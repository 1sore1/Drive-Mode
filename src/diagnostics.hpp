// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_DIAGNOSTICS_HPP
#define DRIVEMODE_DIAGNOSTICS_HPP
#include <pthread.h>
#include "nbt/app/diag.hpp"
#include "core.hpp"
namespace drivemode {
class Diagnostics : private Reader {
 public:
  Diagnostics();
  ~Diagnostics();
  bool start();
  bool request_scan();
  Snapshot snapshot(bool* busy);
 private:
  Diagnostics(const Diagnostics&);
  Diagnostics& operator=(const Diagnostics&);
  Reading read(uint8_t ecu, uint16_t did);
  static void* entry(void* context);
  void run();
  nbt::app::Diag diag_;
  pthread_t thread_;
  pthread_mutex_t mutex_;
  pthread_cond_t cond_;
  bool started_, stop_, pending_, busy_;
  Snapshot latest_;
};
}
#endif
