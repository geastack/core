// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

namespace gea::host {

// Menu bar mode for desktop apps (TS `MenuBar`, core index.d.ts). install()
// turns the app into a menu bar extra: no Dock icon, an SF Symbol in the menu
// bar, and the app's window becomes a borderless panel that drops down under
// the icon on click and hides when the app loses focus (right-click shows the
// app's menu from setMenu(), or a built-in Quit menu). Frames keep running while the panel is hidden, so polling work
// (Bluetooth, sockets, timers) carries on. macOS only; elsewhere supported()
// is false and the calls do nothing.
struct MenuBarFacade {
  bool supported() const;
  // `symbol` is an SF Symbol name, e.g. "waveform".
  bool install(const std::string &symbol) const;
  // True once install() has made this a menu bar app. The host then keeps the
  // app running when its panel hides, though no window is left on screen.
  bool active() const;
  void setSymbol(const std::string &symbol) const;
  bool shown() const;
  void show() const;
  void hide() const;
  // The right-click / control-click menu: a `Menu` handle (host/menu.h), or
  // -1 for the built-in "Quit <App>" menu. May be called before install().
  void setMenu(double menu) const;
  // A top-level menu `title` in the app's own menu bar, before Window. Again
  // with the same title replaces it; -1 removes it.
  void setAppMenu(const std::string &title, double menu) const;
  // Opens the app's help book (macOS Help Viewer) at `anchor`, or at its
  // start page when the anchor is empty. A no-op without a help book.
  void showHelp(const std::string &anchor) const;
};

inline constexpr MenuBarFacade MenuBar{};

namespace menu_bar_platform {
// Platform hooks; host/menu_bar.cpp holds the no-op fallbacks.
bool supported();
bool install(const std::string &symbol);
bool active();
void setSymbol(const std::string &symbol);
bool shown();
void show();
void hide();
void setMenu(double menu);
void setAppMenu(const std::string &title, double menu);
void showHelp(const std::string &anchor);
// The NSMenu a right-click on the icon shows right now (nullptr off-Mac or
// before install). For the macOS replay harness, which opens it headlessly.
void *nativeSecondaryMenu();
}  // namespace menu_bar_platform

}  // namespace gea::host
