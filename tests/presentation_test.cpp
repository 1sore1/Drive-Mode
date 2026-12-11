// SPDX-License-Identifier: MPL-2.0
#include "presentation.hpp"
#ifdef DRIVEMODE_ARM_TEST
#include "arm_test_shim.hpp"
extern "C" int strcmp(const char*, const char*);
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
using namespace drivemode;
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static nbt::ui::Action choose(size_t i) {
  nbt::ui::Action a = {}; a.kind = nbt::ui::Action::kChoose; a.index = i; return a;
}
unsigned presentation_tests() {
  checks = 0;
  Snapshot vehicle;
  nbt::ui::Page page;
  Presentation basic(false);
  basic.update(page, vehicle, false, false, 100);
  CHECK(!strcmp(page.title, "DriveMode Basic"));
  CHECK(page.item_count() == 6 && !strcmp(page.status, "Offline"));
  CHECK(basic.action(choose(1)) == Effect::None && !basic.demo());
  basic.update(page, vehicle, false, false, 100);
  CHECK(page.dialog && !strcmp(page.dialog->title, "Vehicle control locked"));
  nbt::ui::Action back = {}; back.kind = nbt::ui::Action::kBack;
  CHECK(basic.action(back) == Effect::None);
  basic.update(page, vehicle, false, false, 100);
  CHECK(!page.dialog && basic.action(back) == Effect::Quit);
  nbt::ui::Action dismiss = {}; dismiss.kind = nbt::ui::Action::kDismiss;
  basic.action(dismiss);
  basic.action(choose(3)); basic.update(page, vehicle, false, false, 100);
  CHECK(basic.demo() && !strcmp(page.status, "SIMULATION"));
  CHECK(!strcmp(page.lines[0], "AWD target"));
  for (unsigned i = 0; i < 50; ++i) {
    basic.action(choose(1)); basic.update(page, vehicle, false, false, 100 + i);
    CHECK(basic.simulated().selected == DesiredDrive::Rwd && !strcmp(page.lines[0], "RWD target"));
    basic.action(choose(0)); basic.update(page, vehicle, false, false, 100 + i);
    CHECK(basic.simulated().selected == DesiredDrive::Awd && !strcmp(page.lines[0], "AWD target"));
  }
  for (unsigned fault = 1; fault <= 3; ++fault) {
    basic.action(choose(4)); basic.update(page, vehicle, false, false, 200);
    CHECK(!strcmp(page.lines[0], "Drive state unknown"));
    const DesiredDrive previous = basic.simulated().selected;
    basic.action(choose(1)); basic.update(page, vehicle, false, false, 200);
    CHECK(basic.simulated().selected == previous);
  }
  basic.action(choose(4));
  basic.action(choose(1)); basic.update(page, vehicle, false, false, 201);
  CHECK(basic.simulated().selected == DesiredDrive::Awd);
  CHECK(page.dialog && !strcmp(page.dialog->title, "Target change unconfirmed"));
  basic.action(dismiss);
  basic.action(choose(4)); basic.update(page, vehicle, false, false, 202);
  CHECK(!strcmp(page.lines[0], "AWD target"));
  CHECK(basic.action(choose(3)) == Effect::Refresh && !basic.demo());
  CHECK(!basic.refresh_due(10000, false, true));

  Presentation live(true);
  live.update(page, vehicle, false, false, 100);
  CHECK(!strcmp(page.title, "DriveMode Live") && page.item_count() == 9);
  nbt::ui::Item preview;
  live.update(page, vehicle, false, false, 100, ProfilePreview::Off);
  page.items->get(1, preview);
  CHECK(!strcmp(preview.text, "Profile preview") && !strcmp(preview.value, "[ ] Off"));
  live.update(page, vehicle, false, false, 100, ProfilePreview::On,
              ManualControls::Hidden, LiveControls::Ready);
  page.items->get(1, preview);
  CHECK(!strcmp(preview.value, "[x] Enabled") && !live.automatic());
  page.items->get(2, preview);
  CHECK(!strcmp(preview.text, "Parked Live test") && !strcmp(preview.value, "Off"));
  CHECK(live.refresh_due(5000, false, true));
  live.requested(5000);
  CHECK(!live.refresh_due(9999, false, true));
  CHECK(live.refresh_due(10000, false, true));
  CHECK(!live.refresh_due(10000, true, true));
  CHECK(!live.refresh_due(10000, false, false));
  CHECK(!live.refresh_due(4999, false, true));
  live.action(choose(6)); live.update(page, vehicle, false, false, 200);
  CHECK(live.demo() && live.automatic());
  CHECK(!live.refresh_due(10000, false, true));
  CHECK(!strcmp(page.lines[0], "AWD target"));
  for (unsigned i = 0; i < 50; ++i) {
    live.action(choose(4)); live.update(page, vehicle, false, false, 201 + i);
    CHECK(live.simulated().dsc_state == DscState::Off && live.simulated().selected == DesiredDrive::Rwd);
    live.action(choose(3)); live.update(page, vehicle, false, false, 201 + i);
    CHECK(live.simulated().selected == DesiredDrive::Rwd);  // DSC OFF overrides Sport+.
    live.action(choose(2)); live.update(page, vehicle, false, false, 201 + i);
    CHECK(live.simulated().selected == DesiredDrive::Rwd);  // DSC OFF overrides Comfort.
    live.action(choose(4)); live.update(page, vehicle, false, false, 201 + i);
    CHECK(live.simulated().selected == DesiredDrive::Awd);
  }
  live.action(choose(1)); live.update(page, vehicle, false, false, 500);
  CHECK(!live.automatic());
  live.action(choose(4)); live.update(page, vehicle, false, false, 501);
  CHECK(live.simulated().selected == DesiredDrive::Awd);  // Automation disabled.
  live.action(choose(1)); live.update(page, vehicle, false, false, 502);
  CHECK(live.simulated().selected == DesiredDrive::Rwd);
  live.action(choose(7)); live.update(page, vehicle, false, false, 503);
  CHECK(!strcmp(page.lines[0], "Drive state unknown"));
  live.action(choose(2)); live.update(page, vehicle, false, false, 504);
  CHECK(!strcmp(page.lines[0], "Drive state unknown"));
  live.action(choose(99));
  CHECK(live.action(choose(6)) == Effect::Refresh && !live.demo());
  live.update(page, vehicle, false, false, 505);
  CHECK(!strcmp(page.status, "Offline") && !live.automatic());
  CHECK(live.action(back) == Effect::Quit);
  nbt::ui::Action quit = {}; quit.kind = nbt::ui::Action::kQuit;
  CHECK(live.action(quit) == Effect::Quit);
  return checks;
}
