// SPDX-License-Identifier: MPL-2.0
#include "diagnostics.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"
#include <string.h>
namespace drivemode {
Diagnostics::Diagnostics() : started_(false), stop_(false), pending_(false), busy_(false) {
  pthread_mutex_init(&mutex_, NULL);
  pthread_cond_init(&cond_, NULL);
}
Diagnostics::~Diagnostics() {
  pthread_mutex_lock(&mutex_);
  stop_ = true;
  pthread_cond_signal(&cond_);
  pthread_mutex_unlock(&mutex_);
  diag_.cancel();
  if (started_) pthread_join(thread_, NULL);
  pthread_cond_destroy(&cond_);
  pthread_mutex_destroy(&mutex_);
}
bool Diagnostics::start() {
  if (started_) return true;
  if (!diag_.init()) return false;
  started_ = pthread_create(&thread_, NULL, entry, this) == 0;
  return started_;
}
bool Diagnostics::request_scan() {
  pthread_mutex_lock(&mutex_);
  const bool accepted = started_ && !stop_ && !busy_ && !pending_;
  if (accepted) { pending_ = true; pthread_cond_signal(&cond_); }
  pthread_mutex_unlock(&mutex_);
  return accepted;
}
Snapshot Diagnostics::snapshot(bool* busy) {
  pthread_mutex_lock(&mutex_);
  Snapshot s = latest_;
  if (busy) *busy = busy_ || pending_;
  pthread_mutex_unlock(&mutex_);
  return s;
}
Reading Diagnostics::read(uint8_t ecu, uint16_t did) {
  Reading r;
  // Strictly validate the echoed DID ourselves: the SDK's read helper only
  // validates the service. No writes, sessions, resets or fault clearing.
  const uint8_t request[] = {0x22, uint8_t(did >> 8), uint8_t(did)};
  uint8_t reply[128];
  size_t size = 0;
  const nbt::app::Diag::Status status = diag_.request(ecu, request, sizeof(request), reply, sizeof(reply), &size, 1200);
  switch (status) {
    case nbt::app::Diag::kOk: r.result = Result::Ok; break;
    case nbt::app::Diag::kTimeout: r.result = Result::Timeout; break;
    case nbt::app::Diag::kRefused: r.result = Result::Refused; break;
    case nbt::app::Diag::kNoRoute: r.result = Result::NoRoute; break;
    case nbt::app::Diag::kNotParked: r.result = Result::NotParked; break;
    case nbt::app::Diag::kBusy: r.result = Result::Busy; break;
    case nbt::app::Diag::kMalformed: r.result = Result::Malformed; break;
    case nbt::app::Diag::kNoChannel: r.result = Result::NoChannel; break;
    case nbt::app::Diag::kCancelled: r.result = Result::Cancelled; break;
  }
  r = decode_reply(r.result, did, reply, size);
  char hex[129];
  static const char digits[] = "0123456789ABCDEF";
  for (size_t i = 0; i < r.size; ++i) {
    hex[i * 2] = digits[r.bytes[i] >> 4]; hex[i * 2 + 1] = digits[r.bytes[i] & 15];
  }
  hex[r.size * 2] = 0;
  nbt::app::log_info("read ecu=%02X did=%04X status=%s nrc=%02X data=%s", ecu, did, result_text(r.result), r.nrc, hex);
  return r;
}
void* Diagnostics::entry(void* context) { static_cast<Diagnostics*>(context)->run(); return NULL; }
void Diagnostics::run() {
  pthread_mutex_lock(&mutex_);
  while (!stop_) {
    while (!stop_ && !pending_) pthread_cond_wait(&cond_, &mutex_);
    if (stop_) break;
    pending_ = false; busy_ = true;
    pthread_mutex_unlock(&mutex_);
    Snapshot s = scan(*this);
    s.completed_ms = nbt::app::monotonic_ms();
    pthread_mutex_lock(&mutex_);
    s.sequence = latest_.sequence + 1;
    latest_ = s; busy_ = false;
  }
  pthread_mutex_unlock(&mutex_);
}
}
