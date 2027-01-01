/*
	cmd_screen.cpp — What is on the guest's screen, and clicking it by name:
	guest screen, guest menu, guest click, guest dialog.
*/
#include "debugger/cmd_script.h"
#include "debugger/cmd_util.h"
#include "debugger/dbg_io.h"
#include "guest/guest_dialog.h"
#include "guest/guest_screen.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

using guest::DialogItemType;
using guest::Point;
using guest::Rect;

static Point Center(const Rect &r)
{
	return {r.centerH(), r.centerV()};
}

static bool Contains(const Rect &r, Point p)
{
	return p.h >= r.left && p.h < r.right && p.v >= r.top && p.v < r.bottom;
}

static const char *ItemTypeName(DialogItemType t)
{
	switch (t)
	{
		case DialogItemType::Button:
			return "button";
		case DialogItemType::CheckBox:
			return "checkbox";
		case DialogItemType::RadioButton:
			return "radio";
		case DialogItemType::ResControl:
			return "control";
		case DialogItemType::StaticText:
			return "static";
		case DialogItemType::EditText:
			return "edit";
		case DialogItemType::Icon:
			return "icon";
		case DialogItemType::Picture:
			return "picture";
		case DialogItemType::UserItem:
			return "user";
	}
	return "?";
}

/* On one line, whatever is in it */
static std::string Quoted(const std::string &text)
{
	std::string out = "\"";
	for (char c : text)
	{
		if (c == '\r' || c == '\n')
			out += "\\n";
		else if (static_cast<unsigned char>(c) >= 0x20)
			out += c;
	}
	return out + "\"";
}

/* ── guest screen ───────────────────────────────────── */

static void WriteDialogItems(DbgIO &io, const guest::DialogInfo &dlg)
{
	for (const auto &item : dlg.items)
	{
		const Point c = guest::itemCenter(dlg, item);
		const bool button = item.type == DialogItemType::Button;
		/* Hidden items are moved far to the right */
		if (item.bounds.left > 8192) continue;
		io.write("    %-8s (%d,%d)", ItemTypeName(item.type), c.h, c.v);
		if (!item.text.empty()) io.write(" %s", Quoted(item.text).c_str());
		if (button && item.index == dlg.defaultItem) io.write(" default");
		if (item.type == DialogItemType::CheckBox || item.type == DialogItemType::RadioButton)
			io.write(item.value != 0 ? " on" : " off");
		if (!item.enabled && item.type != DialogItemType::StaticText &&
			item.type != DialogItemType::Icon && item.type != DialogItemType::Picture &&
			item.type != DialogItemType::UserItem)
			io.write(" disabled");
		io.write("\n");
	}
}

static void WriteWindow(DbgIO &io, const guest::Window &w)
{
	io.write("  %s %s(%d,%d)-(%d,%d)", Quoted(w.title).c_str(), w.active ? "active " : "",
			 w.frame.left, w.frame.top, w.frame.right, w.frame.bottom);
	if (w.closeBox) io.write(" close (%d,%d)", w.closePoint().h, w.closePoint().v);
	if (w.zoomBox) io.write(" zoom (%d,%d)", w.zoomPoint().h, w.zoomPoint().v);
	io.write("\n");
	if (w.dialog) WriteDialogItems(io, *w.dialog);
	for (const auto &c : w.controls)
	{
		const Point p = Center(c.rect);
		io.write("    control  (%d,%d)", p.h, p.v);
		if (!c.title.empty()) io.write(" %s", Quoted(c.title).c_str());
		if (c.max > c.min) io.write(" value %d of %d to %d", c.value, c.min, c.max);
		io.write("%s\n", c.enabled ? "" : " disabled");
	}
}

/* Already shown as part of something else */
static bool Listed(const guest::ScreenText &t, const std::vector<guest::Window> &windows)
{
	const Point c = Center(t.rect);
	for (const auto &w : windows)
	{
		if (!Contains(w.frame, c)) continue;
		if (w.titleBar && c.v < w.content.top) return true;
		if (w.dialog)
			for (const auto &item : w.dialog->items)
			{
				Rect r = item.bounds;
				r.left = static_cast<int16_t>(r.left + w.dialog->origin.h);
				r.right = static_cast<int16_t>(r.right + w.dialog->origin.h);
				r.top = static_cast<int16_t>(r.top + w.dialog->origin.v);
				r.bottom = static_cast<int16_t>(r.bottom + w.dialog->origin.v);
				if (!item.text.empty() && Contains(r, c)) return true;
			}
		for (const auto &control : w.controls)
			if (!control.title.empty() && Contains(control.rect, c)) return true;
	}
	return false;
}

void CmdScreen(Debugger &dbg, const std::vector<Token> &args)
{
	if (!ExpectEnd(dbg, args, 0)) return;
	auto &io = dbg.io();
	const auto processes = guest::g_screenTracker.processes();

	io.write("Application: %s", Quoted(processes.front().name).c_str());
	for (size_t i = 1; i < processes.size(); ++i)
		io.write("%s %s", i == 1 ? "  also open:" : ",", Quoted(processes[i].name).c_str());

	io.write("\nMenus:");
	int menuBottom = 0;
	for (const auto &menu : guest::readMenus(processes.front()))
	{
		const Point p = guest::titlePoint(menu);
		menuBottom = 2 * p.v;
		io.write(" %s (%d,%d)%s", Quoted(menu.title).c_str(), p.h, p.v,
				 menu.enabled ? "" : " disabled");
	}
	io.write("\n");

	std::vector<guest::Window> all;
	for (const auto &process : processes)
	{
		auto windows = guest::readWindows(process);
		if (windows.empty()) continue;
		if (process.front)
			io.write("Windows, front first:\n");
		else
			io.write("Windows of %s:\n", Quoted(process.name).c_str());
		for (auto &w : windows)
		{
			WriteWindow(io, w);
			all.push_back(std::move(w));
		}
	}

	bool any = false;
	for (const auto &t : guest::g_screenTracker.text())
	{
		if (t.rect.bottom <= menuBottom || Listed(t, all)) continue;
		if (!any) io.write("Other text:\n");
		any = true;
		const Point c = Center(t.rect);
		io.write("  (%d,%d) %s\n", c.h, c.v, Quoted(t.text).c_str());
	}
}

/* ── guest menu ─────────────────────────────────────── */

static void WriteMenu(DbgIO &io, const guest::Menu &menu)
{
	io.write("%s%s\n", Quoted(menu.title).c_str(), menu.enabled ? "" : " disabled");
	for (const auto &item : menu.items)
	{
		if (item.divider)
		{
			io.write("  ---\n");
			continue;
		}
		io.write("  %s", Quoted(item.text).c_str());
		if (item.cmdKey != 0) io.write(" cmd-%c", item.cmdKey);
		if (item.checked) io.write(" checked");
		if (item.submenu) io.write(" submenu");
		io.write("%s\n", item.enabled ? "" : " disabled");
	}
}

void CmdMenu(Debugger &dbg, const std::vector<Token> &args)
{
	const auto menus = guest::readMenus(guest::g_screenTracker.processes().front());
	if (args.empty() || args[0].isEnd())
	{
		for (const auto &menu : menus)
			WriteMenu(dbg.io(), menu);
		return;
	}
	const auto *menu = guest::findMenu(menus, args[0].text);
	if (!menu)
	{
		dbg.error("no menu \"%s\"", args[0].text.c_str());
		return;
	}
	if (args.size() < 2 || args[1].isEnd())
	{
		WriteMenu(dbg.io(), *menu);
		return;
	}
	if (!ExpectEnd(dbg, args, 2)) return;
	const auto *item = guest::findItem(*menu, args[1].text);
	if (!item)
	{
		dbg.error("no item \"%s\" in menu \"%s\"", args[1].text.c_str(), menu->title.c_str());
		return;
	}
	if (!item->enabled || item->submenu)
	{
		dbg.error("\"%s\" %s", item->text.c_str(),
				  item->submenu ? "opens a submenu: use guest drag" : "is disabled");
		return;
	}
	const std::string what = "menu \"" + menu->title + "\" \"" + item->text + "\"";
	DragMouse(dbg, guest::titlePoint(*menu), guest::itemPoint(*menu, *item), 4, 30, what);
}

/* ── guest click ────────────────────────────────────── */

static std::string Lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(),
				   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

/* Keep the best match: the same text, else one that contains it */
struct Match
{
	std::string wanted;
	std::string text;
	Point point{};
	int quality = 0; // 2: exact
	int count = 0;	 // of that quality
	bool enabled = true;

	explicit Match(const std::string &name) : wanted(Lower(name)) {}
	void offer(const std::string &candidate, Point p, bool isEnabled = true)
	{
		const std::string c = Lower(candidate);
		const int q = c == wanted ? 2 : !wanted.empty() && c.find(wanted) != c.npos ? 1 : 0;
		if (q == 0 || q < quality) return;
		if (q == quality)
		{
			++count;
			return;
		}
		quality = q;
		count = 1;
		text = candidate;
		point = p;
		enabled = isEnabled;
	}
};

/* From the middle of an icon's name to the middle of the icon, in the Finder */
static constexpr int kIconAboveName = 16;

static bool FindClickTarget(Debugger &dbg, const std::string &kind, const std::string &name,
							Point &out)
{
	Match match(name);
	if (kind == "button")
	{
		/* Front window first; a dialog keeps clicks from the others */
		for (const auto &w : guest::readWindows(guest::g_screenTracker.processes().front()))
		{
			if (w.dialog)
				for (const auto &item : w.dialog->items)
				{
					if (item.type == DialogItemType::Button ||
						item.type == DialogItemType::CheckBox ||
						item.type == DialogItemType::RadioButton)
						match.offer(item.text, guest::itemCenter(*w.dialog, item), item.enabled);
				}
			for (const auto &c : w.controls)
				match.offer(c.title, Center(c.rect), c.enabled);
			break;
		}
	}
	else
	{
		std::vector<guest::Window> windows;
		if (kind == "icon")
			for (const auto &process : guest::g_screenTracker.processes())
				for (auto &w : guest::readWindows(process))
					windows.push_back(std::move(w));
		for (const auto &t : guest::g_screenTracker.text())
		{
			Point p = Center(t.rect);
			if (kind == "icon")
			{
				/* Not the title of the disk's window */
				if (Listed(t, windows)) continue;
				p.v = static_cast<int16_t>(p.v - kIconAboveName);
			}
			match.offer(t.text, p);
		}
	}

	if (match.quality == 0)
		dbg.error("no %s matching \"%s\"", kind == "button" ? "button" : "visible text",
				  name.c_str());
	else if (match.count > 1)
		dbg.error("\"%s\" is there %d times: click by position (guest screen)", name.c_str(),
				  match.count);
	else if (!match.enabled)
		dbg.error("button \"%s\" is disabled", match.text.c_str());
	else
	{
		out = match.point;
		dbg.io().write("click %s %s at (%d,%d)\n", kind.c_str(), Quoted(match.text).c_str(), out.h,
					   out.v);
		return true;
	}
	return false;
}

void CmdClick(Debugger &dbg, const std::vector<Token> &args)
{
	static const char *const kUsage = "guest click button \"title\" [double]\n"
									  "       guest click icon \"name\" [double]\n"
									  "       guest click text \"text\" [double]\n"
									  "       guest click <x> <y> [double]";
	const bool byName =
		args.size() >= 2 &&
		(args[0].isWord("button") || args[0].isWord("text") || args[0].isWord("icon")) &&
		!args[1].isEnd();
	const bool byPosition = args.size() >= 2 && args[0].isNumberUpTo(INT16_MAX) &&
							args[1].isNumberUpTo(INT16_MAX);
	if (!byName && !byPosition)
	{
		dbg.usage(kUsage);
		return;
	}
	const bool twice = args.size() >= 3 && args[2].isWord("double");
	if (!ExpectEnd(dbg, args, twice ? 3 : 2)) return;

	Point p;
	if (byPosition)
	{
		p = {static_cast<int16_t>(args[0].numValue), static_cast<int16_t>(args[1].numValue)};
		dbg.io().write("click at (%d,%d)\n", p.h, p.v);
	}
	else if (!FindClickTarget(dbg, args[0].text, args[1].text, p))
		return;
	ClickMouse(dbg, p, twice);
}

/* ── guest dialog ───────────────────────────────────── */

void CmdDialog(Debugger &dbg, const std::vector<Token> &)
{
	const auto dlg = guest::readFrontDialog();
	if (!dlg)
	{
		dbg.io().write("Front window is not a dialog (or no windows open)\n");
		return;
	}

	dbg.io().write("Dialog @ $%08X  origin=(%d,%d)  portRect=(%d,%d,%d,%d)  default=%d\n",
				   dlg->windowPtr, dlg->origin.h, dlg->origin.v, dlg->portRect.top,
				   dlg->portRect.left, dlg->portRect.bottom, dlg->portRect.right, dlg->defaultItem);
	dbg.io().write("  %zu items:\n", dlg->items.size());

	for (const auto &item : dlg->items)
	{
		dbg.io().write("  #%d  %-8s  %s  (%d,%d,%d,%d)", item.index, ItemTypeName(item.type),
					   item.enabled ? "en" : "DIS", item.bounds.top, item.bounds.left,
					   item.bounds.bottom, item.bounds.right);
		if (!item.text.empty()) dbg.io().write("  %s", Quoted(item.text).c_str());
		dbg.io().write("\n");
	}
}
