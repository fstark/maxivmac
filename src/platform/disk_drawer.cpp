/*
	disk_drawer.cpp
*/

#include "platform/disk_drawer.h"
#include "platform/common/mac_disk_box.h"
#include "platform/disk_pictures.h"
#include "platform/ui_script.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace desk;

static constexpr uint64_t kSlideMs = 200;
static constexpr float kEdge = 12, kPadding = 24, kWidest = 1000;
static constexpr float kHeader = 44, kCardHeight = kHeader + kDriveHeight + 50;
static constexpr float kDriveGap = 14, kNarrowDrive = 108, kSection = 32;
static constexpr float kDiskPitch = kDiskWidth + 18, kOptionsWidth = 262, kOptionGap = 30;
static constexpr float kWideEnough = 820;
static constexpr float kHalo = 7; // around a chosen disk

static constexpr const char *kAskedLabel = "Insert the disk that the Mac asks for";
static constexpr const char *kNextLabel = "When one comes out, insert the next";

static DiskLook LookOf(const DiskBox::Disk &disk, bool isAway)
{
	return {disk.label, disk.sizeKB, disk.isCd, isAway};
}

/* ── It slides ────────────────────────────────────────── */

/* From where it is, if it was still moving */
void DiskDrawer::slide(bool isOpening)
{
	const float done = isOpening ? shown() : 1 - shown();
	const auto spent = static_cast<uint64_t>((1 - std::cbrt(1 - done)) * static_cast<float>(kSlideMs));
	slideFrom_ = SDL_GetTicks() - spent;
}

void DiskDrawer::open(DiskNotices::Drawer how)
{
	closeAt_ = 0;
	if (!isOpen())
	{
		slide(true);
		diskCount_ = TheDiskBox().disks().size();
		drag_ = {};
	}
	state_ = how;
}

void DiskDrawer::close()
{
	if (!isOpen()) return;
	slide(false);
	state_ = DiskNotices::Drawer::Closed;
	closeAt_ = 0;
	drag_ = {};
	hasMouse_ = false;
}

void DiskDrawer::closeSoon()
{
	static constexpr uint64_t kSeenMs = 550;
	if (isOpen() && closeAt_ == 0) closeAt_ = SDL_GetTicks() + kSeenMs;
}

/* 0: below the window, 1: open */
float DiskDrawer::shown() const
{
	const float time = std::min(1.0f, static_cast<float>(SDL_GetTicks() - slideFrom_) / static_cast<float>(kSlideMs));
	const float left = (1 - time) * (1 - time) * (1 - time);
	return isOpen() ? 1 - left : left;
}

bool DiskDrawer::isVisible() const
{
	return isOpen() || (slideFrom_ != 0 && SDL_GetTicks() - slideFrom_ < kSlideMs);
}

/* ── A frame ──────────────────────────────────────────── */

bool DiskDrawer::draw(Ui &ui, const std::string &key)
{
	if (drag_ || TheDiskBox().chosen()) closeAt_ = 0; // the user isn't done
	if (closeAt_ != 0 && SDL_GetTicks() >= closeAt_) close();
	if (!isVisible()) return false;
	ui_ = &ui;
	const ImVec2 screen = ImGui::GetIO().DisplaySize;
	const float width = std::min(screen.x - 2 * kEdge, kWidest);
	const float y = screen.y - (kCardHeight + kEdge) * shown();
	const Rect card{std::round((screen.x - width) / 2), std::round(y), width, kCardHeight};

	ui.beginOver("##drawer", card, Ui::Clicks::Here);
	ui.card(card, 16);
	hasMouse_ = isOpen() && ImGui::IsMousePosValid() && card.contains(ImGui::GetMousePos());
	driveUnderMouse_ = {};
	view_ = card;
	const bool isWide = card.w > kWideEnough; // for the options at the top, or after the disks
	drawHeader(card, key, isWide);
	const float left = drawDrives(card) + kSection;
	drawDisks({left - kHalo, card.y + kHeader - kHalo, card.right() - kPadding / 2 - left + kHalo, kCardHeight - kHeader + kHalo},
			  !isWide);
	drawDrag();
	if (ImGui::GetIO().AppFocusLost) forgetDrag();
	if (drag_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) endDrag();
	ui.end();
	return std::exchange(wantsToAdd_, false);
}

/* A script has no mouse, and sees everything */
bool DiskDrawer::canClick() const
{
	return isOpen() && (UiScript::get().hasMouse() || view_.contains(ImGui::GetMousePos()));
}

static std::string Advice()
{
	const DiskBox &box = TheDiskBox();
	if (std::string message = box.message(); !message.empty()) return message;
	if (box.disks().empty()) return "No disks yet";
	const bool isAnyHere = std::ranges::any_of(box.disks(), [](const DiskBox::Disk &disk) { return !disk.drive; });
	return isAnyHere ? "Choose a disk" : "Every disk is in a drive";
}

void DiskDrawer::drawHeader(const Rect &card, const std::string &key, bool hasOptions)
{
	const float y = card.y + 15, keyWidth = ui_->widthOf(key, Font::Small);
	const float asked = 23 + ui_->widthOf(kAskedLabel, Font::Small) + kOptionGap;
	float right = card.right() - kPadding - keyWidth;
	ui_->text(right, y, key, Font::Small, kQuiet);
	right -= kOptionGap;
	if (hasOptions)
	{
		right -= asked + 23 + ui_->widthOf(kNextLabel, Font::Small);
		drawOptions(right, y, asked, 0);
	}
	ui_->text(card.x + kPadding, y, Advice(), Font::Body, kInk, right - card.x - kPadding - 12);
}

/* How far the content of a view is moved to the left, with the wheel over it */
float DiskDrawer::scrolled(float &scroll, const Rect &view, float width)
{
	static constexpr float kWheelStep = 28;
	const ImGuiIO &io = ImGui::GetIO();
	if (ImGui::IsMousePosValid() && view.contains(ImGui::GetMousePos()))
		scroll -= (io.MouseWheel + io.MouseWheelH) * kWheelStep;
	scroll = std::clamp(scroll, 0.0f, std::max(0.0f, width - view.w));
	return std::round(scroll);
}

/* ── The drives ───────────────────────────────────────── */

float DiskDrawer::drawDrives(const Rect &card)
{
	const size_t count = TheDiskBox().drives().size();
	const auto drives = static_cast<float>(count);
	const float most = card.w / 2 - kPadding / 3;
	const float width = std::clamp((most - (drives - 1) * kDriveGap) / drives, kNarrowDrive, kDriveWidth);
	const float all = drives * (width + kDriveGap) - kDriveGap;
	view_ = {card.x + kPadding - kHalo, card.y, std::min(all, most) + 2 * kHalo, card.h};
	const float from = card.x + kPadding - scrolled(driveScroll_, view_, all + 2 * kHalo);
	ui_->draw()->PushClipRect({view_.x, view_.y}, {view_.right(), view_.bottom()}, true);
	for (size_t i = 0; i < count; i++)
		drawDrive(i, {from + static_cast<float>(i) * (width + kDriveGap), card.y + kHeader, width, kDriveHeight});
	ui_->draw()->PopClipRect();
	return view_.right() - kHalo;
}

void DiskDrawer::drawDrive(size_t index, const Rect &rect)
{
	const DiskBox &box = TheDiskBox();
	const DiskBox::Drive &drive = box.drives()[index];
	const DiskBox::Offer offer = box.offerOf(index);
	const bool isTarget = drag_ && drag_->hasMoved && box.canRead(index, drag_->disk);
	const bool isShown = shownDrive_ == index && SDL_GetTicks() < shownUntil_;
	DiskLook inside;
	if (drive.disk) inside = LookOf(box.disks()[*drive.disk], false);
	DrawDrive(*ui_, rect,
			  {drive.name, drive.largestKB, drive.isCd, drive.disk ? &inside : nullptr,
			   offer != DiskBox::Offer::None || isTarget || isShown});
	const Rect target{rect.x - kDriveGap / 2, view_.y, rect.w + kDriveGap, view_.h}; // no gap for a disk to fall in
	if (ImGui::IsMousePosValid() && view_.contains(ImGui::GetMousePos()) && target.contains(ImGui::GetMousePos()))
		driveUnderMouse_ = index;
	if (offer == DiskBox::Offer::None) return;
	const char *label = offer == DiskBox::Offer::Insert ? "Insert here" : "Try to eject";
	const Rect button{rect.x, rect.bottom() + 8, rect.w, 26};
	const bool isNamed = ui_->area(drive.name + ": " + label, button).isClicked; // for a script
	if ((ui_->button(label, button, true) || isNamed) && canClick()) ClickDrive(index);
}

void DiskDrawer::showDrive(size_t index)
{
	static constexpr uint64_t kShownMs = 900;
	shownDrive_ = index;
	shownUntil_ = SDL_GetTicks() + kShownMs;
}

/* ── The disks ────────────────────────────────────────── */

/* It fades where there is more */
static void DrawFade(ImDrawList *draw, const Rect &view, bool isMoreLeft, bool isMoreRight)
{
	static constexpr float kFade = 36;
	const ImU32 clear = kCard & ~IM_COL32_A_MASK;
	if (isMoreLeft)
		draw->AddRectFilledMultiColor({view.x, view.y}, {view.x + kFade, view.bottom()}, kCard, clear, clear, kCard);
	if (isMoreRight)
		draw->AddRectFilledMultiColor({view.right() - kFade, view.y}, {view.right(), view.bottom()}, clear, kCard, kCard, clear);
}

/* It may have been chosen with a drop on the Mac */
void DiskDrawer::showChosen(float viewWidth)
{
	const auto chosen = TheDiskBox().chosen();
	if (std::exchange(lastChosen_, chosen) == chosen || !chosen) return;
	const float x = static_cast<float>(*chosen) * kDiskPitch;
	diskScroll_ = std::min(std::max(diskScroll_, x + 2 * kDiskPitch - viewWidth), x - 20);
}

void DiskDrawer::drawDisks(const Rect &view, bool hasOptions)
{
	const size_t count = TheDiskBox().disks().size();
	const float width = kHalo + static_cast<float>(count + 1) * kDiskPitch + (hasOptions ? kOptionsWidth : 0);
	if (count != diskCount_) diskScroll_ = static_cast<float>(count) * kDiskPitch - view.w + kDiskPitch; // the one that was added
	diskCount_ = count;
	showChosen(view.w);
	view_ = view;
	const float moved = scrolled(diskScroll_, view, width);
	const float from = view.x + kHalo - moved, y = view.y + kHalo;
	ui_->draw()->PushClipRect({view.x, view.y}, {view.right(), view.bottom()}, true);
	for (size_t i = 0; i < count && i < TheDiskBox().disks().size(); i++)
		drawDisk(i, from + static_cast<float>(i) * kDiskPitch, y);
	drawAdd(from + static_cast<float>(count) * kDiskPitch, y);
	if (hasOptions) drawOptions(from + static_cast<float>(count + 1) * kDiskPitch, y + 14, 0, 30);
	DrawFade(ui_->draw(), view, moved > 0, moved < std::round(width - view.w));
	ui_->draw()->PopClipRect();
}

/* The name of its drive, below it */
static void DrawPlace(Ui &ui, float x, float y, const std::string &name)
{
	const float width = std::min(kDiskPitch - 4, ui.widthOf(name, Font::Small) + 13);
	const float left = x + (kDiskWidth - width) / 2, top = y + kDiskHeight + 7;
	ui.draw()->AddCircleFilled({left + 3, top + ui.lineHeight(Font::Small) / 2}, 3, kLed, 16);
	ui.text(left + 12, top, name, Font::Small, kQuiet, width - 12);
}

void DiskDrawer::drawDisk(size_t index, float x, float y)
{
	const DiskBox &box = TheDiskBox();
	const DiskBox::Disk &disk = box.disks()[index];
	const Rect rect{x, y, kDiskWidth, kDiskHeight};
	const bool isDragged = drag_ && drag_->disk == index && drag_->hasMoved;
	const bool isClicked = ui_->area(disk.label, rect).isClicked && canClick();
	DrawDisk(*ui_, x, y, LookOf(disk, disk.drive || isDragged));
	if (disk.drive)
	{
		DrawPlace(*ui_, x, y, box.drives()[*disk.drive].name);
		if (isClicked) showDrive(*disk.drive);
		return;
	}
	if (box.chosen() == index)
	{
		const Rect halo = rect.grown(kHalo - 2);
		ui_->draw()->AddRect({halo.x, halo.y}, {halo.right(), halo.bottom()}, kAction, 9, 0, 2);
	}
	if (!box.isReadable(index)) DrawRefusal(*ui_, x, y);
	if (!isClicked) return;
	if (UiScript::get().hasMouse()) // nothing to release
		ClickDisk(index);
	else
		drag_ = Drag{index, ImGui::GetMousePos()};
}

void DiskDrawer::drawAdd(float x, float y)
{
	const Rect rect{x, y, kDiskWidth, kDiskHeight};
	const Mouse mouse = ui_->area("Add a disk…", rect);
	const ImU32 color = mouse.isOver && canClick() ? kInk : kQuiet;
	ui_->dashes(rect, 8, kSoftLine);
	ui_->text(x, y + 26, "Add", Font::Small, color, kDiskWidth, Align::Center);
	ui_->text(x, y + 42, "a disk…", Font::Small, color, kDiskWidth, Align::Center);
	if (mouse.isClicked && canClick()) wantsToAdd_ = true;
}

void DiskDrawer::drawOptions(float x, float y, float dx, float dy)
{
	DiskBox &box = TheDiskBox();
	if (ui_->checkbox(kAskedLabel, x, y, box.insertsAsked(), Font::Small) && canClick())
		box.setInsertsAsked(!box.insertsAsked());
	if (ui_->checkbox(kNextLabel, x + dx, y + dy, box.insertsNext(), Font::Small) && canClick())
		box.setInsertsNext(!box.insertsNext());
}

/* ── Dragging a disk ──────────────────────────────────── */

void DiskDrawer::drawDrag()
{
	static constexpr float kLeast = 5;
	if (!drag_ || !ImGui::IsMousePosValid()) return;
	const ImVec2 mouse = ImGui::GetMousePos();
	if (std::hypot(mouse.x - drag_->from.x, mouse.y - drag_->from.y) > kLeast) drag_->hasMoved = true;
	if (!drag_->hasMoved) return;
	ui_->draw()->PushClipRectFullScreen();
	DrawDisk(*ui_, mouse.x - kDiskWidth / 2, mouse.y - kDiskHeight / 2, LookOf(TheDiskBox().disks()[drag_->disk], false));
	ui_->draw()->PopClipRect();
}

void DiskDrawer::endDrag()
{
	const Drag drag = *std::exchange(drag_, {});
	if (!drag.hasMoved)
		ClickDisk(drag.disk);
	else if (driveUnderMouse_)
		DragDisk(drag.disk, *driveUnderMouse_);
}
