// SPDX-License-Identifier: Apache-2.0
#include "document.h"
#include "css_atom.h"
#include "child_node_list.h"
#include "selector.h"
#include "tree_state.h"

#include "internal.h"

#include "display.h"
#include "display_underlay.h"
#include "tree_internal.h"
#include "tree_events.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

namespace gea::embedded::ui {

namespace {

bool g_direct_canvas_context_used = false;

std::string normalizeSelector(const char *raw)
{
	if (!raw) return std::string();
	std::string selector(raw);
	auto first = std::find_if_not(selector.begin(), selector.end(), [](unsigned char ch) { return std::isspace(ch); });
	auto last = std::find_if_not(selector.rbegin(), selector.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
	if (first >= last) return std::string();
	return std::string(first, last);
}

std::string lowerAscii(std::string value)
{
	for (char &ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
	return value;
}

NodeHandle findElementById(Tree &tree, const char *id)
{
	if (!id || id[0] == '\0') return NodeHandle();
	for (int nodeId = 0; nodeId < tree.nodeCount(); nodeId++) {
		if (std::strcmp(tree.getAttribute(nodeId, "id"), id) == 0) return NodeHandle(nodeId);
	}
	return NodeHandle();
}

}  // namespace

Document &Document::instance()
{
	static Document document;
	return document;
}

ViewElement Document::body() const
{
	Tree &tree = Tree::instance();
	if (tree.mountedRoot() >= 0) return ViewElement(tree.mountedRoot());
	// Detached nodes may already exist when a page first appends to body.
	// Use the same mounted root that document queries traverse.
	return ensureAppRoot();
}

NodeHandle Document::documentElement() const
{
	return NodeHandle(Tree::instance().mountedRoot());
}

int Document::viewportScrollX() const
{
	const auto &tree = Tree::instance();
	return tree.scrollLeft(tree.mountedRoot());
}

int Document::viewportScrollY() const
{
	const auto &tree = Tree::instance();
	return tree.scrollTop(tree.mountedRoot());
}

void Document::scrollViewportTo(double x, double y) const
{
	auto &tree = Tree::instance();
	const int root = tree.mountedRoot();
	if (root < 0) return;
	const auto offset = [](double value) {
		return std::isfinite(value) ? static_cast<int>(std::clamp(value, 0.0, static_cast<double>(std::numeric_limits<int>::max()))) : 0;
	};
	tree.setScrollLeft(root, offset(x));
	tree.setScrollTop(root, offset(y));
}

NodeHandle Document::head() const
{
	const NodeHandle root = documentElement();
	if (!root.valid() || std::strcmp(root.tagName(), "html") != 0) return {};
	for (NodeHandle child = root.firstChildHandle(); child.valid(); child = child.nextSiblingHandle()) {
		if (std::strcmp(child.tagName(), "head") == 0) return child;
	}
	return {};
}

ViewElement Document::createView() const
{
	return ViewElement::create();
}

ViewElement Document::createButton() const
{
	return ViewElement(Tree::instance().createButton());
}

TextElement Document::createText(const char *text) const
{
	return TextElement::create(text);
}

ImageElement Document::createImage() const
{
	return ImageElement::create();
}

CanvasElement Document::createCanvas() const
{
	return CanvasElement::create();
}

int Document::mountedCanvasNode() const
{
	auto &tree = Tree::instance();
	const int root = tree.mountedRoot();
	if (root < 0) return -1;
	return tree.node(root).type == NodeType::Canvas ? root : -1;
}

void Document::markDirectCanvasContextUsed()
{
	g_direct_canvas_context_used = true;
}

bool Document::directCanvasContextUsed()
{
	return g_direct_canvas_context_used;
}

CameraElement Document::createCamera() const
{
	return CameraElement::create();
}

LottieElement Document::createLottie() const
{
	return LottieElement::create();
}

NodeHandle Document::createAudio() const
{
	return NodeHandle(Tree::instance().createAudio());
}

NodeHandle Document::createDocumentFragment() const
{
	return NodeHandle(Tree::instance().createDocumentFragment());
}

NodeHandle Document::createComment(const char *text) const
{
	auto &tree = Tree::instance();
	const int id = tree.createComment();
	if (id >= 0) tree.setText(id, text ? text : "");
	return NodeHandle(id);
}

ViewElement Document::createVirtualList() const
{
	return ViewElement(Tree::instance().createVirtualList());
}

NodeHandle Document::activeElement() const {
 const auto native=queryNativeFocus();
 auto node=native.handled?native.node:NodeHandle(Tree::instance().activeInputId());
 return node.valid()&&node.isConnected()?node:NodeHandle();
}

DocumentSelection Document::selection() const
{
	if (!selection_.anchorNode.isConnected() || !selection_.focusNode.isConnected()) selection_ = {};
	return selection_;
}

void Document::selectAllChildren(const NodeHandle &node)
{
	if (!node.isConnected()) return;
	selection_ = {node, node, 0, node.childNodesHandle().length()};
}

void Document::clearSelection()
{
	selection_ = {};
}

NodeHandle Document::createElement(const char *tag) const
{
	std::string lowered = tag ? tag : "";
	std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char ch) { return std::tolower(ch); });
	if (lowered == "iframe") return createIFrame();
	NodeHandle node;
	if (lowered == "button") node = createButton();
	else if (lowered == "canvas") node = createCanvas();
	else if (lowered == "camera") node = createCamera();
	else if (lowered == "lottie") node = createLottie();
	else if (lowered == "audio") node = createAudio();
	else if (lowered == "img" || lowered == "image" || lowered == "video") node = createImage();
	else if (lowered == "virtual-list") node = createVirtualList();
	else node = createView();
	if (!lowered.empty()) node.setTagName(lowered.c_str());
	// Tables are laid out as grids: the table is the grid, its rows and row
	// groups make no box, and the grid layout places the cells
	// (placeTableCells in layout.cpp). Defaults, so an app's CSS still wins.
	if (node.valid()) {
		if (lowered == "table")
			Tree::instance().setDefaultStyle(node.id(), Property::Display, kDisplayGrid);
		else if (lowered == "tr" || lowered == "thead" || lowered == "tbody" || lowered == "tfoot")
			Tree::instance().setDefaultStyle(node.id(), Property::Display, kDisplayContents);
	}
	return node;
}

NodeHandle Document::createIFrame() const
{
	NodeHandle node = createView();
	if (!node.valid()) return node;
	ensureRareData(node.id()).htmlIFrameIdentity = true;
	node.setTagName("iframe");
	return node;
}

NodeHandle Document::createElementNS(const std::string &namespaceUri, const std::string &qualifiedName) const
{
	constexpr std::string_view html = "http://www.w3.org/1999/xhtml";
	constexpr std::string_view xml = "http://www.w3.org/XML/1998/namespace";
	constexpr std::string_view xmlns = "http://www.w3.org/2000/xmlns/";
	const auto colon = qualifiedName.find(':');
	const bool prefixed = colon != std::string::npos;
	const auto prefix = prefixed ? qualifiedName.substr(0, colon) : std::string{};
	const auto local = prefixed ? qualifiedName.substr(colon + 1) : qualifiedName;
	const auto alpha = [](unsigned char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
	const auto nameStart = [&](unsigned char ch) { return alpha(ch) || ch == '_' || ch >= 0x80; };
	const auto restrictedName = [&](unsigned char ch) {
		return nameStart(ch) || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
	};
	constexpr std::string_view forbidden("\0\t\n\f\r />", 8);
	const bool validPrefix = !prefixed || (!prefix.empty() && prefix.find_first_of(forbidden) == std::string::npos);
	const bool validLocal = !local.empty() &&
	    (alpha(local.front()) ? local.find_first_of(forbidden) == std::string::npos
	                         : (nameStart(local.front()) || local.front() == ':') &&
	                               std::all_of(local.begin(), local.end(), [&](unsigned char ch) { return restrictedName(ch) || ch == ':'; }));
	if (!validPrefix || !validLocal) throw std::invalid_argument("InvalidCharacterError: invalid qualified element name");
	if ((prefixed && namespaceUri.empty()) || (prefix == "xml" && namespaceUri != xml) ||
	    ((prefix == "xmlns" || qualifiedName == "xmlns") != (namespaceUri == xmlns)))
		throw std::invalid_argument("NamespaceError: invalid qualified element namespace");
	const auto uriAtom = internCssAtom(namespaceUri);
	const auto prefixAtom = internCssAtom(prefix);
	if ((!namespaceUri.empty() && uriAtom == kInvalidCssAtom) || (prefixed && prefixAtom == kInvalidCssAtom))
		throw std::length_error("Native namespace table exhausted");
	auto node = namespaceUri == html && std::none_of(local.begin(), local.end(), [](char ch) { return ch >= 'A' && ch <= 'Z'; })
	    ? createElement(local)
	    : NodeHandle(createView());
	if (!node.valid()) return node;
	auto &metadata = ensureRareData(node.id());
	metadata.hasExplicitNamespace = true;
	metadata.namespaceUri = uriAtom;
	metadata.namespacePrefix = prefixAtom;
	node.setTagName(local.c_str());
	return node;
}

namespace {
// The interned id a node's attribute store keeps (`NodeAttributeStore::set`).
CssAtomId nodeIdAtom(int node)
{
 const NodeRareData *rd=rareDataFor(node);
 return rd?rd->attributes.idAtom:kInvalidCssAtom;
}
}

NodeHandle Document::getElementById(const char *id) const
{
 if (!id || !*id) return {};
 auto &tree=Tree::instance();
 if(tree.mountedRoot()<0) return std::strcmp(id,"app")==0?ensureAppRoot("app"):NodeHandle();
 NodeHandle root(tree.mountedRoot());
 if(!root.valid())return {};
 const std::size_t length=std::strlen(id);
 if(length>=std::size_t(kNodeAttributeValueMax-1)){
  // Longer than the attribute store keeps, so its atom is of a truncated value: compare the text.
  if(std::strcmp(root.getAttribute("id"),id)==0)return root;
  for(auto node:root.querySelectorAll("*"))if(std::strcmp(node.getAttribute("id"),id)==0)return node;
  return {};
 }
 // Every id attribute is interned when it is set, so an id no atom names is on no node, and the walk compares
 // atoms: the first match in document order, without collecting every node or reading an attribute string.
 const CssAtomId atom=findCssAtom(id,length);
 if(atom==kInvalidCssAtom)return {};
 if(nodeIdAtom(root.id())==atom)return root;
 std::vector<int> pending;
 for(int c=tree.node(root.id()).last_child,left=tree.nodeCount();left>0&&NodeHandle(c).valid();--left,c=tree.node(c).prev_sibling)pending.push_back(c);
 for(int left=tree.nodeCount();left>0&&!pending.empty();--left){
  const int n=pending.back();pending.pop_back();
  if(!NodeHandle(n).valid())continue;
  if(nodeIdAtom(n)==atom)return NodeHandle(n);
  for(int c=tree.node(n).last_child,b=tree.nodeCount();b>0&&NodeHandle(c).valid();--b,c=tree.node(c).prev_sibling)pending.push_back(c);
 }
 return {};
}
NodeHandle Document::querySelector(const char *s) const
{
 auto q=selector::parse(s);q.requireValid();auto &tree=Tree::instance();
 const auto normalized=normalizeSelector(s);
 if(tree.mountedRoot()<0&&(normalized=="body"||normalized=="#app"))ensureAppRoot("app");
 const int root=tree.mountedRoot();
 const int n=root>=0&&NodeHandle(root).valid()?q.firstMatch(tree,root,true):-1;
 return n>=0?NodeHandle(n):NodeHandle();
}
std::vector<NodeHandle> Document::querySelectorAll(const char *s) const
{
 auto q=selector::parse(s);q.requireValid();auto &tree=Tree::instance();
 // Generated application bootstrap queries its single native root before
 // any node is mounted. Ordinary queries never manufacture nodes.
 const auto normalized=normalizeSelector(s);
 if(tree.mountedRoot()<0&&(normalized=="body"||normalized=="#app"))ensureAppRoot("app");
 NodeHandle root(tree.mountedRoot());std::vector<NodeHandle> out;if(!root.valid())return out;
 if(q.matches(tree,root.id(),root.id()))out.push_back(root);
 auto descendants=root.querySelectorAll(s);out.insert(out.end(),descendants.begin(),descendants.end());return out;
}

struct ElementTagCollection::Filter {
	explicit Filter(const std::string &name) : qualifiedName(name), htmlName(name)
	{
		for (char &ch : htmlName)
			if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
	}

	static bool isHtml(const NodeHandle &node)
	{
		const auto *uri = node.namespaceURI();
		return uri && *uri == "http://www.w3.org/1999/xhtml";
	}

	bool matches(const NodeHandle &node) const
	{
		if (node.nodeType != 1) return false;
		if (qualifiedName == "*") return true;
		const auto &name = isHtml(node) ? htmlName : qualifiedName;
		const auto *prefix = node.namespacePrefix();
		return prefix ? name == *prefix + ':' + node.tagName() : name == node.tagName();
	}

	template <typename Select>
	NodeHandle find(Select select) const
	{
		const NodeHandle root(Tree::instance().mountedRoot());
		for (auto node = root; node;) {
			if (matches(node) && select(node)) return node;
			if (auto child = node.firstChildHandle()) {
				node = child;
				continue;
			}
			NodeHandle next;
			while (node && node.identity() != root.identity()) {
				next = node.nextSiblingHandle();
				if (next) break;
				node = node.parentHandle();
			}
			node = next;
		}
		return {};
	}

	std::string qualifiedName;
	std::string htmlName;
};

ElementTagCollection::ElementTagCollection(const std::string &qualifiedName)
	: filter_(std::make_shared<Filter>(qualifiedName))
{
}

std::uint32_t ElementTagCollection::length() const
{
	std::uint32_t count = 0;
	if (filter_) filter_->find([&count](const NodeHandle &) { ++count; return false; });
	return count;
}

std::optional<NodeHandle> ElementTagCollection::indexed(std::uint32_t index) const
{
	if (!filter_) return std::nullopt;
	auto element = filter_->find([&index](const NodeHandle &) {
		if (index == 0) return true;
		--index;
		return false;
	});
	if (!element) return std::nullopt;
	return element;
}

NodeHandle ElementTagCollection::item(double index) const
{
	return indexed(collectionItemIndex(index)).value_or(NodeHandle{});
}

NodeHandle ElementTagCollection::namedItem(const std::string &name) const
{
	if (!filter_ || name.empty()) return {};
	return filter_->find([&name](const NodeHandle &node) {
		return name == node.getAttribute("id") || (Filter::isHtml(node) && name == node.getAttribute("name"));
	});
}

ElementTagCollection Document::getElementsByTagName(const std::string &qualifiedName) const
{
	return ElementTagCollection(qualifiedName);
}

namespace {
// Preferred mount size, set by platform targets via Application::init.
// ensureAppRoot reads this when creating the implicit #app root so
// fullscreen targets get the panel-sized root instead of kWidth × kHeight.
int g_preferred_mount_w = 0;
int g_preferred_mount_h = 0;

// Map a pointer/touch event type to a slot index, aliasing pointer* onto its
// touch* sibling (the web binds onPointerDown/Move/Up; the device synthesizes
// touch*). Mirrors eventTypeIndex's pointer/touch grouping in tree_events.cpp.
int pointerTypeIndex(const char *type)
{
	if (!type) return -1;
	if (std::strcmp(type, "click") == 0) return 0;
	if (std::strcmp(type, "touchstart") == 0 || std::strcmp(type, "pointerdown") == 0) return 1;
	if (std::strcmp(type, "touchmove") == 0 || std::strcmp(type, "pointermove") == 0) return 2;
	if (std::strcmp(type, "touchend") == 0 || std::strcmp(type, "pointerup") == 0) return 3;
 if (std::strcmp(type, "pointercancel") == 0 || std::strcmp(type, "touchcancel") == 0) return 4;
	return -1;
}
}  // namespace

bool dispatchDocumentPointer(gea::framework::events::PointerEvent &event)
{
	const int wantIdx = pointerTypeIndex(event.typeName());
	if (wantIdx < 0) return false;
	toCssPixels(event);
 bool fired = dispatchWindowEvent(event, true);
 if (!event.propagationStopped) fired = dispatchDocumentEvent(event, true) || fired;
 if (!event.propagationStopped) fired = dispatchDocumentEvent(event, false) || fired;
 if (!event.propagationStopped && event.bubbles) fired = dispatchWindowEvent(event, false) || fired;
	return fired;
}


void Document::setPreferredMountSize(int width, int height)
{
	g_preferred_mount_w = width;
	g_preferred_mount_h = height;
}

int Document::preferredMountWidth()  { return g_preferred_mount_w; }
int Document::preferredMountHeight() { return g_preferred_mount_h; }

ViewElement Document::ensureAppRoot(const char *id) const
{
	const char *rootId = (id && id[0] != '\0') ? id : "app";
#if GEA_UI_NODE_ATTRIBUTES
	NodeHandle existing = findElementById(Tree::instance(), rootId);
#else
	// With no authored attributes or ID selectors, the framework's implicit
	// #app is just the mounted root. Its built-in identity needs no per-node
	// attribute owner. Authored DOM lookups retain the ordinary path above.
	if (std::strcmp(rootId, "app") != 0) std::abort();
	NodeHandle existing(Tree::instance().mountedRoot());
#endif
	ViewElement root = existing ? ViewElement(existing.id()) : createView();
	Tree &tree = Tree::instance();
	const int rootW = g_preferred_mount_w  > 0 ? g_preferred_mount_w
	                : tree.mountedWidth()  > 0 ? tree.mountedWidth()
	                : gea::platform::display::kWidth;
	const int rootH = g_preferred_mount_h  > 0 ? g_preferred_mount_h
	                : tree.mountedHeight() > 0 ? tree.mountedHeight()
	                : gea::platform::display::kHeight;
	if (!existing) {
#if GEA_UI_NODE_ATTRIBUTES
		root.setAttribute("id", rootId);
#endif
		root.style().width(rootW);
		root.style().height(rootH);
	}
	if (tree.mountedRoot() < 0) mount(root, rootW, rootH);
	return root;
}

std::shared_ptr<void> Document::propertyStorage(const std::shared_ptr<void> &initial) const
{
	std::lock_guard lock(propertyStorageMutex_);
	if (!propertyStorage_) propertyStorage_ = initial;
	return propertyStorage_;
}

void Document::clear() const
{
	selection_ = {};
	std::shared_ptr<void> retiredProperties;
	{
		std::lock_guard lock(propertyStorageMutex_);
		retiredProperties.swap(propertyStorage_);
	}
	retiredProperties.reset();
	g_direct_canvas_context_used = false;
	Tree::instance().clear();
}

void Document::mount(NodeHandle root, int width, int height) const
{
	// Override caller-supplied dimensions with the platform's preferred
	// mount size if it set one. The JSX → C++ bundler emits hardcoded
	// `kWidth, kHeight` here, which is the right thing for fixed-size
	// embedded panels but wrong for fullscreen platforms (geaos passes
	// /dev/fb0's dimensions). Targets that don't call
	// Document::setPreferredMountSize keep the existing behavior.
	if (g_preferred_mount_w > 0) {
		width = g_preferred_mount_w;
		// Also override the root's inline width so app CSS (`width: 100vw`)
		// has a parent the right size.
		root.style().width(width);
	}
	if (g_preferred_mount_h > 0) {
		height = g_preferred_mount_h;
		root.style().height(height);
	}
	Tree::instance().mount(root.id(), width, height);
}

void Document::refresh(NodeHandle root, int width, int height) const
{
	Tree::instance().refresh(root.id(), width, height);
}

void Document::refreshMountedIfDirty() const
{
	if (directCanvasContextUsed()) return;
	// Post-fling image repaint: the first quiet frame after scroll-held image
	// blits marks the tree dirty so this very refresh repaints the covers.
	rootScrollImageHoldTick();
	auto &tree = Tree::instance();
	const int root = tree.mountedRoot();
	if (root < 0) return;
	if (!tree.refreshRequired()) return;
	tree.refresh(root, tree.mountedWidth(), tree.mountedHeight());
}

void Document::frame(int timestampMs) const
{
	Tree::instance().frame(timestampMs);
}

void Document::addEventListener(const char *type, gea::framework::events::EventListener listener) const
{
 setDocumentEventListener(type, std::move(listener));
}

}  // namespace gea::embedded::ui

namespace
{
	gea::framework::display::Underlay::Paint underlayPaint = nullptr;
	gea::framework::display::Underlay::Describe underlayDescribe = nullptr;
	void *underlayUser = nullptr;
	int underlayX0 = 0, underlayY0 = 0, underlayX1 = -1, underlayY1 = -1;
	bool underlayOpaque = false;
}  // namespace

bool gea::framework::display::Underlay::composited()
{
	return !gea::embedded::ui::Document::directCanvasContextUsed() && gea::embedded::ui::Tree::instance().mountedRoot() >= 0;
}

void gea::framework::display::Underlay::set(Paint paint, void *user, int x0, int y0, int x1, int y1, Describe describe)
{
	underlayPaint = paint;
	underlayDescribe = describe;
	underlayUser = user;
	underlayX0 = x0;
	underlayY0 = y0;
	underlayX1 = x1;
	underlayY1 = y1;
	underlayOpaque = false;
}

void gea::framework::display::Underlay::setOpaque(bool opaque)
{
	underlayOpaque = opaque;
}

bool gea::framework::display::Underlay::covers(int x0, int y0, int x1, int y1)
{
	return underlayPaint && underlayOpaque && x0 >= underlayX0 && y0 >= underlayY0 && x1 <= underlayX1 && y1 <= underlayY1;
}

void gea::framework::display::Underlay::clear()
{
	underlayPaint = nullptr;
	underlayDescribe = nullptr;
	underlayUser = nullptr;
	underlayOpaque = false;
}

bool gea::framework::display::Underlay::describe(Sink &sink)
{
	if (!underlayPaint || !underlayDescribe) return false;
	sink.area(underlayX0, underlayY0, underlayX1, underlayY1);
	underlayDescribe(sink, underlayUser);
	return true;
}

bool gea::framework::display::Underlay::active()
{
	return underlayPaint != nullptr;
}

void gea::framework::display::Underlay::paint(int x0, int y0, int x1, int y1)
{
	if (!underlayPaint) return;
	x0 = std::max(x0, underlayX0);
	y0 = std::max(y0, underlayY0);
	x1 = std::min(x1, underlayX1);
	y1 = std::min(y1, underlayY1);
	if (x0 > x1 || y0 > y1) return;
	underlayPaint(x0, y0, x1, y1, underlayUser);
	// The painter writes pixels directly, so the canvas has no record of them.
	// A display that stages the replay in a strip copies back only the canvas's
	// dirty box, which left the frame black under everything but the HUD text.
	if (auto *canvas = gea::platform::display::Display::canvas()) {
		int cx0 = 0, cy0 = 0, cx1 = -1, cy1 = -1;
		canvas->currentClip(&cx0, &cy0, &cx1, &cy1);
		x0 = std::max(x0, cx0);
		y0 = std::max(y0, cy0);
		x1 = std::min(x1, cx1);
		y1 = std::min(y1, cy1);
		if (x0 <= x1 && y0 <= y1) canvas->markDirty(x0, y0, x1, y1);
	}
}
