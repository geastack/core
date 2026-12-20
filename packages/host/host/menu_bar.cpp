// SPDX-License-Identifier: Apache-2.0
// The `MenuBar` host API (host/menu_bar.h). The menu bar itself is the
// platform's (host/menu_bar_apple.mm on macOS); these fallbacks make every
// other host a no-op.
#include "host/menu_bar.h"

namespace gea::host {

bool MenuBarFacade::supported() const { return menu_bar_platform::supported(); }
bool MenuBarFacade::install(const std::string &symbol) const { return menu_bar_platform::install(symbol); }
bool MenuBarFacade::active() const { return menu_bar_platform::active(); }
void MenuBarFacade::setSymbol(const std::string &symbol) const { menu_bar_platform::setSymbol(symbol); }
bool MenuBarFacade::shown() const { return menu_bar_platform::shown(); }
void MenuBarFacade::show() const { menu_bar_platform::show(); }
void MenuBarFacade::hide() const { menu_bar_platform::hide(); }
void MenuBarFacade::setMenu(double menu) const { menu_bar_platform::setMenu(menu); }
void MenuBarFacade::setAppMenu(const std::string &title, double menu) const { menu_bar_platform::setAppMenu(title, menu); }
void MenuBarFacade::showHelp(const std::string &anchor) const { menu_bar_platform::showHelp(anchor); }

namespace menu_bar_platform {

__attribute__((weak)) bool supported() { return false; }
__attribute__((weak)) bool install(const std::string &) { return false; }
__attribute__((weak)) bool active() { return false; }
__attribute__((weak)) void setSymbol(const std::string &) {}
__attribute__((weak)) bool shown() { return true; }
__attribute__((weak)) void show() {}
__attribute__((weak)) void hide() {}
__attribute__((weak)) void setMenu(double) {}
__attribute__((weak)) void setAppMenu(const std::string &, double) {}
__attribute__((weak)) void showHelp(const std::string &) {}
__attribute__((weak)) void *nativeSecondaryMenu() { return nullptr; }

}  // namespace menu_bar_platform
}  // namespace gea::host
