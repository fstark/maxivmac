/*
	guest_screen.h — What is on the guest's screen: menus, windows, controls and
	text, with their positions.

	Menus, windows and controls are read from the guest's own structures.  Under
	MultiFinder and System 7 each application has its own, swapped into low memory
	while it runs, so ScreenTracker notes where they are as applications call
	traps.  It also remembers where text is drawn.
*/
#pragma once
#include "guest/guest_dialog.h"
#include "guest/guest_types.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace guest
{

struct Process
{
	GuestAddr zone = 0; // its heap: tells processes apart
	std::string name;
	GuestAddr windowList = 0;
	GuestAddr menuList = 0; // Handle
	bool front = false;
	GuestAddr eventPtr = 0;				   // where it asked for an event
	GuestAddr eventSp = 0;				   // its stack then
	std::array<uint32_t, 4> eventBefore{}; // what was there
};

struct MenuItem
{
	int index = 0; // 1-based
	std::string text;
	bool enabled = true;
	bool divider = false;
	bool checked = false;
	char cmdKey = 0; // 0: none
	bool submenu = false;
	int top = 0, bottom = 0; // relative to the first item
};

struct Menu
{
	GuestAddr ptr = 0;
	std::string title; // "Apple" for the Apple menu
	bool enabled = true;
	int left = 0, right = 0; // of the title, in the menu bar
	int width = 0, height = 0;
	std::vector<MenuItem> items;
};

struct Control
{
	std::string title;
	Rect rect{}; // global
	bool enabled = true;
	int value = 0, min = 0, max = 0;
};

struct Window
{
	GuestAddr ptr = 0;
	std::string title;
	Rect frame{};	// global, with the title bar
	Rect content{}; // global
	bool active = false;
	bool titleBar = false;
	bool closeBox = false, zoomBox = false;
	std::vector<Control> controls;
	std::optional<DialogInfo> dialog;

	Point closePoint() const;
	Point zoomPoint() const;
};

struct ScreenText
{
	std::string text;
	Rect rect{}; // global
};

std::vector<Menu> readMenus(const Process &process);
std::vector<Window> readWindows(const Process &process); // visible ones, front first

/// First menu or item whose name matches, ignoring case: exactly, else at the start.
const Menu *findMenu(const std::vector<Menu> &menus, std::string_view title);
const MenuItem *findItem(const Menu &menu, std::string_view text);

/// Where to press and release to choose an item.
Point titlePoint(const Menu &menu);
Point itemPoint(const Menu &menu, const MenuItem &item);

class ScreenTracker
{
public:
	/// Every A-line trap, before it runs.
	void onTrap(uint16_t trapWord, GuestAddr a0, GuestAddr a5, GuestAddr sp);

	/// The front application first.  The running one is always up to date.
	std::vector<Process> processes() const;

	/// Text that is still visible, in reading order.
	std::vector<ScreenText> text() const;

private:
	struct Drawn
	{
		std::string text;
		Rect rect;
		std::vector<uint8_t> pixels; // 1 where different from the corner
		uint32_t ink;
	};
	struct Pending
	{
		std::string text;
		GuestAddr port = 0, sp = 0;
		Point pen{};
		Rect area{};				  // where it can draw, at most
		std::vector<uint32_t> before; // the pixels there
	};

	void noteProcess(uint16_t trap, GuestAddr a0, GuestAddr sp);
	void beginText(uint16_t trap, GuestAddr a5, GuestAddr sp);
	void endText();
	static bool visible(const Drawn &drawn);
	static bool textPlace(GuestAddr port, Point pen, int width, Rect &out);

	std::vector<Process> processes_;
	std::vector<Drawn> drawn_;
	std::optional<Pending> pending_;
	uint32_t lastTicks_ = 0;
};

extern ScreenTracker g_screenTracker;

} // namespace guest
