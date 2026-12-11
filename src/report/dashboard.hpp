// SPDX-License-Identifier: MPL-2.0
#ifndef DRIVEMODE_DASHBOARD_HPP
#define DRIVEMODE_DASHBOARD_HPP

#include "nbt/ui/draw.hpp"
#include "nbt/ui/renderer.hpp"
#include "core.hpp"
#include "menu_navigation.hpp"

namespace drivemode {
class Dashboard {
 public:
  void update(nbt::ui::Page& page, const MenuNavigation& nav, const char* target,
              const char* result, DesiredDrive drive, uint32_t key) {
    target_ = target;
    result_ = result;
    drive_ = drive;
    tab_ = nav.tab();
    inside_ = nav.inside();
    selected_ = nav.selected();
    first_ = nav.first();
    items_ = page.items;
    drawing_.key = hash(hash(key + unsigned(drive), target), result);
    drawing_.key = drawing_.key * 16777619u + unsigned(tab_ * 64 + first_ * 8 + selected_ * 2 + inside_);
    for (size_t i = 0; items_ && i < items_->count(); ++i) {
      nbt::ui::Item item;
      items_->get(i, item);
      drawing_.key = hash(hash(drawing_.key, item.text), item.value);
    }
    page.custom = &drawing_;
  }

 private:
  struct Rect { int x, y, w, h; };
  static int render(void* context, const nbt::ui::DrawContext& where) {
    return static_cast<Dashboard*>(context)->draw(where);
  }
  static int hit(void* context, int x, int y) {
    const Dashboard& panel = *static_cast<const Dashboard*>(context);
    for (int i = 0; i < 3; ++i) {
      const Rect& r = panel.tabs_[i];
      if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
    }
    for (int i = 0; i < 3; ++i) {
      const Rect& r = panel.actions_[i];
      if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
        return static_cast<int>(MenuNavigation::kTabs + panel.first_) + i;
    }
    return -1;
  }

  static uint32_t hash(uint32_t key, const char* value) {
    if (value) while (*value) key = (key ^ static_cast<uint8_t>(*value++)) * 16777619u;
    return key;
  }

  int draw(const nbt::ui::DrawContext& ctx) {
    namespace ui = nbt::ui::draw;
    constexpr uint32_t surface = 0x101D26, border = 0x253946, ink = 0xEEF8FF;
    constexpr uint32_t muted = 0x9BB1BF, quiet = 0x465F6D, accent = 0x5EF3DE;
    constexpr uint32_t selected_surface = 0x15353D, instrument = 0x0B151D;
    lv_obj_set_style_bg_opa(ctx.screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ctx.screen, lv_color_hex(0x1B313F), 0);
    const int gap = ui::px(8);
    const int width = ctx.right - ctx.left;
    const int tab_height = ui::px(26);
    const int top = ctx.top + tab_height + ui::px(8);
    const int h = ctx.bottom - top;
    const int status_w = (width - 2 * gap) * 29 / 100;
    const int diagram_w = (width - 2 * gap) * 26 / 100;
    const int diagram_x = ctx.left + status_w + gap;
    const int right_x = diagram_x + diagram_w + gap;
    const int right_w = ctx.right - right_x;
    const int inset = ui::px(9);
    if (right_w <= 0 || h <= 0) return -1;
    auto box = [&](int x, int y, int w, int height, uint32_t color, int radius) {
      return ui::box(ctx.screen, x, y, w, height, color, LV_OPA_COVER, radius) != nullptr;
    };
    auto label = [&](const char* text, const lv_font_t* font, uint32_t color, int x, int y, int w) {
      return ui::label(ctx.screen, text, font, color, x, y, w) != nullptr;
    };
    auto card = [&](int x, int y, int w, int height, uint32_t outline, uint32_t fill) {
      return box(x, y, w, height, outline, ui::px(6)) &&
             box(x + 1, y + 1, w - 2, height - 2, fill, ui::px(6) - 1);
    };
    const char* tab_names[] = {"Basic", "Live", "Diagnostics"};
    const int tab_gap = ui::px(3);
    const int tab_w = (width - 2 * tab_gap) / 3;
    if (!box(ctx.left, ctx.top, width, tab_height, instrument, ui::px(6))) return -1;
    for (size_t i = 0; i < MenuNavigation::kTabs; ++i) {
      const int x = ctx.left + int(i) * (tab_w + tab_gap);
      tabs_[i] = {x, ctx.top, tab_w, tab_height};
      const bool current = i == tab_;
      const bool focused = current && !inside_;
      const char* name = tab_names[i];
      const int text_x = x + (tab_w - ui::text_width(name, ctx.fonts.item)) / 2;
      if (focused && !card(x, ctx.top, tab_w, tab_height, accent, selected_surface)) return -1;
      if (!label(name, ctx.fonts.item, current ? accent : muted, text_x,
                 ctx.top + (tab_height - ctx.fonts.item->line_height) / 2, tab_w - (text_x - x)))
        return -1;
      if (current && inside_ &&
          !box(x + inset, ctx.top + tab_height - ui::px(3), tab_w - 2 * inset, ui::px(2), accent, ui::px(1)))
        return -1;
    }
    const bool target_known = drive_ != DesiredDrive::None;
    const int label_y = top + inset;
    const int hero_y = label_y + ctx.fonts.line->line_height + ui::px(4);
    const int rule_y = hero_y + ctx.fonts.title->line_height + ui::px(9);
    if (!card(ctx.left, top, status_w, h, border, surface) ||
        !label("DRIVE TARGET", ctx.fonts.line, muted, ctx.left + inset, label_y, status_w - 2 * inset) ||
        !label(target_, ctx.fonts.title, target_known ? accent : ink, ctx.left + inset, hero_y, status_w - 2 * inset) ||
        !box(ctx.left + inset, rule_y, status_w - inset * 2, 1, border, 0) ||
        !box(ctx.left + inset, rule_y, (status_w - inset * 2) / 3, 2, target_known ? accent : quiet, 0) ||
        !ui::paragraph(ctx.screen, result_, ctx.fonts.line, ink, ctx.left + inset, rule_y + ui::px(8),
                       status_w - inset * 2, 3))
      return -1;

    if (!card(diagram_x, top, diagram_w, h, border, instrument) ||
        !label("DRIVETRAIN", ctx.fonts.line, muted, diagram_x + inset, top + inset, diagram_w - 2 * inset))
      return -1;
    // Both axes use one scale. The 72 by 178 body and its wheelbase keep
    // their proportions as the card or the panel gets wider.
    constexpr int drawing_width = 104, drawing_height = 188;
    const int art_top = label_y + ctx.fonts.line->line_height + ui::px(4);
    const int art_bottom = top + h - ui::px(6);
    const int height_limit = art_bottom - art_top;
    const int width_limit = (diagram_w - 2 * inset) * drawing_height / drawing_width;
    const int art_height = height_limit < width_limit ? height_limit : width_limit;
    if (art_height <= 0) return -1;
    const int cx = diagram_x + diagram_w / 2;
    const int origin_y = art_top + (height_limit - art_height) / 2;
    auto scaled = [&](int units) { return units * art_height / drawing_height; };
    auto part = [&](int x, int y, int w, int height, uint32_t color, int radius) {
      return box(cx + scaled(x), origin_y + scaled(y), scaled(w), scaled(height), color, scaled(radius));
    };
    if (!part(-36, 5, 72, 178, 0x557A8A, 19) ||
        !part(-35, 6, 70, 176, 0x183341, 18) ||
        !part(-27, 16, 54, 35, 0x224552, 11) ||
        !part(-26, 54, 52, 23, 0x355C69, 7) ||
        !part(-22, 79, 44, 44, 0x142C39, 6) ||
        !part(-25, 129, 50, 20, 0x284C5D, 6) ||
        !part(-26, 155, 52, 18, 0x234453, 8) ||
        !part(-27, 13, 16, 3, muted, 1) ||
        !part(11, 13, 16, 3, muted, 1) ||
        !part(-1, 44, 3, 104, drive_ == DesiredDrive::Awd ? accent : quiet, 1))
      return -1;
    const int axles[] = {44, 148};
    for (unsigned index = 0; index < 2; ++index) {
      const int y = axles[index];
      const uint32_t path = drive_ == DesiredDrive::Awd || (index == 1 && drive_ == DesiredDrive::Rwd) ? accent : quiet;
      if (!part(-43, y - 1, 86, 3, path, 1)) return -1;
      const int wheels[] = {-50, 37};
      for (int x : wheels) {
        if (!part(x, y - 17, 13, 34, quiet, 4) ||
            !part(x + 1, y - 16, 11, 32, 0x09131B, 3) ||
            !part(x + 5, y - 11, 3, 22, path, 1))
          return -1;
      }
    }

    const int row_gap = ui::px(5);
    const int row = (h - row_gap * 2) / 3;
    if (row <= 0) return -1;
    const size_t count = items_ ? items_->count() : 0;
    const bool scroll = count > MenuNavigation::kVisible && inside_;
    const int row_w = right_w - (scroll ? ui::px(7) : 0);
    for (int i = 0; i < 3; ++i) {
      actions_[i] = {};
      const size_t index = first_ + size_t(i);
      if (index >= count) continue;
      nbt::ui::Item item;
      items_->get(index, item);
      const int y = top + i * (row + row_gap);
      actions_[i] = {right_x, y, row_w, row};
      const bool selected = inside_ && selected_ == index;
      const int value_width = item.value ? row_w * 30 / 100 : 0;
      if (!card(right_x, y, row_w, row, selected ? accent : border, selected ? selected_surface : surface) ||
          !label(item.text, ctx.fonts.item, selected || inside_ ? ink : muted, right_x + inset,
                 y + (row - ctx.fonts.item->line_height) / 2, row_w - 2 * inset - value_width)) return -1;
      if (selected && !box(right_x + 2, y + row / 4, ui::px(2), row / 2, accent, ui::px(1))) return -1;
      if (item.value && !label(item.value, ctx.fonts.line, selected ? accent : muted,
                               right_x + row_w - value_width, y + (row - ctx.fonts.line->line_height) / 2,
                               value_width - inset)) return -1;
    }
    if (scroll) {
      const int track = h;
      const int x = ctx.right - ui::px(3);
      const int thumb = track * int(MenuNavigation::kVisible) / int(count);
      const int offset = (track - thumb) * int(first_) / int(count - MenuNavigation::kVisible);
      if (!box(x, top, ui::px(3), track, border, ui::px(1)) ||
          !box(x, top + offset, ui::px(3), thumb, accent, ui::px(1))) return -1;
    }
    return 0;
  }

  const char* target_ = "Unknown";
  const char* result_ = "";
  DesiredDrive drive_ = DesiredDrive::None;
  size_t tab_ = 0, selected_ = 0, first_ = 0;
  bool inside_ = false;
  const nbt::ui::Items* items_ = nullptr;
  Rect tabs_[3] = {}, actions_[3] = {};
  nbt::ui::Custom drawing_ = {render, hit, this, 0};
};
}  // namespace drivemode
#endif
