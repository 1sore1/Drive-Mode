// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_PRESENTATION_HPP
#define DRIVEMODE_PRESENTATION_HPP
#include "core.hpp"
#include "nbt/ui/nav.hpp"
namespace drivemode {
enum class Effect { None, Refresh, Quit };
enum class ProfilePreview { Hidden, Off, On };
enum class ManualControls { Hidden, OpenReady, RestoreReady };
enum class LiveControls { Hidden, Ready, Armed, Running };
class Presentation {
 public:
  explicit Presentation(bool live_edition);
  void update(nbt::ui::Page& page, const Snapshot& vehicle, bool busy, bool available, uint64_t now,
              ProfilePreview preview = ProfilePreview::Hidden,
              ManualControls manual = ManualControls::Hidden,
              LiveControls live_controls = LiveControls::Hidden);
  Effect action(const nbt::ui::Action& action);
  bool refresh_due(uint64_t now, bool busy, bool available) const;
  void requested(uint64_t now) { last_request_ = now; }
  bool demo() const { return demo_; }
  bool automatic() const { return automatic_; }
  const SimulatedVehicle& simulated() const { return simulation_; }
 private:
  void message(const char* title, const char* text);
  const bool live_edition_;
  bool demo_, monitor_, automatic_, dialog_open_;
  uint64_t last_request_;
  unsigned last_sequence_;
  SimulatedVehicle simulation_;
  nbt::ui::ItemList<9> items_;
  nbt::ui::Dialog dialog_;
  char dsc_[128], vtg_[128], target_[128];
};
}
#endif
