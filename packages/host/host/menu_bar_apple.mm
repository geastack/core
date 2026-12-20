// SPDX-License-Identifier: Apache-2.0
// macOS menu bar mode for the `MenuBar` host API (host/menu_bar.h): a status
// item with an SF Symbol, the app's window restyled as a borderless panel that
// drops down under it, accessory activation (no Dock icon), the right-click
// menu (the app's `Menu` from setMenu, else Quit), and a timer that
// keeps the app delegate's frames coming while the panel is hidden -- the
// window's display link stops with the window.
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_OSX

#import <AppKit/AppKit.h>

#include <cstdlib>

#include "host/menu.h"
#include "host/menu_bar.h"

static const CGFloat kPanelGap = 6;
static const NSTimeInterval kHiddenTick = 1.0 / 20.0;

// The app's right-click menu handle (host/menu.h), -1 for the built-in one.
// Kept as a handle and resolved per click, so setMenu() before install() just
// works and a destroyed menu falls back to Quit.
static double gCustomMenu = -1;

@interface GeaMenuBar : NSObject
@property(nonatomic, strong) NSStatusItem *item;
@property(nonatomic, weak) NSWindow *window;
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, strong) NSMenu *menu;
@property(nonatomic, strong) id keyMonitor;
@end

@implementation GeaMenuBar

- (NSWindow *)appWindow {
  id delegate = NSApp.delegate;
  if ([delegate respondsToSelector:@selector(window)]) {
    id window = [delegate performSelector:@selector(window)];
    if ([window isKindOfClass:[NSWindow class]]) return window;
  }
  for (NSWindow *window in NSApp.windows) {
    if (window.canBecomeMainWindow) return window;
  }
  return NSApp.windows.firstObject;
}

- (void)installWithSymbol:(NSString *)symbol {
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

  NSWindow *window = [self appWindow];
  self.window = window;
  if (window) {
    const NSSize size = window.contentView.bounds.size;
    window.styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView;
    window.titlebarAppearsTransparent = YES;
    window.titleVisibility = NSWindowTitleHidden;
    for (NSWindowButton button : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
      [window standardWindowButton:button].hidden = YES;
    }
    window.movable = NO;
    window.level = NSPopUpMenuWindowLevel;
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorTransient;
    [window setContentSize:size];
    [window orderOut:nil];
  }

  self.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
  [self setSymbol:symbol];
  self.item.button.target = self;
  self.item.button.action = @selector(clicked:);
  [self.item.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];

  NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"]
                       ?: [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"]
                       ?: NSProcessInfo.processInfo.processName;
  self.menu = [[NSMenu alloc] init];
  NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:[@"Quit " stringByAppendingString:name]
                                                action:@selector(terminate:)
                                         keyEquivalent:@"q"];
  quit.target = NSApp;
  [self.menu addItem:quit];

  // A menu bar app has no menu of its own in the main menu bar, so AppKit never
  // matches its menu's shortcuts (Cmd+D in `shortcut: "Cmd+D"`) while that menu
  // is closed. While the app is active, a key press with Command, Control or
  // Option goes to that menu first, as it would to a regular app's main menu.
  __weak GeaMenuBar *weakSelf = self;
  self.keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                          handler:^NSEvent *(NSEvent *event) {
    const NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    if (!(flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) return event;
    NSMenu *menu = [weakSelf secondaryMenu];
    if (menu && [menu performKeyEquivalent:event]) return nil;
    return event;
  }];

  // The panel stays open while you work in other apps or windows: only a click
  // on the icon (or hide()) closes it.

  self.timer = [NSTimer timerWithTimeInterval:kHiddenTick
                                       target:self
                                     selector:@selector(tickWhileHidden:)
                                     userInfo:nil
                                      repeats:YES];
  self.timer.tolerance = kHiddenTick / 4;
  [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];

  // A scripted replay (the macOS target's GEA_MACOS_REPLAY_PLAN) drives the
  // panel's window, so it opens the panel the way a click on the icon does.
  if (std::getenv("GEA_MACOS_REPLAY_PLAN")) dispatch_async(dispatch_get_main_queue(), ^{ [self show]; });
}

- (void)setSymbol:(NSString *)symbol {
  NSImage *image = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:nil];
  if (!image) image = [NSImage imageWithSystemSymbolName:@"circle" accessibilityDescription:nil];
  [image setTemplate:YES];
  self.item.button.image = image;
}

- (BOOL)shown {
  return self.window.isVisible;
}

// The menu a right-click or control-click shows: the app's from setMenu(),
// else the built-in Quit menu.
- (NSMenu *)secondaryMenu {
  NSMenu *custom = gCustomMenu >= 0 ? (__bridge NSMenu *)gea::host::menu_platform::nativeMenu(gCustomMenu) : nil;
  return custom ?: self.menu;
}

- (void)clicked:(id)sender {
  NSEvent *event = NSApp.currentEvent;
  const BOOL secondary = event.type == NSEventTypeRightMouseUp || (event.modifierFlags & NSEventModifierFlagControl);
  if (secondary) {
    self.item.menu = [self secondaryMenu];
    [self.item.button performClick:nil];
    self.item.menu = nil;
    return;
  }
  if (self.shown) [self hide];
  else [self show];
}

- (void)show {
  NSWindow *window = self.window;
  NSWindow *bar = self.item.button.window;
  if (!window || !bar) return;
  const NSRect anchor = bar.frame;
  const NSSize size = window.frame.size;
  const NSRect visible = (bar.screen ?: NSScreen.mainScreen).visibleFrame;
  CGFloat x = NSMidX(anchor) - size.width / 2;
  x = MAX(NSMinX(visible) + kPanelGap, MIN(x, NSMaxX(visible) - size.width - kPanelGap));
  const CGFloat y = NSMinY(anchor) - size.height - kPanelGap;
  [window setFrameOrigin:NSMakePoint(x, y)];
  [NSApp activateIgnoringOtherApps:YES];
  [window makeKeyAndOrderFront:nil];
  // Keys go to the app as soon as the panel opens, without a click first.
  NSView *content = window.contentView;
  if (window.firstResponder == window && content.acceptsFirstResponder) [window makeFirstResponder:content];
}

- (void)hide {
  [self.window orderOut:nil];
}

- (void)tickWhileHidden:(NSTimer *)timer {
  if (self.shown) return;
  id delegate = NSApp.delegate;
  // An open `<window>` element's own display link drives frames then.
  const SEL drives = @selector(geaAuxiliaryWindowDrivesFrames);
  if ([delegate respondsToSelector:drives] &&
      reinterpret_cast<BOOL (*)(id, SEL)>([delegate methodForSelector:drives])(delegate, drives))
    return;
  if ([delegate respondsToSelector:@selector(tick)]) [delegate performSelector:@selector(tick)];
}

@end

namespace gea::host::menu_bar_platform {
namespace {

GeaMenuBar *installed = nil;

NSString *nsString(const std::string &text) { return [NSString stringWithUTF8String:text.c_str()] ?: @""; }

}  // namespace

bool supported() { return true; }

bool install(const std::string &symbol) {
  if (installed) return true;
  installed = [[GeaMenuBar alloc] init];
  [installed installWithSymbol:nsString(symbol)];
  return true;
}

bool active() { return installed != nil; }

void setSymbol(const std::string &symbol) { [installed setSymbol:nsString(symbol)]; }

bool shown() { return installed ? installed.shown : true; }

void show() { [installed show]; }

void hide() { [installed hide]; }

void setMenu(double menu) { gCustomMenu = menu; }

namespace {
// The top-level menu-bar items setAppMenu added, by title.
NSMutableDictionary<NSString *, NSMenuItem *> *gAppMenus = nil;

void applyAppMenu(NSString *title, double handle, int attempts) {
  NSMenu *mainMenu = NSApp.mainMenu;
  if (!mainMenu) {
    // The host builds its menu bar as it finishes launching.
    if (attempts > 0)
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 10), dispatch_get_main_queue(), ^{ applyAppMenu(title, handle, attempts - 1); });
    return;
  }
  if (!gAppMenus) gAppMenus = [NSMutableDictionary dictionary];
  NSMenuItem *previous = gAppMenus[title];
  if (previous) {
    if ([mainMenu indexOfItem:previous] >= 0) [mainMenu removeItem:previous];
    if (NSApp.helpMenu == previous.submenu) NSApp.helpMenu = nil;
    previous.submenu = nil;
    [gAppMenus removeObjectForKey:title];
  }
  NSMenu *menu = handle >= 0 ? (__bridge NSMenu *)gea::host::menu_platform::nativeMenu(handle) : nil;
  if (!menu) return;
  menu.title = title;
  NSMenuItem *top = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
  top.submenu = menu;
  // A menu titled Help is the system Help menu: it goes last, after Window,
  // and AppKit adds its search field to it.
  if ([title isEqualToString:@"Help"]) {
    [mainMenu addItem:top];
    NSApp.helpMenu = menu;
    gAppMenus[title] = top;
    return;
  }
  // Every other app menu goes before the Window menu.
  NSInteger index = mainMenu.numberOfItems;
  for (NSInteger i = 0; i < mainMenu.numberOfItems; i++) {
    NSMenu *sub = [mainMenu itemAtIndex:i].submenu;
    if (sub && (sub == NSApp.windowsMenu || [sub.title isEqualToString:@"Window"])) {
      index = i;
      break;
    }
  }
  [mainMenu insertItem:top atIndex:index];
  gAppMenus[title] = top;
}
}  // namespace

void setAppMenu(const std::string &title, double menu) {
  NSString *t = nsString(title);
  if ([NSThread isMainThread]) applyAppMenu(t, menu, 50);
  else dispatch_async(dispatch_get_main_queue(), ^{ applyAppMenu(t, menu, 50); });
}

void showHelp(const std::string &anchor) {
  NSString *a = nsString(anchor);
  dispatch_async(dispatch_get_main_queue(), ^{
    // The book Info.plist's CFBundleHelpBookName names; macOS registers it
    // from the app bundle on launch.
    NSString *book = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleHelpBookName"];
    if (a.length > 0 && book.length > 0) [NSHelpManager.sharedHelpManager openHelpAnchor:a inBook:book];
    else [NSApp showHelp:nil];
  });
}

void *nativeSecondaryMenu() { return (__bridge void *)[installed secondaryMenu]; }

}  // namespace gea::host::menu_bar_platform

#endif
