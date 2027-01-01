/*
	box_window.h — the box of disks of a Mac that is on, in a window beside it

	It only shows the box, and passes on what the user does: platform/common/mac_disk_box.h does it.
*/

#pragma once

#include "platform/desk_ui.h"
#include "platform/desk_window.h"

#include <SDL3/SDL.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

class BoxWindow
{
public:
	// Beside the window of the Mac.  Returns the problem, or an empty string.  If it is already
	// open, it only comes to the front.
	std::string open(const std::string &macName, SDL_Window *mac);
	void close();
	bool isOpen() const { return window_.isOpen(); }
	bool hasFocus() const { return isOpen() && SDL_GetKeyboardFocus() == window_.sdl(); }

	// True if it was for this window
	bool handleEvent(const SDL_Event &event);
	// Draws a frame when it is time to.  True if the user wants to add a disk.
	bool update(bool followsScript);

private:
	struct Drag
	{
		size_t disk;
		ImVec2 from;
		bool hasMoved = false;
	};

	void draw();
	void drawDrives(float height);
	void drawDrive(size_t index, const desk::Rect &rect);
	void drawDisks(float height);
	void drawDisk(size_t index, float x, float y, const desk::Rect &view);
	void showDrive(size_t index);
	void drawBottom(float y);
	void drawDrag();
	void endDrag();
	float scrolled(float &scroll, const desk::Rect &view, float height);
	void fit();

	DeskWindow window_;
	SDL_Window *mac_ = nullptr;
	bool isMacWanted_ = false; // after a click here
	desk::Ui ui_;
	uint64_t lastFrame_ = 0;
	float driveScroll_ = 0, diskScroll_ = 0;
	std::optional<Drag> drag_;
	std::optional<size_t> driveUnderMouse_;
	size_t shownDrive_ = 0;
	uint64_t shownUntil_ = 0;
	size_t diskCount_ = 0;
	int width_ = 0, height_ = 0;
	bool wantsToAdd_ = false;
};
