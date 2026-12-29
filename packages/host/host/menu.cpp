// SPDX-License-Identifier: Apache-2.0
// The `Menu` host API (host/menu.h). Menus themselves are the platform's
// (host/menu_apple.mm on macOS); these fallbacks make every other host a
// no-op that hands out dummy handles, keeps no callback and never fires.
#include "host/menu.h"

#include <utility>

namespace gea::host {

double MenuFacade::create() const { return menu_platform::create(); }
double MenuFacade::item(const std::string &label, const std::string &key, double modifiers, const std::string &role,
                        std::function<void()> onClick) const
{
  return menu_platform::item(label, key, static_cast<int>(modifiers), role, std::move(onClick));
}
double MenuFacade::separator() const { return menu_platform::separator(); }
void MenuFacade::append(double menu, double item) const { menu_platform::append(menu, item); }
void MenuFacade::clear(double menu) const { menu_platform::clear(menu); }
void MenuFacade::setLabel(double item, const std::string &label) const { menu_platform::setLabel(item, label); }
void MenuFacade::setEnabled(double item, bool enabled) const { menu_platform::setEnabled(item, enabled); }
void MenuFacade::setChecked(double item, bool checked) const { menu_platform::setChecked(item, checked); }
void MenuFacade::setVisible(double item, bool visible) const { menu_platform::setVisible(item, visible); }
void MenuFacade::setSymbol(double item, const std::string &symbol) const { menu_platform::setSymbol(item, symbol); }
void MenuFacade::setSubmenu(double item, double menu) const { menu_platform::setSubmenu(item, menu); }
void MenuFacade::release(double handle) const { menu_platform::release(handle); }

namespace menu_platform {

__attribute__((weak)) double create() { return 0; }
__attribute__((weak)) double item(const std::string &, const std::string &, int, const std::string &,
                                  std::function<void()>)
{
  return 0;
}
__attribute__((weak)) double separator() { return 0; }
__attribute__((weak)) void append(double, double) {}
__attribute__((weak)) void clear(double) {}
__attribute__((weak)) void setLabel(double, const std::string &) {}
__attribute__((weak)) void setEnabled(double, bool) {}
__attribute__((weak)) void setChecked(double, bool) {}
__attribute__((weak)) void setVisible(double, bool) {}
__attribute__((weak)) void setSymbol(double, const std::string &) {}
__attribute__((weak)) void setSubmenu(double, double) {}
__attribute__((weak)) void release(double) {}
__attribute__((weak)) void *nativeMenu(double) { return nullptr; }

}  // namespace menu_platform
}  // namespace gea::host
