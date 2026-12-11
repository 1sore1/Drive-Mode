// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_MANUAL_DRIVE_HPP
#define DRIVEMODE_MANUAL_DRIVE_HPP

#include "drive_cycle.hpp"

namespace drivemode {
enum class ManualResult { Blocked, OperatorRestored, FallbackRestored, RestoreUnconfirmed, ProfileRestored };
enum class RestoreTrigger { Wait, Operator, Profile, Fallback, ClockError };

inline RestoreTrigger restore_wait_trigger(RestoreTrigger requested, bool fallback, uint64_t began, uint64_t now) {
  if (fallback) return RestoreTrigger::Fallback;
  if (!began || now < began) return RestoreTrigger::ClockError;
  return requested;
}

template <typename Port>
bool verify_awd_after_restore(Port& port) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    port.request_restore();
    if (port.awd_readback()) return true;
  }
  return false;
}

template <typename Port>
ManualResult restore_manual_awd(Port& port) {
  if (!port.matches_firmware() || !port.parked_running()) return ManualResult::Blocked;
  return port.awd_readback() || verify_awd_after_restore(port) ?
      ManualResult::OperatorRestored : ManualResult::RestoreUnconfirmed;
}

// Wait only after observing an off target. The port checks stationary
// preconditions before each write.
template <typename Port>
ManualResult run_manual_drive(Port& port) {
  if (!port.matches_firmware() || !port.awd_readback() || !port.parked_running())
    return ManualResult::Blocked;
  if (!port.request_rwd()) return ManualResult::Blocked;
  const OffTarget target = port.rwd_readback();
  const auto trigger = target == OffTarget::Unconfirmed ? RestoreTrigger::Fallback : port.wait_manual_awd(target);
  if (!verify_awd_after_restore(port)) return ManualResult::RestoreUnconfirmed;
  if (trigger == RestoreTrigger::Operator) return ManualResult::OperatorRestored;
  if (trigger == RestoreTrigger::Profile) return ManualResult::ProfileRestored;
  return ManualResult::FallbackRestored;
}
}  // namespace drivemode
#endif
