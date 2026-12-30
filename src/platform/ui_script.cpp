/*
	ui_script.cpp
*/

#include "platform/ui_script.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

UiScript &UiScript::get()
{
	static UiScript s_script;
	return s_script;
}

std::string UiScript::load(const std::string &path)
{
	std::ifstream in(path);
	if (!in) return "can't read " + path;
	isActive_ = true;
	for (std::string line; std::getline(in, line);)
	{
		if (line.empty() || line[0] == '#') continue;
		const size_t space = std::min(line.find(' '), line.size());
		commands_.push_back({line.substr(0, space), line.substr(std::min(space + 1, line.size()))});
	}
	return {};
}

void UiScript::fail(const std::string &reason)
{
	fprintf(stderr, "ui-script: %s\n", reason.c_str());
	std::exit(1);
}

/* What is pointed at may only appear after a few frames */
bool UiScript::isWaiting()
{
	static constexpr int kPatience = 30;
	if (SDL_GetTicks() < waitUntil_) return true;
	if (std::error_code ec; !waitFor_.empty() && !std::filesystem::exists(waitFor_, ec)) return true;
	waitFor_.clear();
	if (!pointing_) return false;
	const Command command = *pointing_;
	if (command.verb == "absent")
	{
		if (isFound_) fail("there is a \"" + command.argument + '"');
		if (++pointingFrames_ < 3) return true;
	}
	else if (!isFound_)
	{
		if (++pointingFrames_ < kPatience) return true;
		fail(command.verb + ": there is no \"" + command.argument + '"');
	}
	pointing_.reset();
	return false;
}

void UiScript::nextFrame()
{
	if (!isActive_ || isWaiting()) return;
	if (commands_.empty())
	{
		wantsQuit_ = true;
		return;
	}
	const Command command = commands_.front();
	commands_.pop_front();
	run(command);
}

static ImGuiKey KeyNamed(const std::string &name)
{
	for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; key++)
		if (name == ImGui::GetKeyName(static_cast<ImGuiKey>(key))) return static_cast<ImGuiKey>(key);
	return ImGuiKey_None;
}

static void DropFile(const std::string &argument)
{
	std::istringstream in(argument);
	SDL_Event event{};
	event.type = SDL_EVENT_DROP_FILE;
	in >> event.drop.x >> event.drop.y >> std::ws;
	static std::string s_path; // SDL doesn't copy it
	std::getline(in, s_path);
	event.drop.data = s_path.c_str();
	SDL_PushEvent(&event);
}

void UiScript::run(const Command &command)
{
	const auto &[verb, argument] = command;
	if (verb == "click" || verb == "hover" || verb == "expect" || verb == "absent")
	{
		pointing_ = command;
		pointingFrames_ = 0;
		isFound_ = false;
		hovered_.clear();
	}
	else if (verb == "pointer")
		hasPointer_ = true;
	else if (verb == "type")
		ImGui::GetIO().AddInputCharactersUTF8(argument.c_str());
	else if (verb == "key")
	{
		const ImGuiKey key = KeyNamed(argument);
		if (key == ImGuiKey_None) fail("no key is named \"" + argument + '"');
		ImGui::GetIO().AddKeyEvent(key, true);
		ImGui::GetIO().AddKeyEvent(key, false);
	}
	else if (verb == "action")
		action_ = argument;
	else if (verb == "macs")
		scriptOfMacs_ = argument;
	else if (verb == "choose")
		choice_ = argument;
	else if (verb == "drop")
		DropFile(argument);
	else if (verb == "answer")
		answer_ = argument == "yes";
	else if (verb == "wait")
		waitUntil_ = SDL_GetTicks() + static_cast<uint64_t>(std::atoi(argument.c_str()));
	else if (verb == "after")
		waitFor_ = argument;
	else if (verb == "shot")
		shot_ = argument;
	else if (verb == "quit")
		wantsQuit_ = true;
	else
		fail("unknown command \"" + verb + '"');
}

/* ImGui gives one of these to each of the next frames */
static void ClickAt(float x, float y)
{
	ImGuiIO &io = ImGui::GetIO();
	io.AddMousePosEvent(x, y);
	io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
	io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
}

UiScript::Mouse UiScript::mouseOn(std::string_view name, float x, float y)
{
	if (!isActive_) return Mouse::Away;
	if (pointing_ && pointing_->argument == name && !isFound_)
	{
		isFound_ = true;
		if (pointing_->verb == "click" && hasPointer_)
			ClickAt(x, y);
		else if (pointing_->verb == "click")
			return Mouse::Clicks;
		if (pointing_->verb == "hover") hovered_ = name;
	}
	return !hovered_.empty() && hovered_ == name ? Mouse::Over : Mouse::Away;
}

void ShowBox(SDL_Window *window, const char *title, const char *message)
{
	if (UiScript::get().isActive())
		printf("box: %s: %s\n", title, message);
	else
		SDL_ShowSimpleMessageBox(0, title, message, window);
}

bool AskBox(SDL_Window *window, const char *title, const char *message, const char *action)
{
	if (UiScript::get().isActive())
	{
		const bool answer = UiScript::get().takeAnswer();
		printf("question: %s: %s [%s] -> %s\n", title, message, action, answer ? "yes" : "no");
		return answer;
	}
	constexpr int kCancel = 0, kAction = 1;
	const SDL_MessageBoxButtonData buttons[] = {
		{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCancel,
		 "Cancel"},
		{0, kAction, action},
	};
	const SDL_MessageBoxData box = {
		SDL_MESSAGEBOX_WARNING, window, title, message, SDL_arraysize(buttons), buttons, nullptr};
	int chosen = kCancel;
	return SDL_ShowMessageBox(&box, &chosen) && chosen == kAction;
}
