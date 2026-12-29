/*
	running_panel.h — the edit panel of a Mac that is on, in a window beside it
*/

#pragma once

#include "platform/desk_ui.h"
#include "platform/desk_window.h"
#include "platform/machine_panel.h"

#include <SDL3/SDL.h>
#include <optional>
#include <string>

class RunningPanel
{
public:
	// "edit" is the machine as it is now.  Returns the problem, or an empty string.  If it is
	// already open, it only comes to the front.
	std::string open(MachineEdit edit);
	void close();
	bool isOpen() const { return panel_.has_value(); }
	bool hasFocus() const { return isOpen() && SDL_GetKeyboardFocus() == window_.sdl(); }
	// Asks if something isn't saved
	bool canClose();

	// True if it was for this window
	bool handleEvent(const SDL_Event &event);

	struct Saved
	{
		MacFileEntry before, after;
	};
	// Draws a frame when it is time to.  Returns what the user saved, once.
	std::optional<Saved> update();

private:
	DeskWindow window_;
	desk::Ui ui_;
	MachineTextures textures_;
	std::optional<MachinePanel> panel_;
	MacFileEntry before_;
	uint64_t lastFrame_ = 0;
};
