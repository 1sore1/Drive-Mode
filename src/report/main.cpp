// SPDX-License-Identifier: MPL-2.0
#include <atomic>
#include <cstring>
#include <poll.h>
#include <pthread.h>

#include "nbt/app/car_data.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/diag.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/diag_wire.h"
#include "nbt/ui/window.hpp"
#include "awd_probe.hpp"
#include "compatibility.hpp"
#include "cycle_channel.hpp"
#include "dashboard.hpp"
#include "drive_cycle.hpp"
#include "dtc_reply.hpp"
#include "live_preference.hpp"
#include "live_test.hpp"
#include "manual_drive.hpp"

namespace {
using nbt::app::Diag;
using drivemode::DriveIssue;

drivemode::LiveSample sample_live_mode(const nbt::app::CarData& car) {
  char value[201];
  uint64_t sequence = 0;
  if (!car.read("driving.mode", value, sizeof(value), &sequence))
    return {drivemode::LiveMode::Unavailable, 0};
  return {drivemode::decode_live_mode(value), sequence};
}

struct ModeSignal {
  const char* name;
  char last_value[201];

  void poll(const nbt::app::CarData& car_data, uint64_t now) {
    char value[sizeof(last_value)];
    uint64_t sequence = 0;
    if (!car_data.read(name, value, sizeof(value), &sequence)) return;
    if (std::strcmp(last_value, value) == 0) return;
    std::strcpy(last_value, value);
    nbt::app::log_info("MODE sample_ms=%llu property=%s sequence=%llu value=%s",
                       static_cast<unsigned long long>(now), name,
                       static_cast<unsigned long long>(sequence), value);
  }
};

class ModeCapture {
 public:
  void init() {
    available_ = car_data_.init();
    nbt::app::log_info("MODE capture=%s", available_ ? "available" : "unavailable");
  }

  bool available() const { return available_; }

  void poll(uint64_t now, bool cycle_context = false) {
    if (!available_) return;
    for (ModeSignal& signal : signals_) signal.poll(car_data_, now);
    if (cycle_context) context_.poll(car_data_, now);
  }

 private:
  nbt::app::CarData car_data_;
  bool available_ = false;
  ModeSignal signals_[3] = {{"driving.mode", {}}, {"driving.mode35up", {}},
                            {"driving.DSCActive", {}}};
  ModeSignal context_ = {"hmi.graphicalContext", {}};
};

// Diagnostic data can exceed one log line. Preserve every byte with offsets.
void log_payload(uint8_t ecu, uint16_t did, const uint8_t* bytes, size_t size) {
  const char digits[] = "0123456789ABCDEF";
  for (size_t offset = 0; offset < size;) {
    char hex[65];
    const size_t count = size - offset < 32 ? size - offset : 32;
    for (size_t i = 0; i < count; ++i) {
      hex[2 * i] = digits[bytes[offset + i] >> 4];
      hex[2 * i + 1] = digits[bytes[offset + i] & 15];
    }
    hex[2 * count] = '\0';
    nbt::app::log_info("ID ecu=%02X did=%04X offset=%u total=%u data=%s", unsigned(ecu),
                       unsigned(did), unsigned(offset), unsigned(size), hex);
    offset += count;
  }
}

bool positive(Diag::Status status, const uint8_t* reply, size_t size, uint8_t service,
              uint8_t ecu, unsigned identifier) {
  if (status != Diag::kOk) {
    nbt::app::log_info("READ ecu=%02X sid=%02X id=%04X bridge_status=%u",
                       unsigned(ecu), unsigned(service), identifier, unsigned(status));
    return false;
  }
  if (size == 3 && reply[0] == 0x7F && reply[1] == service) {
    nbt::app::log_info("READ ecu=%02X sid=%02X id=%04X nrc=%02X",
                       unsigned(ecu), unsigned(service), identifier, unsigned(reply[2]));
    return false;
  }
  return true;
}

enum ScanState { kIdle, kReading, kComplete, kPartial, kOffline, kCompatibility, kProbeAccepted, kProbeBlocked, kProbeUnconfirmed };

class Collector : private drivemode::Reader {
 public:
  explicit Collector(bool connect) : worker_started_(false), stopping_(false), state_(kOffline) {
    pthread_mutex_init(&snapshot_mutex_, nullptr);
    if (connect && diag_.init()) state_ = kIdle;
  }
  ~Collector() {
    stopping_ = true;
    diag_.cancel();
    if (worker_started_) pthread_join(worker_, nullptr);
    pthread_mutex_destroy(&snapshot_mutex_);
  }
  ScanState state() const { return state_.load(); }
  drivemode::Snapshot snapshot() {
    pthread_mutex_lock(&snapshot_mutex_);
    const auto value = snapshot_;
    pthread_mutex_unlock(&snapshot_mutex_);
    return value;
  }
  bool start_vehicle() { return start_worker(run_vehicle); }
  bool start_compatibility() { return start_worker(run_compatibility); }
  drivemode::CompatibilityCheck compatibility() {
    pthread_mutex_lock(&snapshot_mutex_);
    const auto value = compatibility_;
    pthread_mutex_unlock(&snapshot_mutex_);
    return value;
  }
  drivemode::CycleStatus cycle_status() const { return cycle_status_.load(); }
  DriveIssue drive_issue() const { return drive_issue_.load(); }
  bool manual_active() const { return manual_active_.load(); }
  void end_manual(drivemode::RestoreTrigger trigger) {
    using drivemode::RestoreTrigger;
    if (trigger == RestoreTrigger::Fallback) {
      shutdown_restore_ = true;
    } else if (drivemode::off_target_active(cycle_status())) {
      RestoreTrigger expected = RestoreTrigger::Wait;
      manual_restore_.compare_exchange_strong(expected, trigger);
    }
  }
  void restore_manual() {
    using drivemode::CycleStatus;
    const CycleStatus current = cycle_status();
    if (drivemode::off_target_active(current)) {
      end_manual(drivemode::RestoreTrigger::Operator);
      return;
    }
    if (state() == kOffline || manual_active() || current == CycleStatus::Running) return;
    if (worker_started_) pthread_join(worker_, nullptr);
    const bool retry = current == CycleStatus::RestoreUnconfirmed;
    drive_issue_ = DriveIssue::None;
    cycle_status_ = CycleStatus::Running;
    worker_started_ = pthread_create(&worker_, nullptr, retry ? run_retry_awd : run_manual_awd, this) == 0;
    if (!worker_started_) cycle_status_ = retry ? current : CycleStatus::Unavailable;
  }
  void start_manual(uint64_t live_sequence = 0) {
    using drivemode::CycleStatus;
    const CycleStatus current = cycle_status();
    if (state() == kOffline || manual_active() || current == CycleStatus::Running ||
        current == CycleStatus::RestoreUnconfirmed) return;
    if (worker_started_) pthread_join(worker_, nullptr);
    shutdown_restore_ = false;
    manual_restore_ = drivemode::RestoreTrigger::Wait;
    live_sequence_ = live_sequence;
    manual_active_ = true;
    drive_issue_ = DriveIssue::None;
    cycle_status_ = CycleStatus::Running;
    worker_started_ = pthread_create(&worker_, nullptr, run_manual, this) == 0;
    if (!worker_started_) {
      manual_active_ = false;
      cycle_status_ = CycleStatus::Unavailable;
    }
  }
  void start_cycle() {
    if (state() == kOffline || manual_active() || !drivemode::can_start_cycle(cycle_status())) return;
    if (worker_started_) pthread_join(worker_, nullptr);
    shutdown_restore_ = false;
    live_sequence_ = 0;
    drive_issue_ = DriveIssue::None;
    cycle_status_ = drivemode::CycleStatus::Running;
    worker_started_ = pthread_create(&worker_, nullptr, run_cycle, this) == 0;
    if (!worker_started_) cycle_status_ = drivemode::CycleStatus::Unavailable;
  }
  void start(bool probe = false) { start_worker(probe ? run_probe : run); }

 private:
  bool start_worker(void* (*entry)(void*)) {
    if (state() == kReading || state() == kOffline) return false;
    if (worker_started_) pthread_join(worker_, nullptr);
    state_ = kReading;
    worker_started_ = pthread_create(&worker_, nullptr, entry, this) == 0;
    if (!worker_started_) {
      nbt::app::log_info("REPORT worker could not start");
      state_ = kPartial;
    }
    return worker_started_;
  }

  static void* run_vehicle(void* context) {
    Collector& collector = *static_cast<Collector*>(context);
    auto snapshot = drivemode::scan(collector);
    snapshot.completed_ms = nbt::app::monotonic_ms();
    pthread_mutex_lock(&collector.snapshot_mutex_);
    snapshot.sequence = collector.snapshot_.sequence + 1;
    collector.snapshot_ = snapshot;
    pthread_mutex_unlock(&collector.snapshot_mutex_);
    collector.state_ = kComplete;
    return nullptr;
  }

  static void* run_compatibility(void* context) {
    Collector& collector = *static_cast<Collector*>(context);
    const auto check = collector.read_compatibility();
    pthread_mutex_lock(&collector.snapshot_mutex_);
    collector.compatibility_ = check;
    pthread_mutex_unlock(&collector.snapshot_mutex_);
    collector.state_ = kCompatibility;
    return nullptr;
  }

  static void* run_manual(void* context) {
    Collector& collector = *static_cast<Collector*>(context);
    using drivemode::CycleStatus;
    using drivemode::ManualResult;
    nbt::app::log_info("MANUAL begin source=%s", collector.live_sequence_ ? "live" : "button");
    bool active = false;
    const bool baseline = collector.read_faults(0x29, &active) && collector.read_faults(0x19, &active);
    if (!baseline || active)
      collector.drive_issue_ = active ? DriveIssue::ActiveFault : DriveIssue::FaultReadFailed;
    const auto result = baseline && !active ? drivemode::run_manual_drive(collector) : ManualResult::Blocked;
    if (result != ManualResult::Blocked) {
      nbt::app::log_info("MANUAL final fault snapshot");
      collector.read_faults(0x29);
      collector.read_faults(0x19);
    }
    nbt::app::log_info("MANUAL end result=%u baseline_ok=%u baseline_active_fault=%u",
                       unsigned(result), unsigned(baseline), unsigned(active));
    switch (result) {
      case ManualResult::Blocked: collector.cycle_status_ = CycleStatus::Blocked; break;
      case ManualResult::OperatorRestored: collector.cycle_status_ = CycleStatus::ManualAwdRestored; break;
      case ManualResult::ProfileRestored: collector.cycle_status_ = CycleStatus::LiveRestored; break;
      case ManualResult::FallbackRestored: collector.cycle_status_ = CycleStatus::ManualFallback; break;
      case ManualResult::RestoreUnconfirmed: collector.cycle_status_ = CycleStatus::RestoreUnconfirmed; break;
    }
    collector.manual_active_ = false;
    return nullptr;
  }

  drivemode::Reading read(uint8_t ecu, uint16_t did) override {
    if (stopping_) return drivemode::decode_reply(drivemode::Result::Cancelled, did, nullptr, 0);
    const uint8_t request[] = {0x22, uint8_t(did >> 8), uint8_t(did)};
    uint8_t reply[67];
    size_t size = 0;
    const auto status = diag_.request(ecu, request, sizeof(request), reply, sizeof(reply), &size, 1200);
    using drivemode::Result;
    switch (status) {
      case Diag::kOk: return drivemode::decode_reply(Result::Ok, did, reply, size);
      case Diag::kTimeout: return drivemode::decode_reply(Result::Timeout, did, nullptr, 0);
      case Diag::kRefused: return drivemode::decode_reply(Result::Refused, did, nullptr, 0);
      case Diag::kNoRoute: return drivemode::decode_reply(Result::NoRoute, did, nullptr, 0);
      case Diag::kNotParked: return drivemode::decode_reply(Result::NotParked, did, nullptr, 0);
      case Diag::kBusy: return drivemode::decode_reply(Result::Busy, did, nullptr, 0);
      case Diag::kMalformed: return drivemode::decode_reply(Result::Malformed, did, nullptr, 0);
      case Diag::kCancelled: return drivemode::decode_reply(Result::Cancelled, did, nullptr, 0);
      default: return drivemode::Reading();
    }
  }

  void confirm_awd(bool retry) {
    using drivemode::CycleStatus;
    using drivemode::ManualResult;
    const auto result = drivemode::restore_manual_awd(*this);
    nbt::app::log_info("MANUAL single AWD result=%u", unsigned(result));
    cycle_status_ = result == ManualResult::OperatorRestored ? CycleStatus::ManualAwdRestored :
        result == ManualResult::Blocked && !retry ? CycleStatus::Blocked : CycleStatus::RestoreUnconfirmed;
  }
  static void* run_manual_awd(void* context) {
    static_cast<Collector*>(context)->confirm_awd(false);
    return nullptr;
  }
  static void* run_retry_awd(void* context) {
    static_cast<Collector*>(context)->confirm_awd(true);
    return nullptr;
  }

  static void* run_cycle(void* context) {
    Collector& collector = *static_cast<Collector*>(context);
    using drivemode::CycleStatus;
    using drivemode::DriveCycleResult;
    nbt::app::log_info("CYCLE begin sample_ms=%llu",
                       static_cast<unsigned long long>(nbt::app::monotonic_ms()));
    bool active = false;
    const bool baseline = collector.read_faults(0x29, &active) && collector.read_faults(0x19, &active);
    if (!baseline || active)
      collector.drive_issue_ = active ? DriveIssue::ActiveFault : DriveIssue::FaultReadFailed;
    const auto result = baseline && !active ? drivemode::run_drive_cycle(collector) :
                                             DriveCycleResult::PreconditionsFailed;
    if (result != DriveCycleResult::PreconditionsFailed) {
      nbt::app::log_info("CYCLE final fault snapshot");
      collector.read_faults(0x29);
      collector.read_faults(0x19);
    }
    nbt::app::log_info("CYCLE end result=%u baseline_ok=%u baseline_active_fault=%u sample_ms=%llu",
                       unsigned(result), unsigned(baseline), unsigned(active),
                       static_cast<unsigned long long>(nbt::app::monotonic_ms()));
    switch (result) {
      case DriveCycleResult::PreconditionsFailed: collector.cycle_status_ = CycleStatus::Blocked; break;
      case DriveCycleResult::RwdUnconfirmedAwdVerified: collector.cycle_status_ = CycleStatus::AwdRestored; break;
      case DriveCycleResult::BothTargetsVerified: collector.cycle_status_ = CycleStatus::BothTargets; break;
      case DriveCycleResult::AwdRestoreUnconfirmed: collector.cycle_status_ = CycleStatus::RestoreUnconfirmed; break;
      case DriveCycleResult::ClutchOpenAwdRestored: collector.cycle_status_ = CycleStatus::ClutchOpenRestored; break;
    }
    return nullptr;
  }

  static void* run(void* context) {
    static_cast<Collector*>(context)->collect();
    return nullptr;
  }

  static void* run_probe(void* context) {
    Collector& collector = *static_cast<Collector*>(context);
    collector.drive_issue_ = DriveIssue::None;
    nbt::app::log_info("AWD PROBE begin");
    const auto result = drivemode::probe_awd(collector);
    const ScanState state = result == drivemode::AwdProbeResult::AcceptedInAwd ? kProbeAccepted :
        result == drivemode::AwdProbeResult::PreconditionsFailed ? kProbeBlocked : kProbeUnconfirmed;
    nbt::app::log_info("AWD PROBE end result=%u", unsigned(result));
    collector.state_ = state;
    return nullptr;
  }

  template <typename Transport>
  friend drivemode::AwdProbeResult drivemode::probe_awd(Transport&);
  template <typename Port>
  friend drivemode::DriveCycleResult drivemode::run_drive_cycle(Port&);
  template <typename Port>
  friend drivemode::ManualResult drivemode::run_manual_drive(Port&);
  template <typename Port>
  friend drivemode::ManualResult drivemode::restore_manual_awd(Port&);
  template <typename Port>
  friend bool drivemode::verify_awd_after_restore(Port&);

  bool match_reply(uint8_t ecu, const uint8_t* request, size_t request_size,
                   const uint8_t* expected, size_t expected_size, unsigned timeout = 1200) {
    if (stopping_) return false;
    uint8_t reply[NBT_DIAG_WIRE_REPLY_MAX];
    size_t size = 0;
    const auto status = diag_.request(ecu, request, request_size, reply, sizeof(reply), &size, timeout);
    const unsigned id = request_size >= 3 ? (unsigned(request[1]) << 8) | request[2] : request[1];
    if (!positive(status, reply, size, request[0], ecu, id)) return false;
    const bool match = size == expected_size && std::memcmp(reply, expected, size) == 0;
    nbt::app::log_info("AWD PROBE ecu=%02X sid=%02X id=%04X length=%u match=%u",
                       unsigned(ecu), unsigned(request[0]), id, unsigned(size), unsigned(match));
    return match;
  }

  drivemode::CompatibilityCheck read_compatibility() {
    const auto check = drivemode::check_compatibility(*this);
    nbt::app::log_info("COMPATIBILITY DSC=%06X status=%u VTG=%06X status=%u",
                       unsigned(check.dsc.id), unsigned(check.dsc.status),
                       unsigned(check.vtg.id), unsigned(check.vtg.status));
    return check;
  }

  bool matches_firmware() {
    using drivemode::CompatibilityStatus;
    const auto status = read_compatibility().status();
    if (status == CompatibilityStatus::Match) return true;
    drive_issue_ = status == CompatibilityStatus::Unsupported ? DriveIssue::Unsupported :
                   DriveIssue::CompatibilityUnknown;
    return false;
  }

  uint8_t target_readback(uint8_t function_value) {
    const uint8_t function[] = {0x22, 0xDB, 0xE1}, expected[] = {0x62, 0xDB, 0xE1, function_value};
    const uint8_t target[] = {0x22, 0x40, 0x02};
    const bool dsc_matches = match_reply(0x29, function, sizeof(function), expected, sizeof(expected));
    if (stopping_) return 0;
    uint8_t reply[16];
    size_t size = 0;
    const auto status = diag_.request(0x19, target, sizeof(target), reply, sizeof(reply), &size, 1200);
    if (!positive(status, reply, size, target[0], 0x19, 0x4002)) return 0;
    const bool vtg_matches = size == 7 && reply[0] == 0x62 && reply[1] == target[1] &&
                             reply[2] == target[2];
    if (size >= 3) log_payload(0x19, 0x4002, reply + 3, size - 3);
    return dsc_matches && vtg_matches ? reply[5] : 0;
  }

  bool awd_readback() {
    if (target_readback(0x01) == 0x20) return true;
    if (drive_issue() == DriveIssue::None) drive_issue_ = DriveIssue::AwdTargetUnknown;
    return false;
  }
  drivemode::OffTarget rwd_readback() { return drivemode::off_target(target_readback(0x00)); }

  bool parked_running() {
    const uint8_t gear[] = {0x22, 0xDA, 0x2E}, park_running[] = {0x62, 0xDA, 0x2E, 0x00, 0x01};
    const uint8_t speed[] = {0x01, 0x0D}, zero[] = {0x41, 0x0D, 0x00};
    const uint8_t rpm[] = {0x01, 0x0C};
    drive_issue_ = DriveIssue::MotionUnknown;
    if (stopping_) return false;
    uint8_t reply[8];
    size_t size = 0;
    const auto status = diag_.request(0x12, rpm, sizeof(rpm), reply, sizeof(reply), &size, 500);
    if (!positive(status, reply, size, rpm[0], 0x12, rpm[1])) return false;
    if (size != 4 || reply[0] != 0x41 || reply[1] != rpm[1]) return false;
    const bool running = reply[2] || reply[3];
    nbt::app::log_info("AWD PROBE engine_running=%u", unsigned(running));
    if (!running) {
      drive_issue_ = DriveIssue::EngineStopped;
      return false;
    }
    if (!check_motion(0x18, gear, sizeof(gear), park_running, sizeof(park_running), DriveIssue::SelectPark) ||
        !check_motion(0x12, speed, sizeof(speed), zero, sizeof(zero), DriveIssue::VehicleMoving)) return false;
    drive_issue_ = DriveIssue::None;
    return true;
  }

  bool check_motion(uint8_t ecu, const uint8_t* request, size_t request_size,
                    const uint8_t* expected, size_t expected_size, DriveIssue mismatch) {
    if (stopping_) return false;
    uint8_t reply[8];
    size_t size = 0;
    const auto status = diag_.request(ecu, request, request_size, reply, sizeof(reply), &size, 500);
    const unsigned id = request_size == 3 ? (unsigned(request[1]) << 8) | request[2] : request[1];
    if (!positive(status, reply, size, request[0], ecu, id) || size != expected_size ||
        std::memcmp(reply, expected, request_size) != 0) return false;
    const bool matches = std::memcmp(reply, expected, expected_size) == 0;
    nbt::app::log_info("AWD PROBE ecu=%02X sid=%02X id=%04X length=%u match=%u",
                       unsigned(ecu), unsigned(request[0]), id, unsigned(size), unsigned(matches));
    if (!matches) drive_issue_ = mismatch;
    return matches;
  }

  bool request_drive(uint8_t value) {
    const uint8_t request[] = {0x2E, 0xDB, 0xE1, value}, ack[] = {0x6E, 0xDB, 0xE1};
    nbt::app::log_info("CYCLE drive_request=%s sample_ms=%llu", value == 0 ? "RWD" : "AWD",
                       static_cast<unsigned long long>(nbt::app::monotonic_ms()));
    return match_reply(0x29, request, sizeof(request), ack, sizeof(ack), 3000);
  }

  bool request_awd() { return request_drive(0x01); }
  bool request_rwd() {
    if (shutdown_restore_) return false;
    if (live_sequence_) {
      nbt::app::CarData car;
      if (!car.init()) {
        drive_issue_ = DriveIssue::LiveModeChanged;
        return false;
      }
      const auto latest = sample_live_mode(car);
      if (latest.mode != drivemode::LiveMode::DscOff || latest.sequence < live_sequence_) {
        drive_issue_ = DriveIssue::LiveModeChanged;
        nbt::app::log_info("LIVE opening blocked; DSC OFF changed or unavailable");
        return false;
      }
    }
    request_drive(0x00);
    return true;
  }
  drivemode::RestoreTrigger wait_manual_awd(drivemode::OffTarget target) {
    using drivemode::CycleStatus;
    using drivemode::RestoreTrigger;
    const uint64_t began = nbt::app::monotonic_ms();
    if (!began) return RestoreTrigger::ClockError;
    const bool open = target == drivemode::OffTarget::ClutchOpen;
    cycle_status_ = live_sequence_ ? (open ? CycleStatus::LiveClutchOpen : CycleStatus::LiveRear) :
                                    (open ? CycleStatus::ManualClutchOpen : CycleStatus::ManualRear);
    auto trigger = drivemode::restore_wait_trigger(manual_restore_, shutdown_restore_, began, began);
    while (trigger == RestoreTrigger::Wait) {
      ::poll(nullptr, 0, 50);
      trigger = drivemode::restore_wait_trigger(manual_restore_, shutdown_restore_, began,
                                                nbt::app::monotonic_ms());
    }
    nbt::app::log_info("MANUAL restore_trigger=%s", trigger == RestoreTrigger::Operator ? "operator" :
                       trigger == RestoreTrigger::Profile ? "live-profile" :
                       trigger == RestoreTrigger::Fallback ? "fallback" : "clock-error");
    cycle_status_ = CycleStatus::Running;
    return trigger;
  }

  void request_restore() {
    if (parked_running()) request_awd();
    else nbt::app::log_info("CYCLE AWD restore blocked by stationary checks");
  }

  bool read_id(uint8_t ecu, uint16_t did, uint32_t* sgbd = nullptr) {
    const uint8_t request[] = {0x22, uint8_t(did >> 8), uint8_t(did)};
    uint8_t reply[NBT_DIAG_WIRE_REPLY_MAX];
    size_t size = 0;
    const auto status = diag_.request(ecu, request, sizeof(request), reply, sizeof(reply), &size, 1200);
    if (!positive(status, reply, size, request[0], ecu, did)) return false;
    if (size < 4 || reply[0] != 0x62 || reply[1] != request[1] || reply[2] != request[2]) {
      nbt::app::log_info("ID ecu=%02X did=%04X malformed reply size=%u",
                         unsigned(ecu), unsigned(did), unsigned(size));
      return false;
    }
    log_payload(ecu, did, reply + 3, size - 3);
    if (sgbd && size == 6) {
      *sgbd = (uint32_t(reply[3]) << 16) | (uint32_t(reply[4]) << 8) | uint32_t(reply[5]);
    }
    return true;
  }

  bool read_faults(uint8_t ecu, bool* active = nullptr) {
    const uint8_t request[] = {0x19, 0x02, 0xFF};
    uint8_t reply[NBT_DIAG_WIRE_REPLY_MAX];
    size_t size = 0;
    const auto status = diag_.request(ecu, request, sizeof(request), reply, sizeof(reply), &size, 4000);
    if (!positive(status, reply, size, request[0], ecu, request[1])) return false;
    if (!drivemode::valid_dtc_reply(reply, size)) {
      nbt::app::log_info("DTC ecu=%02X malformed reply size=%u", unsigned(ecu), unsigned(size));
      return false;
    }
    nbt::app::log_info("DTC ecu=%02X count=%u supported_status_mask=%02X", unsigned(ecu),
                       unsigned((size - 3) / 4), unsigned(reply[2]));
    for (size_t i = 3; i < size; i += 4) {
      if (active && (reply[i + 3] & 0x01)) *active = true;
      nbt::app::log_info("DTC ecu=%02X code=%02X%02X%02X status=%02X", unsigned(ecu),
                         unsigned(reply[i]), unsigned(reply[i + 1]),
                         unsigned(reply[i + 2]), unsigned(reply[i + 3]));
    }
    return reply[2] != 0;
  }

  void collect() {
    // BMW SGBD/SVK and standard hardware and software IDs. Exclude VIN and serial numbers.
    const uint16_t ids[] = {0xF150, 0xF101, 0xF181, 0xF187, 0xF188, 0xF189, 0xF191};
    const uint8_t ecus[] = {0x29, 0x19};
    bool complete = true;
    uint32_t dsc_id = 0, vtg_id = 0;
    nbt::app::log_info("REPORT begin DSC=29 VTG=19");
    for (uint8_t ecu : ecus) {
      if (stopping_) break;
      const bool faults_ok = read_faults(ecu);
      bool identified = false;
      bool software = false;
      for (uint16_t did : ids) {
        if (stopping_) break;
        uint32_t* id = did == 0xF150 ? (ecu == 0x29 ? &dsc_id : &vtg_id) : nullptr;
        if (!read_id(ecu, did, id)) continue;
        identified |= did == 0xF150;
        software |= did == 0xF101 || did == 0xF181 || did == 0xF188 || did == 0xF189;
      }
      nbt::app::log_info("SUMMARY ecu=%02X identified=%u software=%u faults_read=%u", unsigned(ecu),
                         unsigned(identified), unsigned(software), unsigned(faults_ok));
      complete &= identified && software && faults_ok;
    }
    if (!stopping_ && dsc_id == 0x0F1620 && vtg_id == 0x0F1480) {
      const bool dsc_function_read = read_id(0x29, 0xDBE1);
      const bool vtg_target_read = !stopping_ && read_id(0x19, 0x4002);
      nbt::app::log_info("READBACK dsc_function=%u vtg_target=%u", unsigned(dsc_function_read),
                         unsigned(vtg_target_read));
    }
    nbt::app::log_info("REPORT end status=%s", stopping_ ? "cancelled" : complete ? "complete" : "partial");
    state_ = complete && !stopping_ ? kComplete : kPartial;
  }

  Diag diag_;
  pthread_t worker_;
  bool worker_started_;
  std::atomic<bool> stopping_;
  std::atomic<ScanState> state_;
  std::atomic<drivemode::CycleStatus> cycle_status_{drivemode::CycleStatus::Waiting};
  std::atomic<DriveIssue> drive_issue_{DriveIssue::None};
  std::atomic<bool> manual_active_{false}, shutdown_restore_{false};
  std::atomic<drivemode::RestoreTrigger> manual_restore_{drivemode::RestoreTrigger::Wait};
  uint64_t live_sequence_ = 0;
  pthread_mutex_t snapshot_mutex_;
  drivemode::Snapshot snapshot_;
  drivemode::CompatibilityCheck compatibility_ = {
      {0, drivemode::CompatibilityStatus::Unverified, drivemode::BlockIssue::IdNotRead},
      {0, drivemode::CompatibilityStatus::Unverified, drivemode::BlockIssue::IdNotRead}};
};

int run_mode_service(nbt::app::Lifecycle& lifecycle) {
  using drivemode::CycleStatus;
  using drivemode::DriveStatus;
  using drivemode::LiveReturn;
  using drivemode::LiveStatus;
  using drivemode::RestoreTrigger;
  ModeCapture capture;
  capture.init();
  nbt::app::CarData live_data;
  live_data.init();
  const drivemode::LivePreference preference(lifecycle.data_dir());
  bool live_enabled = preference.enabled();
  bool save_failed = false;
  drivemode::LiveMonitor live_monitor;
  uint64_t live_off_sequence = 0;
  bool live_return_sent = false;
  Collector collector(true);
  drivemode::CycleChannel channel;
  const bool ready = collector.state() != kOffline && channel.open(lifecycle.data_dir(), true);
  nbt::app::log_info("CYCLE service=%s Live saved=%s", ready ? "available" : "unavailable",
                     live_enabled ? "on" : "off");
  if (!lifecycle.send_ready()) return 1;
  DriveStatus last{CycleStatus::Waiting, LiveStatus::Off, DriveIssue::None};
  uint64_t context_until = 0;
  while (!lifecycle.stopping() || collector.cycle_status() == CycleStatus::Running || collector.manual_active()) {
    const uint64_t now = nbt::app::monotonic_ms();
    if (lifecycle.stopping()) collector.end_manual(RestoreTrigger::Fallback);
    if (collector.cycle_status() == CycleStatus::Running || collector.manual_active()) context_until = now + 3000;
    capture.poll(now, context_until && now <= context_until);
    const auto sample = sample_live_mode(live_data);
    drivemode::DriveRequest request = {};
    const bool received = ready && !lifecycle.stopping() && channel.receive(request);
    if (received) {
      if (!request.issued || now < request.issued || now - request.issued > 2000) {
        nbt::app::log_info("CYCLE ignored stale UI request");
      } else {
        capture.poll(now, true);
        switch (request.command) {
          case drivemode::DriveCommand::Cycle: collector.start_cycle(); break;
          case drivemode::DriveCommand::Open: collector.start_manual(); break;
          case drivemode::DriveCommand::Restore: collector.restore_manual(); break;
          case drivemode::DriveCommand::Status: break;
          case drivemode::DriveCommand::EnableLive:
            save_failed = !preference.save(true);
            live_enabled = !save_failed;
            nbt::app::log_info("LIVE enable saved=%u", unsigned(!save_failed));
            break;
          case drivemode::DriveCommand::DisableLive:
            live_enabled = false;
            save_failed = !preference.save(false);
            if (live_off_sequence && collector.manual_active()) {
              collector.end_manual(RestoreTrigger::Fallback);
            }
            nbt::app::log_info("LIVE disable saved=%u", unsigned(!save_failed));
            break;
        }
      }
    }
    if (!lifecycle.stopping()) {
      const auto cycle = collector.cycle_status();
      const bool can_open = ready && live_enabled && !collector.manual_active() &&
                            cycle != CycleStatus::Running && cycle != CycleStatus::RestoreUnconfirmed;
      if (live_monitor.update(sample, can_open)) {
        live_off_sequence = sample.sequence;
        live_return_sent = false;
        nbt::app::log_info("LIVE DSC OFF sequence=%llu",
                           static_cast<unsigned long long>(live_off_sequence));
        collector.start_manual(live_off_sequence);
      }
      if (live_off_sequence && !collector.manual_active()) live_off_sequence = 0;
      if (live_off_sequence && !live_return_sent && drivemode::live_off(collector.cycle_status())) {
        const auto restore = drivemode::live_return(sample, live_off_sequence);
        if (restore != LiveReturn::Wait) {
          live_return_sent = true;
          nbt::app::log_info("LIVE restore requested source=%s sequence=%llu",
                             restore == LiveReturn::Profile ? "profile" : "fallback",
                             static_cast<unsigned long long>(sample.sequence));
          collector.end_manual(restore == LiveReturn::Profile ? RestoreTrigger::Profile : RestoreTrigger::Fallback);
        }
      }
    }
    const LiveStatus live_status = save_failed ? LiveStatus::SaveFailed :
        !live_enabled ? LiveStatus::Off : live_off_sequence ? LiveStatus::Running :
        live_monitor.waiting_for_dsc_off() ? LiveStatus::WaitForDscOff : LiveStatus::WaitForAwdProfile;
    const DriveStatus status{collector.cycle_status(), live_status, collector.drive_issue()};
    if (received || status.cycle != last.cycle || status.live != last.live || status.issue != last.issue) {
      channel.send(status);
      last = status;
    }
    if (!lifecycle.stopping()) lifecycle.tick(now, nullptr, nullptr);
    ::poll(nullptr, 0, 100);
  }
  return 0;
}

const char* status_text(ScanState state) {
  switch (state) {
    case kIdle: return "Ready to scan";
    case kReading: return "Reading DSC and VTG";
    case kComplete: return "Scan complete";
    case kPartial: return "Partial report";
    case kOffline: return "Diagnostics unavailable";
    case kCompatibility: return "Compatibility check complete";
    case kProbeAccepted: return "AWD command accepted; AWD still reported";
    case kProbeBlocked: return "AWD probe blocked by preconditions";
    case kProbeUnconfirmed: return "AWD command unconfirmed; export the log";
  }
  return "Offline";
}

const char* cycle_text(drivemode::CycleStatus status, ScanState state) {
  using drivemode::CycleStatus;
  switch (status) {
    case CycleStatus::Waiting: return status_text(state);
    case CycleStatus::Running: return "Drive cycle in progress";
    case CycleStatus::Blocked: return "Command blocked by preconditions";
    case CycleStatus::AwdRestored: return "AWD verified | RWD unconfirmed";
    case CycleStatus::BothTargets: return "Both targets verified | AWD restored";
    case CycleStatus::ClutchOpenRestored: return "Clutch-open target | AWD restored";
    case CycleStatus::RestoreUnconfirmed: return "AWD restoration unconfirmed";
    case CycleStatus::Unavailable: return "Cycle service unavailable";
    case CycleStatus::ManualClutchOpen: return "Clutch-open target. Select AWD.";
    case CycleStatus::ManualRear: return "RWD target. Select AWD.";
    case CycleStatus::ManualAwdRestored: return "AWD target verified";
    case CycleStatus::ManualFallback: return "AWD restored automatically";
    case CycleStatus::LiveClutchOpen: return "Clutch-open target. Comfort / Sport+ or Basic AWD.";
    case CycleStatus::LiveRear: return "RWD target. Comfort / Sport+ or Basic AWD.";
    case CycleStatus::LiveRestored: return "AWD restored by Live profile";
  }
  return "Unknown cycle status";
}

const char* compatibility_text(drivemode::CompatibilityStatus status) {
  using drivemode::CompatibilityStatus;
  switch (status) {
    case CompatibilityStatus::Match: return "Compatible";
    case CompatibilityStatus::Unsupported: return "Unsupported";
    case CompatibilityStatus::Unverified: return "Not verified";
  }
  return "Not verified";
}

const char* block_issue_text(drivemode::BlockIssue issue) {
  using drivemode::BlockIssue;
  switch (issue) {
    case BlockIssue::None: return "OK";
    case BlockIssue::IdNotRead: return "ID unread";
    case BlockIssue::IdMismatch: return "ID mismatch";
    case BlockIssue::SoftwareNotRead: return "SW unread";
    case BlockIssue::SoftwareMismatch: return "SW mismatch";
  }
  return "";
}

const char* drive_issue_text(DriveIssue issue) {
  switch (issue) {
    case DriveIssue::EngineStopped: return "Start the engine in P.";
    case DriveIssue::SelectPark: return "Select P.";
    case DriveIssue::VehicleMoving: return "Stop the vehicle and select P.";
    case DriveIssue::MotionUnknown: return "Cannot verify engine, P or speed.";
    case DriveIssue::Unsupported: return "Block or software mismatch.";
    case DriveIssue::CompatibilityUnknown: return "Cannot verify DSC / VTG software.";
    case DriveIssue::AwdTargetUnknown: return "AWD target could not be verified.";
    case DriveIssue::ActiveFault: return "Active DSC or VTG fault.";
    case DriveIssue::FaultReadFailed: return "Could not read DSC / VTG faults.";
    case DriveIssue::LiveModeChanged: return "DSC OFF signal changed or was lost.";
    case DriveIssue::None: return nullptr;
  }
  return nullptr;
}
}

int main(int argc, char** argv) {
  nbt::app::log_init("drivemode-diagnostics");
  nbt::app::Lifecycle lifecycle;
  const int started = lifecycle.init(argc, argv);
  if (started != 0) return started;
  nbt::app::log_install_crash_handlers();
  if (lifecycle.is_service()) return run_mode_service(lifecycle);
  nbt::ui::Window window;
  const nbt::ui::WindowConfig look = {"Drive Mode", 0, 0, false, nullptr, 0};
  if (!window.open(lifecycle, look)) return 1;
  {
    Collector collector(!lifecycle.is_check_mode());
    nbt::app::CarData car_data;
    const bool car_data_available = !lifecycle.is_check_mode() && car_data.init();
    uint64_t last_live_refresh = 0;
    drivemode::MenuNavigation navigation;
    ModeCapture mode_capture;
    const bool background_capture = lifecycle.has_cap("service");
    nbt::ui::Page page;
    nbt::ui::ItemList<3> basic_items;
    nbt::ui::ItemList<1> live_items;
    nbt::ui::ItemList<4> items;
    enum DiagnosticItem { CheckCompatibility, ScanFaults, ProbeAwd, RunCycle };
    items.add("Check compatibility", nbt::ui::kItemAction, "Read only");
    items.add("Scan DSC and VTG", nbt::ui::kItemAction);
    items.add("Test AWD command", nbt::ui::kItemAction);
    items.add("Run drive cycle", nbt::ui::kItemAction);
    using drivemode::CycleStatus;
    using drivemode::DriveCommand;
    using drivemode::DriveRequest;
    using drivemode::DriveStatus;
    using drivemode::LiveStatus;
    drivemode::CycleChannel channel;
    const bool cycle_channel = !lifecycle.is_check_mode() && background_capture &&
                               channel.open(lifecycle.data_dir(), false);
    CycleStatus cycle = CycleStatus::Waiting;
    LiveStatus live_state = LiveStatus::Off;
    DriveIssue drive_issue = DriveIssue::None;
    uint64_t awd_requested_at = 0;
    bool awd_send_failed = false;
    bool live_send_failed = false;
    drivemode::Dashboard dashboard;
    nbt::ui::Dialog confirmation;
    confirmation.lines = 3;
    confirmation.items[0] = "Cancel";
    confirmation.item_count = 2;
    enum class Confirmation { Probe, Cycle, ManualOpen, EnableLive };
    Confirmation confirmed_action = Confirmation::Probe;
    nbt::app::log_info("ready, %dx%d, caps %s", window.width(), window.height(), lifecycle.bridge_caps());
    if (!lifecycle.send_ready()) return 1;
    unsigned status_attempts = cycle_channel ? 3 : 0;
    uint64_t next_status_request = 0;
    if (!lifecycle.is_check_mode() && !background_capture) mode_capture.init();
    collector.start_vehicle();
    while (!lifecycle.stopping()) {
      const uint64_t now = nbt::app::monotonic_ms();
      if ((status_attempts || awd_requested_at) && now >= next_status_request) {
        channel.send(DriveRequest{now, DriveCommand::Status, {}});
        next_status_request = now + (status_attempts ? 500 : 1000);
        if (status_attempts) --status_attempts;
      }
      window.poll(now);
      mode_capture.poll(now);
      DriveStatus service_result;
      if (cycle_channel && channel.receive(service_result)) {
        status_attempts = 0;
        const auto previous = cycle;
        cycle = service_result.cycle;
        live_state = service_result.live;
        drive_issue = service_result.issue;
        if (cycle != previous && cycle != CycleStatus::Running && !drivemode::off_target_active(cycle)) {
          awd_requested_at = 0;
          awd_send_failed = false;
        }
        if (cycle != previous && (cycle == CycleStatus::ManualAwdRestored || cycle == CycleStatus::ManualFallback ||
            cycle == CycleStatus::RestoreUnconfirmed || cycle == CycleStatus::LiveRestored))
          collector.start_vehicle();
      }
      bool navigation_changed = false;
      for (nbt::ui::NavEvent event; window.next(now, &event);) {
        nbt::ui::Action action = {nbt::ui::Action::kNone, 0, event};
        if (page.dialog) {
          action = window.handle(page, event);
        } else {
          int slot = -1;
          if (event.key == nbt::ui::kNavTap) {
            const auto hit = window.renderer().hit(event.x, event.y);
            if (hit.kind == nbt::ui::Hit::kSlot) slot = static_cast<int>(hit.index);
          }
          const auto effect = navigation.handle(event.key, page.item_count(), slot);
          if (effect == drivemode::MenuEffect::Redraw) {
            navigation_changed = true;
            break;
          }
          if (effect == drivemode::MenuEffect::Quit) action.kind = nbt::ui::Action::kQuit;
          else if (effect == drivemode::MenuEffect::Choose) {
            action.kind = nbt::ui::Action::kChoose;
            action.index = navigation.selected();
          }
        }
        if (action.kind == nbt::ui::Action::kQuit) {
          nbt::app::log_info(event.key == nbt::ui::kNavBack ? "BACK pressed: closing" : "BACK held: closing");
          lifecycle.request_stop();
          break;
        }
        const size_t tab = navigation.tab();
        const bool real_dialog = page.dialog == &confirmation;
        const bool in_command = cycle == CycleStatus::Running || drivemode::off_target_active(cycle);
        if (real_dialog && (action.kind == nbt::ui::Action::kAnswer || action.kind == nbt::ui::Action::kDismiss)) {
          page.dialog = nullptr;
          if (action.kind == nbt::ui::Action::kAnswer && action.index == 1) {
            if (confirmed_action == Confirmation::Probe) collector.start(true);
            else {
              const DriveCommand command = confirmed_action == Confirmation::Cycle ? DriveCommand::Cycle :
                  confirmed_action == Confirmation::EnableLive ? DriveCommand::EnableLive : DriveCommand::Open;
              const DriveRequest request{nbt::app::monotonic_ms(), command, {}};
              const bool sent = channel.send(request);
              cycle = sent ? CycleStatus::Running : CycleStatus::Unavailable;
              awd_send_failed = false;
              if (command == DriveCommand::EnableLive) live_send_failed = !sent;
            }
          }
          continue;
        }
        if (tab == 0) {
          if (action.kind == nbt::ui::Action::kChoose &&
              action.index < 2 && cycle_channel) {
            const bool off_target_active = drivemode::off_target_active(cycle);
            if (action.index == 0 && collector.state() != kOffline &&
                (off_target_active || (!in_command && collector.state() != kReading))) {
              const DriveRequest request{nbt::app::monotonic_ms(), DriveCommand::Restore, {}};
              awd_requested_at = 0;
              awd_send_failed = !channel.send(request);
              if (!awd_send_failed) {
                awd_requested_at = request.issued;
                if (!off_target_active) cycle = CycleStatus::Running;
              } else {
                nbt::app::log_info("MANUAL restore request could not be sent");
              }
            } else if (action.index == 1 && !in_command && collector.state() != kReading &&
                       collector.state() != kOffline && cycle != CycleStatus::RestoreUnconfirmed) {
              confirmed_action = Confirmation::ManualOpen;
              confirmation.title = "Select RWD?";
              confirmation.text = "Stay in P. The clutch-open request stays selected until you choose AWD.";
              confirmation.items[1] = "Select RWD";
              confirmation.focus = 0;
              page.dialog = &confirmation;
            }
          } else if (action.kind == nbt::ui::Action::kChoose && action.index == 2 && !in_command) {
            collector.start_vehicle();
          }
          continue;
        }
        if (tab == 1) {
          if (action.kind == nbt::ui::Action::kChoose && action.index == 0 && cycle_channel) {
            if (live_state != LiveStatus::Off) {
              const DriveRequest cancel{nbt::app::monotonic_ms(), DriveCommand::DisableLive, {}};
              live_send_failed = !channel.send(cancel);
              if (live_send_failed) nbt::app::log_info("LIVE cancellation not sent");
            } else if (!in_command && collector.state() != kReading &&
                       collector.state() != kOffline && cycle != CycleStatus::RestoreUnconfirmed) {
              confirmed_action = Confirmation::EnableLive;
              confirmation.title = "Enable Live?";
              confirmation.text = "In P, use Comfort or Sport+ before DSC OFF. For autostart, enable Start with the car in App Manager.";
              confirmation.items[1] = "Enable Live";
              confirmation.focus = 0;
              page.dialog = &confirmation;
            }
          }
          continue;
        }
        if (action.kind != nbt::ui::Action::kChoose || collector.state() == kReading ||
            collector.state() == kOffline || in_command) continue;
        if (action.index == CheckCompatibility) {
          collector.start_compatibility();
        } else if (action.index == ScanFaults) {
          collector.start();
        } else {
          if (!drivemode::can_start_cycle(cycle)) continue;
          const bool confirm_cycle = action.index == RunCycle;
          if (confirm_cycle && !cycle_channel) {
            cycle = CycleStatus::Unavailable;
            continue;
          }
          confirmed_action = confirm_cycle ? Confirmation::Cycle : Confirmation::Probe;
          confirmation.title = confirm_cycle ? "Run AWD / RWD / AWD?" : "Send AWD command?";
          confirmation.text = confirm_cycle ?
              "Use Park and the parking brake. Keep the engine running until the AWD result appears." :
              "The command runs only if Park, zero speed and the AWD target agree.";
          confirmation.items[1] = confirm_cycle ? "Run once" : "Send AWD";
          confirmation.focus = 0;
          page.dialog = &confirmation;
        }
      }
      const size_t tab = navigation.tab();
      const auto state = collector.state();
      const auto snapshot = collector.snapshot();
      const char* result = cycle_text(cycle, state);
      char detail_line[112];
      const char* target = "--";
      auto drive = drivemode::DesiredDrive::None;
      const bool manual_off = drivemode::manual_off(cycle);
      const bool live_off = drivemode::live_off(cycle);
      const bool restored = cycle == CycleStatus::ManualAwdRestored || cycle == CycleStatus::ManualFallback ||
                            cycle == CycleStatus::LiveRestored;
      const bool in_command = cycle == CycleStatus::Running || manual_off || live_off;
      const bool busy = state == kReading || in_command;
      if (tab < 2) {
        const uint64_t display_ms = nbt::app::monotonic_ms();
        const bool eligible = cycle_channel && state != kOffline;
        if (tab == 0) {
          basic_items.clear();
          basic_items.add((manual_off || live_off || cycle == CycleStatus::RestoreUnconfirmed) ?
                          "Return AWD" : "AWD: full drive", nbt::ui::kItemAction,
                          eligible && (manual_off || live_off || !busy) ? "Restore" : "Locked");
          basic_items.add("RWD: rear drive", nbt::ui::kItemAction,
                          eligible && !busy && cycle != CycleStatus::RestoreUnconfirmed ? "Select" : "Locked");
          basic_items.add("Refresh vehicle", nbt::ui::kItemAction, state == kReading ? "Reading" : "Read only");
          page.items = &basic_items;
        } else {
          live_items.clear();
          const char* live_status = !eligible ? "Unavailable" :
              live_state == LiveStatus::SaveFailed ? "Save failed" :
              live_state == LiveStatus::Running ? "Running" :
              live_state == LiveStatus::WaitForDscOff ? "Select DSC OFF" :
              live_state == LiveStatus::WaitForAwdProfile ? "Waiting" : "Off";
          live_items.add(live_state == LiveStatus::Off ? "Enable Live" : "Disable Live",
                         nbt::ui::kItemAction, live_status);
          page.items = &live_items;
          if (!busy && state != kOffline && now >= last_live_refresh &&
              now - last_live_refresh >= 5000 && collector.start_vehicle())
            last_live_refresh = now;
        }
        page.status = eligible ? "Park only" : "Diagnostics unavailable";
        page.busy = busy;
        const bool sample_current = !busy && drivemode::fresh(snapshot, display_ms);
        if (sample_current) drive = drivemode::f25_target_readback(snapshot);
        char raw_mode[201];
        const char* value = car_data_available &&
            car_data.read("driving.mode", raw_mode, sizeof(raw_mode), nullptr) ? raw_mode : nullptr;
        result = drivemode::f25_mode_line(snapshot, display_ms, value, false);
        const char mode_prefix[] = "iDrive reports ";
        if (std::strncmp(result, mode_prefix, sizeof(mode_prefix) - 1) == 0)
          result += sizeof(mode_prefix) - 1;
        if (in_command || restored ||
                                cycle == CycleStatus::RestoreUnconfirmed || cycle == CycleStatus::Blocked ||
                                cycle == CycleStatus::Unavailable)
          result = cycle_text(cycle, state);
        if (tab == 1 && !in_command && cycle != CycleStatus::RestoreUnconfirmed &&
            cycle != CycleStatus::Blocked && cycle != CycleStatus::Unavailable) {
          if (live_state == LiveStatus::WaitForAwdProfile) result = "Select Comfort or Sport+ first.";
          if (live_state == LiveStatus::WaitForDscOff) result = "Ready in P. Select DSC OFF.";
        }
        if (manual_off || live_off)
          drive = cycle == CycleStatus::ManualRear || cycle == CycleStatus::LiveRear ?
                  drivemode::DesiredDrive::Rwd : drivemode::DesiredDrive::None;
      } else {
        page.items = &items;
        page.status = "Diagnostics";
        page.busy = busy;
        if (state == kCompatibility && !in_command && cycle != CycleStatus::RestoreUnconfirmed) {
          const auto check = collector.compatibility();
          char dsc[7] = "--", vtg[7] = "--";
          if (check.dsc.id) std::snprintf(dsc, sizeof(dsc), "%06X", unsigned(check.dsc.id));
          if (check.vtg.id) std::snprintf(vtg, sizeof(vtg), "%06X", unsigned(check.vtg.id));
          std::snprintf(detail_line, sizeof(detail_line), "%s\nDSC %s %s\nVTG %s %s",
                        compatibility_text(check.status()), dsc, block_issue_text(check.dsc.issue),
                        vtg, block_issue_text(check.vtg.issue));
          result = detail_line;
        } else if (state == kReading && !in_command && cycle != CycleStatus::RestoreUnconfirmed) {
          result = status_text(state);
        }
        if (cycle == CycleStatus::AwdRestored || cycle == CycleStatus::BothTargets ||
            cycle == CycleStatus::ClutchOpenRestored || restored ||
            (cycle == CycleStatus::Waiting && state == kProbeAccepted)) drive = drivemode::DesiredDrive::Awd;
      }
      if (awd_send_failed) {
        result = "AWD command not sent. Stay in P. Retry in Basic.";
      } else if (awd_requested_at) {
        const uint64_t wait_ms = cycle == CycleStatus::Running ? 12000 : 2500;
        const bool waiting = now < awd_requested_at || now - awd_requested_at < wait_ms;
        result = waiting ? "Returning AWD. Stay in P." :
                 "No AWD confirmation yet. Stay in P.";
      } else if (cycle == CycleStatus::RestoreUnconfirmed) {
        const char* issue = drive_issue_text(drive_issue);
        std::snprintf(detail_line, sizeof(detail_line), "AWD unconfirmed. Stay in P.\n%s",
                      issue && drive_issue != DriveIssue::AwdTargetUnknown ? issue : "Retry in Basic.");
        result = detail_line;
      } else if (tab == 1 && live_send_failed) {
        result = "Live command not sent. Check App Manager.";
      } else if (cycle == CycleStatus::Blocked && !(tab == 2 && state == kCompatibility)) {
        if (const char* issue = drive_issue_text(drive_issue)) result = issue;
      } else if (tab == 2 && state == kProbeBlocked) {
        if (const char* issue = drive_issue_text(collector.drive_issue())) result = issue;
      }
      if (drive != drivemode::DesiredDrive::None) target = drive == drivemode::DesiredDrive::Awd ? "AWD" : "RWD";
      else if (cycle == CycleStatus::ManualClutchOpen || cycle == CycleStatus::LiveClutchOpen)
        target = "CLUTCH OPEN";
      page.title = "Drive Mode";
      page.backdrop = nbt::ui::kBackdropDim;
      page.line_count = 0;
      navigation.clamp_items(page.item_count());
      page.focus = navigation.inside() ? navigation.selected() : page.item_count();
      page.hint = navigation.inside() ? "Turn: action   Press: select   BACK: screens" :
                                        "Turn: screen   Press: open   BACK: exit";
      dashboard.update(page, navigation, target, result, drive, unsigned(state) * 16u + unsigned(cycle));
      lifecycle.tick(now, tab == 2 ? "Diagnostics" : tab == 1 ? "Live" : "Basic", nullptr);
      (void)lifecycle.consume_show_requested();
      window.show(page, now);
      if (!navigation_changed) window.wait(100);
    }
  }
  window.close();
  lifecycle.close_fds();
  return 0;
}
