/*
	desk_ui.h — what the launcher and the edit panel are drawn with

	Both draw directly in one window.  Everything that can be clicked goes through area(), with
	a name, that --ui-script uses.  Sizes are in points.
*/

#pragma once

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace desk
{
struct Rect
{
	float x, y, w, h;
	float right() const { return x + w; }
	float bottom() const { return y + h; }
	bool contains(ImVec2 p) const { return p.x >= x && p.y >= y && p.x < right() && p.y < bottom(); }
	Rect grown(float by) const { return {x - by, y - by, w + 2 * by, h + 2 * by}; }
};

inline constexpr float kWidth = 900, kHeight = 664; // of the window

constexpr ImU32 Rgb(uint32_t rgb, uint8_t alpha = 255)
{
	return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, alpha);
}
inline constexpr ImU32 kDesk = Rgb(0xc89f68), kCream = Rgb(0xf3ead8), kInk = Rgb(0x2a2016),
					   kQuiet = Rgb(0x5b4a33), kShelf = Rgb(0xa87f49), kDisk = Rgb(0x2f3e57),
					   kDiskQuiet = Rgb(0xd5deec), kCase = Rgb(0xe4e0d3), kCaseLow = Rgb(0xcbc6b7),
					   kCaseLine = Rgb(0x8d897c), kDark = Rgb(0x2b2b2a),
					   kLine = Rgb(0x7a5c36), kDashes = Rgb(0x6b4e2a), kRing = Rgb(0x1f5fd0),
					   kPopup = Rgb(0xfffdf8), kNote = Rgb(0xf3dfb4), kLed = Rgb(0x4d9a52),
					   kWhite = Rgb(0xffffff), kProblem = Rgb(0xa3281c), kCard = Rgb(0xfdf9f1),
					   kSoftLine = Rgb(0xbdac8d);
/* What one does is solid, and what is chosen is light: they must not look the same */
inline constexpr ImU32 kAction = Rgb(0x35618f), kActionOver = Rgb(0x44739f), kChosen = Rgb(0xdbe6f1);

enum class Font
{
	Small,	   // 12
	SmallBold, // 12
	Body,	   // 13
	BodyBold,  // 13
	Label,	   // 15
	LabelBold, // 15
	Heading,   // 24, bold
	Count
};

enum class Align
{
	Left,
	Center,
	Right
};

struct Mouse
{
	bool isOver = false, isClicked = false, isDoubleClicked = false;
};

class Ui
{
public:
	// In the context of the window, before a frame: see DeskWindow::prepare()
	void loadFonts(float scale);
	// The same, after those that are there
	void addFonts(float scale);

	// Each frame
	void begin();
	void end();
	// Over a part of the window of a Mac, which shows around it.  end() ends it too.
	enum class Clicks
	{
		Here,
		GoThrough
	};
	void beginOver(const char *name, const Rect &rect, Clicks clicks);
	ImDrawList *draw() const { return draw_; }

	/* ── Text ──  One line, cut with "…" if it is wider than width (0: no limit) */
	float text(float x, float y, std::string_view text, Font font, ImU32 color, float width = 0,
			   Align align = Align::Left);
	// Returns the height
	float paragraph(float x, float y, float width, const std::string &text, Font font, ImU32 color);
	float widthOf(std::string_view text, Font font) const;
	float lineHeight(Font font) const;

	/* ── What can be clicked ── */
	Mouse area(std::string_view name, const Rect &rect);
	bool button(std::string_view label, const Rect &rect, bool isMain = false, bool isEnabled = true);
	bool link(std::string_view label, float x, float y, float width = 0); // underlined
	bool checkbox(std::string_view label, float x, float y, bool isOn, Font font = Font::Body);
	// One of a list: with an outline if it is the current one
	bool choice(std::string_view label, std::string_view note, const Rect &rect, bool isOn,
				bool isEnabled = true, Align align = Align::Left);
	// Returns true while it changes.  "text" is what it contains.
	bool textField(const char *name, const Rect &rect, std::string &text, Font font,
				   bool hasFrame = true);
	bool isTyping() const { return ImGui::GetIO().WantTextInput; }
	bool isKeyPressed(ImGuiKey key) const { return ImGui::IsKeyPressed(key, false); }

	void card(const Rect &rect, float rounding); // over the screen of a Mac, with a shadow
	void ring(const Rect &rect, float rounding);
	void dashes(const Rect &rect, float rounding, ImU32 color);
	void plus(float x, float y, float size);

	/* ── Popups ──  One at a time, or one on top of another.  What is drawn outside doesn't
	   react while one is open, and a click there, or Escape, closes it. */
	void openPopup(std::string name);
	// The one that is open stays below, and is back when this one closes.  Draw that one first.
	void openPopupOnTop(std::string name);
	void closePopup() { popup_ = std::exchange(popupBelow_, {}); }
	void closeAllPopups()
	{
		popup_.clear();
		popupBelow_.clear();
	}
	bool isPopupOpen(std::string_view name = {}) const
	{
		return name.empty() ? !popup_.empty() : popup_ == name || popupBelow_ == name;
	}
	// Draws the content from its top left corner, and returns the height it took.  The popup
	// has the height of its content, and is moved to stay in the window.
	using Content = std::function<float(float x, float y, float width)>;
	enum class Grows
	{
		Down, // y is its top
		Up	  // y is its bottom
	};
	void popup(std::string_view name, float x, float y, float width, const Content &content,
			   Grows grows = Grows::Down);

private:
	/* A popup that was just opened doesn't react to the click that opened it, nor before its
	   place is known */
	bool reacts() const { return isInPopup_ ? isPopupReady_ : popupBefore_.empty(); }

	ImFont *fonts_[static_cast<int>(Font::Count)] = {};
	ImDrawList *draw_ = nullptr;
	std::string popup_, popupBefore_; // now, and when the frame began
	std::string popupBelow_;		  // under popup_
	bool isInPopup_ = false, isPopupReady_ = false;
	std::map<std::string, float, std::less<>> popupHeights_;
};
} // namespace desk
