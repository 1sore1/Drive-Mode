// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_AWD_PROBE_HPP
#define DRIVEMODE_AWD_PROBE_HPP

namespace drivemode {
enum class AwdProbeResult { PreconditionsFailed, AcceptedInAwd, Unconfirmed };

// The transport owns identification, ECU I/O and logging. A timed-out write
// may still have reached the ECU, so check the final target even without ACK.
template <typename Transport>
AwdProbeResult probe_awd(Transport& transport) {
  if (!transport.matches_firmware() || !transport.awd_readback() || !transport.parked_running())
    return AwdProbeResult::PreconditionsFailed;
  const bool accepted = transport.request_awd();
  const bool still_awd = transport.awd_readback();
  return accepted && still_awd ? AwdProbeResult::AcceptedInAwd : AwdProbeResult::Unconfirmed;
}
}  // namespace drivemode
#endif
