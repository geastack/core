// SPDX-License-Identifier: Apache-2.0
// The `Menu` host API (host/menu.h). On macOS (built as Objective-C++ against
// host/menu_apple.mm) it drives real NSMenus: shortcuts, setters, submenus,
// clicks deferred to menu::runCallbacks, the quit role, release from inside a
// click and the unmount discard. Elsewhere it checks the inert fallback.
#include "host/menu.h"

#include <cstdio>
#include <string>

#if defined(__OBJC__)
#import <AppKit/AppKit.h>
__asm__(".linker_option \"-framework\", \"AppKit\"");
#endif

using gea::host::Menu;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
  }
}

}  // namespace

int main() {
#if defined(__OBJC__)
  @autoreleasepool {
    [NSApplication sharedApplication];
    int opens = 0;
    int records = 0;
    const double menu = Menu.create();
    const double open = Menu.item("Open", "enter", Menu.kAltModifier, "", [&] { opens++; });
    const double separator = Menu.separator();
    const double record = Menu.item("Record", "r", Menu.kCommandModifier | Menu.kShiftModifier, "", [&] { records++; });
    const double quit = Menu.item("", "q", Menu.kCommandModifier, "quit", [] {});
    const double sub = Menu.create();
    const double low = Menu.item("Low", "f5", 0, "", [] {});
    Menu.append(sub, low);
    Menu.append(menu, open);
    Menu.append(menu, separator);
    Menu.append(menu, record);
    Menu.append(menu, quit);
    Menu.setSubmenu(open, sub);

    NSMenu *ns = (__bridge NSMenu *)gea::host::menu_platform::nativeMenu(menu);
    check(ns != nil && ns.numberOfItems == 4, "four items");
    check(!ns.autoenablesItems, "the app owns enabled");
    NSMenuItem *openItem = [ns itemAtIndex:0];
    check([openItem.keyEquivalent isEqualToString:@"\r"], "enter key equivalent");
    check(openItem.keyEquivalentModifierMask == NSEventModifierFlagOption, "alt modifier");
    check(openItem.submenu == (__bridge NSMenu *)gea::host::menu_platform::nativeMenu(sub), "submenu attached");
    unichar f5 = NSF5FunctionKey;
    check([openItem.submenu.itemArray.firstObject.keyEquivalent isEqualToString:[NSString stringWithCharacters:&f5 length:1]],
          "function key equivalent");
    check([ns itemAtIndex:1].isSeparatorItem, "separator");
    NSMenuItem *recordItem = [ns itemAtIndex:2];
    check([recordItem.keyEquivalent isEqualToString:@"r"], "character key equivalent");
    check(recordItem.keyEquivalentModifierMask == (NSEventModifierFlagCommand | NSEventModifierFlagShift),
          "command shift modifiers");
    NSMenuItem *quitItem = [ns itemAtIndex:3];
    check([quitItem.title hasPrefix:@"Quit "], "quit label defaults to Quit <App>");
    check(quitItem.action == @selector(terminate:) && quitItem.target == NSApp, "quit role terminates natively");

    Menu.setLabel(record, "Stop");
    Menu.setEnabled(record, false);
    Menu.setChecked(record, true);
    Menu.setVisible(open, false);
    Menu.setSymbol(record, "record.circle");
    check([recordItem.title isEqualToString:@"Stop"], "setLabel");
    check(!recordItem.enabled, "setEnabled");
    check(recordItem.state == NSControlStateValueOn, "setChecked");
    check(openItem.hidden, "setVisible");
    check(recordItem.image != nil, "setSymbol");
    Menu.setSymbol(record, "");
    check(recordItem.image == nil, "setSymbol clears");
    Menu.setEnabled(record, true);
    Menu.setVisible(open, true);

    // A click only queues; the frame runs it.
    [ns performActionForItemAtIndex:2];
    check(records == 0, "click deferred to the frame");
    gea::host::menu::runCallbacks();
    check(records == 1, "frame ran the click");
    gea::host::menu::runCallbacks();
    check(records == 1, "a click runs once");

    // Released from inside its own click: the running copy keeps its captures.
    double self = -1;
    self = Menu.item("Self", "", 0, "", [&] {
      Menu.release(self);
      opens += 10;
    });
    Menu.append(menu, self);
    [ns performActionForItemAtIndex:4];
    [ns performActionForItemAtIndex:4];
    gea::host::menu::runCallbacks();
    check(opens == 10, "release inside a click; the second queued click is dropped");
    check(ns.numberOfItems == 4, "release removed the item");

    [ns performActionForItemAtIndex:2];
    gea::host::menu::reset();
    gea::host::menu::runCallbacks();
    check(records == 1, "unmount discards queued clicks");

    // An item lives in one menu: appending elsewhere moves it.
    Menu.append(sub, record);
    check(ns.numberOfItems == 3 && recordItem.menu == openItem.submenu, "append moves an item");

    Menu.release(sub);
    check(openItem.submenu == nil, "releasing a menu detaches it");
    check(gea::host::menu_platform::nativeMenu(sub) == nullptr, "released menu is gone");
    Menu.clear(menu);
    check(ns.numberOfItems == 0, "clear");
  }
#else
  const double menu = Menu.create();
  bool fired = false;
  const double item = Menu.item("Open", "o", Menu.kCommandModifier, "", [&] { fired = true; });
  Menu.append(menu, item);
  Menu.setLabel(item, "Close");
  gea::host::menu::runCallbacks();
  check(!fired, "fallback never fires");
  check(gea::host::menu_platform::nativeMenu(menu) == nullptr, "fallback has no native menu");
  Menu.release(item);
  Menu.release(menu);
#endif
  if (failures == 0) std::printf("PASS menu\n");
  return failures == 0 ? 0 : 1;
}
