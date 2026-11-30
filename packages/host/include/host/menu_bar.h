// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

namespace gea::host {

// Menu bar mode for desktop apps (TS `MenuBar`, core index.d.ts). install()
// turns the app into a menu bar extra: no Dock icon, an SF Symbol in the menu
// bar, and the app's window becomes a borderless panel that drops down under
// the icon on click and hides when the app loses focus (right-click offers
// Quit). Frames keep running while the panel is hidden, so polling work
// (Bluetooth, sockets, timers) carries on. macOS only; elsewhere supported()
// is false and the calls do nothing.
struct MenuBarFacade {
  bool supported() const;
  // `symbol` is an SF Symbol name, e.g. "waveform".
  bool install(const std::string &symbol) const;
  void setSymbol(const std::string &symbol) const;
  bool shown() const;
  void show() const;
  void hide() const;
};

inline constexpr MenuBarFacade MenuBar{};

namespace menu_bar_platform {
// Platform hooks; host/menu_bar.cpp holds the no-op fallbacks.
bool supported();
bool install(const std::string &symbol);
void setSymbol(const std::string &symbol);
bool shown();
void show();
void hide();
}  // namespace menu_bar_platform

}  // namespace gea::host
