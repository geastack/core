// SPDX-License-Identifier: Apache-2.0
#pragma once

#ifndef GEA_HOST_DECLARED
#define GEA_HOST_DECLARED 1
#include "gea/embedded.h"
#endif
#include "gea_runtime.h"
#include "host/form_controls.h"

#include <string>

namespace gea_ir {

// Evaluate the receiver once, even for an empty argument list. A checked rest
// parameter supplies a vector, while direct calls can pass individual tokens.
template <bool Add, typename ClassList>
auto domClassListMutation(ClassList list)
{
	return [list](const auto &...parts) {
		const auto apply = [&](const std::string &token) {
			if constexpr (Add) list.add(token);
			else list.remove(token);
		};
		const auto visit = [&](const auto &part) {
			if constexpr (requires { apply(part); }) apply(part);
			else for (const auto &token : part) apply(token);
		};
		(visit(parts), ...);
	};
}

// Replace a property listener without disturbing listeners registered through
// addEventListener. Register before copying the handler so removal holds the
// exact function identity assigned by the runtime.
template <typename Node, typename Value>
void domSetEventProperty(const Node &node, const char *type, const Value &value)
{
	auto &slot = gea::host::eventHandlerSlot(node.id(), type);
	if (slot) {
		slot();
		slot = nullptr;
	}
	const auto install = [&](const auto &handler) {
		const std::string name(type);
		gea::runtime::host::addDomEventListener(node, name, handler);
		slot = [node, name, handler]() {
			gea::runtime::host::removeDomEventListener(node, name, handler);
		};
	};
	if constexpr (requires { value.has_value(); }) {
		if (value.has_value()) install(*value);
	} else if constexpr (requires { value.functionObjectIdentity(); }) {
		install(value);
	}
}

} // namespace gea_ir
