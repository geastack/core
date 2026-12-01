// Flex-grow shares the integer remainder across the line, one pixel at a time,
// the way a browser spreads the fraction — it never lands on the last item. 240
// `flex: 1` bars in a 1116px row with a 1px gap are 3 or 4px wide each and fill
// the row exactly; before, 239 were 3px and the last swallowed ~150px.
// Shrink spreads its remainder the same way.
#include "ui/document.h"
#include "ui/node_model.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cassert>
#include <cstdio>
#include <string>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
int main() {
 auto &tree=Tree::instance();auto &doc=Document::instance();tree.clear();
 auto root=doc.createElement("main"),row=doc.createElement("div");
 tree.setParent(row.id(),root.id());
 row.style().setProperty("display","flex");row.style().setProperty("flex-direction","row");row.style().setProperty("gap","1px");
 row.style().width(1116);row.style().height(44);
 constexpr int kBars=240;int bars[kBars];
 for(int i=0;i<kBars;i++){auto bar=doc.createElement("div");tree.setParent(bar.id(),row.id());
  bar.style().setProperty("flex","1");bar.style().setProperty("min-width","1px");bar.style().height(10);bars[i]=bar.id();}
 tree.mount(root.id(),1200,200);tree.computeLayout(root.id(),1200,200);
 int narrow=1<<30,wide=0;
 for(int i=0;i<kBars;i++){const int w=tree.node(bars[i]).layout.width;narrow=w<narrow?w:narrow;wide=w>wide?w:wide;}
 const auto &last=tree.node(bars[kBars-1]).layout;
 std::printf("bars %d..%d px, last ends at %d\n",narrow,wide,last.x+last.width);
 assert(wide-narrow<=1);
 assert(last.x+last.width==tree.node(row.id()).layout.x+1116);

 // Shrink: 7 items with a 100px basis in a 650px row lose 50px between them.
 tree.clear();
 auto root2=doc.createElement("main"),row2=doc.createElement("div");tree.setParent(row2.id(),root2.id());
 row2.style().setProperty("display","flex");row2.style().width(650);row2.style().height(20);
 int items[7];
 for(int i=0;i<7;i++){auto item=doc.createElement("div");tree.setParent(item.id(),row2.id());item.style().width(100);item.style().height(10);items[i]=item.id();}
 tree.mount(root2.id(),800,100);tree.computeLayout(root2.id(),800,100);
 narrow=1<<30;wide=0;int total=0;
 for(int i=0;i<7;i++){const int w=tree.node(items[i]).layout.width;total+=w;narrow=w<narrow?w:narrow;wide=w>wide?w:wide;}
 std::printf("shrunk %d..%d px, total %d\n",narrow,wide,total);
 assert(wide-narrow<=1&&total==650);
 tree.clear();
 return 0;
}
