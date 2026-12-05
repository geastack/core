// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstddef>
#include <cstdlib>
#include <type_traits>
namespace gea { template <typename... Arms> class TaggedUnion; template <typename T> class Optional; struct Undefined; }
namespace gea::framework::events {
struct NativeListenerOptions { bool capture=false; bool once=false; };
template <bool ReadOnce = true> NativeListenerOptions listenerOptions(bool capture) { return {capture,false}; }
template <bool ReadOnce = true> NativeListenerOptions listenerOptions(std::nullptr_t) { return {}; }
template <bool ReadOnce = true> NativeListenerOptions listenerOptions(const gea::Undefined &) { return {}; }
template <typename Boolean> bool listenerOptionBoolean(const Boolean &value) {
 if constexpr (std::is_same_v<Boolean,bool>) return value;
 else { static_assert(std::is_same_v<std::remove_cvref_t<decltype(*value)>,bool>); return value.has_value() && *value; }
}
// Generated option records can have no fields that this provider observes.
// The native own-field interface still identifies them as option objects.
template <bool ReadOnce = true, typename Record>
 requires (requires(const Record &value) { value->capture; } || requires(const Record &value) { value->once; } ||
           requires(const Record &value) { &std::remove_cvref_t<decltype(*value)>::gea_ownFieldPresent; })
NativeListenerOptions listenerOptions(const Record &value) {
 if (!value) return {};
 NativeListenerOptions options;
 if constexpr (requires { value->capture; }) options.capture = listenerOptionBoolean(value->capture);
 if constexpr (ReadOnce && requires { value->once; }) options.once = listenerOptionBoolean(value->once);
 return options;
}
template <bool ReadOnce = true, typename T>
NativeListenerOptions listenerOptions(const gea::Optional<T> &value);
template <bool ReadOnce = true, std::size_t Index = 0, typename... Arms>
NativeListenerOptions listenerOptions(const gea::TaggedUnion<Arms...> &value) {
 if (value.template is<Index>()) return listenerOptions<ReadOnce>(value.template get<Index>());
 if constexpr (Index+1<sizeof...(Arms)) return listenerOptions<ReadOnce, Index+1>(value);
 else std::abort();
}
template <bool ReadOnce, typename T>
NativeListenerOptions listenerOptions(const gea::Optional<T> &value) {
 return value.has_value() ? listenerOptions<ReadOnce>(*value) : NativeListenerOptions{};
}
}
