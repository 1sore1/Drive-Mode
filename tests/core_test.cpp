// SPDX-License-Identifier: MPL-2.0
#include "core.hpp"
#include "report/awd_probe.hpp"
#include "report/compatibility.hpp"
#include "report/drive_cycle.hpp"
#include "report/drive_status.hpp"
#include "report/dtc_reply.hpp"
#include "report/live_test.hpp"
#include "report/manual_drive.hpp"
#include "report/menu_navigation.hpp"
#ifdef DRIVEMODE_ARM_TEST
#include "arm_test_shim.hpp"
extern "C" int strcmp(const char*, const char*);
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
using namespace drivemode;
static unsigned checks = 0;
unsigned presentation_tests();
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static Reading id(uint32_t value) {
  Reading r; r.result = Result::Ok; r.size = 3;
  r.bytes[0] = uint8_t(value >> 16); r.bytes[1] = uint8_t(value >> 8); r.bytes[2] = uint8_t(value); return r;
}
class Fake : public Reader {
 public:
  Reading dsc, vtg, target, function;
  unsigned calls;
  Fake() : calls(0) {
    dsc = id(0x0F1620); vtg = id(0x0F1480); target = id(0x20);
    function.result = Result::Ok; function.size = 1; function.bytes[0] = 1;
  }
  Reading read(uint8_t ecu, uint16_t did) {
    ++calls;
    CHECK((did == 0xF150 && (ecu == 0x29 || ecu == 0x19)) ||
          (did == 0x4002 && ecu == 0x19) || (did == 0xDBE1 && ecu == 0x29));
    if (did == 0xDBE1) return function;
    return did == 0x4002 ? target : (ecu == 0x29 ? dsc : vtg);
  }
};
struct ProbeTransport {
  bool firmware = true;
  bool baseline = true;
  bool parked = true;
  bool acknowledged = true;
  bool final_awd = true;
  unsigned reads = 0;
  unsigned writes = 0;
  bool matches_firmware() const { return firmware; }
  bool awd_readback() { return reads++ == 0 ? baseline : final_awd; }
  bool parked_running() const { return parked; }
  bool request_awd() { ++writes; return acknowledged; }
};
struct CompatibilityReader : Reader {
  Reading dsc_id = id(0x0F1620);
  Reading vtg_id = id(0x0F1480);
  Reading dsc_software = software(dsc_profile());
  Reading vtg_software = software(vtg_profile());
  unsigned reads = 0;

  static Reading software(BlockProfile profile) {
    Reading value;
    value.result = Result::Ok;
    value.size = profile.software_size;
    for (size_t i = 0; i < value.size; ++i) value.bytes[i] = profile.software[i];
    return value;
  }

  Reading read(uint8_t ecu, uint16_t did) override {
    CHECK((ecu == 0x29 || ecu == 0x19) && (did == 0xF150 || did == 0xF101));
    ++reads;
    if (did == 0xF150) return ecu == 0x29 ? dsc_id : vtg_id;
    return ecu == 0x29 ? dsc_software : vtg_software;
  }
};
struct DriveCyclePort {
  bool firmware = true;
  bool baseline = true;
  bool parked = true;
  OffTarget off_readback = OffTarget::Unconfirmed;
  bool restored = false;
  bool restored_on_retry = false;
  bool manual_clicked = false;
  bool live_profile_changed = false;
  bool request_allowed = true;
  bool standalone_restore = false;
  unsigned waits = 0;
  unsigned awd_reads = 0;
  unsigned rwd_writes = 0;
  unsigned rwd_reads = 0;
  unsigned restore_writes = 0;
  bool matches_firmware() const { return firmware; }
  bool parked_running() const { return parked; }
  bool awd_readback() {
    if (awd_reads++ == 0) return baseline;
    return restored || (restored_on_retry && restore_writes == 2);
  }
  bool request_rwd() {
    CHECK(restore_writes == 0);
    if (!request_allowed) return false;
    ++rwd_writes;
    return true;
  }
  OffTarget rwd_readback() { CHECK(rwd_writes == 1 && restore_writes == 0); ++rwd_reads; return off_readback; }
  RestoreTrigger wait_manual_awd(OffTarget observed) {
    CHECK(observed == off_readback && observed != OffTarget::Unconfirmed && restore_writes == 0);
    ++waits;
    if (manual_clicked) return RestoreTrigger::Operator;
    return live_profile_changed ? RestoreTrigger::Profile : RestoreTrigger::Fallback;
  }
  void request_restore() {
    CHECK(standalone_restore ? rwd_writes == 0 && rwd_reads == 0 : rwd_writes == 1 && rwd_reads == 1);
    ++restore_writes;
  }
};
extern "C" int main() {
  using Compatibility = CompatibilityStatus;
  CompatibilityReader blocks;
  auto checked = check_compatibility(blocks);
  CHECK(checked.status() == Compatibility::Match && blocks.reads == 4);
  CHECK(checked.dsc.id == 0x0F1620 && checked.vtg.id == 0x0F1480);
  blocks.vtg_software.bytes[0] ^= 1;
  checked = check_compatibility(blocks);
  CHECK(checked.status() == Compatibility::Unsupported && checked.dsc.status == Compatibility::Match);
  CHECK(checked.vtg.issue == BlockIssue::SoftwareMismatch);
  blocks.vtg_software.result = Result::Timeout;
  checked = check_compatibility(blocks);
  CHECK(checked.status() == Compatibility::Unverified && checked.vtg.issue == BlockIssue::SoftwareNotRead);
  blocks.reads = 0;
  blocks.dsc_id = id(0x0F1621);
  checked = check_compatibility(blocks);
  CHECK(checked.status() == Compatibility::Unsupported && checked.dsc.id == 0x0F1621 && blocks.reads == 3);
  CHECK(checked.dsc.issue == BlockIssue::IdMismatch);
  blocks.reads = 0;
  blocks.dsc_id = Reading();
  checked = check_compatibility(blocks);
  CHECK(checked.status() == Compatibility::Unverified && checked.dsc.id == 0 &&
        checked.vtg.id == 0x0F1480 && blocks.reads == 3);
  CHECK(checked.dsc.issue == BlockIssue::IdNotRead);
  CHECK(can_start_cycle(CycleStatus::Waiting));
  CHECK(can_start_cycle(CycleStatus::BothTargets));
  CHECK(can_start_cycle(CycleStatus::ManualAwdRestored));
  CHECK(can_start_cycle(CycleStatus::Blocked));
  CHECK(!can_start_cycle(CycleStatus::Running));
  CHECK(!can_start_cycle(CycleStatus::RestoreUnconfirmed));
  CHECK(!can_start_cycle(CycleStatus::LiveClutchOpen));
  CHECK(!can_start_cycle(CycleStatus::ManualRear));
  LiveMonitor live_monitor;
  CHECK(decode_live_mode("{\"mode\":3}") == LiveMode::AwdProfile);
  CHECK(decode_live_mode("{\"mode\":5}") == LiveMode::AwdProfile);
  CHECK(decode_live_mode("{\"mode\":6}") == LiveMode::DscOff);
  CHECK(decode_live_mode("{\"error\":401}") == LiveMode::Other);
  CHECK(!live_monitor.update({LiveMode::DscOff, 10}, true));
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 0}, true));
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 10}, true));
  CHECK(!live_monitor.update({LiveMode::DscOff, 10}, true));
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 11}, true));
  CHECK(live_monitor.waiting_for_dsc_off());
  CHECK(live_monitor.update({LiveMode::DscOff, 12}, true) && !live_monitor.waiting_for_dsc_off());
  CHECK(!live_monitor.update({LiveMode::DscOff, 13}, true));
  CHECK(live_return({LiveMode::DscOff, 12}, 12) == LiveReturn::Wait);
  CHECK(live_return({LiveMode::AwdProfile, 13}, 12) == LiveReturn::Profile);
  CHECK(live_return({LiveMode::Other, 13}, 12) == LiveReturn::Fallback);
  CHECK(live_return({LiveMode::Unavailable, 0}, 12) == LiveReturn::Fallback);
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 13}, true));
  CHECK(live_monitor.update({LiveMode::DscOff, 14}, true));
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 15}, true));
  CHECK(!live_monitor.update({LiveMode::DscOff, 16}, false));
  CHECK(!live_monitor.update({LiveMode::DscOff, 16}, true));
  CHECK(!live_monitor.update({LiveMode::AwdProfile, 17}, true));
  CHECK(!live_monitor.update({LiveMode::Unavailable, 0}, true));
  CHECK(!live_monitor.update({LiveMode::DscOff, 18}, true));
  DriveCyclePort cancelled_open;
  cancelled_open.request_allowed = false;
  CHECK(run_manual_drive(cancelled_open) == ManualResult::Blocked);
  CHECK(cancelled_open.rwd_writes == 0 && cancelled_open.restore_writes == 0 && cancelled_open.waits == 0);
  CHECK(restore_wait_trigger(RestoreTrigger::Wait, false, 100, 15100) == RestoreTrigger::Wait);
  CHECK(restore_wait_trigger(RestoreTrigger::Wait, false, 100, 3600100) == RestoreTrigger::Wait);
  CHECK(restore_wait_trigger(RestoreTrigger::Operator, false, 100, 3600100) == RestoreTrigger::Operator);
  CHECK(restore_wait_trigger(RestoreTrigger::Profile, false, 100, 3600100) == RestoreTrigger::Profile);
  CHECK(restore_wait_trigger(RestoreTrigger::Wait, true, 100, 3600100) == RestoreTrigger::Fallback);
  CHECK(restore_wait_trigger(RestoreTrigger::Wait, false, 100, 99) == RestoreTrigger::ClockError);
  CHECK(restore_wait_trigger(RestoreTrigger::Wait, false, 0, 100) == RestoreTrigger::ClockError);
  DriveCyclePort live_profile;
  live_profile.live_profile_changed = true;
  live_profile.off_readback = OffTarget::ClutchOpen;
  live_profile.restored = true;
  CHECK(run_manual_drive(live_profile) == ManualResult::ProfileRestored);
  CHECK(live_profile.rwd_writes == 1 && live_profile.restore_writes == 1);
  for (unsigned flags = 0; flags < 32; ++flags) {
    DriveCyclePort port;
    port.standalone_restore = true;
    port.firmware = flags & 1;
    port.parked = flags & 2;
    port.baseline = flags & 4;
    port.restored = flags & 8;
    port.restored_on_retry = flags & 16;
    const auto result = restore_manual_awd(port);
    CHECK(port.rwd_writes == 0 && port.waits == 0);
    if (!port.firmware || !port.parked) {
      CHECK(result == ManualResult::Blocked && port.restore_writes == 0 && port.awd_reads == 0);
    } else if (port.baseline) {
      CHECK(result == ManualResult::OperatorRestored && port.restore_writes == 0 && port.awd_reads == 1);
    } else {
      CHECK(port.restore_writes == (port.restored ? 1u : 2u));
      CHECK(result == (port.restored || port.restored_on_retry ?
                       ManualResult::OperatorRestored : ManualResult::RestoreUnconfirmed));
    }
  }
  using namespace nbt::ui;
  MenuNavigation menu;
  CHECK(menu.tab() == 0 && !menu.inside());
  CHECK(menu.handle(kNavNext, 6) == MenuEffect::Redraw && menu.tab() == 1 && !menu.inside());
  CHECK(menu.handle(kNavNext, 9) == MenuEffect::Redraw && menu.tab() == 2);
  CHECK(menu.handle(kNavNext, 3) == MenuEffect::None && menu.tab() == 2);
  CHECK(menu.handle(kNavSelect, 3) == MenuEffect::Redraw && menu.inside() && menu.selected() == 0);
  CHECK(menu.handle(kNavNext, 3) == MenuEffect::None && menu.selected() == 1 && menu.tab() == 2);
  CHECK(menu.handle(kNavSelect, 3) == MenuEffect::Choose && menu.selected() == 1);
  CHECK(menu.handle(kNavBack, 3) == MenuEffect::Redraw && !menu.inside() && menu.tab() == 2);
  CHECK(menu.handle(kNavPrev, 3) == MenuEffect::Redraw && menu.tab() == 1);
  CHECK(menu.handle(kNavSelect, 9) == MenuEffect::Redraw && menu.inside() && menu.selected() == 0);
  for (size_t i = 1; i < 9; ++i) {
    CHECK(menu.handle(kNavNext, 9) == MenuEffect::None && menu.selected() == i);
    CHECK(menu.first() == (i >= 3 ? i - 2 : 0));
  }
  CHECK(menu.handle(kNavNext, 9) == MenuEffect::None && menu.selected() == 8);
  CHECK(menu.handle(kNavPrev, 9) == MenuEffect::None && menu.selected() == 7 && menu.first() == 6);
  CHECK(menu.handle(kNavPageUp, 9) == MenuEffect::None && menu.selected() == 4 && menu.first() == 4);
  menu.clamp_items(3);
  CHECK(menu.selected() == 2 && menu.first() == 0);
  CHECK(menu.handle(kNavBack, 3) == MenuEffect::Redraw && menu.handle(kNavBack, 3) == MenuEffect::Quit);
  CHECK(menu.handle(kNavTap, 3, 0) == MenuEffect::Redraw && menu.tab() == 0 && menu.inside());
  CHECK(menu.handle(kNavTap, 6, 4) == MenuEffect::Choose && menu.selected() == 1);
  CHECK(menu.handle(kNavQuit, 6) == MenuEffect::Quit);
  CHECK(off_target(0x28) == OffTarget::ClutchOpen);
  CHECK(off_target(0x70) == OffTarget::RearDrive);
  CHECK(off_target(0x20) == OffTarget::Unconfirmed);
  for (unsigned flags = 0; flags < 64; ++flags) {
    DriveCyclePort port;
    port.firmware = flags & 1;
    port.parked = flags & 2;
    port.off_readback = (flags & 4) ? OffTarget::ClutchOpen : OffTarget::Unconfirmed;
    port.manual_clicked = flags & 8;
    port.restored = flags & 16;
    port.restored_on_retry = flags & 32;
    const auto result = run_manual_drive(port);
    if (!port.firmware || !port.parked) {
      CHECK(result == ManualResult::Blocked && port.rwd_writes == 0 && port.restore_writes == 0);
    } else {
      CHECK(port.rwd_writes == 1 && port.restore_writes == (port.restored ? 1u : 2u));
      CHECK(port.waits == ((flags & 4) ? 1u : 0u));
      if (!port.restored && !port.restored_on_retry) CHECK(result == ManualResult::RestoreUnconfirmed);
      else if ((flags & 4) && port.manual_clicked) CHECK(result == ManualResult::OperatorRestored);
      else CHECK(result == ManualResult::FallbackRestored);
    }
  }
  for (unsigned flags = 0; flags < 96; ++flags) {
    DriveCyclePort port;
    port.firmware = flags & 1;
    port.baseline = flags & 2;
    port.parked = flags & 4;
    port.off_readback = static_cast<OffTarget>(flags / 32);
    port.restored = flags & 8;
    port.restored_on_retry = flags & 16;
    const auto result = run_drive_cycle(port);
    if (!port.firmware || !port.baseline || !port.parked) {
      CHECK(result == DriveCycleResult::PreconditionsFailed && port.rwd_writes == 0 && port.restore_writes == 0);
    } else {
      CHECK(port.rwd_writes == 1 && port.restore_writes == (port.restored ? 1u : 2u));
      CHECK(port.awd_reads == port.restore_writes + 1);
      if (!port.restored && !port.restored_on_retry) CHECK(result == DriveCycleResult::AwdRestoreUnconfirmed);
      else if (port.off_readback == OffTarget::RearDrive) CHECK(result == DriveCycleResult::BothTargetsVerified);
      else if (port.off_readback == OffTarget::ClutchOpen) CHECK(result == DriveCycleResult::ClutchOpenAwdRestored);
      else CHECK(result == DriveCycleResult::RwdUnconfirmedAwdVerified);
    }
  }
  for (unsigned flags = 0; flags < 32; ++flags) {
    ProbeTransport probe;
    probe.firmware = flags & 1;
    probe.baseline = flags & 2;
    probe.parked = flags & 4;
    probe.acknowledged = flags & 8;
    probe.final_awd = flags & 16;
    const AwdProbeResult result = probe_awd(probe);
    if (!probe.firmware || !probe.baseline || !probe.parked) {
      CHECK(result == AwdProbeResult::PreconditionsFailed && probe.writes == 0);
    } else {
      CHECK(probe.writes == 1 && probe.reads == 2);
      CHECK(result == (probe.acknowledged && probe.final_awd ? AwdProbeResult::AcceptedInAwd :
                                                              AwdProbeResult::Unconfirmed));
    }
  }
  const uint8_t empty_dtc[] = {0x59, 0x02, 0xFF};
  const uint8_t two_dtcs[] = {0x59, 0x02, 0xFF, 0x48, 0x09, 0x7D, 0x08, 0x44, 0x01, 0x13, 0x01};
  const uint8_t wrong_subfunction[] = {0x59, 0x01, 0xFF};
  const uint8_t denied_dtc[] = {0x7F, 0x19, 0x31};
  CHECK(valid_dtc_reply(empty_dtc, sizeof(empty_dtc)));
  CHECK(valid_dtc_reply(two_dtcs, sizeof(two_dtcs)));
  CHECK(!valid_dtc_reply(two_dtcs, sizeof(two_dtcs) - 1));
  CHECK(!valid_dtc_reply(empty_dtc, 2));
  CHECK(!valid_dtc_reply(wrong_subfunction, sizeof(wrong_subfunction)));
  CHECK(!valid_dtc_reply(denied_dtc, sizeof(denied_dtc)));
  CHECK(!valid_dtc_reply(nullptr, 3));
  const uint8_t good[] = {0x62, 0xF1, 0x50, 0x0F, 0x16, 0x20};
  CHECK(decode_reply(Result::Ok, 0xF150, good, sizeof(good)).size == 3);
  CHECK(decode_reply(Result::Ok, 0xF151, good, sizeof(good)).result == Result::Malformed);
  CHECK(decode_reply(Result::Ok, 0xF150, NULL, 6).result == Result::Malformed);
  // Captured Basic log, SHA-256 d686bcab5676071806aebf5235b37c681779514d50ae7eccd6ee705c1e6965c0.
  // Restore the positive UDS envelope: logs contain the data after the echoed DID.
  const uint8_t observed_lmv[][7] = {
    {0x62, 0x40, 0x02, 0x09, 0xC4, 0x20, 0x0F},
    {0x62, 0x40, 0x02, 0x09, 0xC5, 0x20, 0x0F},
    {0x62, 0x40, 0x02, 0x0B, 0xB8, 0x20, 0x0F},
    {0x62, 0x40, 0x02, 0x0B, 0xB9, 0x20, 0x0F},
  };
  for (size_t i = 0; i < sizeof(observed_lmv) / sizeof(observed_lmv[0]); ++i) {
    const Reading decoded = decode_reply(Result::Ok, 0x4002, observed_lmv[i], sizeof(observed_lmv[i]));
    CHECK(decoded.result == Result::Ok && decoded.size == 4);
    CHECK(parse_target(decoded) == Mode::AwdTarget);
  }
  // Diagnostics 0.0.4 recorded this DSC value with observed_lmv[0].
  const uint8_t observed_dsc_function[] = {0x62, 0xDB, 0xE1, 0x01};
  const Reading dsc_function = decode_reply(Result::Ok, 0xDBE1, observed_dsc_function,
                                            sizeof(observed_dsc_function));
  CHECK(dsc_function.result == Result::Ok && dsc_function.size == 1 && dsc_function.bytes[0] == 1);
  CHECK(decode_reply(Result::Ok, 0x4002, observed_dsc_function,
                     sizeof(observed_dsc_function)).result == Result::Malformed);
  uint8_t reply[128] = {};
  for (size_t size = 0; size <= sizeof(reply); ++size) {
    reply[0] = 0x62; reply[1] = 0xF1; reply[2] = 0x50;
    const Reading decoded = decode_reply(Result::Ok, 0xF150, reply, size);
    CHECK((decoded.result == Result::Ok) == (size >= 3 && size <= 67));
    CHECK(decoded.size <= 64);
  }
  for (unsigned service = 0; service <= 255; ++service) {
    reply[0] = uint8_t(service); reply[1] = 0xF1; reply[2] = 0x50;
    CHECK((decode_reply(Result::Ok, 0xF150, reply, 6).result == Result::Ok) == (service == 0x62));
  }
  for (unsigned nrc = 1; nrc <= 255; ++nrc) {
    reply[0] = 0x7F; reply[1] = 0x22; reply[2] = uint8_t(nrc);
    const Reading decoded = decode_reply(Result::Ok, 0xF150, reply, 3);
    CHECK(decoded.result == Result::Negative && decoded.nrc == nrc && decoded.size == 0);
    CHECK(decode_reply(Result::Ok, 0xF150, reply, 4).result == Result::Malformed);
    reply[1] = 0x2E;
    CHECK(decode_reply(Result::Ok, 0xF150, reply, 3).result == Result::Malformed);
  }
  for (int m = 0; m <= int(DrivingMode::EcoPro); ++m) {
    for (int d = 0; d <= int(DscState::Off); ++d) {
      const DrivingMode mode = DrivingMode(m); const DscState dsc = DscState(d);
      CHECK(profile(mode, dsc, false) == DesiredDrive::None);
      if (mode == DrivingMode::Unknown || dsc == DscState::Unknown)
        CHECK(profile(mode, dsc, true) == DesiredDrive::None);
      else if (dsc == DscState::Off) CHECK(profile(mode, dsc, true) == DesiredDrive::Rwd);
      else if (mode == DrivingMode::Comfort || mode == DrivingMode::SportPlus)
        CHECK(profile(mode, dsc, true) == DesiredDrive::Awd);
      else CHECK(profile(mode, dsc, true) == DesiredDrive::None);
    }
  }
  uint32_t out = 1;
  CHECK(!parse_sgbd(id(0x0F1620), NULL));
  CHECK(parse_sgbd(id(0x0F1620), &out) && out == 0x0F1620);
  CHECK(!parse_sgbd(id(0), &out) && out == 0);
  for (size_t size = 0; size <= 64; ++size) {
    Reading r; memset(r.bytes, 0, sizeof(r.bytes)); r.result = Result::Ok; r.size = size;
    if (size >= 3) { r.bytes[size - 3] = 0x0F; r.bytes[size - 2] = 0x16; r.bytes[size - 1] = 0x20; }
    CHECK(parse_sgbd(r, &out) == (size >= 3 && size <= 7));
  }
  Reading r = id(0x0F1620); r.size = 8; CHECK(!parse_sgbd(r, &out));
  r = id(0x0F1620); r.size = 4; r.bytes[3] = 0x20; CHECK(!parse_sgbd(r, &out));
  for (unsigned q = 0; q <= 255; ++q) {
    r = id(q); const Mode m = parse_target(r);
    CHECK((m != Mode::Unknown) == (q == 0x20 || q == 0x28 || q == 0x70 || q == 0x60));
  }
  CHECK(parse_target(id(0x20)) == Mode::AwdTarget);
  CHECK(parse_target(id(0x28)) == Mode::OpenClutchTarget);
  CHECK(parse_target(id(0x70)) == Mode::RwdTarget);
  CHECK(parse_target(id(0x60)) == Mode::Fallback);
  for (unsigned n = 1; n <= 255; ++n) {
    r = id(0x20); r.nrc = uint8_t(n); CHECK(parse_target(r) == Mode::Unknown);
    CHECK(!parse_sgbd(r, &out));
  }
  for (int e = int(Result::Timeout); e <= int(Result::Negative); ++e) {
    Fake f; f.dsc.result = f.vtg.result = f.target.result = Result(e);
    const Snapshot s = scan(f);
    CHECK(s.dsc_id == 0 && s.vtg_id == 0 && s.mode == Mode::Unknown && f.calls == 2);
    CHECK(!control_supported(s)); CHECK(strlen(result_text(Result(e))) > 0);
  }
  Fake f; Snapshot s = scan(f);
  CHECK(s.dsc_id == 0x0F1620 && s.vtg_id == 0x0F1480 && s.mode == Mode::AwdTarget && f.calls == 4);
  CHECK(f25_target_readback(s) == DesiredDrive::Awd);
  s.dsc_function = dsc_function;
  s.target = decode_reply(Result::Ok, 0x4002, observed_lmv[0], sizeof(observed_lmv[0]));
  CHECK(f25_target_readback(s) == DesiredDrive::Awd);
  s.target = id(0x70);
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  s.dsc_function.bytes[0] = 0;
  CHECK(f25_target_readback(s) == DesiredDrive::Rwd);
  s.dsc_function.size = 0;
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  s.dsc_function.size = 1;
  s.dsc_function.nrc = 0x31;
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  s.dsc_function.nrc = 0;
  s.target = id(0x28);
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  s.target = id(0x60);
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  CHECK(!control_supported(s)); CHECK(!fresh(s, 100));
  s.sequence = 1; s.completed_ms = 100;
  CHECK(fresh(s, 100)); CHECK(fresh(s, 10100)); CHECK(!fresh(s, 10101)); CHECK(!fresh(s, 99));
  // Replay the sequence from the F25 journal, including intermediate modes.
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":3}", true), "iDrive reports Comfort | Profile preview AWD"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":1}", true), "iDrive reports TRACTION"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":6}", true), "iDrive reports DSC OFF | Profile preview RWD"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":6}", false), "iDrive reports DSC OFF"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":4}", true), "iDrive reports Sport"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":5}", true), "iDrive reports Sport+ | Profile preview AWD"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"error\":401}", true), "iDrive mode unknown"));
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":7}", true), "iDrive mode unknown"));
  CHECK(!strcmp(f25_mode_line(s, 100, nullptr, true), "iDrive mode unavailable"));
  CHECK(!strcmp(f25_mode_line(s, 10101, "{\"mode\":6}", true), "iDrive mode unavailable"));
  s.dsc_id = 0x0F1860;
  CHECK(!strcmp(f25_mode_line(s, 100, "{\"mode\":6}", true), "iDrive mode unavailable"));
  f.vtg = id(0x0F2180); f.calls = 0; s = scan(f);
  CHECK(f.calls == 2 && s.mode == Mode::Unknown && !control_supported(s));
  CHECK(f25_target_readback(s) == DesiredDrive::None);
  // A later failure must discard a previous successful state.
  f = Fake(); s = scan(f); f.target.result = Result::Timeout; s = scan(f);
  CHECK(s.mode == Mode::Unknown && s.target.result == Result::Timeout);
  const uint32_t ids[] = {0, 0x0F1620, 0x0F1860, 0x0F2510, 0x0F2850, 0xFFFFFF};
  for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
    s.dsc_id = ids[i]; CHECK(!control_supported(s));
  }
  checks += presentation_tests();
  printf("PASS: %u checks\n", checks);
  return 0;
}
