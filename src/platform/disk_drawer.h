/*
	disk_drawer.h — the box of disks of a Mac that is on, over the bottom of its screen

	It only shows the box, and passes on what the user does: platform/common/mac_disk_box.h does it.
*/

#pragma once

#include "platform/common/disk_notices.h"
#include "platform/desk_ui.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

class DiskDrawer
{
public:
	void open(DiskNotices::Drawer how);
	void close();
	// A disk just went in: one sees it there first
	void closeSoon();
	void forgetDrag() { drag_ = {}; }
	DiskNotices::Drawer state() const { return state_; }
	bool isOpen() const { return state_ != DiskNotices::Drawer::Closed; }
	bool isVisible() const; // also while it slides away
	// The mouse is over it: the Mac must not see the click
	bool hasMouse() const { return hasMouse_; }

	// In a frame of the Mac.  True if the user wants to add a disk.
	bool draw(desk::Ui &ui, const std::string &key);

private:
	struct Drag
	{
		size_t disk;
		ImVec2 from;
		bool hasMoved = false;
	};

	void slide(bool isOpening);
	float shown() const;
	void drawHeader(const desk::Rect &card, const std::string &key, bool hasOptions);
	float drawDrives(const desk::Rect &card); // returns where they end
	void drawDrive(size_t index, const desk::Rect &rect);
	void drawDisks(const desk::Rect &view, bool hasOptions);
	void drawDisk(size_t index, float x, float y);
	void drawAdd(float x, float y);
	void drawOptions(float x, float y, float dx, float dy); // the second is at dx, dy of the first
	void showChosen(float viewWidth);
	void drawDrag();
	void endDrag();
	float scrolled(float &scroll, const desk::Rect &view, float width);
	void showDrive(size_t index);
	bool canClick() const;

	DiskNotices::Drawer state_ = DiskNotices::Drawer::Closed;
	desk::Ui *ui_ = nullptr; // during a frame
	uint64_t slideFrom_ = 0, closeAt_ = 0;
	bool hasMouse_ = false, wantsToAdd_ = false;
	float driveScroll_ = 0, diskScroll_ = 0;
	desk::Rect view_{}; // of what is drawn: nothing outside can be clicked
	std::optional<Drag> drag_;
	std::optional<size_t> driveUnderMouse_;
	size_t shownDrive_ = 0;
	uint64_t shownUntil_ = 0;
	std::optional<size_t> lastChosen_;
	size_t diskCount_ = 0;
};
