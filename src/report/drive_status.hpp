// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_DRIVE_STATUS_HPP
#define DRIVEMODE_DRIVE_STATUS_HPP

namespace drivemode {
enum class CycleStatus : unsigned char {
  Waiting, Running, Blocked, AwdRestored, BothTargets, RestoreUnconfirmed, Unavailable, ClutchOpenRestored,
  ManualClutchOpen, ManualRear, ManualAwdRestored, ManualFallback,
  LiveClutchOpen, LiveRear, LiveRestored
};
enum class DriveIssue : unsigned char {
  None, EngineStopped, SelectPark, VehicleMoving, MotionUnknown, Unsupported,
  CompatibilityUnknown, AwdTargetUnknown, ActiveFault, FaultReadFailed, LiveModeChanged
};

inline bool manual_off(CycleStatus status) {
  return status == CycleStatus::ManualClutchOpen || status == CycleStatus::ManualRear;
}
inline bool live_off(CycleStatus status) {
  return status == CycleStatus::LiveClutchOpen || status == CycleStatus::LiveRear;
}
inline bool off_target_active(CycleStatus status) {
  return manual_off(status) || live_off(status);
}
inline bool can_start_cycle(CycleStatus status) {
  return status != CycleStatus::Running && status != CycleStatus::RestoreUnconfirmed && !off_target_active(status);
}
}  // namespace drivemode
#endif
