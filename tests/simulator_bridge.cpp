// SPDX-License-Identifier: MPL-2.0
// Actual presentation/core code driven by Unicorn, with no QNX or vehicle I/O.
#include "presentation.hpp"
#include <stddef.h>
void* operator new(size_t, void* pointer) noexcept { return pointer; }
namespace {
struct Context {
  drivemode::Presentation view;
  nbt::ui::Page page;
  drivemode::Snapshot vehicle;
  uint64_t now;
  explicit Context(bool live) : view(live), now(1000) { step(); }
  void step() { view.update(page, vehicle, false, false, now); }
};
alignas(Context) unsigned char storage[sizeof(Context)];
Context* context = NULL;
}
extern "C" {
void bridge_init(unsigned live) {
  if (context) context->~Context();
  context = new (storage) Context(live != 0);
}
void bridge_choose(unsigned index) {
  nbt::ui::Action a = {}; a.kind = nbt::ui::Action::kChoose; a.index = index;
  context->view.action(a); context->now += 100; context->step();
}
void bridge_dismiss() {
  nbt::ui::Action a = {}; a.kind = nbt::ui::Action::kDismiss;
  context->view.action(a); context->step();
}
const char* bridge_title() { return context->page.title; }
const char* bridge_status() { return context->page.status; }
const char* bridge_line(unsigned index) { return index < context->page.line_count ? context->page.lines[index] : ""; }
unsigned bridge_count() { return context->page.item_count(); }
const char* bridge_item(unsigned index) {
  nbt::ui::Item item = {}; if (index >= context->page.item_count()) return "";
  context->page.items->get(index, item); return item.text;
}
const char* bridge_value(unsigned index) {
  nbt::ui::Item item = {}; if (index >= context->page.item_count()) return "";
  context->page.items->get(index, item); return item.value ? item.value : "";
}
const char* bridge_dialog_title() { return context->page.dialog ? context->page.dialog->title : ""; }
const char* bridge_dialog_text() { return context->page.dialog ? context->page.dialog->text : ""; }
int main() { return 0; }
}
