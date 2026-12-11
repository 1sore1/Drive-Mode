// SPDX-License-Identifier: MPL-2.0
#include "presentation.hpp"
#include <stdio.h>
namespace drivemode {
Presentation::Presentation(bool live_edition) : live_edition_(live_edition), demo_(false),
    monitor_(live_edition), automatic_(false), dialog_open_(false), last_request_(0), last_sequence_(0) {}
void Presentation::message(const char* title, const char* text) {
  dialog_ = nbt::ui::Dialog(); dialog_.title = title; dialog_.text = text; dialog_.lines = 3;
  dialog_.items[0] = "OK"; dialog_.item_count = 1; dialog_open_ = true;
}
bool Presentation::refresh_due(uint64_t now, bool busy, bool available) const {
  return live_edition_ && monitor_ && !demo_ && available && !busy && now >= last_request_ && now - last_request_ >= 5000;
}
void Presentation::update(nbt::ui::Page& page, const Snapshot& vehicle, bool busy, bool available, uint64_t now,
                          ProfilePreview preview, ManualControls manual, LiveControls live_controls) {
  Snapshot s = vehicle;
  if (demo_) {
    if (automatic_) simulation_.apply_profile();
    s = scan(simulation_); s.completed_ms = now; s.sequence = 1; busy = false;
  }
  const bool valid = !busy && fresh(s, now);
  snprintf(dsc_, sizeof(dsc_), "DSC %06lX | %s | NRC %02X", (unsigned long)s.dsc_id, result_text(s.dsc.result), s.dsc.nrc);
  snprintf(vtg_, sizeof(vtg_), "VTG %06lX | %s | NRC %02X", (unsigned long)s.vtg_id, result_text(s.vtg.result), s.vtg.nrc);
  if (!busy && s.target.size >= 3 && s.target.result == Result::Ok)
    snprintf(target_, sizeof(target_), "LMV qualifier 0x%02X | %s", s.target.bytes[2], demo_ ? "simulated" : "pair unverified");
  else snprintf(target_, sizeof(target_), "LMV target | %s | NRC %02X", result_text(s.target.result), s.target.nrc);
  items_.clear();
  if (live_edition_) {
    items_.add("Live monitor", nbt::ui::kItemAction, monitor_ ? "On / 5 sec" : "Off");
    if (!demo_ && preview != ProfilePreview::Hidden)
      items_.add("Profile preview", nbt::ui::kItemAction, preview == ProfilePreview::On ? "[x] Enabled" : "[ ] Off");
    else
      items_.add("Automatic profiles", nbt::ui::kItemAction, demo_ ? (automatic_ ? "Demo ON" : "Demo OFF") : "Locked");
    if (!demo_ && live_controls != LiveControls::Hidden)
      items_.add("Parked Live test", nbt::ui::kItemAction, live_controls == LiveControls::Armed ? "Armed" :
                 live_controls == LiveControls::Running ? "Running" : "Off");
    else
      items_.add("Comfort -> AWD", nbt::ui::kItemAction, demo_ ? "Simulate" : "Preview only");
    items_.add("Sport+ -> AWD", nbt::ui::kItemAction, demo_ ? "Simulate" : "Preview only");
    items_.add("DSC OFF -> RWD", nbt::ui::kItemAction, demo_ ? (simulation_.dsc_state == DscState::Off ? "DSC OFF" : "DSC active") : "Preview only");
  } else {
    items_.add("AWD: full drive", nbt::ui::kItemAction,
               demo_ ? "Simulate" : manual != ManualControls::Hidden ? "Restore" : "Locked");
    items_.add("RWD: rear drive", nbt::ui::kItemAction,
               demo_ ? "Simulate" : manual == ManualControls::OpenReady ? "Select" : "Locked");
  }
  items_.add("Refresh vehicle", nbt::ui::kItemAction, busy ? "Reading..." : "Read only");
  items_.add("Demo mode", nbt::ui::kItemAction, demo_ ? "ON / no car commands" : "Off");
  items_.add("Demo fault", nbt::ui::kItemAction, demo_ ? (simulation_.fault == SimFault::None ? "None" :
      simulation_.fault == SimFault::Timeout ? "Timeout" : simulation_.fault == SimFault::Refusal ? "ECU refusal" :
      simulation_.fault == SimFault::WrongVtg ? "Unknown VTG" : "Target unchanged") : "Demo only");
  items_.add("Compatibility", nbt::ui::kItemEntry, "0F1620 unverified");
  const size_t focus = page.focus;
  page = nbt::ui::Page(); page.focus = focus;
  page.title = live_edition_ ? "DriveMode Live" : "DriveMode Basic";
  page.status = demo_ ? "SIMULATION" : busy ? "Reading" : available ? "Read only" : "Offline";
  page.busy = busy;
  page.add_line(busy ? "Reading vehicle..." : valid ? mode_text(s.mode) : "Drive state unknown / stale");
  page.add_line(dsc_); page.add_line(vtg_); page.add_line(target_); page.items = &items_;
  if (valid && s.dsc_id == 0x0F1620 && s.vtg_id == 0x0F1480) {
    const DesiredDrive readback = f25_target_readback(s);
    if (readback == DesiredDrive::Awd) page.add_line("DSC and VTG agree on AWD target");
    else if (readback == DesiredDrive::Rwd) page.add_line("DSC and VTG agree on RWD target");
    else page.add_line("Combined target unconfirmed");
  }
  page.hint = demo_ ? "SIMULATION: no vehicle commands. Press BACK to exit." : "LMV target is not measured torque. Press BACK to exit.";
  if (!demo_ && s.sequence != last_sequence_) {
    last_sequence_ = s.sequence;
    if (s.dsc.result != Result::Ok || s.vtg.result != Result::Ok ||
        (s.vtg_id == 0x0F1480 && s.target.result != Result::Ok))
      message("Vehicle read failed", "Check gateway / ENET and close other diagnostic apps. Refresh to retry.");
  }
  if (dialog_open_) page.dialog = &dialog_;
}
Effect Presentation::action(const nbt::ui::Action& a) {
  if (a.kind == nbt::ui::Action::kQuit || (a.kind == nbt::ui::Action::kBack && !dialog_open_))
    return Effect::Quit;
  if (a.kind == nbt::ui::Action::kAnswer || a.kind == nbt::ui::Action::kDismiss || a.kind == nbt::ui::Action::kBack) {
    dialog_open_ = false; return Effect::None;
  }
  if (a.kind != nbt::ui::Action::kChoose || dialog_open_) return Effect::None;
  const size_t refresh_index = live_edition_ ? 5 : 2;
  if (a.index == refresh_index) return demo_ ? Effect::None : Effect::Refresh;
  if (a.index == refresh_index + 1) {
    demo_ = !demo_; automatic_ = demo_ && live_edition_; simulation_ = SimulatedVehicle();
    return demo_ ? Effect::None : Effect::Refresh;
  }
  if (a.index == refresh_index + 2) {
    if (demo_) simulation_.fault = SimFault((unsigned(simulation_.fault) + 1) % 5);
    return Effect::None;
  }
  if (a.index == refresh_index + 3) {
    message("Compatibility", "DSC 0F1620 / VTG 0F1480: experimental reading only. Vehicle writes are disabled.");
    return Effect::None;
  }
  if (a.index >= items_.count()) return Effect::None;
  if (live_edition_ && a.index == 0) { monitor_ = !monitor_; return Effect::None; }
  if (!demo_) {
    message("Vehicle control locked", "DSC 0F1620 control is not validated. Enable Demo mode to test the interface without vehicle commands.");
    return Effect::None;
  }
  if (!live_edition_) {
    const DesiredDrive requested = a.index == 0 ? DesiredDrive::Awd : DesiredDrive::Rwd;
    simulation_.select(requested);
    if (simulation_.fault == SimFault::UnchangedTarget && simulation_.selected != requested) {
      message("Target change unconfirmed", "The requested mode did not appear in both DSC and VTG.");
    }
  }
  else if (a.index == 1) automatic_ = !automatic_;
  else if (a.index == 2) simulation_.driving_mode = DrivingMode::Comfort;
  else if (a.index == 3) simulation_.driving_mode = DrivingMode::SportPlus;
  else if (a.index == 4) simulation_.dsc_state = simulation_.dsc_state == DscState::Off ? DscState::Active : DscState::Off;
  return Effect::None;
}
}
