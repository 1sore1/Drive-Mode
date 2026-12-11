// SPDX-License-Identifier: MPL-2.0
#include "core.hpp"
#include <string.h>

namespace drivemode {
Reading decode_reply(Result status, uint16_t did, const uint8_t* reply, size_t size) {
  Reading r; r.result = status;
  if (status != Result::Ok) return r;
  if (!reply) { r.result = Result::Malformed; return r; }
  if (size == 3 && reply[0] == 0x7F && reply[1] == 0x22 && reply[2]) {
    r.result = Result::Negative; r.nrc = reply[2]; return r;
  }
  if (size < 3 || size > 3 + sizeof(r.bytes) || reply[0] != 0x62 ||
      reply[1] != uint8_t(did >> 8) || reply[2] != uint8_t(did)) {
    r.result = Result::Malformed; return r;
  }
  r.size = size - 3;
  for (size_t i = 0; i < r.size; ++i) r.bytes[i] = reply[i + 3];
  return r;
}
bool parse_sgbd(const Reading& r, uint32_t* id) {
  if (!id) return false;
  *id = 0;
  if (r.result != Result::Ok || r.nrc || r.size < 3 || r.size > 7) return false;
  for (size_t i = 0; i < r.size - 3; ++i) if (r.bytes[i]) return false;
  const size_t p = r.size - 3;
  *id = (uint32_t(r.bytes[p]) << 16) | (uint32_t(r.bytes[p + 1]) << 8) | r.bytes[p + 2];
  return *id != 0;
}
Mode parse_target(const Reading& r) {
  if (r.result != Result::Ok || r.nrc || r.size < 3 || r.size > sizeof(r.bytes)) return Mode::Unknown;
  switch (r.bytes[2]) {
    case 0x20: return Mode::AwdTarget;
    case 0x28: return Mode::OpenClutchTarget;
    case 0x70: return Mode::RwdTarget;
    case 0x60: return Mode::Fallback;
    default: return Mode::Unknown;
  }
}
Snapshot scan(Reader& reader) {
  Snapshot s;
  s.dsc = reader.read(0x29, 0xF150);
  s.vtg = reader.read(0x19, 0xF150);
  if (!parse_sgbd(s.dsc, &s.dsc_id) && s.dsc.result == Result::Ok) s.dsc.result = Result::Malformed;
  if (!parse_sgbd(s.vtg, &s.vtg_id) && s.vtg.result == Result::Ok) s.vtg.result = Result::Malformed;
  // This decoder is specific to LMV 0F1480; never apply it to another VTG.
  if (s.vtg_id == 0x0F1480) {
    s.target = reader.read(0x19, 0x4002);
    s.mode = parse_target(s.target);
    if (s.target.result == Result::Ok && s.mode == Mode::Unknown) s.target.result = Result::Malformed;
    if (s.dsc_id == 0x0F1620) s.dsc_function = reader.read(0x29, 0xDBE1);
  }
  return s;
}
bool control_supported(const Snapshot&) { return false; }
DesiredDrive f25_target_readback(const Snapshot& s) {
  const Reading& function = s.dsc_function;
  if (s.dsc_id != 0x0F1620 || s.vtg_id != 0x0F1480 ||
      function.result != Result::Ok || function.nrc || function.size != 1) {
    return DesiredDrive::None;
  }
  const Mode target = parse_target(s.target);
  if (target == Mode::AwdTarget && function.bytes[0] == 1) return DesiredDrive::Awd;
  if (target == Mode::RwdTarget && function.bytes[0] == 0) return DesiredDrive::Rwd;
  return DesiredDrive::None;
}
DesiredDrive profile(DrivingMode mode, DscState dsc, bool statuses_fresh) {
  if (mode < DrivingMode::Unknown || mode > DrivingMode::EcoPro ||
      dsc < DscState::Unknown || dsc > DscState::Off) return DesiredDrive::None;
  if (!statuses_fresh || dsc == DscState::Unknown || mode == DrivingMode::Unknown) return DesiredDrive::None;
  if (dsc == DscState::Off) return DesiredDrive::Rwd;
  if (mode == DrivingMode::Comfort || mode == DrivingMode::SportPlus) return DesiredDrive::Awd;
  return DesiredDrive::None;
}
SimulatedVehicle::SimulatedVehicle() : driving_mode(DrivingMode::Comfort), dsc_state(DscState::Active),
    fault(SimFault::None), selected(DesiredDrive::Awd), simulated_target_(DesiredDrive::Awd) {}
Reading SimulatedVehicle::read(uint8_t ecu, uint16_t did) {
  Reading r;
  if (fault == SimFault::Timeout) { r.result = Result::Timeout; return r; }
  if (fault == SimFault::Refusal) { r.result = Result::Negative; r.nrc = 0x31; return r; }
  uint32_t value = 0;
  if (did == 0xF150 && ecu == 0x29) value = 0x0F1620;
  else if (did == 0xF150 && ecu == 0x19) value = fault == SimFault::WrongVtg ? 0x0F2180 : 0x0F1480;
  else if (did == 0x4002 && ecu == 0x19) value = simulated_target_ == DesiredDrive::Awd ? 0x20 : 0x70;
  else if (did == 0xDBE1 && ecu == 0x29) {
    r.result = Result::Ok; r.size = 1;
    r.bytes[0] = simulated_target_ == DesiredDrive::Awd ? 1 : 0;
    return r;
  }
  else { r.result = Result::Malformed; return r; }
  r.result = Result::Ok; r.size = 3;
  r.bytes[0] = uint8_t(value >> 16); r.bytes[1] = uint8_t(value >> 8); r.bytes[2] = uint8_t(value);
  return r;
}
void SimulatedVehicle::select(DesiredDrive desired) {
  if (desired != DesiredDrive::Awd && desired != DesiredDrive::Rwd) return;
  if (f25_target_readback(scan(*this)) != selected) return;
  if (fault != SimFault::UnchangedTarget) simulated_target_ = desired;
  if (f25_target_readback(scan(*this)) == desired) selected = desired;
}
void SimulatedVehicle::apply_profile() {
  select(profile(driving_mode, dsc_state, fault == SimFault::None || fault == SimFault::UnchangedTarget));
}
bool fresh(const Snapshot& s, uint64_t now) {
  return s.sequence && now >= s.completed_ms && now - s.completed_ms <= 10000;
}
const char* f25_mode_line(const Snapshot& s, uint64_t now, const char* cds_value, bool show_profile) {
  if (!fresh(s, now) || s.dsc_id != 0x0F1620 || s.vtg_id != 0x0F1480 ||
      s.dsc.result != Result::Ok || s.vtg.result != Result::Ok || !cds_value) {
    return "iDrive mode unavailable";
  }
  if (strcmp(cds_value, "{\"mode\":1}") == 0) return "iDrive reports TRACTION";
  if (strcmp(cds_value, "{\"mode\":3}") == 0)
    return show_profile ? "iDrive reports Comfort | Profile preview AWD" : "iDrive reports Comfort";
  if (strcmp(cds_value, "{\"mode\":4}") == 0) return "iDrive reports Sport";
  if (strcmp(cds_value, "{\"mode\":5}") == 0)
    return show_profile ? "iDrive reports Sport+ | Profile preview AWD" : "iDrive reports Sport+";
  if (strcmp(cds_value, "{\"mode\":6}") == 0)
    return show_profile ? "iDrive reports DSC OFF | Profile preview RWD" : "iDrive reports DSC OFF";
  return "iDrive mode unknown";
}
const char* mode_text(Mode m) {
  switch (m) {
    case Mode::AwdTarget: return "AWD target";
    case Mode::OpenClutchTarget: return "Clutch-open target";
    case Mode::RwdTarget: return "RWD target";
    case Mode::Fallback: return "Fallback / unknown drive";
    default: return "Drive state unknown";
  }
}
const char* result_text(Result r) {
  switch (r) {
    case Result::Ok: return "Read OK";
    case Result::Timeout: return "ECU did not reply";
    case Result::Refused: return "Permission denied";
    case Result::NoRoute: return "Gateway unavailable";
    case Result::NotParked: return "Park not confirmed";
    case Result::Busy: return "Diagnostics busy; retry";
    case Result::Malformed: return "Unknown response format";
    case Result::NoChannel: return "Diagnostics not granted";
    case Result::Cancelled: return "Read cancelled";
    case Result::Negative: return "ECU refused read";
  }
  return "Unknown error";
}
}  // namespace drivemode
