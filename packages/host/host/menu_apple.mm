// SPDX-License-Identifier: Apache-2.0
// macOS menus for the `Menu` host API (host/menu.h): one NSMenu per menu
// handle, one NSMenuItem per item handle. Every item targets one shared
// GeaMenuTarget with its handle as the tag; a click only queues the handle,
// and menu::runCallbacks runs the item's onClick on the next frame. Frames
// run on the main thread on macOS, so the setters write AppKit directly.
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_OSX

#import <AppKit/AppKit.h>

#include <cstdlib>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "host/menu.h"

__asm__(".linker_option \"-framework\", \"AppKit\"");

namespace {

struct Slot {
  NSMenu *menu = nil;
  NSMenuItem *item = nil;
  std::function<void()> onClick;
};

// Handles count up and are never reused, so a click queued for an item that
// was released (or a MenuBar holding a destroyed menu) finds nothing.
long gNextHandle = 1;
std::unordered_map<long, Slot> gSlots;
std::vector<long> gPending;

Slot *lookup(double handle) {
  auto found = gSlots.find(static_cast<long>(handle));
  return found == gSlots.end() ? nullptr : &found->second;
}

NSMenuItem *itemFor(double handle) {
  Slot *slot = lookup(handle);
  return slot ? slot->item : nil;
}

NSMenu *menuFor(double handle) {
  Slot *slot = lookup(handle);
  return slot ? slot->menu : nil;
}

NSString *nsString(const std::string &text) { return [NSString stringWithUTF8String:text.c_str()] ?: @""; }

void runPending() {
  if (gPending.empty()) return;
  std::vector<long> clicked;
  clicked.swap(gPending);
  for (long handle : clicked) {
    Slot *slot = lookup(handle);
    if (!slot) continue;
    // The callback may destroy this menu (or rebuild it into the table); run
    // a copy so its captures outlive the call.
    auto onClick = slot->onClick;
    if (onClick) onClick();
  }
}

void discardPending() { gPending.clear(); }

NSString *keyEquivalent(const std::string &key) {
  if (key.empty()) return @"";
  if (key.size() == 1) return nsString(key);
  static const std::unordered_map<std::string, unichar> named = {
      {"enter", '\r'},
      {"return", '\r'},
      {"tab", '\t'},
      {"space", ' '},
      {"escape", 0x1b},
      {"backspace", 0x08},
      {"delete", NSDeleteFunctionKey},
      {"up", NSUpArrowFunctionKey},
      {"down", NSDownArrowFunctionKey},
      {"left", NSLeftArrowFunctionKey},
      {"right", NSRightArrowFunctionKey},
      {"home", NSHomeFunctionKey},
      {"end", NSEndFunctionKey},
      {"pageup", NSPageUpFunctionKey},
      {"pagedown", NSPageDownFunctionKey},
  };
  unichar character = 0;
  auto found = named.find(key);
  if (found != named.end()) {
    character = found->second;
  } else if (key[0] == 'f' && key.size() <= 3) {
    const int number = std::atoi(key.c_str() + 1);
    if (number >= 1 && number <= 12) character = static_cast<unichar>(NSF1FunctionKey + number - 1);
  }
  if (!character) return nsString(key);
  return [NSString stringWithCharacters:&character length:1];
}

NSEventModifierFlags modifierFlags(int modifiers) {
  NSEventModifierFlags flags = 0;
  if (modifiers & gea::host::MenuFacade::kCommandModifier) flags |= NSEventModifierFlagCommand;
  if (modifiers & gea::host::MenuFacade::kShiftModifier) flags |= NSEventModifierFlagShift;
  if (modifiers & gea::host::MenuFacade::kAltModifier) flags |= NSEventModifierFlagOption;
  if (modifiers & gea::host::MenuFacade::kControlModifier) flags |= NSEventModifierFlagControl;
  return flags;
}

NSString *appName() {
  return [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"]
             ?: [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"]
             ?: NSProcessInfo.processInfo.processName;
}

// A submenu hangs off one item at a time.
void detachFromSupermenu(NSMenu *menu) {
  NSMenu *super = menu.supermenu;
  if (!super) return;
  for (NSMenuItem *item in super.itemArray) {
    if (item.submenu == menu) item.submenu = nil;
  }
}

long insert(Slot slot) {
  const long handle = gNextHandle++;
  gSlots.emplace(handle, std::move(slot));
  return handle;
}

}  // namespace

@interface GeaMenuTarget : NSObject
- (void)fire:(NSMenuItem *)sender;
@end

@implementation GeaMenuTarget
- (void)fire:(NSMenuItem *)sender {
  gPending.push_back(static_cast<long>(sender.tag));
}
@end

namespace {
// NSMenuItem.target is weak.
GeaMenuTarget *target() {
  static GeaMenuTarget *shared = [[GeaMenuTarget alloc] init];
  return shared;
}
}  // namespace

namespace gea::host::menu_platform {

double create() {
  Slot slot;
  slot.menu = [[NSMenu alloc] init];
  // The app owns enabled: AppKit must not re-validate items against the
  // responder chain.
  slot.menu.autoenablesItems = NO;
  return insert(std::move(slot));
}

double item(const std::string &label, const std::string &key, int modifiers, const std::string &role,
            std::function<void()> onClick) {
  const bool quit = role == "quit";
  NSString *title = nsString(label);
  if (quit && title.length == 0) title = [@"Quit " stringByAppendingString:appName()];
  NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title
                                                action:quit ? @selector(terminate:) : @selector(fire:)
                                         keyEquivalent:keyEquivalent(key)];
  item.keyEquivalentModifierMask = modifierFlags(modifiers);
  item.target = quit ? (id)NSApp : (id)target();
  Slot slot;
  slot.item = item;
  if (!quit) slot.onClick = std::move(onClick);
  const long handle = insert(std::move(slot));
  item.tag = handle;
  gea::host::menu::pendingCallbacks = runPending;
  gea::host::menu::discardCallbacks = discardPending;
  return handle;
}

double separator() {
  Slot slot;
  slot.item = [NSMenuItem separatorItem];
  return insert(std::move(slot));
}

void append(double menuHandle, double itemHandle) {
  NSMenu *menu = menuFor(menuHandle);
  NSMenuItem *item = itemFor(itemHandle);
  if (!menu || !item) return;
  if (item.menu) [item.menu removeItem:item];
  [menu addItem:item];
}

void clear(double menuHandle) { [menuFor(menuHandle) removeAllItems]; }

void setLabel(double handle, const std::string &label) { itemFor(handle).title = nsString(label); }

void setEnabled(double handle, bool enabled) { itemFor(handle).enabled = enabled; }

void setChecked(double handle, bool checked) {
  itemFor(handle).state = checked ? NSControlStateValueOn : NSControlStateValueOff;
}

void setVisible(double handle, bool visible) { itemFor(handle).hidden = !visible; }

void setSymbol(double handle, const std::string &symbol) {
  NSMenuItem *item = itemFor(handle);
  if (!item) return;
  item.image = symbol.empty() ? nil : [NSImage imageWithSystemSymbolName:nsString(symbol) accessibilityDescription:nil];
}

void setSubmenu(double itemHandle, double menuHandle) {
  NSMenuItem *item = itemFor(itemHandle);
  if (!item) return;
  NSMenu *menu = menuFor(menuHandle);
  if (menu && item.submenu == menu) return;
  if (menu) detachFromSupermenu(menu);
  item.submenu = menu;
}

void release(double handle) {
  Slot *slot = lookup(handle);
  if (!slot) return;
  if (slot->item) {
    if (slot->item.menu) [slot->item.menu removeItem:slot->item];
    slot->item.submenu = nil;
    slot->item.target = nil;
    slot->item.action = nil;
  }
  if (slot->menu) {
    detachFromSupermenu(slot->menu);
    [slot->menu removeAllItems];
  }
  // Destroying the callback releases its captures; when release() runs inside
  // that callback, runPending holds the copy that is executing.
  auto released = std::move(slot->onClick);
  gSlots.erase(static_cast<long>(handle));
}

void *nativeMenu(double handle) { return (__bridge void *)menuFor(handle); }

}  // namespace gea::host::menu_platform

#endif
