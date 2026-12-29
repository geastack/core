#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include "ui/virtual_keyboard.h"
#include <cassert>
#include <algorithm>
#include <cstdio>
#include <cstring>
namespace gea::framework::graphics::generated{void ensureLinked(){}}
namespace gea::framework::app::generated{void drainMicrotasks(){}}
using namespace gea::embedded::ui;using namespace gea::framework::events;
static void key(const char*label){auto&t=Tree::instance();VirtualKeyboard::instance().sync();int id=-1;for(int i=0;i<t.nodeCount();++i)if(t.node(i).text==label)id=i;assert(id>=0);PointerEvent event{};event.type=PointerEventType::Click;event.targetId=id;t.dispatchEvent(event);}
// Portrait, so the compact keyboard is laid out: its keys are labelled with
// text ("return", "delete"); the landscape layout draws icons on those keys.
static NodeHandle setup(const char*tag="input"){auto&t=Tree::instance();auto&d=Document::instance();t.clear();auto root=d.createView();auto input=d.createElement(tag);root.appendChild(input);d.mount(root,480,640);return input;}
static void checkKeyboard(int width, int height, int radius) {
 auto &t=Tree::instance();
 auto &d=Document::instance();
 t.clear();
 auto root=d.createView();
 auto input=d.createElement("input");
 root.appendChild(input);
 d.mount(root,width,height);
 input.focus();
 for (auto mode : {"", "123", "#+=", "ABC"}) {
  if (*mode) key(mode);
  VirtualKeyboard::instance().sync();
  t.computeLayout(root.id(),width,height);
  int count=0;
  for (int id=0;id<t.nodeCount();++id) {
   const int press=t.pressId(id);
   if (press<30000 || press>=30052 || t.node(id).computedStyle().display==kDisplayNone) continue;
   const auto &box=t.node(id).layout;
   assert(box.width>0 && box.height>0);
   const int x=box.x, y=box.y, right=x+box.width, bottom=y+box.height;
   const int dx=std::max(0,radius-std::min(x,width-right));
   const int dy=std::max(0,radius-std::min(y,height-bottom));
   if (dx*dx+dy*dy>radius*radius)
    std::fprintf(stderr,"key %d outside %dx%d r=%d at %d,%d to %d,%d\n",press,width,height,radius,x,y,right,bottom);
   assert(dx*dx+dy*dy<=radius*radius);
   assert(t.hitTest(x+box.width/2,y+box.height/2)==press);
   ++count;
  }
  assert(count==(*mode=='#'?27:*mode=='1'?30:31));
 }
 input.blur();
 std::printf("PASS keyboard geometry and hit tests %dx%d radius %d\n",width,height,radius);
}
int main(){auto&t=Tree::instance();
#if defined(GEA_EMBEDDED_DISPLAY_ROUND) && GEA_EMBEDDED_DISPLAY_ROUND
 checkKeyboard(466,466,233);
 checkKeyboard(360,360,180);
#elif defined(GEA_EMBEDDED_DISPLAY_CORNER_RADIUS)
 checkKeyboard(410,502,GEA_EMBEDDED_DISPLAY_CORNER_RADIUS);
 checkKeyboard(480,480,GEA_EMBEDDED_DISPLAY_CORNER_RADIUS);
#else
 checkKeyboard(410,502,0);
 checkKeyboard(320,480,0);
#endif
#if GEA_CSS_HEIGHT_PERCENT
 {
  auto &doc = Document::instance();
  t.clear();
  auto root = doc.createView();
  auto app = doc.createView();
  auto input = doc.createElement("input");
  root.appendChild(app);
  app.appendChild(input);
  doc.mount(root, 1024, 600);
  t.setStyle(app.id(), Property::HeightPercent, 100);
  input.focus();
  for (auto letter : {"h", "e", "l", "l", "o"}) key(letter);
  assert(std::strcmp(input.getAttribute("value"), "hello") == 0);
  assert(t.node(app.id()).computedStyle().height_percent == kUnset);
  // Wide keyboard Return is the icon in row 2, column 11.
  PointerEvent enter{};
  enter.type = PointerEventType::Click;
  enter.targetId = -1;
  for (int i = 0; i < t.nodeCount(); ++i)
   if (t.pressId(i) == 30023) enter.targetId = i;
  assert(enter.targetId >= 0);
  t.dispatchEvent(enter);
  VirtualKeyboard::instance().sync();
  assert(!VirtualKeyboard::instance().active());
  assert(t.node(app.id()).computedStyle().height_percent == 100);
  assert(t.node(app.id()).computedStyle().height == kUnset);
 }
#endif
 {auto input=setup();int edits=0,changes=0;t.setEventListener(input.id(),"input",[&](auto&){++edits;});t.setEventListener(input.id(),"change",[&](auto&e){assert(std::strcmp(e.typeName(),"change")==0&&!e.cancelable);++changes;});input.focus();key("q");assert(edits==1&&changes==0);assert(std::strcmp(input.getAttribute("value"),"q")==0);input.blur();fprintf(stderr,"actual virtual-keyboard edits=%d commits=%d\n",edits,changes);assert(changes==1);input.blur();assert(changes==1);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});input.focus();input.blur();assert(changes==0);input.focus();input.setAttribute("value","programmatic");input.blur();assert(changes==0);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});input.focus();key("q");assert(changes==0);key("return");assert(changes==1);key("return");input.blur();assert(changes==1);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});input.focus();key("q");key("delete");input.blur();assert(changes==0);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});input.focus();key("q");input.setDisabled(true);key("q");assert(std::strcmp(input.getAttribute("value"),"q")==0);input.blur();assert(changes==0);}
 {auto input=setup("textarea");int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});input.focus();key("q");key("return");assert(changes==0);input.blur();assert(changes==1);}
 {auto input=setup();int changes=0;input.focus();key("q");const int old=input.id();t.removeNode(old);auto replacement=Document::instance().createElement("input");assert(replacement.id()==old);t.setEventListener(replacement.id(),"change",[&](auto&){++changes;});t.setActiveInput(-1);assert(changes==0);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;t.clear();Document::instance().createElement("input");});input.focus();key("q");input.blur();assert(changes==1);}
 {auto input=setup();int changes=0;t.setEventListener(input.id(),"change",[&](auto&){++changes;});t.setEventListener(input.id(),"input",[&](auto&){input.setDisabled(true);input.blur();});input.focus();key("q");assert(changes==0);}
 t.clear();puts("PASS genuine virtual-keyboard input versus commits, unchanged/programmatic/reverted values, Return/textarea, disabled/stale/reentrant authority; CPU native text path only");}
