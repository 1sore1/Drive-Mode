// SPDX-License-Identifier: MPL-2.0
#include <string.h>
#include "nbt/app/car_data.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/app/companion.hpp"
#include "nbt/ui/phone.hpp"
#include "nbt/ui/window.hpp"
#include "diagnostics.hpp"
#include "presentation.hpp"
#ifndef DRIVEMODE_LIVE
#define DRIVEMODE_LIVE 0
#endif
int main(int argc, char** argv) {
  const char* identity = DRIVEMODE_LIVE ? "drivemode-live" : "drivemode-basic";
  nbt::app::log_init(identity);
  nbt::app::Lifecycle lifecycle;
  const int started = lifecycle.init(argc, argv);
  if (started != 0) return started;
  nbt::app::log_install_crash_handlers();
  nbt::app::log_set_debug(!strcmp(lifecycle.settings().get("debug_log", "off"), "on"));
  nbt::ui::Window window;
  const nbt::ui::WindowConfig look = {DRIVEMODE_LIVE ? "DriveMode Live" : "DriveMode Basic", 0, 0, false, NULL, 0};
  if (!window.open(lifecycle, look)) return 1;
  {
    drivemode::Diagnostics diagnostics;
    const bool available = !lifecycle.is_check_mode() && diagnostics.start();
    drivemode::Presentation app(DRIVEMODE_LIVE != 0);
    nbt::app::CarData car_data;
    const bool car_data_available = !lifecycle.is_check_mode() && car_data.init();
    nbt::app::Companion companion;
    if (!lifecycle.is_check_mode()) companion.init();
    nbt::ui::PhonePage phone(companion);
    nbt::ui::Page page;
    bool busy = false;
    unsigned logged_scan = 0;
    const drivemode::Snapshot initial = diagnostics.snapshot(&busy);
    app.update(page, initial, busy, available, nbt::app::monotonic_ms());
    nbt::app::log_info("ready, %dx%d, caps %s", window.width(), window.height(), lifecycle.bridge_caps());
    if (!lifecycle.send_ready()) return 1;
    if (available) { diagnostics.request_scan(); app.requested(nbt::app::monotonic_ms()); }
    while (!lifecycle.stopping()) {
      const uint64_t now = nbt::app::monotonic_ms();
      window.poll(now);
      auto dispatch = [&](const nbt::ui::Action& action) {
        const drivemode::Effect effect = app.action(action);
        if (effect == drivemode::Effect::Quit) {
          nbt::app::log_info(action.kind == nbt::ui::Action::kBack ? "BACK pressed: closing" : "BACK held: closing");
          lifecycle.request_stop();
        }
        if (effect == drivemode::Effect::Refresh && !app.demo()) {
          if (diagnostics.request_scan()) app.requested(now);
        }
      };
      for (nbt::ui::NavEvent e; window.next(now, &e);) dispatch(window.handle(page, e));
      for (nbt::ui::Action a; phone.next(page, &a);) dispatch(a);
      const drivemode::Snapshot snapshot = diagnostics.snapshot(&busy);
      const uint64_t display_ms = nbt::app::monotonic_ms();
      app.update(page, snapshot, busy, available, display_ms);
      if (!app.demo()) {
        char raw_mode[201];
        const char* value = car_data_available &&
            car_data.read("driving.mode", raw_mode, sizeof(raw_mode), nullptr) ? raw_mode : nullptr;
        const char* mode_line = drivemode::f25_mode_line(snapshot, display_ms, value, DRIVEMODE_LIVE != 0);
        page.add_line(mode_line);
        if (!DRIVEMODE_LIVE && !busy && snapshot.sequence != logged_scan) {
          logged_scan = snapshot.sequence;
          nbt::app::log_info("SCAN %u | %s | VTG %s", logged_scan, mode_line,
                             drivemode::mode_text(snapshot.mode));
        }
      }
      if (app.refresh_due(now, busy, available) && diagnostics.request_scan()) app.requested(now);
      bool changed = false;
      lifecycle.tick(now, app.demo() ? "Simulation" : "Read only", &changed);
      if (changed) nbt::app::log_set_debug(!strcmp(lifecycle.settings().get("debug_log", "off"), "on"));
      (void)lifecycle.consume_show_requested();
      window.show(page, now); phone.show(page); window.wait(100);
    }
  }
  window.close(); lifecycle.close_fds(); return 0;
}
