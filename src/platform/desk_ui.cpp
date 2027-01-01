/*
	desk_ui.cpp
*/

#include "platform/desk_ui.h"
#include "config/mac_file.h"
#include "platform/ui_script.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace desk
{
/* ── Fonts ────────────────────────────────────────────── */

static constexpr struct
{
	float size;
	bool isBold;
} kFonts[] = {{12, false}, {12, true}, {13, false}, {13, true}, {15, false}, {15, true}, {24, true}};

void Ui::loadFonts(float scale)
{
	ImGui::GetIO().Fonts->Clear(); // those of a display with another density
	addFonts(scale);
}

void Ui::addFonts(float scale)
{
	static constexpr ImWchar kRanges[] = {
		0x0020, 0x024F, // Latin
		0x0370, 0x052F, // Greek and Cyrillic, for names
		0x2010, 0x2026, // dashes, quotes, ...
		0x2190, 0x2193, // arrows
		0x2318, 0x2318, // the Command key
		0,
	};
	ImGuiIO &io = ImGui::GetIO();
	for (size_t i = 0; i < std::size(kFonts); i++)
	{
		const std::string path =
			DataPath(kFonts[i].isBold ? "fonts/Inter-SemiBold.ttf" : "fonts/Inter-Regular.ttf");
		std::error_code ec;
		ImFontConfig config;
		config.RasterizerDensity = scale;
		config.OversampleH = 2;
		config.SizePixels = kFonts[i].size;
		fonts_[i] = std::filesystem::exists(path, ec)
						? io.Fonts->AddFontFromFileTTF(path.c_str(), kFonts[i].size, &config, kRanges)
						: nullptr;
		if (!fonts_[i]) fonts_[i] = io.Fonts->AddFontDefault(&config);
	}
}

/* ── Frame ────────────────────────────────────────────── */

void Ui::begin()
{
	popupBefore_ = popup_;
	isInPopup_ = false;
	ImGui::SetNextWindowPos({0, 0});
	ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
	ImGui::Begin("##desk", nullptr,
				 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
					 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
					 ImGuiWindowFlags_NoScrollWithMouse);
	ImGui::PopStyleVar(2);
	draw_ = ImGui::GetWindowDrawList();
	draw_->AddRectFilled({0, 0}, ImGui::GetIO().DisplaySize, kDesk);
}

void Ui::beginOver(const char *name, const Rect &rect, Clicks clicks)
{
	popupBefore_ = popup_;
	isInPopup_ = false;
	ImGui::SetNextWindowPos({rect.x, rect.y});
	ImGui::SetNextWindowSize({rect.w, rect.h});
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
	ImGui::Begin(name, nullptr,
				 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
					 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing |
					 ImGuiWindowFlags_NoScrollWithMouse |
					 (clicks == Clicks::GoThrough ? ImGuiWindowFlags_NoMouseInputs : 0));
	ImGui::PopStyleVar(2);
	draw_ = ImGui::GetWindowDrawList();
}

void Ui::end()
{
	if (!popupBefore_.empty() && popup_ == popupBefore_ && isKeyPressed(ImGuiKey_Escape)) closePopup();
	ImGui::End();
}

/* ── Text ─────────────────────────────────────────────── */

float Ui::widthOf(std::string_view text, Font font) const
{
	ImFont *f = fonts_[static_cast<int>(font)];
	return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text.data(), text.data() + text.size()).x;
}

float Ui::lineHeight(Font font) const
{
	return std::round(kFonts[static_cast<int>(font)].size * 1.4f);
}

/* Without cutting a character of several bytes */
static void DropLastCharacter(std::string &text)
{
	while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80)
		text.pop_back();
	if (!text.empty()) text.pop_back();
}

float Ui::text(float x, float y, std::string_view text, Font font, ImU32 color, float width, Align align)
{
	std::string line(text);
	float w = widthOf(line, font);
	if (width > 0 && w > width)
	{
		while (!line.empty() && widthOf(line + "…", font) > width)
			DropLastCharacter(line);
		line += "…";
		w = widthOf(line, font);
	}
	if (align == Align::Center) x += (width - w) / 2;
	if (align == Align::Right) x += width - w;
	ImFont *f = fonts_[static_cast<int>(font)];
	/* In the middle of its line, on whole points so that it stays sharp */
	const float top = y + (lineHeight(font) - f->FontSize) / 2;
	draw_->AddText(f, f->FontSize, {std::round(x), std::round(top)}, color, line.c_str());
	return w;
}

float Ui::paragraph(float x, float y, float width, const std::string &words, Font font, ImU32 color)
{
	float height = 0;
	std::string line;
	const auto flush = [&]
	{
		text(x, y + height, line, font, color);
		height += lineHeight(font);
		line.clear();
	};
	for (size_t at = 0; at < words.size();)
	{
		const size_t end = std::min(words.find_first_of(" \n", at), words.size());
		std::string word = words.substr(at, end - at);
		/* A path can be longer than a line */
		while (widthOf(word, font) > width)
		{
			if (!line.empty()) flush();
			line = word;
			while (widthOf(line, font) > width)
				DropLastCharacter(line);
			word = word.substr(line.size());
			flush();
		}
		const std::string longer = line.empty() ? word : line + " " + word;
		if (!line.empty() && widthOf(longer, font) > width)
		{
			flush();
			line = word;
		}
		else
			line = longer;
		if (end < words.size() && words[end] == '\n') flush();
		at = end + 1;
	}
	if (!line.empty()) flush();
	return height;
}

/* ── What can be clicked ──────────────────────────────── */

Mouse Ui::area(std::string_view name, const Rect &rect)
{
	Mouse mouse;
	if (!reacts()) return mouse;
	if (UiScript::get().isActive())
	{
		const auto script = UiScript::get().mouseOn(name, rect.x + rect.w / 2, rect.y + rect.h / 2);
		mouse.isClicked = script == UiScript::Mouse::Clicks;
		mouse.isOver = script == UiScript::Mouse::Over;
		if (UiScript::get().hasMouse()) return mouse;
	}
	mouse.isOver = ImGui::IsMousePosValid() && rect.contains(ImGui::GetMousePos());
	mouse.isClicked = mouse.isOver && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	mouse.isDoubleClicked = mouse.isOver && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
	if (mouse.isOver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	return mouse;
}

bool Ui::button(std::string_view label, const Rect &r, bool isMain, bool isEnabled)
{
	const Mouse mouse = isEnabled ? area(label, r) : Mouse{};
	const float rounding = 7;
	const ImVec2 from{r.x, r.y}, to{r.right(), r.bottom()};
	const uint8_t alpha = isEnabled ? 255 : 110;
	if (isMain)
		draw_->AddRectFilled(from, to, mouse.isOver ? kActionOver : Rgb(0x35618f, alpha), rounding);
	else
	{
		if (mouse.isOver) draw_->AddRectFilled(from, to, Rgb(0x7a5c36, 40), rounding);
		draw_->AddRect(from, to, Rgb(0x7a5c36, alpha), rounding);
	}
	const Font font = isMain && r.h > 40 ? Font::LabelBold : isMain ? Font::BodyBold : Font::Body;
	text(r.x + 6, r.y + (r.h - lineHeight(font)) / 2, label, font,
		 isMain ? kWhite : Rgb(0x2a2016, alpha), r.w - 12, Align::Center);
	return mouse.isClicked;
}

bool Ui::link(std::string_view label, float x, float y, float most)
{
	const float all = widthOf(label, Font::Body), width = most > 0 ? std::min(all, most) : all, height = lineHeight(Font::Body);
	const Mouse mouse = area(label, Rect{x, y, width, height}.grown(4));
	const ImU32 color = mouse.isOver ? kRing : kInk;
	text(x, y, label, Font::Body, color, most);
	draw_->AddLine({x, y + height}, {x + width, y + height}, color);
	return mouse.isClicked;
}

bool Ui::checkbox(std::string_view label, float x, float y, bool isOn, Font font)
{
	static constexpr float kBox = 15;
	const float height = lineHeight(font);
	const Mouse mouse = area(label, Rect{x, y, kBox + 8 + widthOf(label, font), height}.grown(4));
	const float top = y + (height - kBox) / 2;
	const ImVec2 from{x, top}, to{x + kBox, top + kBox};
	draw_->AddRectFilled(from, to, isOn ? kAction : kWhite, 3);
	draw_->AddRect(from, to, mouse.isOver ? kRing : kInk, 3);
	if (isOn)
	{
		const ImVec2 tick[] = {{x + 3.5f, top + 7.5f}, {x + 6.5f, top + 10.5f}, {x + 11.5f, top + 4.5f}};
		draw_->AddPolyline(tick, 3, kWhite, 0, 2);
	}
	text(x + kBox + 8, y, label, font, kInk);
	return mouse.isClicked;
}

bool Ui::choice(std::string_view label, std::string_view note, const Rect &r, bool isOn, bool isEnabled,
				Align align)
{
	const Mouse mouse = isEnabled ? area(label, r) : Mouse{};
	const ImVec2 from{r.x, r.y}, to{r.right(), r.bottom()};
	draw_->AddRectFilled(from, to, isOn ? kChosen : mouse.isOver ? Rgb(0xe6d6b8) : kCream, 6);
	if (isOn) draw_->AddRect(from, to, kAction, 6, 0, 1.5f);
	const ImU32 color = isOn || isEnabled ? kInk : Rgb(0xa08c6c);
	const float y = r.y + (r.h - lineHeight(Font::Body)) / 2;
	const float noteWidth = note.empty() ? 0 : widthOf(note, Font::Body) + 10;
	const float padding = align == Align::Center ? 2 : 10;
	text(r.x + padding, y, label, Font::Body, color, r.w - 2 * padding - noteWidth, align);
	if (!note.empty())
		text(r.x + 10, y, note, Font::Body, kQuiet, r.w - 20, Align::Right);
	return mouse.isClicked;
}

static int GrowText(ImGuiInputTextCallbackData *data)
{
	if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
	{
		auto *text = static_cast<std::string *>(data->UserData);
		text->resize(static_cast<size_t>(data->BufTextLen));
		data->Buf = text->data();
	}
	return 0;
}

bool Ui::textField(const char *name, const Rect &r, std::string &text, Font font, bool hasFrame)
{
	ImFont *f = fonts_[static_cast<int>(font)];
	const Mouse mouse = area(name, r);
	if (hasFrame)
	{
		draw_->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, kWhite, 6);
		draw_->AddRect({r.x, r.y}, {r.right(), r.bottom()}, kLine, 6);
	}
	else if (mouse.isOver)
		draw_->AddRectFilled({r.x - 6, r.y}, {r.right(), r.bottom()}, Rgb(0x7a5c36, 30), 6);
	const float padding = hasFrame ? 8 : 0;
	ImGui::SetCursorScreenPos({r.x + padding, r.y});
	ImGui::PushFont(f);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, (r.h - f->FontSize) / 2});
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
	ImGui::PushStyleColor(ImGuiCol_Text, kInk);
	ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, Rgb(0x1f5fd0, 90));
	ImGui::PushItemWidth(r.w - 2 * padding);
	ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1); // the popup already dims it
	ImGui::BeginDisabled(!reacts());
	if (mouse.isClicked && UiScript::get().hasMouse()) ImGui::SetKeyboardFocusHere();
	const bool isChanged = ImGui::InputText(
		(std::string("##") + name).c_str(), text.data(), text.capacity() + 1,
		ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AutoSelectAll, GrowText, &text);
	ImGui::EndDisabled();
	ImGui::PopStyleVar();
	ImGui::PopItemWidth();
	ImGui::PopStyleColor(3);
	ImGui::PopStyleVar(2);
	ImGui::PopFont();
	return isChanged;
}

/* ── Shapes ───────────────────────────────────────────── */

void Ui::card(const Rect &r, float rounding)
{
	draw_->PushClipRectFullScreen();
	for (int i = 14; i > 0; i -= 2)
	{
		const auto size = static_cast<float>(i);
		draw_->AddRectFilled({r.x - size, r.y + 4 - size}, {r.right() + size, r.bottom() + 4 + size}, Rgb(0x1e1408, 10),
							 rounding + size);
	}
	draw_->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, kCard, rounding);
	draw_->PopClipRect();
}

void Ui::ring(const Rect &rect, float rounding)
{
	const Rect r = rect.grown(3.5f);
	draw_->AddRect({r.x, r.y}, {r.right(), r.bottom()}, kRing, rounding + 3, 0, 3);
}

void Ui::dashes(const Rect &r, float rounding, ImU32 color)
{
	static constexpr float kDash = 5, kGap = 4;
	draw_->PathRect({r.x, r.y}, {r.right(), r.bottom()}, rounding);
	const ImVector<ImVec2> path = draw_->_Path;
	draw_->PathClear();
	float phase = 0;
	for (int i = 0; i < path.Size; i++)
	{
		const ImVec2 a = path[i], b = path[(i + 1) % path.Size];
		const float length = std::hypot(b.x - a.x, b.y - a.y);
		for (float at = 0; at < length;)
		{
			const bool isDash = phase < kDash;
			const float step = std::min(length - at, (isDash ? kDash : kDash + kGap) - phase);
			const auto point = [&](float d)
			{ return ImVec2{a.x + (b.x - a.x) * d / length, a.y + (b.y - a.y) * d / length}; };
			if (isDash) draw_->AddLine(point(at), point(at + step), color, 1.5f);
			at += step;
			phase += step;
			if (phase >= kDash + kGap - 0.01f) phase = 0;
		}
	}
}

void Ui::plus(float x, float y, float size)
{
	draw_->AddLine({x - size / 2, y}, {x + size / 2, y}, kInk, 2);
	draw_->AddLine({x, y - size / 2}, {x, y + size / 2}, kInk, 2);
}

/* ── Popups ───────────────────────────────────────────── */

void Ui::openPopup(std::string name)
{
	popupHeights_.erase(name);
	popupBelow_.clear();
	popup_ = std::move(name);
}

void Ui::openPopupOnTop(std::string name)
{
	std::string below = popup_;
	openPopup(std::move(name));
	popupBelow_ = std::move(below);
}

static void DrawPopupFrame(ImDrawList *draw, const Rect &r)
{
	for (int i = 8; i > 0; i--) // a shadow
	{
		const auto size = static_cast<float>(i);
		draw->AddRectFilled({r.x - size, r.y + 6 - size}, {r.right() + size, r.bottom() + 6 + size},
							Rgb(0x321e00, 9), 10 + size);
	}
	draw->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, kPopup, 10);
}

void Ui::popup(std::string_view name, float x, float y, float width, const Content &content, Grows grows)
{
	static constexpr float kPadding = 16, kMargin = 10;
	/* The click that opened it was in this frame */
	const bool isOnTop = popup_ == name && popupBefore_ == name;
	if (!isOnTop && popupBelow_ != name) return;
	const auto known = popupHeights_.find(name);
	const bool isMeasured = known != popupHeights_.end();
	const float height = (isMeasured ? known->second : 0) + 2 * kPadding;
	const ImVec2 screen = ImGui::GetIO().DisplaySize;
	Rect r{x, grows == Grows::Up ? y - height : y, width, height};
	r.x = std::clamp(r.x, kMargin, std::max(kMargin, screen.x - width - kMargin));
	r.y = std::clamp(r.y, kMargin, std::max(kMargin, screen.y - height - kMargin));

	draw_->AddRectFilled({0, 0}, screen, Rgb(0x3c2300, 30));
	if (isMeasured) DrawPopupFrame(draw_, r);

	/* Its first frame only measures it */
	if (!isMeasured) draw_->PushClipRect({0, 0}, {0, 0});
	isInPopup_ = true;
	isPopupReady_ = isMeasured && isOnTop;
	const std::string opened(name);
	const float used = content(r.x + kPadding, r.y + kPadding, width - 2 * kPadding);
	isInPopup_ = false;
	if (!isMeasured) draw_->PopClipRect();
	if (isPopupOpen(opened)) popupHeights_[opened] = used;

	const bool isOutside = !r.contains(ImGui::GetMousePos());
	if (!UiScript::get().hasMouse() && isMeasured && isOutside && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		isOnTop && popup_ == opened)
		closePopup();
}
} // namespace desk
