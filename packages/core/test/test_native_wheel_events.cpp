// `wheel` reaches node listeners along the tree path with its deltas, gesture
// phase and pointer position, and preventDefault is observable by the host
// (which uses it to keep the native scroll container from scrolling).
#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include <cassert>
#include <cmath>
#include <string>
#include <vector>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::framework::events;
int main() {
 auto &tree=Tree::instance();auto &doc=Document::instance();tree.clear();
 auto root=doc.createElement("main"),list=doc.createElement("div"),row=doc.createElement("div");
 tree.setParent(list.id(),root.id());tree.setParent(row.id(),list.id());tree.mount(root.id(),320,240);

 // No listener: the host's zero-overhead gate stays closed.
 assert(!tree.hasListenersForType("wheel"));
 PointerEvent probe{};probe.type=PointerEventType::Wheel;
 assert(std::string(probe.typeName())=="wheel");

 std::vector<int> order;double seenX=0,seenY=0;std::string phase,momentum;int clientX=-1;
 tree.setEventListener(row.id(),"wheel",[&](PointerEvent &ev){
  order.push_back(1);seenX=ev.deltaX;seenY=ev.deltaY;phase=ev.wheelPhase;momentum=ev.momentumPhase;clientX=ev.clientX;
  assert(ev.eventPhase==EventPhase::AtTarget);
  if(std::abs(ev.deltaX)>std::abs(ev.deltaY))ev.preventDefault();
 });
 tree.setEventListener(list.id(),"wheel",[&](PointerEvent &ev){
  order.push_back(2);assert(ev.eventPhase==EventPhase::Bubbling);assert(ev.target.id()==row.id());
 });
 assert(tree.hasListenersForType("wheel"));

 // Horizontal swipe: the row consumes it; the ancestor still sees it bubble.
 PointerEvent swipe{};swipe.type=PointerEventType::Wheel;swipe.targetId=row.id();
 swipe.deltaX=12.5;swipe.deltaY=-1;swipe.wheelPhase="began";swipe.x=swipe.clientX=40;swipe.y=swipe.clientY=20;
 assert(tree.dispatchEvent(swipe));
 assert((order==std::vector<int>{1,2}));
 assert(seenX==12.5&&seenY==-1&&phase=="began"&&momentum.empty()&&clientX==40);
 assert(swipe.defaultPrevented);

 // Vertical scroll (a momentum event): not prevented, so the host forwards it.
 order.clear();
 PointerEvent scroll{};scroll.type=PointerEventType::Wheel;scroll.targetId=row.id();
 scroll.deltaY=30;scroll.momentumPhase="changed";
 assert(tree.dispatchEvent(scroll));
 assert((order==std::vector<int>{1,2}));
 assert(seenY==30&&phase.empty()&&momentum=="changed");
 assert(!scroll.defaultPrevented);

 // A wheel listener is not a scroll listener, and vice versa.
 assert(!tree.hasListenersForType("scroll"));
 tree.clear();
 assert(!tree.hasListenersForType("wheel"));
 return 0;
}
