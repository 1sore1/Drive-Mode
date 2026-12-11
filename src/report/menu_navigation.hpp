// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_MENU_NAVIGATION_HPP
#define DRIVEMODE_MENU_NAVIGATION_HPP

#include "nbt/ui/nav.hpp"

namespace drivemode {
enum class MenuEffect { None, Redraw, Choose, Quit };

class MenuNavigation {
 public:
  static constexpr size_t kTabs = 3;
  static constexpr size_t kVisible = 3;

  size_t tab() const { return tab_; }
  bool inside() const { return inside_; }
  size_t selected() const { return selected_; }
  size_t first() const { return first_; }

  MenuEffect handle(nbt::ui::NavKey key, size_t count, int hit = -1) {
    using namespace nbt::ui;
    clamp_items(count);
    switch (key) {
      case kNavQuit: return MenuEffect::Quit;
      case kNavBack:
        if (!inside_) return MenuEffect::Quit;
        inside_ = false;
        return MenuEffect::Redraw;
      case kNavSelect:
        if (!inside_) {
          inside_ = true;
          selected_ = first_ = 0;
          return MenuEffect::Redraw;
        }
        return count ? MenuEffect::Choose : MenuEffect::None;
      case kNavTap: return tap(hit, count);
      case kNavPrev:
      case kNavUp:
      case kNavLeft: return move(-1, count);
      case kNavNext:
      case kNavDown:
      case kNavRight: return move(1, count);
      case kNavPageUp: return move(-int(kVisible), count);
      case kNavPageDown: return move(int(kVisible), count);
      default: return MenuEffect::None;
    }
  }

  void clamp_items(size_t count) {
    if (!count) {
      selected_ = first_ = 0;
      return;
    }
    if (selected_ >= count) selected_ = count - 1;
    const size_t last_page = count > kVisible ? count - kVisible : 0;
    if (first_ > last_page) first_ = last_page;
    if (selected_ < first_) first_ = selected_;
    if (selected_ >= first_ + kVisible) first_ = selected_ - kVisible + 1;
  }

 private:
  MenuEffect tap(int hit, size_t count) {
    if (hit < 0) return MenuEffect::None;
    const size_t index = static_cast<size_t>(hit);
    if (index < kTabs) {
      tab_ = index;
      inside_ = true;
      selected_ = first_ = 0;
      return MenuEffect::Redraw;
    }
    if (!inside_ || index - kTabs >= count) return MenuEffect::None;
    selected_ = index - kTabs;
    clamp_items(count);
    return MenuEffect::Choose;
  }

  static size_t moved(size_t from, int delta, size_t limit) {
    if (delta < 0) return from < static_cast<size_t>(-delta) ? 0 : from - static_cast<size_t>(-delta);
    const size_t increment = static_cast<size_t>(delta);
    return increment > limit - from ? limit : from + increment;
  }

  MenuEffect move(int delta, size_t count) {
    if (!inside_) {
      const auto next = moved(tab_, delta, kTabs - 1);
      if (next == tab_) return MenuEffect::None;
      tab_ = next;
      selected_ = first_ = 0;
      return MenuEffect::Redraw;
    }
    if (count) {
      selected_ = moved(selected_, delta, count - 1);
      clamp_items(count);
    }
    return MenuEffect::None;
  }

  size_t tab_ = 0;
  size_t selected_ = 0;
  size_t first_ = 0;
  bool inside_ = false;
};
}  // namespace drivemode
#endif
