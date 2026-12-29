// Real InputController through Tree APIs. No TouchRuntime/OS/SDL input or devices.
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/tree_internal.h"
#include "pixel.h"
#include <cassert>
#include <cstdio>
#include <string>
namespace gea::framework::app::generated {void drainMicrotasks(){}}
namespace gea::framework::graphics::generated {void ensureLinked(){}}
using namespace gea::embedded::ui;
using namespace gea::embedded::test;
static NodeHandle scroller(NodeHandle root){auto&d=Document::instance();auto s=d.createView(),content=d.createView();s.style().setProperty("width","120px");s.style().setProperty("height","120px");s.style().setProperty("flex-shrink","0");s.style().setProperty("overflow","auto");content.style().setProperty("height","800px");content.style().setProperty("width","120px");content.style().setProperty("flex-shrink","0");s.appendChild(content);root.appendChild(s);s.setAttribute("momentum","");return s;}
int main(int argc,char**argv){assert(argc==2);std::string mode=argv[1];auto&t=Tree::instance();auto&d=Document::instance();t.clear();auto root=d.createView();
 if (mode == "tail-x" || mode == "tail-y") {
  const bool horizontal = mode == "tail-x";
  auto list = scroller(root);
  auto child = list.firstChildHandle();
  child.style().setProperty(horizontal ? "width" : "height", "10000px");
  if (horizontal) child.style().setProperty("height", "120px");
  d.mount(root,320,240);
  const int id = list.id();
  auto offset = [&]() { return horizontal ? t.scrollLeft(id) : t.scrollTop(id); };
  int now = 1000;
  for (int direction : {1, -1}) for (int step : {8, 16, 33}) {
   now += 5000;
   if (horizontal) t.setScrollLeft(id, 5000);
   else t.setScrollTop(id, 5000);
   setNativeNowMs(now);
   t.pointerDown(60,60);
   for (int i = 1; i <= 3; ++i) {
    setNativeNowMs(now += 16);
    const int point = 60 - direction * 12 * i;
    t.pointerMove(horizontal ? point : 60, horizontal ? 60 : point);
   }
   t.pointerUp();
   int start = offset(), previous = start;
   bool stopped = false;
   for (int elapsed = step; elapsed <= 4500; elapsed += step) {
    t.tickInput(now + elapsed);
    int current = offset();
    assert(direction * (current - previous) >= 0);
    assert(!stopped || current == previous);
    if (current == previous) stopped = true;
    previous = current;
   }
   assert(stopped && direction * (previous - start) > 200);
   assert(previous > 0 && previous < 9800);
  }
  return 0;
 }
 if (mode == "handoff") {
  using namespace gea::framework::events;
  auto list = scroller(root);
  d.mount(root,320,240);
  const int id = list.id();
  t.pointerDown(60,90);
  assert(!t.pointerMove(60,86) && t.scrollTop(id)==0);
  assert(t.pointerMove(60,85) && t.scrollTop(id)==1);
  assert(t.pointerMove(60,79) && t.scrollTop(id)==7);
  assert(t.pointerMove(60,82) && t.scrollTop(id)==4);
  t.pointerUp();
  t.pointerDown(60,90);
  t.setScrollTop(id,0);
  assert(t.pointerMove(60,64) && t.scrollTop(id)==22);
  assert(t.pointerMove(60,59) && t.scrollTop(id)==27);
  t.pointerUp();
  t.pointerDown(60,60);
  assert(!t.pointerMove(60,63));
  assert(t.pointerMove(60,86) && t.scrollTop(id)==5);
  t.pointerUp();
  // The drawing surface receives both tiny and coalesced moves unchanged.
  auto surface = list.firstChildHandle();
  surface.setAttribute("touch-action","none");
  int samples = 0;
  const int ys[] = {89,86,64,59};
  t.setEventListener(surface.id(),"touchmove",[&](PointerEvent &event) {
    assert(samples < 4 && event.clientX == 60 && event.clientY == ys[samples]);
    ++samples;
  });
  dispatchTouch(TouchPhase::Down,true,60,90);
  for (int y : ys) dispatchTouch(TouchPhase::Move,true,60,y);
  dispatchTouch(TouchPhase::Up,false,60,59);
  assert(samples==4 && t.scrollTop(id)==5);
  t.clear();
  root = d.createView();
  auto rail = d.createView();
  rail.style().setProperty("overflow","auto");
  rail.style().width(120);
  rail.style().height(120);
  root.appendChild(rail);
  auto child = scroller(rail);
  child.style().width(480);
  d.mount(root,320,240);
  // A diagonal landing on a vertical list inside a pager stays undecided.
  t.pointerDown(60,90);
  assert(!t.pointerMove(53,85));
  assert(t.pointerMove(53,77));
  assert(t.scrollTop(child.id())==9 && t.node(rail.id()).layout.scroll_x==0);
  t.pointerUp();
  t.pointerDown(60,90);
  assert(t.pointerMove(34,90) && t.node(rail.id()).layout.scroll_x==22);
  assert(t.pointerMove(29,90) && t.node(rail.id()).layout.scroll_x==27);
  t.pointerUp();
  t.clear();
  puts("PASS scroll handoff and raw drawing coordinates");
  return 0;
 } else if(mode=="pressed"){
  auto old=d.createButton();old.style().width(120);old.style().height(40);old.style().backgroundColor(1234);root.appendChild(old);d.mount(root,320,240);const auto normal=t.node(old.id()).computedStyle().bg_color;t.pointerDown(20,20);const auto pressed=t.node(old.id()).computedStyle().bg_color;assert(pressed!=normal);const int id=old.id();old.remove();assert(!old.valid());auto replacement=d.createButton();assert(replacement.id()==id);replacement.style().width(120);replacement.style().height(40);replacement.style().backgroundColor(gea::framework::graphics::pixel::toRgb565(pressed));root.appendChild(replacement);d.refresh(root,320,240);assert(t.node(id).computedStyle().has_bg&&t.node(id).computedStyle().bg_color==pressed);t.pointerUp();assert(t.node(id).computedStyle().has_bg&&t.node(id).computedStyle().bg_color==pressed);t.pointerDown(20,20);assert(t.node(id).computedStyle().bg_color!=pressed);t.pointerUp();assert(t.node(id).computedStyle().bg_color==pressed);
 }else{
  assert(mode=="drag"||mode=="momentum"||mode=="adoption");auto old=scroller(root);d.mount(root,320,240);const int id=old.id();assert(t.node(id).layout.height==120&&t.node(id).layout.scroll_content_height>120);setNativeNowMs(1000);t.pointerDown(60,90);setNativeNowMs(1016);assert(t.pointerMove(60,66)==1);setNativeNowMs(1032);assert(t.pointerMove(60,42)==1);const int dragged=t.scrollTop(id);assert(dragged>0);
  if(mode=="momentum"){t.pointerUp();t.tickInput(1048);assert(t.scrollTop(id)>dragged);}
  old.remove();assert(!old.valid());auto replacement=scroller(root);assert(replacement.id()==id);d.refresh(root,320,240);t.setScrollTop(id,137);assert(t.scrollTop(id)==137);setNativeNowMs(1064);
  if(mode=="drag"){assert(t.pointerMove(60,18)==0);assert(t.scrollTop(id)==137);t.pointerUp();}
  if(mode=="adoption")t.pointerUp();
  t.tickInput(1080);t.tickInput(1096);assert(t.scrollTop(id)==137);
  // A fresh real gesture is admitted; the old-owner guard must not poison input.
  setNativeNowMs(1112);t.pointerDown(60,90);setNativeNowMs(1128);assert(t.pointerMove(60,66)==1);assert(t.scrollTop(id)>137);t.pointerUp();
  if (mode == "momentum") {
    // Polled input can deliver the lift one display frame after the last move.
    auto coast = [&](int start, int step, int releaseDelay, int cadence = 55, int moves = 2) {
      t.resetInput();
      t.setScrollTop(id, 100);
      setNativeNowMs(start);
      t.pointerDown(60, 110);
      for (int i = 1; i <= moves; ++i) {
        setNativeNowMs(start + i * cadence);
        t.pointerMove(60, 110 - step * i);
      }
      const int before = t.scrollTop(id);
      const int release = start + moves * cadence + releaseDelay;
      setNativeNowMs(release);
      t.pointerUp();
      t.tickInput(release + 32);
      return t.scrollTop(id) - before;
    };
    assert(coast(2000, 40, 55) > 0);
    assert(coast(2500, 40, 65, 65) > 0);
    assert(coast(3000, 40, 200) == 0);
    assert(coast(4000, 6, 55) == 0);
    assert(coast(5000, 24, 55, 16, 1) > 0);
    assert(coast(6000, 24, 140, 16, 1) == 0);
    assert(coast(7000, 5, 55, 16, 1) == 0);
  }
 }
 t.clear();puts("PASS real InputController destructive reuse; active behavior and fresh gesture proved");}
