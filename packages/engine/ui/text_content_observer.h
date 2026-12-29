// SPDX-License-Identifier: Apache-2.0
// Optional platform observation of element.textContent assignments. Runs on
// the DOM owner after the new children have been installed, including during
// synchronous work between frames. The callback must not mutate the tree.
#pragma once

namespace gea::embedded::ui {

class NodeHandle;
using TextContentObserver = void (*)(const NodeHandle &);
// Called only on the DOM owner. Restore the previous observer when finished.
TextContentObserver setTextContentObserver(TextContentObserver observer);

}  // namespace gea::embedded::ui
