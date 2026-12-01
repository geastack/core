// A `<window>` element (node_model.h `isDetachedRoot`) is its own root: its
// parent's layout, paint and hit testing skip it, computeLayout(window, w, h)
// lays its subtree out at that size, the display its styles give it applies
// only to that pass, and `close` reaches listeners on it and its ancestors.
#include "ui/document.h"
#include "ui/node_model.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include <cassert>
#include <string>
#include <vector>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::framework::events;
int main() {
 auto &tree=Tree::instance();auto &doc=Document::instance();tree.clear();
 auto root=doc.createElement("main"),top=doc.createElement("div"),win=doc.createElement("window"),
      content=doc.createElement("div"),side=doc.createElement("div"),below=doc.createElement("div");
 tree.setParent(top.id(),root.id());tree.setParent(win.id(),root.id());tree.setParent(content.id(),win.id());tree.setParent(side.id(),win.id());
 tree.setParent(below.id(),root.id());
 top.style().height(100);below.style().height(40);content.style().width(120);content.style().height(50);side.style().width(80);side.style().height(20);
 // An authored display on the window is kept for the window's own pass.
 win.style().display(kDisplayFlex);
 assert(tree.isDetachedRoot(win.id())&&!tree.isDetachedRoot(content.id()));
 assert(tree.detachedRootOf(content.id())==win.id()&&tree.detachedRootOf(below.id())==-1);
 assert(tree.node(win.id()).computedStyle().display==kDisplayNone);

 tree.mount(root.id(),320,240);
 tree.computeLayout(root.id(),320,240);
 // The window takes no room in its parent: `below` follows `top` directly.
 assert(tree.node(below.id()).layout.y==100);
 // Nothing in the main tree hits the window's content.
 for(int y=0;y<240;y+=10)for(int x=0;x<320;x+=10){const int hit=tree.hitTest(x,y);assert(hit!=win.id()&&hit!=content.id());}

 // The window's own pass: its size, and its authored flex display (a row:
 // `side` sits beside `content`, not below it as in block flow).
 win.style().width(500);win.style().height(400);
 tree.computeLayout(win.id(),500,400);
 assert(tree.node(win.id()).layout.width==500&&tree.node(win.id()).layout.height==400);
 assert(tree.node(content.id()).layout.width==120&&tree.node(content.id()).layout.height==50);
 assert(tree.node(side.id()).layout.x==120&&tree.node(side.id()).layout.y==0);
 assert(tree.node(win.id()).computedStyle().display==kDisplayNone);
 // ...and the main tree is unchanged by it.
 tree.computeLayout(root.id(),320,240);
 assert(tree.node(below.id()).layout.y==100);
 // getBoundingClientRect inside the window answers the window's own boxes:
 // the window being `display: none` to the main tree does not blank them,
 // and measuring does not relayout them against the main viewport.
 tree.computeLayout(win.id(),500,400);
 {
  const auto rect=side.getBoundingClientRect();
  assert(rect.left()==120&&rect.top()==0&&rect.width()==80&&rect.height()==20);
  const auto again=content.getBoundingClientRect();
  assert(again.width()==120&&again.height()==50);
  assert(side.getBoundingClientRect().left()==120);
 }
 tree.computeLayout(root.id(),320,240);

 // A tag change out of / into `window` restores / hides it.
 tree.setTagName(win.id(),"div");
 assert(!tree.isDetachedRoot(win.id())&&tree.node(win.id()).computedStyle().display==kDisplayFlex);
 tree.setTagName(win.id(),"window");
 assert(tree.node(win.id()).computedStyle().display==kDisplayNone);

 // `close` (the user closed the window) bubbles from the window.
 PointerEvent probe{};probe.type=PointerEventType::Close;
 assert(std::string(probe.typeName())=="close");
 std::vector<int> order;
 tree.setEventListener(win.id(),"close",[&](PointerEvent &ev){order.push_back(1);assert(ev.eventPhase==EventPhase::AtTarget);});
 tree.setEventListener(root.id(),"close",[&](PointerEvent &ev){order.push_back(2);assert(ev.target.id()==win.id());});
 assert(tree.hasListenersForType("close"));
 PointerEvent close{};close.type=PointerEventType::Close;close.targetId=win.id();close.cancelable=false;
 tree.dispatchEvent(close);
 assert((order==std::vector<int>{1,2}));
 tree.clear();
 return 0;
}
