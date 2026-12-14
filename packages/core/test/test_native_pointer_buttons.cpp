// Actual TouchRuntime entry used by SDL queued events; authored CPU contacts.
#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include "touch.h"
#include "event.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::framework::events;
template<class E> int buttonOf(const E &e){if constexpr(requires{e.button;})return e.button;else return -404;}
template<class E> int buttonsOf(const E &e){if constexpr(requires{e.buttons;})return e.buttons;else return -404;}
int main(){
 auto &doc=Document::instance();auto &tree=Tree::instance();tree.clear();
 auto root=doc.createView(),button=doc.createButton();button.style().width(120);button.style().height(40);root.appendChild(button);doc.mount(root,320,240);
 std::vector<std::string> phases;int clicks=0;
 for(const char *name:{"pointerdown","pointermove","pointerup"})tree.setEventListener(button.id(),name,[&](PointerEvent &e){
  const std::string name=e.typeName();phases.push_back(name);
  if (phases.size() <= 3) assert(e.timeStamp == 100 + 15 * phases.size());
  const int expected=name=="pointermove"?-1:0;
  std::fprintf(stderr,"native phase=%s button=%d buttons=%d\n",name.c_str(),buttonOf(e),buttonsOf(e));
  assert(buttonOf(e)==expected);assert(buttonsOf(e)==(name=="pointerup"?0:1));
 });
 tree.setEventListener(button.id(),"click",[&](PointerEvent &e){++clicks;assert(buttonOf(e)==0&&buttonsOf(e)==0);});
 for(TouchPhase phase:{TouchPhase::Down,TouchPhase::Move,TouchPhase::Up}){Event event{};event.type=EventType::Touch;event.touchPhase=phase;event.data=100+15*static_cast<int>(phase);event.touching=phase!=TouchPhase::Up;event.x=phase==TouchPhase::Down?20:21;event.y=20;TouchRuntime::dispatchEvent(event);}
 assert((phases==std::vector<std::string>{"pointerdown","pointermove","pointerup"}));assert(clicks==1);
 auto gesture=[](int dy, bool reverse=false, int dx=0){
  auto send=[dx](TouchPhase phase,int y){
   Event e{};e.type=EventType::Touch;e.touchPhase=phase;e.touching=phase!=TouchPhase::Up;
   e.x=phase==TouchPhase::Down?20:20+dx;e.y=y;TouchRuntime::dispatchEvent(e);
  };
  send(TouchPhase::Down,30);
  send(TouchPhase::Move,30+dy);
  if(reverse)send(TouchPhase::Move,30);
  send(TouchPhase::Up,reverse?30:30+dy);
 };
 // A plain button still tolerates finger jitter beyond scroll slop.
 gesture(-14);
 assert(clicks==2);
 tree.clear();
 auto list=doc.createView(),row=doc.createButton();
 list.style().setProperty("display","block");
 list.style().setProperty("overflow-y","scroll");
 list.style().width(160);list.style().height(80);
 row.style().width(160);row.style().height(240);
 list.appendChild(row);doc.mount(list,160,80);
 tree.computeLayout(list.id(),160,80);
 int presses=0;
 tree.setEventListener(row.id(),"click",[&](PointerEvent &){++presses;});
 gesture(-4);
 assert(presses==1 && tree.scrollTop(list.id())==0);
 gesture(14); // outward at the top edge
 assert(presses==1 && tree.scrollTop(list.id())==0);
 gesture(-14);
 assert(tree.scrollTop(list.id())>0);
 assert(presses==1);
 gesture(14,true);
 assert(presses==1);
 gesture(0);
 assert(presses==2);
 tree.clear();
 auto strip=doc.createView(),tile=doc.createButton();
 strip.style().setProperty("display","block");
 strip.style().setProperty("overflow-x","scroll");
 strip.style().width(80);strip.style().height(80);
 tile.style().width(240);tile.style().height(80);
 strip.appendChild(tile);doc.mount(strip,80,80);
 tree.computeLayout(strip.id(),80,80);
 tree.setEventListener(tile.id(),"click",[&](PointerEvent &){++presses;});
 gesture(0,false,-11);
 assert(tree.scrollLeft(strip.id())>0 && presses==2);
 PointerEvent unknown{};assert(buttonOf(unknown)==-1&&buttonsOf(unknown)==0);
 tree.clear();std::puts("PASS actual TouchRuntime authored contact button/buttons; no SDL queue, HAL or physical input execution");
}
