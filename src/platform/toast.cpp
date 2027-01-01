/*
	toast.cpp
*/

#include "platform/toast.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <utility>

using namespace desk;

static constexpr uint64_t kSlideMs = 220, kStayMs = 2600;

void Toast::show(std::string words)
{
	const uint64_t now = SDL_GetTicks();
	if (!isVisible()) from_ = now; // else it is there already
	words_ = std::move(words);
	until_ = now + kStayMs;
}

bool Toast::isVisible() const
{
	return SDL_GetTicks() < until_;
}

/* 0: above the window, 1: in its place */
static float Shown(uint64_t from, uint64_t until)
{
	const uint64_t now = SDL_GetTicks();
	const uint64_t near = std::min(now - from, until > now ? until - now : 0);
	const float left = 1 - std::min(1.0f, static_cast<float>(near) / static_cast<float>(kSlideMs));
	return 1 - left * left * left;
}

void Toast::draw(Ui &ui, const std::string &hint)
{
	static constexpr float kHeight = 36, kTop = 12, kPadding = 18, kGap = 14, kMargin = 10;
	if (!isVisible()) return;
	const float screen = ImGui::GetIO().DisplaySize.x;
	const float hintWidth = ui.widthOf(hint, Font::Small);
	const float most = screen - 2 * (kMargin + kPadding) - kGap - hintWidth;
	const float words = std::min(ui.widthOf(words_, Font::Body) + 1, most);
	const float width = words + kGap + hintWidth + 2 * kPadding;
	const float y = kTop - (kHeight + 2 * kTop) * (1 - Shown(from_, until_));
	const Rect r{(screen - width) / 2, y, width, kHeight};

	ui.beginOver("##toast", r, Ui::Clicks::GoThrough);
	ui.card(r, kHeight / 2);
	(void)ui.area(words_, r); // its name, for a script
	ui.text(r.x + kPadding, r.y + (kHeight - ui.lineHeight(Font::Body)) / 2, words_, Font::Body, kInk, words);
	ui.text(r.right() - kPadding - hintWidth, r.y + (kHeight - ui.lineHeight(Font::Small)) / 2, hint, Font::Small, kQuiet);
	ui.end();
}
