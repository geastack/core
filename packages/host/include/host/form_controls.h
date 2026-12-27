// Form-control members of the HTML element interfaces (HTMLInputElement,
// HTMLSelectElement, HTMLOutputElement) over the engine's one element handle.
//
// Standalone and std-only: host headers are included before the runtime's
// types, so the node type is a template parameter, instantiated where a
// geatsc-plugin-gea row names gea::embedded::ui::NodeHandle.
#pragma once

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gea::host {

/**
 * HTML's "rules for parsing floating-point number values", as valueAsNumber
 * reads a number input: the whole string must be a valid floating-point number
 * (optional '-', digits with an optional fraction, optional exponent; no '+',
 * no leading '.', no surrounding space), else NaN.
 */
inline double formNumber(const std::string& text) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  std::size_t i = 0;
  const std::size_t n = text.size();
  auto digit = [&](std::size_t at) { return at < n && text[at] >= '0' && text[at] <= '9'; };
  if (i < n && text[i] == '-') i++;
  if (!digit(i)) return nan;
  while (digit(i)) i++;
  if (i < n && text[i] == '.') {
    i++;
    if (!digit(i)) return nan;
    while (digit(i)) i++;
  }
  if (i < n && (text[i] == 'e' || text[i] == 'E')) {
    i++;
    if (i < n && (text[i] == '-' || text[i] == '+')) i++;
    if (!digit(i)) return nan;
    while (digit(i)) i++;
  }
  if (i != n) return nan;
  const double value = std::strtod(text.c_str(), nullptr);
  return std::isfinite(value) ? value : nan;
}

/**
 * The listener an element's `on<type>` handler property installed, as a
 * function that removes it. Assigning the property again removes the previous
 * listener first, so a handler property holds one listener, as in a browser.
 */
inline std::function<void()>& eventHandlerSlot(int node, const char* type) {
  static std::map<std::pair<int, std::string>, std::function<void()>> slots;
  return slots[{node, type}];
}

namespace form_detail {
template <typename Node>
bool isTag(const Node& node, const char* tag) {
  const char* name = node.tagName();
  if (name == nullptr) return false;
  std::size_t i = 0;
  for (; name[i] != '\0' && tag[i] != '\0'; i++) {
    if (std::tolower(static_cast<unsigned char>(name[i])) != tag[i]) return false;
  }
  return name[i] == '\0' && tag[i] == '\0';
}

template <typename Node>
std::string attribute(const Node& node, const char* name) {
  const char* value = node.getAttribute(name);
  return value == nullptr ? std::string() : std::string(value);
}

/** An option's value: its value attribute when present, else its text. */
template <typename Node>
std::string optionValue(const Node& option) {
  return option.hasAttribute("value") ? attribute(option, "value") : option.domTextContent();
}
}  // namespace form_detail

/**
 * An element's `value`, as the HTML element it is defines it:
 * an <output>'s is its text content, a <select>'s is the value of its selected
 * option (the last one marked `selected`, else the first), and every other
 * element's reflects its value attribute.
 */
template <typename Node>
std::string formValue(const Node& node) {
  if (form_detail::isTag(node, "output")) return node.domTextContent();
  if (form_detail::isTag(node, "select")) {
    const std::vector<Node> options = node.querySelectorAll("option");
    if (options.empty()) return std::string();
    const Node* chosen = &options.front();
    for (const Node& option : options) {
      if (option.hasAttribute("selected")) chosen = &option;
    }
    return form_detail::optionValue(*chosen);
  }
  return form_detail::attribute(node, "value");
}

/**
 * Sets `value`: an <output>'s text content; for a <select>, selects the first
 * option with that value and deselects the rest (none matching selects none);
 * otherwise the value attribute.
 */
template <typename Node>
void setFormValue(const Node& node, const std::string& value) {
  if (form_detail::isTag(node, "output")) {
    node.setDomTextContent(value.c_str());
    return;
  }
  if (form_detail::isTag(node, "select")) {
    bool found = false;
    for (const Node& option : node.querySelectorAll("option")) {
      if (!found && form_detail::optionValue(option) == value) {
        option.setAttribute("selected", "");
        found = true;
      } else {
        option.removeAttribute("selected");
      }
    }
    return;
  }
  node.setAttribute("value", value.c_str());
}

}  // namespace gea::host
