/*
	file_dialog.h — the open dialog of the system

	SDL can answer on another thread, and after the window that asked is gone: the answer waits
	here until poll().  With a --ui-script, "choose PATH" answers instead.
*/

#pragma once

#include <SDL3/SDL.h>
#include <memory>
#include <optional>
#include <string>

class FileDialog
{
public:
	void openImage(SDL_Window *window);
	void openFolder(SDL_Window *window);
	// The path that was chosen, once.  Nothing after Cancel.
	std::optional<std::string> poll();

private:
	struct Answer;
	std::shared_ptr<Answer> expect();
	std::shared_ptr<Answer> answer_; // to the last question
};
