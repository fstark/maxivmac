/*
	guest_screen.cpp — What is on the guest's screen.

	Record layouts: IM I (Window, Menu, Control and Dialog Managers), IM V (color).
*/
#include "guest/guest_screen.h"
#include "guest/guest_mem.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_map>

namespace guest
{

ScreenTracker g_screenTracker;

/* ── Low-memory globals ───────────────────────────────── */

static constexpr GuestAddr kScreenRow = 0x0106;
static constexpr GuestAddr kTicks = 0x016A;
static constexpr GuestAddr kROM85 = 0x028E;
static constexpr GuestAddr kApplZone = 0x02AA;
static constexpr GuestAddr kScrnBase = 0x0824;
static constexpr GuestAddr kMainDevice = 0x08A4;
static constexpr GuestAddr kCurApName = 0x0910;
static constexpr GuestAddr kWindowList = 0x09D6;
static constexpr GuestAddr kMenuList = 0x0A1C;
static constexpr GuestAddr kMBarHeight = 0x0BAA;

static bool HasColorQuickDraw()
{
	return peek16(kROM85) < 0x4000;
}

static int MenuBarHeight()
{
	const int h = peekS16(kMBarHeight);
	return h > 0 && h < 64 ? h : 20;
}

/* ── Names ────────────────────────────────────────────── */

static std::string Lower(std::string_view s)
{
	std::string out(s);
	std::transform(out.begin(), out.end(), out.begin(),
				   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return out;
}

/* Exactly the same, else starting with name */
template <class T, class Name>
static const T *FindByName(const std::vector<T> &all, std::string_view name, Name nameOf)
{
	const std::string wanted = Lower(name);
	const T *prefix = nullptr;
	for (const T &one : all)
	{
		const std::string got = Lower(nameOf(one));
		if (got == wanted) return &one;
		if (prefix == nullptr && !wanted.empty() && got.starts_with(wanted)) prefix = &one;
	}
	return prefix;
}

const Menu *findMenu(const std::vector<Menu> &menus, std::string_view title)
{
	return FindByName(menus, title, [](const Menu &m) -> const std::string & { return m.title; });
}

const MenuItem *findItem(const Menu &menu, std::string_view text)
{
	return FindByName(menu.items, text,
					  [](const MenuItem &i) -> const std::string & { return i.text; });
}

/* ── Menus ────────────────────────────────────────────── */

static void ReadMenu(GuestAddr p, Menu &menu)
{
	static constexpr int kLine = 16, kIconLine = 36, kMaxItems = 255;

	menu.ptr = p;
	menu.width = peekS16(p + 2);
	menu.height = peekS16(p + 4);
	const uint32_t enable = peek32(p + 10);
	menu.enabled = (enable & 1) != 0;
	/* System 7's own menus have an icon for a title */
	static constexpr int kHelpMenu = -16490, kApplicationMenu = -16489, kKeyboardMenu = -16491;
	const int id = peekS16(p);
	if (peek8(p + 14) == 1 && peek8(p + 15) == 0x14)
		menu.title = "Apple";
	else if (id == kHelpMenu)
		menu.title = "Help";
	else if (id == kApplicationMenu)
		menu.title = "Application";
	else if (id == kKeyboardMenu)
		menu.title = "Keyboard";
	else
		menu.title = peekPString(p + 14);

	GuestAddr q = p + 15 + peek8(p + 14);
	int y = 0;
	for (int i = 1; i <= kMaxItems && peek8(q) != 0; ++i)
	{
		MenuItem item;
		item.index = i;
		item.text = peekPString(q);
		q += 1 + peek8(q);
		const uint8_t icon = peek8(q), cmd = peek8(q + 1), mark = peek8(q + 2);
		q += 4;
		item.divider = item.text.starts_with('-');
		/* Items after the 31st can't be disabled */
		item.enabled = menu.enabled && !item.divider && (i > 31 || ((enable >> i) & 1) != 0);
		item.submenu = cmd == 0x1B;
		if (cmd > 0x20) item.cmdKey = static_cast<char>(cmd);
		item.checked = mark != 0 && !item.submenu;
		item.top = y;
		/* $1D and $1E: a reduced icon, a small icon; $1C: a script code */
		const bool tall = icon != 0 && cmd != 0x1C && cmd != 0x1D && cmd != 0x1E;
		y += tall ? kIconLine : kLine;
		item.bottom = y;
		menu.items.push_back(std::move(item));
	}
}

std::vector<Menu> readMenus(const Process &process)
{
	/* MenuList: offset of the last menu, right edge, resource ID, then a handle
	   and a left edge for each menu */
	std::vector<Menu> menus;
	const GuestAddr list = deref(process.menuList);
	if (list == 0) return menus;
	const int last = std::min<int>(peek16(list), 6 * 64);
	for (int off = 6; off <= last; off += 6)
	{
		const GuestAddr p = deref(peek32(list + off));
		if (p == 0) continue;
		Menu menu;
		ReadMenu(p, menu);
		menu.left = peekS16(list + off + 4);
		menu.right = peekS16(off == last ? list + 2 : list + off + 6 + 4);
		menus.push_back(std::move(menu));
	}
	return menus;
}

Point titlePoint(const Menu &menu)
{
	/* The System 7 menus are at the right, not after the previous one */
	const int width = menu.right > menu.left ? std::min(menu.right - menu.left, 40) : 20;
	return {static_cast<int16_t>(menu.left + width / 2), static_cast<int16_t>(MenuBarHeight() / 2)};
}

Point itemPoint(const Menu &menu, const MenuItem &item)
{
	return {static_cast<int16_t>(titlePoint(menu).h),
			static_cast<int16_t>(MenuBarHeight() + (item.top + item.bottom) / 2)};
}

/* ── Windows ──────────────────────────────────────────── */

static Rect RegionBox(GuestAddr handle)
{
	const GuestAddr p = deref(handle);
	return p == 0 ? Rect{} : peekRect(p + 2);
}

static Rect Moved(Rect r, int dh, int dv)
{
	r.left = static_cast<int16_t>(r.left + dh);
	r.right = static_cast<int16_t>(r.right + dh);
	r.top = static_cast<int16_t>(r.top + dv);
	r.bottom = static_cast<int16_t>(r.bottom + dv);
	return r;
}

/* Standard window definition: boxes 14 pixels from the edges of the frame */
Point Window::closePoint() const
{
	return {static_cast<int16_t>(frame.left + 14), static_cast<int16_t>(frame.top + 9)};
}
Point Window::zoomPoint() const
{
	return {static_cast<int16_t>(frame.right - 15), static_cast<int16_t>(frame.top + 9)};
}

static std::vector<Control> ReadControls(GuestAddr window, Point origin)
{
	static constexpr int kMaxControls = 200;
	std::vector<Control> controls;
	GuestAddr h = peek32(window + 140);
	for (int i = 0; i < kMaxControls; ++i)
	{
		const GuestAddr p = deref(h);
		if (p == 0) break;
		h = peek32(p);
		if (peek8(p + 16) == 0) continue;	  /* invisible */
		if (peekS16(p + 10) > 8192) continue; /* or put out of sight */
		Control c;
		c.title = peekPString(p + 40);
		c.rect = Moved(peekRect(p + 8), origin.h, origin.v);
		c.enabled = peek8(p + 17) < 254;
		c.value = peekS16(p + 18);
		c.min = peekS16(p + 20);
		c.max = peekS16(p + 22);
		controls.push_back(std::move(c));
	}
	return controls;
}

std::vector<Window> readWindows(const Process &process)
{
	static constexpr int kMaxWindows = 100;
	std::vector<Window> windows;
	GuestAddr p = process.windowList;
	for (int i = 0; i < kMaxWindows && p != 0 && (p & 1) == 0; ++i, p = peek32(p + 144))
	{
		if (peek8(p + 110) == 0) continue; /* invisible */
		Window w;
		w.ptr = p;
		w.title = peekPString(deref(peek32(p + 134)));
		w.frame = RegionBox(peek32(p + 114));
		w.content = RegionBox(peek32(p + 118));
		if (w.frame.right <= w.frame.left) continue; /* the System 7 desktop */
		w.active = peek8(p + 111) != 0;
		w.titleBar = w.content.top - w.frame.top >= 16;
		w.closeBox = w.titleBar && peek8(p + 112) != 0;
		w.zoomBox = w.titleBar && peek8(p + 113) != 0;
		w.dialog = readDialog(p);
		if (!w.dialog) w.controls = ReadControls(p, windowOrigin(p));
		windows.push_back(std::move(w));
	}
	return windows;
}

/* ── Applications ─────────────────────────────────────── */

enum : uint16_t
{
	kTrapWaitNextEvent = 0xA860,
	kTrapGetNextEvent = 0xA970,
	kTrapLaunch = 0xA9F2,
	kTrapExitToShell = 0xA9F4,
	kTrapDrawChar = 0xA883,
	kTrapDrawString = 0xA884,
	kTrapDrawText = 0xA885,
};

static void ReadRunning(Process &p)
{
	p.name = peekPString(kCurApName);
	p.windowList = peek32(kWindowList);
	p.menuList = peek32(kMenuList);
}

/* Does this event show that its receiver is the front application? */
static bool IsFrontEvent(GuestAddr event)
{
	enum
	{
		mouseDown = 1,
		keyDown = 3,
		autoKey = 5,
		activateEvt = 8,
		osEvt = 15
	};
	switch (peek16(event))
	{
		case mouseDown:
		case keyDown:
		case autoKey:
			return true;
		case activateEvt:
			return (peek16(event + 14) & 1) != 0;
		case osEvt: /* resume, not suspend */
			return peek8(event + 2) == 1 && (peek8(event + 5) & 1) != 0;
		default:
			return false;
	}
}

static std::array<uint32_t, 4> ReadEvent(GuestAddr p)
{
	return {peek32(p), peek32(p + 4), peek32(p + 8), peek32(p + 12)};
}

/* Does _Launch replace the application that calls it? */
static bool LaunchReplaces(GuestAddr block)
{
	const bool extended = peek16(block + 6) == 0x4C43; /* 'LC' */
	return !extended || (peek16(block + 14) & 0x4000) == 0;
}

void ScreenTracker::noteProcess(uint16_t trap, GuestAddr a0, GuestAddr sp)
{
	const GuestAddr zone = peek32(kApplZone);
	auto it = std::find_if(processes_.begin(), processes_.end(),
						   [&](const Process &p) { return p.zone == zone; });
	const bool asksEvent = trap == kTrapGetNextEvent || trap == kTrapWaitNextEvent;
	if (it == processes_.end())
	{
		/* At start-up, others come here before any application */
		if (!asksEvent || peek8(kCurApName) == 0) return;
		processes_.push_back({});
		it = processes_.end() - 1;
		it->zone = zone;
	}

	/* A record on the stack is gone when its function returns */
	if (it->eventPtr > it->eventSp && sp > it->eventPtr) it->eventPtr = 0;

	/* Traps called while it waits come here too: before there is an event, or
	   with part of it */
	if (it->eventPtr == 0)
		;
	else if (const auto event = ReadEvent(it->eventPtr); event != it->eventBefore)
	{
		if (IsFrontEvent(it->eventPtr))
			for (auto &p : processes_)
				p.front = &p == &*it;
		it->eventBefore = event;
	}

	if (asksEvent)
	{
		/* It may be swapped out in here */
		ReadRunning(*it);
		it->eventPtr = peek32(trap == kTrapGetNextEvent ? sp : sp + 8);
		it->eventBefore = ReadEvent(it->eventPtr);
		it->eventSp = sp;
	}
	else if (trap == kTrapExitToShell || (trap == kTrapLaunch && LaunchReplaces(a0)))
		processes_.erase(it);
}

std::vector<Process> ScreenTracker::processes() const
{
	std::vector<Process> all = processes_;
	const GuestAddr zone = peek32(kApplZone);
	auto it =
		std::find_if(all.begin(), all.end(), [&](const Process &p) { return p.zone == zone; });
	if (it == all.end())
	{
		all.insert(all.begin(), Process{});
		it = all.begin();
		it->zone = zone;
	}
	ReadRunning(*it);
	if (std::none_of(all.begin(), all.end(), [](const Process &p) { return p.front; }))
	{
		/* No event told yet: the first that has menus */
		auto first = std::find_if(all.begin(), all.end(),
								  [](const Process &p) { return !readMenus(p).empty(); });
		if (first != all.end()) first->front = true;
	}
	std::stable_partition(all.begin(), all.end(), [](const Process &p) { return p.front; });
	all.front().front = true;
	return all;
}

/* ── Text ─────────────────────────────────────────────── */

struct Screen
{
	GuestAddr base = 0;
	int rowBytes = 0, depth = 1;
	Rect bounds{};
};

static Screen MainScreen()
{
	Screen s;
	if (HasColorQuickDraw())
	{
		const GuestAddr map = deref(peek32(deref(peek32(kMainDevice)) + 22));
		if (map == 0) return s;
		s.base = peek32(map);
		s.rowBytes = peek16(map + 4) & 0x3FFF;
		s.bounds = peekRect(map + 6);
		s.depth = peek16(map + 32);
	}
	else
	{
		s.base = peek32(kScrnBase);
		s.rowBytes = peek16(kScreenRow);
		s.bounds = {0, 0, 342, static_cast<int16_t>(s.rowBytes * 8)};
	}
	return s;
}

/* Empty if the rectangle isn't all on the screen */
static std::vector<uint32_t> ReadPixels(const Rect &r)
{
	std::vector<uint32_t> out;
	const Screen s = MainScreen();
	if (s.base == 0 || s.depth < 1 || s.depth > 32) return out;
	if (r.left < s.bounds.left || r.top < s.bounds.top || r.right > s.bounds.right ||
		r.bottom > s.bounds.bottom)
		return out;
	for (int y = r.top; y < r.bottom; ++y)
		for (int x = r.left; x < r.right; ++x)
		{
			const int bit = x * s.depth;
			const GuestAddr a = s.base + static_cast<uint32_t>(y * s.rowBytes + bit / 8);
			if (s.depth == 32)
				out.push_back(peek32(a));
			else if (s.depth == 16)
				out.push_back(peek16(a));
			else
				out.push_back((peek8(a) >> (8 - s.depth - bit % 8)) & ((1u << s.depth) - 1));
		}
	return out;
}

/* Which pixels differ from the background, the most frequent value.  That
   doesn't change when the whole text is highlighted.  Without the first and last
   columns, where the insertion point may be. */
static std::vector<uint8_t> Shape(const std::vector<uint32_t> &pixels, const Rect &r)
{
	std::unordered_map<uint32_t, int> counts;
	uint32_t background = 0;
	int most = 0;
	for (uint32_t v : pixels)
		if (const int n = ++counts[v]; n > most)
		{
			most = n;
			background = v;
		}
	const auto width = static_cast<size_t>(r.right - r.left);
	std::vector<uint8_t> out;
	out.reserve(pixels.size());
	for (size_t i = 0; i < pixels.size(); ++i)
	{
		const size_t column = i % width;
		out.push_back(column != 0 && column != width - 1 && pixels[i] != background);
	}
	return out;
}

bool ScreenTracker::visible(const Drawn &drawn)
{
	const auto now = Shape(ReadPixels(drawn.rect), drawn.rect);
	if (now.size() != drawn.pixels.size()) return false;
	uint32_t different = 0;
	for (size_t i = 0; i < now.size(); ++i)
		different += now[i] != drawn.pixels[i];
	return different * 3 < drawn.ink; /* the pointer may cover some of it */
}

/* Where text of this width goes on the screen.  False if the port isn't there. */
bool ScreenTracker::textPlace(GuestAddr port, Point pen, int width, Rect &out)
{
	const bool color = (peek16(port + 6) & 0xC000) == 0xC000;
	const GuestAddr map = color ? deref(peek32(port + 2)) : port + 2;
	const Screen screen = MainScreen();
	if (screen.base == 0 || peek32(map) != screen.base) return false;

	int size = peekS16(port + 74);
	if (size <= 0) size = 12;
	const Rect bounds = peekRect(map + 6);
	out = Moved({static_cast<int16_t>(pen.v - size), pen.h, static_cast<int16_t>(pen.v + size / 4),
				 static_cast<int16_t>(pen.h + width)},
				-bounds.left, -bounds.top);
	out.right = std::min(out.right, screen.bounds.right);
	return out.right > out.left;
}

void ScreenTracker::beginText(uint16_t trap, GuestAddr a5, GuestAddr sp)
{
	const GuestAddr port = peek32(peek32(a5));
	if (port == 0) return;
	Pending t;
	if (trap == kTrapDrawString)
		t.text = peekPString(peek32(sp));
	else if (trap == kTrapDrawChar)
		t.text = peekText(sp + 1, 1);
	else
		t.text = peekText(peek32(sp + 4) + peek16(sp + 2), std::min<uint32_t>(peek16(sp), 255));
	if (t.text.empty()) return;
	t.port = port;
	t.sp = sp;
	t.pen = {peekS16(port + 50), peekS16(port + 48)};
	if (!textPlace(port, t.pen, 4096, t.area)) return;
	t.before = ReadPixels(t.area);
	if (t.before.empty()) return;
	pending_ = std::move(t);
}

/* The pen has moved by the width of the text */
void ScreenTracker::endText()
{
	static constexpr size_t kMaxDrawn = 1000;
	const Pending t = std::move(*pending_);
	pending_.reset();

	const Point pen{peekS16(t.port + 50), peekS16(t.port + 48)};
	if (pen.v != t.pen.v || pen.h <= t.pen.h) return;
	Drawn d;
	d.text = t.text;
	if (!textPlace(t.port, t.pen, pen.h - t.pen.h, d.rect)) return;
	const auto after = ReadPixels(d.rect);
	const int width = d.rect.right - d.rect.left, areaWidth = t.area.right - t.area.left;
	if (width > areaWidth || d.rect.top != t.area.top) return;
	bool changed = false;
	for (size_t i = 0; i < after.size() && !changed; ++i)
	{
		const size_t row = i / static_cast<size_t>(width), column = i % static_cast<size_t>(width);
		changed = after[i] != t.before[row * static_cast<size_t>(areaWidth) + column];
	}
	if (!changed) return; /* clipped, or drawn again */

	d.pixels = Shape(after, d.rect);
	d.ink = static_cast<uint32_t>(std::count(d.pixels.begin(), d.pixels.end(), 1));
	if (d.ink == 0) return;

	std::erase_if(drawn_, [&](const Drawn &old)
				  { return old.rect.top == d.rect.top && old.rect.left == d.rect.left; });
	if (drawn_.size() >= kMaxDrawn)
		std::erase_if(drawn_, [](const Drawn &old) { return !visible(old); });
	if (drawn_.size() >= kMaxDrawn) drawn_.erase(drawn_.begin());
	drawn_.push_back(std::move(d));
}

/* Append b, drawn over the end of a, as TextEdit does while typing, or a letter
   or two just after it.  Longer texts that touch can be the names of two icons. */
static bool Join(ScreenText &a, const ScreenText &b)
{
	if (a.rect.bottom != b.rect.bottom || a.rect.top != b.rect.top) return false;
	const int gap = b.rect.left - a.rect.right;
	if (gap > 3) return false;
	static constexpr size_t kLetters = 3; /* bytes of UTF-8 */
	size_t common = 0;
	if (gap >= -1)
	{
		if (a.text.size() > kLetters && b.text.size() > kLetters) return false;
	}
	else
	{
		if (b.rect.right <= a.rect.right) return a.text.find(b.text) != a.text.npos;
		for (common = std::min(a.text.size(), b.text.size()); common > 0; --common)
			if (a.text.ends_with(std::string_view(b.text).substr(0, common))) break;
		if (common == 0) return false;
	}
	a.text += b.text.substr(common);
	a.rect.right = b.rect.right;
	return true;
}

std::vector<ScreenText> ScreenTracker::text() const
{
	std::vector<ScreenText> all;
	for (const auto &d : drawn_)
		if (visible(d)) all.push_back({d.text, d.rect});
	std::stable_sort(all.begin(), all.end(),
					 [](const ScreenText &a, const ScreenText &b)
					 {
						 return a.rect.bottom != b.rect.bottom ? a.rect.bottom < b.rect.bottom
															   : a.rect.left < b.rect.left;
					 });
	std::vector<ScreenText> out;
	for (auto &t : all)
		if (out.empty() || !Join(out.back(), t)) out.push_back(std::move(t));
	return out;
}

void ScreenTracker::onTrap(uint16_t trapWord, GuestAddr a0, GuestAddr a5, GuestAddr sp)
{
	const uint32_t ticks = peek32(kTicks);
	if (ticks < lastTicks_) *this = ScreenTracker(); /* restarted */
	lastTicks_ = ticks;

	/* Traps called by the drawing itself are deeper in the stack */
	if (pending_ && sp >= pending_->sp) endText();

	if ((trapWord & 0x0800) == 0) return;
	const uint16_t trap = trapWord & 0xFBFF; /* without the auto-pop bit */
	noteProcess(trap, a0, sp);
	if (trap == kTrapDrawString || trap == kTrapDrawText || trap == kTrapDrawChar)
		beginText(trap, a5, sp);
}

} // namespace guest
