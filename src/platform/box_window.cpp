/*
	box_window.cpp
*/

#include "platform/box_window.h"
#include "platform/common/mac_disk_box.h"
#include "platform/disk_pictures.h"
#include "platform/ui_script.h"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace desk;

static constexpr float kMargin = 18, kTop = 18, kGap = 12;
static constexpr float kOfferHeight = 30, kDrivePitch = kDriveHeight + kOfferHeight + 8;
static constexpr float kDisksLeft = kMargin + kDriveWidth + 2 * kGap;
static constexpr float kCellWidth = kDiskWidth + 11, kCellHeight = kDiskHeight + 32;
static constexpr float kBottom = 108; // two checkboxes, and a button or a message
static constexpr size_t kMostRows = 4;

static size_t PerRow()
{
	return TheDiskBox().disks().size() <= 6 ? 3 : 4;
}

static size_t Rows()
{
	return (TheDiskBox().disks().size() + PerRow() - 1) / PerRow();
}

static int Width()
{
	return static_cast<int>(kDisksLeft + static_cast<float>(PerRow()) * kCellWidth - (kCellWidth - kDiskWidth) + kMargin);
}

/* When there are more, the next one is half visible, to show that the wheel gets there */
static float RowsInView(size_t count)
{
	return count > kMostRows ? kMostRows + 0.45f : static_cast<float>(std::max<size_t>(count, 1));
}

static int Height()
{
	const float disks = RowsInView(Rows()) * kCellHeight + kBottom;
	const float drives = RowsInView(TheDiskBox().drives().size()) * kDrivePitch;
	return static_cast<int>(kTop + std::max(disks, drives));
}

static DiskLook LookOf(const DiskBox::Disk &disk, bool isAway)
{
	return {disk.label, disk.sizeKB, disk.isCd, isAway};
}

/* ── The window ───────────────────────────────────────── */

/* On the right of the Mac, or on its left.  If there is no place, the Mac moves as far as needed. */
static void PlaceBeside(SDL_Window *mac, SDL_Window *box, int width)
{
	static constexpr int kSpace = 12;
	int x = 0, y = 0, macWidth = 0;
	SDL_Rect screen;
	if (!SDL_GetWindowPosition(mac, &x, &y) || !SDL_GetWindowSize(mac, &macWidth, nullptr) ||
		!SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(mac), &screen))
		return;
	const int right = screen.x + screen.w, needed = width + kSpace;
	if (x + macWidth + needed > right && x - needed >= screen.x)
	{
		SDL_SetWindowPosition(box, x - needed, y);
		return;
	}
	const int macX = std::max(screen.x, std::min(x, right - needed - macWidth));
	if (macX != x) SDL_SetWindowPosition(mac, macX, y);
	SDL_SetWindowPosition(box, std::min(macX + macWidth + kSpace, right - width), y);
}

std::string BoxWindow::open(const std::string &macName, SDL_Window *mac)
{
	const bool isScripted = UiScript::get().isActive();
	if (isOpen())
	{
		if (!isScripted) SDL_RaiseWindow(window_.sdl());
		return {};
	}
	width_ = Width();
	height_ = Height();
	const std::string problem = window_.open(("Disks of " + macName).c_str(), width_, height_, isScripted);
	if (!problem.empty()) return "The box of disks can't be opened: " + problem + ".";
	ui_ = {};
	drag_ = {};
	mac_ = mac;
	isMacWanted_ = false;
	diskCount_ = TheDiskBox().disks().size();
	if (!isScripted) PlaceBeside(mac, window_.sdl(), width_);
	return {};
}

void BoxWindow::close()
{
	window_.close();
}

bool BoxWindow::handleEvent(const SDL_Event &event)
{
	if (!isOpen() || SDL_GetWindowFromEvent(&event) != window_.sdl()) return false;
	if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
	{
		TheDiskBox().chooseNone();
		close();
		return true;
	}
	/* As if it was dropped on the Mac */
	if (event.type == SDL_EVENT_DROP_FILE) return false;
	if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
	{
		/* Without the focus, it forgot where the mouse is */
		SDL_Event motion{};
		motion.motion = {.type = SDL_EVENT_MOUSE_MOTION, .windowID = event.button.windowID, .x = event.button.x, .y = event.button.y};
		window_.handleEvent(motion);
	}
	window_.handleEvent(event);
	if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) isMacWanted_ = true;
	return true;
}

/* A dropped disk needs a place, and is at the end */
void BoxWindow::fit()
{
	const size_t count = TheDiskBox().disks().size();
	if (count != diskCount_) diskScroll_ = static_cast<float>(Rows()) * kCellHeight;
	diskCount_ = count;
	if (Width() == width_ && Height() == height_) return;
	width_ = Width();
	height_ = Height();
	SDL_SetWindowSize(window_.sdl(), width_, height_);
}

bool BoxWindow::update(bool followsScript)
{
	/* The Mac comes first: no more often than a display shows it */
	static constexpr uint64_t kFrameMs = 16;
	if (!isOpen() || SDL_GetTicks() - lastFrame_ < kFrameMs) return false;
	lastFrame_ = SDL_GetTicks();

	UiScript &script = UiScript::get();
	fit();
	window_.prepare(ui_);
	window_.beginFrame();
	if (followsScript) script.nextFrame();
	if (std::string shot = script.takeShot(); !shot.empty()) window_.capture(std::move(shot));
	window_.newFrame();
	ui_.begin();
	draw();
	ui_.end();
	/* There is nothing to type here.  Only once the click is done: without the focus, there is no mouse. */
	const bool isDone = !drag_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left);
	window_.endFrame();
	if (isMacWanted_ && isDone)
	{
		isMacWanted_ = false;
		if (!script.isActive()) SDL_RaiseWindow(mac_);
	}
	return std::exchange(wantsToAdd_, false);
}

/* ── What it shows ────────────────────────────────────── */

void BoxWindow::draw()
{
	const float width = static_cast<float>(width_), height = static_cast<float>(height_);
	ui_.draw()->AddRectFilled({0, 0}, {width, height}, kCream);
	driveUnderMouse_ = {};
	drawDrives(height);
	const float line = kDisksLeft - kGap;
	ui_.draw()->AddLine({line, kTop}, {line, height - kTop}, kLine);
	drawDisks(height - kBottom);
	drawBottom(height - kBottom);
	drawDrag();
	if (drag_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) endDrag();
}

/* How far the content of a view is moved up, with the wheel over it */
float BoxWindow::scrolled(float &scroll, const Rect &view, float height)
{
	static constexpr float kWheelStep = 24;
	if (ImGui::IsMousePosValid() && view.contains(ImGui::GetMousePos()))
		scroll -= ImGui::GetIO().MouseWheel * kWheelStep;
	scroll = std::clamp(scroll, 0.0f, std::max(0.0f, height - view.h));
	return std::round(scroll);
}

void BoxWindow::drawDrives(float height)
{
	const size_t count = TheDiskBox().drives().size();
	const Rect view{0, 0, kDisksLeft - kGap, height};
	const float up = scrolled(driveScroll_, view, kTop + static_cast<float>(count) * kDrivePitch);
	ui_.draw()->PushClipRect({view.x, view.y}, {view.right(), view.bottom()}, true);
	for (size_t i = 0; i < count; i++)
	{
		const float y = kTop + static_cast<float>(i) * kDrivePitch - up;
		if (y + kDrivePitch > 0 && y < height) drawDrive(i, {kMargin, y, kDriveWidth, kDriveHeight});
	}
	ui_.draw()->PopClipRect();
}

void BoxWindow::drawDrive(size_t index, const Rect &place)
{
	const DiskBox &box = TheDiskBox();
	const DiskBox::Drive &drive = box.drives()[index];
	const DiskBox::Offer offer = box.offerOf(index);
	const bool isDragging = drag_ && drag_->hasMoved;
	const bool isTarget = isDragging && box.canRead(index, drag_->disk);
	const bool isShown = shownDrive_ == index && SDL_GetTicks() < shownUntil_;
	Rect rect = place;
	if (offer != DiskBox::Offer::None) rect.h += kOfferHeight;
	DiskLook inside;
	if (drive.disk) inside = LookOf(box.disks()[*drive.disk], false);
	DrawDrive(ui_, rect,
			  {drive.name, drive.largestKB, drive.isCd, drive.disk ? &inside : nullptr,
			   offer != DiskBox::Offer::None || isTarget || isShown});
	const Rect target{rect.x, rect.y, rect.w, kDrivePitch}; // no gap for a disk to fall in
	if (ImGui::IsMousePosValid() && target.contains(ImGui::GetMousePos())) driveUnderMouse_ = index;
	if (offer == DiskBox::Offer::None) return;
	const char *label = offer == DiskBox::Offer::Insert ? "Insert here" : "Try to eject";
	const Rect button{rect.x + 12, place.bottom() + 1, rect.w - 24, 23};
	const bool isNamed = ui_.area(drive.name + ": " + label, button).isClicked; // for a script
	if (ui_.button(label, button, true) || isNamed) ClickDrive(index);
}

void BoxWindow::drawDisks(float height)
{
	const size_t count = TheDiskBox().disks().size();
	const Rect view{kDisksLeft - kGap / 2, kTop - 8, static_cast<float>(width_) - kDisksLeft + kGap / 2, height - kTop + 8};
	const float up = scrolled(diskScroll_, view, 8 + static_cast<float>(Rows()) * kCellHeight);
	ui_.draw()->PushClipRect({view.x, view.y}, {view.right(), view.bottom()}, true);
	for (size_t i = 0; i < count && i < TheDiskBox().disks().size(); i++)
	{
		const float x = kDisksLeft + static_cast<float>(i % PerRow()) * kCellWidth;
		const float y = kTop + static_cast<float>(i / PerRow()) * kCellHeight - up;
		if (y + kDiskHeight > view.y && y < view.bottom()) drawDisk(i, x, y, view);
	}
	ui_.draw()->PopClipRect();
}

void BoxWindow::showDrive(size_t index)
{
	static constexpr uint64_t kShownMs = 900;
	shownDrive_ = index;
	shownUntil_ = SDL_GetTicks() + kShownMs;
}

void BoxWindow::drawDisk(size_t index, float x, float y, const Rect &view)
{
	const DiskBox &box = TheDiskBox();
	const DiskBox::Disk &disk = box.disks()[index];
	const Rect rect{x, y, kDiskWidth, kDiskHeight};
	const bool isDragged = drag_ && drag_->disk == index && drag_->hasMoved;
	/* Only the part that isn't under the checkboxes.  A script has no mouse. */
	const bool isScripted = UiScript::get().hasMouse();
	const bool isClicked = ui_.area(disk.label, rect).isClicked && (isScripted || view.contains(ImGui::GetMousePos()));
	DrawDisk(ui_, x, y, LookOf(disk, disk.drive || isDragged));
	if (disk.drive)
	{
		const std::string &name = box.drives()[*disk.drive].name;
		const float width = std::min(kCellWidth - 2, ui_.widthOf(name, Font::Small) + 26);
		const float left = x + (kDiskWidth - width) / 2, top = y + kDiskHeight + 5;
		ui_.draw()->AddRectFilled({left, top}, {left + width, top + 17}, Rgb(0xe4d9c0), 8);
		ui_.draw()->AddCircleFilled({left + 10, top + 8.5f}, 3.2f, kLed, 16);
		ui_.text(left + 18, top + (17 - ui_.lineHeight(Font::Small)) / 2, name, Font::Small, kQuiet, width - 22);
		if (isClicked) showDrive(*disk.drive);
		return;
	}
	if (box.chosen() == index) ui_.draw()->AddRect({x - 5, y - 5}, {rect.right() + 5, rect.bottom() + 5}, kAction, 8, 0, 2.4f);
	if (!box.isReadable(index)) DrawRefusal(ui_, x, y);
	if (!isClicked) return;
	if (isScripted) // nothing to release
		ClickDisk(index);
	else
		drag_ = Drag{index, ImGui::GetMousePos()};
}

/* ── Dragging a disk ──────────────────────────────────── */

void BoxWindow::drawDrag()
{
	static constexpr float kLeast = 5;
	if (!drag_ || !ImGui::IsMousePosValid()) return;
	const ImVec2 mouse = ImGui::GetMousePos();
	if (std::hypot(mouse.x - drag_->from.x, mouse.y - drag_->from.y) > kLeast) drag_->hasMoved = true;
	if (drag_->hasMoved)
		DrawDisk(ui_, mouse.x - kDiskWidth / 2, mouse.y - kDiskHeight / 2, LookOf(TheDiskBox().disks()[drag_->disk], false));
}

void BoxWindow::endDrag()
{
	const Drag drag = *std::exchange(drag_, {});
	if (!drag.hasMoved)
		ClickDisk(drag.disk);
	else if (driveUnderMouse_)
		DragDisk(drag.disk, *driveUnderMouse_);
}

/* ── Below the disks ──────────────────────────────────── */

void BoxWindow::drawBottom(float y)
{
	DiskBox &box = TheDiskBox();
	if (ui_.checkbox("Insert the disk that the Mac asks for", kDisksLeft, y + 4, box.insertsAsked()))
		box.setInsertsAsked(!box.insertsAsked());
	if (ui_.checkbox("When one comes out, insert the next", kDisksLeft, y + 28, box.insertsNext()))
		box.setInsertsNext(!box.insertsNext());

	const std::string message = box.message();
	const Rect note{kDisksLeft, y + 58, static_cast<float>(width_) - kDisksLeft - kMargin, 32};
	if (message.empty())
	{
		wantsToAdd_ = ui_.button("Add a disk…", note);
		return;
	}
	ui_.draw()->AddRectFilled({note.x, note.y}, {note.right(), note.bottom()}, kNote, 6);
	ui_.text(note.x + 12, note.y + (note.h - ui_.lineHeight(Font::Body)) / 2, message, Font::Body, kInk, note.w - 24);
}
