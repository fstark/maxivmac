/*
	file_dialog.cpp
*/

#include "platform/file_dialog.h"
#include "platform/ui_script.h"

#include <mutex>
#include <utility>

struct FileDialog::Answer
{
	std::mutex mutex;
	std::optional<std::string> path;
};

std::shared_ptr<FileDialog::Answer> FileDialog::expect()
{
	answer_ = std::make_shared<Answer>();
	if (std::string path = UiScript::get().takeChoice(); !path.empty()) answer_->path = std::move(path);
	return answer_;
}

/* "userdata" is a shared_ptr of its own: the dialog may outlive the panel */
template <typename Answer>
static void SDLCALL OnChosen(void *userdata, const char *const *paths, int)
{
	const std::unique_ptr<std::shared_ptr<Answer>> answer(static_cast<std::shared_ptr<Answer> *>(userdata));
	if (!paths || !paths[0]) return;
	const std::scoped_lock lock((*answer)->mutex);
	(*answer)->path = paths[0];
}

void FileDialog::openImage(SDL_Window *window)
{
	static const SDL_DialogFileFilter kFilters[] = {
		{"Disk Images", "dsk;img;hfs;dmg;iso;image;dc42;cdr;toast"},
		{"All Files", "*"},
	};
	const auto answer = expect();
	if (UiScript::get().isActive()) return;
	SDL_ShowOpenFileDialog(OnChosen<Answer>, new std::shared_ptr<Answer>(answer), window, kFilters, 2, nullptr,
						   false);
}

void FileDialog::openFolder(SDL_Window *window)
{
	const auto answer = expect();
	if (UiScript::get().isActive()) return;
	SDL_ShowOpenFolderDialog(OnChosen<Answer>, new std::shared_ptr<Answer>(answer), window, nullptr, false);
}

std::optional<std::string> FileDialog::poll()
{
	if (!answer_) return {};
	const std::scoped_lock lock(answer_->mutex);
	return std::exchange(answer_->path, std::nullopt);
}
