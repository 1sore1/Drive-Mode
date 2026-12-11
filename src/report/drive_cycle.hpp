// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_DRIVE_CYCLE_HPP
#define DRIVEMODE_DRIVE_CYCLE_HPP

namespace drivemode {
enum class DriveCycleResult {
  PreconditionsFailed,
  RwdUnconfirmedAwdVerified,
  BothTargetsVerified,
  AwdRestoreUnconfirmed,
  ClutchOpenAwdRestored
};
enum class OffTarget { Unconfirmed, ClutchOpen, RearDrive };

inline OffTarget off_target(unsigned qualifier) {
  if (qualifier == 0x28) return OffTarget::ClutchOpen;
  if (qualifier == 0x70) return OffTarget::RearDrive;
  return OffTarget::Unconfirmed;
}

// Port writes may time out after reaching DSC. Always attempt restoration
// after asking for RWD. The port must enforce the stationary checks at each
// write and independently confirm each target from fresh DSC/VTG replies.
template <typename Port>
DriveCycleResult run_drive_cycle(Port& port) {
  if (!port.matches_firmware() || !port.awd_readback() || !port.parked_running())
    return DriveCycleResult::PreconditionsFailed;
  port.request_rwd();
  const OffTarget target = port.rwd_readback();
  for (int attempt = 0; attempt < 2; ++attempt) {
    port.request_restore();
    if (!port.awd_readback()) continue;
    if (target == OffTarget::RearDrive) return DriveCycleResult::BothTargetsVerified;
    if (target == OffTarget::ClutchOpen) return DriveCycleResult::ClutchOpenAwdRestored;
    return DriveCycleResult::RwdUnconfirmedAwdVerified;
  }
  return DriveCycleResult::AwdRestoreUnconfirmed;
}
}  // namespace drivemode
#endif
