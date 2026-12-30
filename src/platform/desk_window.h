/*
	desk_window.h — a window drawn with ImGui: the launcher, and the edit panel

	Each has its own GL and ImGui contexts, so one can be open beside the window of a Mac.
*/

#pragma once

#include "core/monitor_sizes.h"

#include <SDL3/SDL.h>
#include <functional>
#include <string>

struct ImGuiContext;
namespace desk
{
class Ui;
}

// What was drawn in the current GL context, as a PNG.  Before the buffers are swapped.
void SaveFrame(const std::string &path, int width, int height);

// What a Mac II with a Multiple Scan monitor will be offered, or 0 × 0
MonitorSize HostScreenSize();

class DeskWindow
{
public:
	DeskWindow() = default;
	~DeskWindow() { close(); }
	DeskWindow(const DeskWindow &) = delete;
	DeskWindow &operator=(const DeskWindow &) = delete;

	// Returns why it can't be done, or an empty string.  A hidden one is for scripts.
	std::string open(const char *title, int width, int height, bool isHidden = false);
	void close();
	bool isOpen() const { return window_ != nullptr; }
	SDL_Window *sdl() const { return window_; }
	SDL_WindowID id() const { return window_ ? SDL_GetWindowID(window_) : 0; }
	float scale() const; // pixels per point

	void handleEvent(const SDL_Event &event);

	// Something for the contexts of the window, outside a frame
	void with(const std::function<void()> &action);
	// Before each frame: loads the fonts, again if the window went to another kind of display
	void prepare(desk::Ui &ui);

	// Between the first two, input can be added.  What is drawn comes after the second.  The
	// contexts of the caller come back at the end.
	void beginFrame();
	void newFrame();
	void endFrame();
	// The next frame goes to a PNG too
	void capture(std::string path) { capturePath_ = std::move(path); }

private:
	void enter();
	void leave();

	SDL_Window *window_ = nullptr;
	SDL_GLContext gl_ = nullptr;
	ImGuiContext *imgui_ = nullptr;
	std::string capturePath_;
	float fontScale_ = 0;

	SDL_Window *otherWindow_ = nullptr;
	SDL_GLContext otherGl_ = nullptr;
	ImGuiContext *otherImgui_ = nullptr;
};
