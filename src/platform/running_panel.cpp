/*
	running_panel.cpp
*/

#include "platform/running_panel.h"
#include "platform/ui_script.h"

#include <utility>

std::string RunningPanel::open(MachineEdit edit)
{
	const bool isScripted = UiScript::get().isActive();
	if (isOpen())
	{
		if (!isScripted) SDL_RaiseWindow(window_.sdl());
		return {};
	}
	const std::string title = "Edit " + edit.name;
	const std::string problem = window_.open(title.c_str(), static_cast<int>(desk::kWidth),
											 static_cast<int>(desk::kHeight), isScripted);
	if (!problem.empty()) return "The panel can't be opened: " + problem + ".";
	ui_ = {};
	window_.with([this] { ui_.loadFonts(window_.scale()); });
	before_ = edit.entry();
	panel_.emplace(std::move(edit), true);
	return {};
}

void RunningPanel::close()
{
	panel_.reset();
	window_.close();
}

bool RunningPanel::handleEvent(const SDL_Event &event)
{
	if (!isOpen() || SDL_GetWindowFromEvent(&event) != window_.sdl()) return false;
	if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
	{
		const bool canClose = !panel_->edit().isChanged() ||
							  AskBox(window_.sdl(), "Close without saving?", "Your changes will be lost.", "Close");
		if (canClose) close();
		return true;
	}
	window_.handleEvent(event);
	if (event.type == SDL_EVENT_DROP_FILE && event.drop.data)
		panel_->drop(ui_, event.drop.data, event.drop.x, event.drop.y);
	return true;
}

std::optional<RunningPanel::Saved> RunningPanel::update()
{
	/* The Mac comes first: no more often than a display shows it */
	static constexpr uint64_t kFrameMs = 16;
	if (!isOpen() || SDL_GetTicks() - lastFrame_ < kFrameMs) return {};
	lastFrame_ = SDL_GetTicks();

	UiScript &script = UiScript::get();
	window_.beginFrame();
	script.nextFrame();
	if (std::string shot = script.takeShot(); !shot.empty()) window_.capture(std::move(shot));
	window_.newFrame();
	ui_.begin();
	const MachinePanel::Result result = panel_->draw(ui_, window_.sdl());
	ui_.end();
	window_.endFrame();
	if (result == MachinePanel::Result::None) return {};

	std::optional<Saved> saved;
	if (result == MachinePanel::Result::Saved) saved = Saved{before_, panel_->edit().entry()};
	close();
	return saved;
}
