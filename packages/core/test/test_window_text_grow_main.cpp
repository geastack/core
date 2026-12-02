// A label that grows inside a `<window>` widens its auto-sized button, as on
// the web. A `<window>` is display:none to the tree around it, and setText
// stored text under it as hidden -- no layout dirt -- so the label kept the
// width its first, shorter text gave it. A play button reading "> PLAY 180:02"
// clipped "|| PAUSE 00:04 / 180:02" to "|| PAUSE 00:0" once playback started.
#include "ui/document.h"
#include "ui/node_model.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cassert>
#include <cstdio>
#include <utility>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
int main() {
 auto &tree=Tree::instance();auto &doc=Document::instance();tree.clear();
 auto root=doc.createElement("main"),win=doc.createElement("window"),row=doc.createElement("div"),
      button=doc.createElement("div"),head=doc.createElement("div"),label=doc.createElement("span"),next=doc.createElement("div"),nextLabel=doc.createElement("span");
 tree.setParent(win.id(),root.id());tree.setParent(head.id(),win.id());tree.setParent(row.id(),head.id());
 for(auto [k,v]:{std::pair{"display","flex"},{"flex-direction","column"},{"padding","20px"}})head.style().setProperty(k,v);tree.setParent(button.id(),row.id());
 tree.setParent(label.id(),button.id());tree.setParent(next.id(),row.id());tree.setParent(nextLabel.id(),next.id());
 win.style().width(600);win.style().height(300);
 for(auto [k,v]:{std::pair{"display","flex"},{"flex-direction","row"},{"gap","10px"}})row.style().setProperty(k,v);
 for(auto el:{button,next})for(auto [k,v]:{std::pair{"display","flex"},{"align-items","center"},{"height","36px"},{"padding","0px 14px"}})el.style().setProperty(k,v);
 label.style().setProperty("white-space","nowrap");nextLabel.style().setProperty("white-space","nowrap");
 root.style().set(Property::FontSize,16);root.style().set(Property::LineHeight,20);
 auto text=doc.createText("> PLAY 180:02"),nextText=doc.createText("TRASH");
 label.appendChild(text);nextLabel.appendChild(nextText);
 tree.mount(root.id(),320,240);
 tree.refresh(root.id(),320,240);
 tree.takeDetachedRootChanges();
 tree.computeLayout(win.id(),600,300);
 const int shortW=tree.node(label.id()).layout.width;
 assert(shortW>0&&tree.node(button.id()).layout.width==shortW+28);
 // A frame with no change, as the host's window loop runs every frame: the
 // main root's refresh records every box's size as the previous frame's.
 tree.takeDetachedRootChanges();
 tree.computeLayout(win.id(),600,300);
 tree.refresh(root.id(),320,240);

 // The macOS host's frame: the windows' changes first, then the main root.
 text.setText("|| PAUSE 00:04 / 180:02");
 const int changes=tree.takeDetachedRootChanges();
 const bool scoped=(changes&Tree::kDetachedLayout)&&tree.relayoutDetachedRoot(win.id());
 if((changes&Tree::kDetachedLayout)&&!scoped)tree.computeLayout(win.id(),600,300);
 tree.refresh(root.id(),320,240);
 const int longW=tree.node(label.id()).layout.width;
 std::printf("label %d -> %d, button %d, next x %d\n",shortW,longW,tree.node(button.id()).layout.width,tree.node(next.id()).layout.x);
 assert(changes&Tree::kDetachedLayout);
 assert(longW>shortW);
 assert(tree.node(button.id()).layout.width==longW+28);
 assert(tree.node(next.id()).layout.x==tree.node(button.id()).layout.x+longW+28+10);
 tree.clear();
 return 0;
}
