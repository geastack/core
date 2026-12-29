// native-menu-contract.ts on a recording fake menu platform: the platform half
// of host/menu.h and MenuBar.setMenu, with clicks raised by click() instead of
// AppKit and drained by menu::runCallbacks() the way Application::frame does.
#include "host/menu.h"
#include "host/menu_bar.h"

#include <cassert>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gea::framework::graphics::generated { void ensureLinked() {} }
extern void __gea_top_level();

namespace {

struct Slot {
	bool menu = false;
	std::string label;
	std::string role;
	std::function<void()> onClick;
};

long gNext = 1;
std::map<long, Slot> gSlots;
std::vector<long> gPending;
double gMenuBarMenu = -2;

void log(const std::string &line)
{
	std::printf("%s\n", line.c_str());
	std::fflush(stdout);
}

std::string num(double value) { return std::to_string(static_cast<long>(value)); }

long insert(Slot slot)
{
	const long handle = gNext++;
	gSlots.emplace(handle, std::move(slot));
	return handle;
}

long find(const std::string &label)
{
	for (const auto &[handle, slot] : gSlots)
		if (!slot.menu && slot.label == label) return handle;
	return -1;
}

void runPending()
{
	std::vector<long> clicked;
	clicked.swap(gPending);
	for (long handle : clicked) {
		auto found = gSlots.find(handle);
		if (found == gSlots.end()) continue;
		auto onClick = found->second.onClick;
		if (onClick) onClick();
	}
}

void discardPending() { gPending.clear(); }

// What a click on the item does natively: a quit item terminates without the
// app; any other item is queued for the next frame.
void click(long handle)
{
	auto found = gSlots.find(handle);
	if (found == gSlots.end() || found->second.role == "quit") return;
	gPending.push_back(handle);
}

void frame(const char *step)
{
	log(std::string("-- ") + step);
	gea::host::menu::runCallbacks();
}

}  // namespace

namespace gea::host::menu_platform {

double create()
{
	Slot slot;
	slot.menu = true;
	const long handle = insert(std::move(slot));
	log("create " + num(handle));
	return handle;
}

double item(const std::string &label, const std::string &key, int modifiers, const std::string &role,
            std::function<void()> onClick)
{
	Slot slot;
	slot.label = label;
	slot.role = role;
	slot.onClick = std::move(onClick);
	const long handle = insert(std::move(slot));
	log("item " + num(handle) + " '" + label + "' key=" + key + " mods=" + std::to_string(modifiers) + " role=" + role);
	gea::host::menu::pendingCallbacks = runPending;
	gea::host::menu::discardCallbacks = discardPending;
	return handle;
}

double separator()
{
	const long handle = insert(Slot{});
	log("separator " + num(handle));
	return handle;
}

void append(double menu, double item) { log("append " + num(menu) + " " + num(item)); }
void clear(double menu) { log("clear " + num(menu)); }
void setLabel(double item, const std::string &label)
{
	gSlots[static_cast<long>(item)].label = label;
	log("setLabel " + num(item) + " '" + label + "'");
}
void setEnabled(double item, bool enabled) { log("setEnabled " + num(item) + " " + (enabled ? "true" : "false")); }
void setChecked(double item, bool checked) { log("setChecked " + num(item) + " " + (checked ? "true" : "false")); }
void setVisible(double item, bool visible) { log("setVisible " + num(item) + " " + (visible ? "true" : "false")); }
void setSymbol(double item, const std::string &symbol) { log("setSymbol " + num(item) + " " + symbol); }
void setSubmenu(double item, double menu) { log("setSubmenu " + num(item) + " " + num(menu)); }
void release(double handle)
{
	log("release " + num(handle));
	auto released = std::move(gSlots[static_cast<long>(handle)].onClick);
	gSlots.erase(static_cast<long>(handle));
}
void *nativeMenu(double) { return nullptr; }

}  // namespace gea::host::menu_platform

namespace gea::host::menu_bar_platform {
void setMenu(double menu)
{
	gMenuBarMenu = menu;
	log("menuBar.setMenu " + num(menu));
}
}  // namespace gea::host::menu_bar_platform

int main()
{
	__gea_top_level();
	const long record = find("Start Recording");
	const long open = find("Open");
	const long quit = find("Quit Casey");
	const long doomed = find("Self destruct");
	assert(record > 0 && open > 0 && quit > 0 && doomed > 0);
	assert(gMenuBarMenu > 0);

	frame("nothing clicked");
	click(record);
	frame("record clicked");
	click(record);
	frame("record clicked again");
	click(open);
	frame("open clicked");
	click(record);
	frame("record clicked after the handler swap");
	click(open);
	frame("open clicked again");
	click(record);
	frame("record clicked with no handler");
	click(quit);
	frame("quit clicked");
	click(doomed);
	click(doomed);
	frame("self destruct clicked twice");
	assert(gMenuBarMenu == -1);
	assert(gSlots.find(doomed) == gSlots.end());
	click(record);
	gea::host::menu::reset();
	frame("click discarded by unmount");
	log("ok");
}
