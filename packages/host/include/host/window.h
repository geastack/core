// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <display.h>
#include <event_listener_options.h>
#include <ui/document.h>
#include <ui/tree_events.h>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace gea {
template <typename Signature> struct CallableObject;
template <typename T> class Optional;
struct Undefined;
class Value;
namespace detail {
template <typename T> const void *payloadTypeTagFor();
}
}

namespace gea::host {

[[noreturn]] inline void throwRuntimeError(const char *kind, const std::string &message);

// A value token for the one engine-owned document. Its members dispatch
// through Document::instance(), and copies denote the same document.
struct DocumentFacade {
  explicit constexpr operator bool() const noexcept { return true; }
  constexpr bool operator==(const DocumentFacade &) const = default;
  constexpr bool valid() const noexcept { return true; }
  std::shared_ptr<void> propertyStorage(const std::shared_ptr<void> &initial = {}) const {
    return gea::embedded::ui::Document::instance().propertyStorage(initial);
  }
};

inline constexpr DocumentFacade documentValue{};

template <typename Node>
  requires std::is_same_v<Node, gea::embedded::ui::NodeHandle>
inline gea::embedded::ui::NativeComputedStyle getComputedStyle(
  Node node,
  std::string_view pseudo = {}
)
{
  if (static_cast<int>(node.nodeType) != 1)
    throwRuntimeError("TypeError", "getComputedStyle requires a live element");
  return gea::embedded::ui::getComputedStyle(node, pseudo);
}

// Templates, like the overload they forward to: a plain inline body would
// instantiate it -- and odr-use throwRuntimeError, which only the generated
// runtime defines -- in every host translation unit that includes this header.
template <typename Node>
  requires std::is_base_of_v<gea::embedded::ui::NodeHandle, Node>
inline auto getComputedStyle(const Node &node, std::nullptr_t)
{
  return gea::host::getComputedStyle(static_cast<const gea::embedded::ui::NodeHandle &>(node));
}

template <typename Node>
  requires std::is_base_of_v<gea::embedded::ui::NodeHandle, Node>
inline auto getComputedStyle(const Node &node, const gea::Undefined &)
{
  return gea::host::getComputedStyle(static_cast<const gea::embedded::ui::NodeHandle &>(node));
}

template <typename T>
auto getComputedStyle(gea::embedded::ui::NodeHandle node, const gea::Optional<T> &pseudo)
{
  return pseudo.has_value() ? gea::host::getComputedStyle(node, std::string_view(*pseudo)) : gea::host::getComputedStyle(node);
}

template <typename Node, typename Pseudo = std::string_view>
  requires std::is_same_v<Node, gea::embedded::ui::NodeHandle>
gea::embedded::ui::NativeComputedStyle getComputedStyle(
  const gea::Optional<Node> &node,
  Pseudo pseudo = {}
)
{
  if (!node.has_value()) throwRuntimeError("TypeError", "getComputedStyle requires a live element");
  return gea::host::getComputedStyle(*node, pseudo);
}

template <typename Node, typename Pseudo = std::string_view>
  requires (std::is_same_v<Node, std::nullptr_t> || std::is_same_v<Node, gea::Undefined>)
gea::embedded::ui::NativeComputedStyle getComputedStyle(const Node &, const Pseudo & = {})
{
  throwRuntimeError("TypeError", "getComputedStyle requires a live element");
}

inline gea::embedded::ui::NodeHandle documentCreateElementNS(const std::string &uri, const std::string &name)
{
  return gea::embedded::ui::Document::instance().createElementNS(uri, name);
}

inline gea::embedded::ui::NodeHandle documentCreateElementNS(std::nullptr_t, const std::string &name)
{
  return documentCreateElementNS(std::string{}, name);
}

template <typename T>
gea::embedded::ui::NodeHandle documentCreateElementNS(const gea::Optional<T> &uri, const std::string &name)
{
  return uri.has_value() ? documentCreateElementNS(*uri, name) : documentCreateElementNS(nullptr, name);
}

struct SelectionFacade {
  gea::embedded::ui::DocumentSelection state() const {
    return gea::embedded::ui::Document::instance().selection();
  }
  int rangeCount() const {
    return state().anchorNode.valid() ? 1 : 0;
  }
  void selectAllChildren(const gea::embedded::ui::NodeHandle &node) const {
    gea::embedded::ui::Document::instance().selectAllChildren(node);
  }
  void removeAllRanges() const {
    gea::embedded::ui::Document::instance().clearSelection();
  }
};

// One interface object for the engine's realm. Iframe nodes are created
// through Document, so this value has no construct entry.
struct HTMLIFrameElementInterface {};
inline constexpr HTMLIFrameElementInterface htmlIFrameElementInterface{};

struct HTMLInputElementInterface {};
inline constexpr HTMLInputElementInterface htmlInputElementInterface{};

struct HTMLTextAreaElementInterface {};
inline constexpr HTMLTextAreaElementInterface htmlTextAreaElementInterface{};

struct HTMLCanvasElementInterface {};
inline constexpr HTMLCanvasElementInterface htmlCanvasElementInterface{};

template <typename T>
bool isHtmlTag(const T &value, const char *expectedTag)
{
  using gea::embedded::ui::NodeHandle;
  using gea::embedded::ui::ViewElement;
  using gea::framework::events::EventTarget;
  auto matches = [expectedTag](const NodeHandle &nh) {
    if (!nh.valid()) return false;
    const char *tag = nh.tagName();
    return tag && std::strcmp(tag, expectedTag) == 0;
  };
  if constexpr (std::is_base_of_v<NodeHandle, T>) {
    return matches(value);
  } else if constexpr (std::is_same_v<T, EventTarget>) {
    return value.valid() && matches(NodeHandle(value.id()));
  } else if constexpr (std::is_same_v<T, gea::Value>) {
    if (value.payloadType() == gea::detail::payloadTypeTagFor<NodeHandle>() && value.payload())
      return matches(value.template as<NodeHandle>());
    if (value.payloadType() == gea::detail::payloadTypeTagFor<ViewElement>() && value.payload())
      return matches(value.template as<ViewElement>());
    if (value.payloadType() == gea::detail::payloadTypeTagFor<EventTarget>() && value.payload()) {
      const auto &et = value.template as<EventTarget>();
      return et.valid() && matches(NodeHandle(et.id()));
    }
    return false;
  } else {
    return false;
  }
}

template <typename T>
bool isHtmlInput(const T &value) { return isHtmlTag(value, "input"); }

template <typename T>
bool isHtmlTextArea(const T &value) { return isHtmlTag(value, "textarea"); }

template <typename T>
bool isHtmlCanvas(const T &value) { return isHtmlTag(value, "canvas"); }

template <typename T>
bool isHtmlIFrame(const T &value)
{
  using gea::embedded::ui::NodeHandle;
  using gea::embedded::ui::ViewElement;
  if constexpr (std::is_base_of_v<NodeHandle, T>) {
    return value.isHtmlIFrame();
  } else if constexpr (std::is_same_v<T, gea::Value>) {
    if (value.payloadType() == gea::detail::payloadTypeTagFor<NodeHandle>() && value.payload())
      return value.template as<NodeHandle>().isHtmlIFrame();
    if (value.payloadType() == gea::detail::payloadTypeTagFor<ViewElement>() && value.payload())
      return value.template as<ViewElement>().isHtmlIFrame();
    return false;
  } else {
    return false;
  }
}

struct WindowFacade {
  constexpr bool operator==(const WindowFacade &) const = default;
  const void* identity() const {
    static const char owner = 0;
    return &owner;
  }
  SelectionFacade getSelection() const { return {}; }
  template <typename Result, typename Argument>
  void addEventListener(const std::string &type,
                        const gea::CallableObject<Result(Argument)> &handler,
                        bool capture = false, bool once = false) const {
    if (gea::embedded::ui::windowEventListenersRetiring()) return;
    static_assert(std::is_constructible_v<std::decay_t<Argument>,
                  const gea::framework::events::PointerEvent &>,
                  "native window listener needs an installed event carrier");
    const auto held = handler;
    if (!gea::embedded::ui::addWindowEventListener(type.c_str(),
          handler.functionObjectIdentity().get(),
          gea::framework::events::explicitEventCallback([](auto& held, gea::framework::events::PointerEvent &event) {
            held.call(static_cast<std::decay_t<Argument>>(event));
          }, held), capture, once))
      throwRuntimeError("TypeError", "Native window could not register event listener: " + type);
  }
  template <typename Result>
  void addEventListener(const std::string &type,
                        const gea::CallableObject<Result()> &handler,
                        bool capture = false, bool once = false) const {
    if (gea::embedded::ui::windowEventListenersRetiring()) return;
    const auto held = handler;
    if (!gea::embedded::ui::addWindowEventListener(type.c_str(),
          handler.functionObjectIdentity().get(),
          gea::framework::events::explicitEventCallback([](auto& held, gea::framework::events::PointerEvent &) { held.call(); }, held),
          capture, once))
      throwRuntimeError("TypeError", "Native window could not register event listener: " + type);
  }
  template <typename Handler>
    requires (!requires(const Handler &handler) { handler.functionObjectIdentity(); })
  void addEventListener(const std::string &, const Handler &handler, bool = false, bool = false) const {
    using H = std::decay_t<Handler>;
    if constexpr (std::is_same_v<H, std::nullptr_t>) {
      return;
    } else if constexpr (requires { handler.tag(); }) {
      if (handler.tag() == H::Tag::Null || handler.tag() == H::Tag::Undefined) return;
    }
    throwRuntimeError("TypeError", "Native window listeners must be functions");
  }

  template <typename Handler>
  void removeEventListener(const std::string &type, const Handler &handler,
                           bool capture = false) const {
    if constexpr (requires { handler.functionObjectIdentity(); })
      gea::embedded::ui::removeWindowEventListener(type.c_str(), handler.functionObjectIdentity().get(), capture);
  }
  template <typename Handler, typename Options>
    requires (!std::is_same_v<std::decay_t<Options>,bool>)
  void addEventListener(const std::string &type, const Handler &handler, const Options &options) const {
    if constexpr (requires { handler.functionObjectIdentity(); }) {
      const auto parsed = gea::framework::events::listenerOptions(options);
      addEventListener(type, handler, parsed.capture, parsed.once);
    } else {
      addEventListener(type, handler);
    }
  }
  template <typename Handler, typename Options>
    requires (!std::is_same_v<std::decay_t<Options>,bool>)
  void removeEventListener(const std::string &type, const Handler &handler, const Options &options) const {
    if constexpr (requires { handler.functionObjectIdentity(); }) {
      const auto parsed = gea::framework::events::listenerOptions(options);
      removeEventListener(type, handler, parsed.capture);
    }
  }
  double innerWidth() const {
#if defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) && GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT
    return static_cast<double>(gea::platform::display::kWidth);
#else
    int w = gea::embedded::ui::Document::preferredMountWidth();
    return static_cast<double>(w > 0 ? w : gea::platform::display::kWidth);
#endif
  }

  double innerHeight() const {
#if defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) && GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT
    return static_cast<double>(gea::platform::display::kHeight);
#else
    int h = gea::embedded::ui::Document::preferredMountHeight();
    return static_cast<double>(h > 0 ? h : gea::platform::display::kHeight);
#endif
  }

  double scrollX() const { return gea::embedded::ui::Document::instance().viewportScrollX(); }
  double scrollY() const { return gea::embedded::ui::Document::instance().viewportScrollY(); }
  double devicePixelRatio() const { return gea::embedded::ui::devicePixelRatio(); }
  void scrollTo(double x, double y) const { gea::embedded::ui::Document::instance().scrollViewportTo(x, y); }
};

inline constexpr WindowFacade window{};

}  // namespace gea::host
