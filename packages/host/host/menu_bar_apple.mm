// SPDX-License-Identifier: Apache-2.0
// macOS menu bar mode for the `MenuBar` host API (host/menu_bar.h): a status
// item with an SF Symbol, the app's window restyled as a borderless panel that
// drops down under it, accessory activation (no Dock icon), and a timer that
// keeps the app delegate's frames coming while the panel is hidden -- the
// window's display link stops with the window.
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_OSX

#import <AppKit/AppKit.h>

#include "host/menu_bar.h"

static const CGFloat kPanelGap = 6;
static const NSTimeInterval kHiddenTick = 1.0 / 20.0;

@interface GeaMenuBar : NSObject
@property(nonatomic, strong) NSStatusItem *item;
@property(nonatomic, weak) NSWindow *window;
@property(nonatomic, strong) NSTimer *timer;
@property(nonatomic, strong) NSMenu *menu;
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

  [NSNotificationCenter.defaultCenter addObserver:self
                                         selector:@selector(resigned:)
                                             name:NSApplicationDidResignActiveNotification
                                           object:nil];

  self.timer = [NSTimer timerWithTimeInterval:kHiddenTick
                                       target:self
                                     selector:@selector(tickWhileHidden:)
                                     userInfo:nil
                                      repeats:YES];
  self.timer.tolerance = kHiddenTick / 4;
  [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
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

- (void)clicked:(id)sender {
  NSEvent *event = NSApp.currentEvent;
  const BOOL secondary = event.type == NSEventTypeRightMouseUp || (event.modifierFlags & NSEventModifierFlagControl);
  if (secondary) {
    self.item.menu = self.menu;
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
}

- (void)hide {
  [self.window orderOut:nil];
}

- (void)resigned:(NSNotification *)notification {
  [self hide];
}

- (void)tickWhileHidden:(NSTimer *)timer {
  if (self.shown) return;
  id delegate = NSApp.delegate;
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

void setSymbol(const std::string &symbol) { [installed setSymbol:nsString(symbol)]; }

bool shown() { return installed ? installed.shown : true; }

void show() { [installed show]; }

void hide() { [installed hide]; }

}  // namespace gea::host::menu_bar_platform

#endif
