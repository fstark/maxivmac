/*
	ui_script.h — --ui-script=FILE: drives the windows without showing them

	For the tests, and for the pictures in the docs.  One command per line:

	  click NAME     what has this name in the launcher or the panel
	  pointer        from now on, "click" moves the real mouse of ImGui and presses its button
	  hover NAME     the same, with the mouse only over it
	  expect NAME    fails if nothing has this name
	  absent NAME    fails if something does
	  type TEXT      in the field that is edited
	  key NAME       Enter, Escape, Backspace...
	  action NAME    in a running Mac: keep, panel, box, close box, overlay or restart
	  macs FILE      the Macs that the launcher starts get this script
	  choose PATH    in the next file dialog
	  drop X Y PATH  a file on the window
	  answer yes|no  to the next question.  Boxes are printed instead of shown.
	  wait MS
	  after FILE     waits until this file is there: a debugger script made it, for example
	  shot PNG       the window as it is now, or that of the Mac if the panel is closed
	  quit

	A command that can't be done ends the program with status 1.
*/

#pragma once

#include <SDL3/SDL.h>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

class UiScript
{
public:
	static UiScript &get();

	// Returns the problem, or an empty string
	std::string load(const std::string &path);
	bool isActive() const { return isActive_; }

	// At the start of each frame.  Types and presses keys in the current ImGui context.
	void nextFrame();
	bool wantsQuit() const { return wantsQuit_; }
	std::string takeShot() { return std::exchange(shot_, {}); }
	std::string takeAction() { return std::exchange(action_, {}); }
	const std::string &scriptOfMacs() const { return scriptOfMacs_; }
	std::string takeChoice() { return std::exchange(choice_, {}); }
	bool takeAnswer() { return std::exchange(answer_, false); }

	// Called for everything that has a name, each time it is drawn
	enum class Mouse
	{
		Away,
		Over,
		Clicks
	};
	Mouse mouseOn(std::string_view name, float x, float y);
	// Or the mouse is that of ImGui
	bool hasMouse() const { return isActive_ && !hasPointer_; }

private:
	struct Command
	{
		std::string verb, argument;
	};
	void run(const Command &command);
	[[noreturn]] void fail(const std::string &reason);
	bool isWaiting();

	bool isActive_ = false, wantsQuit_ = false, answer_ = false, hasPointer_ = false;
	std::deque<Command> commands_;
	std::optional<Command> pointing_; // click, hover, expect or absent
	int pointingFrames_ = 0;
	bool isFound_ = false;
	std::string hovered_, shot_, action_, scriptOfMacs_, choice_;
	uint64_t waitUntil_ = 0;
	std::string waitFor_; // a file
};

// Boxes, printed if there is a script
void ShowBox(SDL_Window *window, const char *title, const char *message);
// Two buttons, "action" and Cancel, which is the default.  True for the action.
bool AskBox(SDL_Window *window, const char *title, const char *message, const char *action);
