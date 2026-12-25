/*
	test_guest_screen.cpp — Menus, windows, controls and text read from guest memory.
*/
#include "guest/guest_mem.h"
#include "guest/guest_screen.h"
#include <cstring>
#include <doctest/doctest.h>
#include <string>

extern uint8_t g_ram[];

namespace
{
constexpr uint32_t kRamSize = 4096;

void put8(uint32_t a, int v)
{
	g_ram[a] = static_cast<uint8_t>(v);
}
void put16(uint32_t a, int v)
{
	put8(a, v >> 8);
	put8(a + 1, v);
}
void put32(uint32_t a, uint32_t v)
{
	put16(a, static_cast<int>(v >> 16));
	put16(a + 2, static_cast<int>(v & 0xFFFF));
}
void putStr(uint32_t a, const std::string &s)
{
	put8(a, static_cast<int>(s.size()));
	std::memcpy(g_ram + a + 1, s.data(), s.size());
}
void putRect(uint32_t a, int top, int left, int bottom, int right)
{
	put16(a, top);
	put16(a + 2, left);
	put16(a + 4, bottom);
	put16(a + 6, right);
}

/* A Mac Plus */
void clearRam()
{
	std::memset(g_ram, 0, kRamSize);
	put16(0x028E, 0x7FFF); /* ROM85 */
	put16(0x0BAA, 20);	   /* MBarHeight */
}
} // namespace

TEST_CASE("guest_screen: menus")
{
	clearRam();
	/* A handle at $400 to a menu bar with one menu, whose handle is at $404 */
	put32(0x400, 0x500);
	put16(0x500, 6);
	put16(0x502, 80);
	put32(0x506, 0x404);
	put16(0x50A, 37);
	put32(0x404, 0x600);
	put16(0x600, 129);
	put32(0x60A, 0xFFFFFFFB); /* item 2 disabled */
	putStr(0x60E, "File");
	uint32_t p = 0x613;
	auto item = [&](const std::string &text, int icon, int cmd, int mark)
	{
		putStr(p, text);
		p += 1 + static_cast<uint32_t>(text.size());
		put8(p, icon);
		put8(p + 1, cmd);
		put8(p + 2, mark);
		p += 4;
	};
	item("Open\xC9", 0, 'O', 0);
	item("Close", 0, 0, 0);
	item("-", 0, 0, 0);
	item("Open by Name", 0, 0, 0x12);

	guest::Process process;
	process.menuList = 0x400;
	const auto menus = guest::readMenus(process);
	REQUIRE(menus.size() == 1);
	const auto &menu = menus[0];
	CHECK(menu.title == "File");
	CHECK(menu.left == 37);
	CHECK(menu.right == 80);
	REQUIRE(menu.items.size() == 4);
	CHECK(menu.items[0].text == "Open…");
	CHECK(menu.items[0].cmdKey == 'O');
	CHECK(menu.items[0].enabled);
	CHECK(!menu.items[1].enabled);
	CHECK(menu.items[2].divider);
	CHECK(menu.items[3].checked);

	CHECK(guest::findMenu(menus, "file") == &menu);
	CHECK(guest::findMenu(menus, "Edit") == nullptr);
	/* The first that starts with the text, unless one is the same */
	CHECK(guest::findItem(menu, "open") == &menu.items[0]);
	CHECK(guest::findItem(menu, "open by name") == &menu.items[3]);
	CHECK(guest::itemPoint(menu, menu.items[3]).v == 20 + 3 * 16 + 8);
}

TEST_CASE("guest_screen: windows and controls")
{
	clearRam();
	const uint32_t w1 = 0x600, w2 = 0x700, hidden = 0x800;
	auto window = [](uint32_t w, uint32_t next, bool visible)
	{
		put16(w + 108, 8);
		put8(w + 110, visible);
		put32(w + 144, next);
	};
	window(hidden, w1, false);
	window(w1, w2, true);
	window(w2, 0, true);

	/* w1: content at (10,60), frame around it, title, one control */
	put16(w1 + 8, -60);
	put16(w1 + 10, -10);
	put8(w1 + 111, 1);
	put8(w1 + 112, 1);
	put32(w1 + 114, 0x400);
	put32(0x400, 0x900);
	putRect(0x902, 41, 9, 161, 111);
	put32(w1 + 118, 0x404);
	put32(0x404, 0x910);
	putRect(0x912, 60, 10, 160, 110);
	put32(w1 + 134, 0x408);
	put32(0x408, 0x920);
	putStr(0x920, "Untitled");
	put32(w1 + 140, 0x40C);
	put32(0x40C, 0x940);
	putRect(0x948, 10, 20, 30, 80);
	put8(0x940 + 16, 255);
	put8(0x940 + 17, 255); /* inactive */
	putStr(0x940 + 40, "Go");

	/* w2 has no title bar */
	put32(w2 + 114, 0x410);
	put32(0x410, 0x9A0);
	putRect(0x9A2, 0, 0, 50, 50);
	put32(w2 + 118, 0x410);

	guest::Process process;
	process.windowList = hidden;
	const auto windows = guest::readWindows(process);
	REQUIRE(windows.size() == 2);
	CHECK(windows[0].title == "Untitled");
	CHECK(windows[0].active);
	CHECK(windows[0].closeBox);
	CHECK(!windows[0].zoomBox);
	CHECK(windows[0].closePoint().h == 23);
	REQUIRE(windows[0].controls.size() == 1);
	CHECK(windows[0].controls[0].title == "Go");
	CHECK(!windows[0].controls[0].enabled);
	CHECK(windows[0].controls[0].rect.left == 30);
	CHECK(windows[0].controls[0].rect.top == 70);
	CHECK(!windows[1].titleBar);
}

TEST_CASE("guest_screen: the front application")
{
	clearRam();
	guest::ScreenTracker tracker;
	constexpr uint16_t kGetNextEvent = 0xA970;
	const uint32_t sp = 0xF00, eventA = 0xE00, eventB = 0xE20;
	auto run = [&](uint32_t zone, const char *name, uint32_t event)
	{
		put32(0x02AA, zone);
		putStr(0x0910, name);
		put32(sp, event);
		tracker.onTrap(kGetNextEvent, 0, 0, sp);
	};

	/* Traps at start-up, before any application */
	tracker.onTrap(kGetNextEvent, 0, 0, sp);
	run(0x1000, "Finder", eventA);
	run(0x2000, "TeachText", eventB);
	auto all = tracker.processes();
	REQUIRE(all.size() == 2);
	CHECK(all[0].name == "Finder");

	/* Traps called inside GetNextEvent come before the event */
	put16(eventA, 8);
	put16(eventA + 14, 1);
	run(0x1000, "Finder", eventA);
	put32(0x02AA, 0x2000);
	tracker.onTrap(0xA8A2, 0, 0, sp - 8);

	/* TeachText is activated, and asks for the next event */
	put16(eventB, 8);
	put16(eventB + 14, 1);
	run(0x2000, "TeachText", eventB);
	all = tracker.processes();
	CHECK(all[0].name == "TeachText");
	CHECK(all[1].name == "Finder");

	/* A null event for the Finder in the background changes nothing */
	run(0x1000, "Finder", eventA);
	CHECK(tracker.processes()[0].name == "TeachText");

	/* TeachText quits */
	put32(0x02AA, 0x2000);
	tracker.onTrap(0xA9F4, 0, 0, sp);
	put32(0x02AA, 0x1000);
	putStr(0x0910, "Finder");
	all = tracker.processes();
	REQUIRE(all.size() == 1);
	CHECK(all[0].name == "Finder");

	/* The Finder starts MultiFinder, which replaces it */
	put32(0x02AA, 0x1000);
	tracker.onTrap(0xA9F2, 0xE40, 0, sp);
	run(0x4000, "Finder", eventA);
	all = tracker.processes();
	REQUIRE(all.size() == 1);
	CHECK(all[0].zone == 0x4000);

	/* A launch that comes back */
	put16(0xE40 + 6, 0x4C43);
	put16(0xE40 + 14, 0x4000);
	tracker.onTrap(0xA9F2, 0xE40, 0, sp);
	CHECK(tracker.processes().size() == 1);
	CHECK(tracker.processes()[0].zone == 0x4000);

	/* A restart: the clock starts again */
	put32(0x016A, 100);
	run(0x1000, "Finder", eventA);
	put32(0x016A, 1);
	run(0x3000, "Other", eventA);
	CHECK(tracker.processes().size() == 1);
}

TEST_CASE("guest_screen: visible text")
{
	/* A screen of 64 by 24 at $C00.  bounds are 512 by 342, so the rest of it
	   reads as 0. */
	clearRam();
	const uint32_t screen = 0xC00, port = 0xA00, a5 = 0xB00, sp = 0xF00, text = 0xB80;
	put16(0x0106, 8);
	put32(0x0824, screen);
	put32(a5, a5 + 4);
	put32(a5 + 4, port);
	put32(port + 2, screen);
	putRect(port + 8, 0, 0, 342, 64);
	putStr(text, "Hi");

	guest::ScreenTracker tracker;
	auto draw = [&](bool ink)
	{
		put16(port + 48, 16);
		put16(port + 50, 8);
		put32(sp, text);
		tracker.onTrap(0xA884, 0, a5, sp);
		if (ink)
			for (uint32_t y = 6; y < 14; ++y)
				put8(screen + y * 8 + 1, 0x24);
		put16(port + 50, 16);
		tracker.onTrap(0xA8A2, 0, a5, sp + 4);
	};

	draw(false); /* clipped: no pixel changes */
	CHECK(tracker.text().empty());

	draw(true);
	auto visible = tracker.text();
	REQUIRE(visible.size() == 1);
	CHECK(visible[0].text == "Hi");
	CHECK(visible[0].rect.left == 8);
	CHECK(visible[0].rect.right == 16);

	/* Highlighted */
	for (uint32_t y = 0; y < 24; ++y)
		put8(screen + y * 8 + 1, ~g_ram[screen + y * 8 + 1]);
	CHECK(tracker.text().size() == 1);

	/* Erased */
	for (uint32_t y = 0; y < 24; ++y)
		put8(screen + y * 8 + 1, 0);
	CHECK(tracker.text().empty());
}

TEST_CASE("guest_screen: texts that touch")
{
	clearRam();
	const uint32_t screen = 0xC00, port = 0xA00, a5 = 0xB00, sp = 0xF00, text = 0xB80;
	put16(0x0106, 8);
	put32(0x0824, screen);
	put32(a5, a5 + 4);
	put32(a5 + 4, port);
	put32(port + 2, screen);
	putRect(port + 8, 0, 0, 342, 64);

	guest::ScreenTracker tracker;
	auto draw = [&](const char *s, int column)
	{
		putStr(text, s);
		put16(port + 48, 16);
		put16(port + 50, column * 8);
		put32(sp, text);
		tracker.onTrap(0xA884, 0, a5, sp);
		for (uint32_t y = 6; y < 14; ++y)
			put8(screen + y * 8 + static_cast<uint32_t>(column), 0x24);
		put16(port + 50, column * 8 + 8);
		tracker.onTrap(0xA8A2, 0, a5, sp + 4);
	};
	draw("Empty Folder", 1);
	draw("System Folder", 2);
	draw("a", 4);
	draw("b", 5);
	const auto visible = tracker.text();
	REQUIRE(visible.size() == 3);
	CHECK(visible[0].text == "Empty Folder");
	CHECK(visible[1].text == "System Folder");
	CHECK(visible[2].text == "ab");
}
