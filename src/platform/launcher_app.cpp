/*
	launcher_app.cpp
*/

#include "platform/launcher_app.h"
#include "config/mac_file.h"
#include "config/machine_folder.h"
#include "launcher/machine_text.h"
#include "launcher/running_macs.h"
#include "launcher/state_file.h"
#include "platform/desk_ui.h"
#include "platform/desk_window.h"
#include "platform/host_shell.h"
#include "platform/launcher_view.h"
#include "platform/machine_panel.h"
#include "platform/ui_script.h"
#include "util/exit_status.h"
#include "util/stop_signal.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>

namespace
{
class LauncherApp
{
public:
	explicit LauncherApp(const std::vector<std::string> &options) : options_(options) {}
	int run();

private:
	void handleEvents();
	void drawFrame();
	void scan();
	void updateStates();
	void selectLastUsed();
	void handle(const LauncherRequest &request);
	void startOrShow(const std::string &macPath);
	void pollStarting();
	void copy(const std::string &macPath);
	void remove(const std::string &macPath);
	void edit(const std::string &macPath);
	void openPanel(MachineEdit edit);
	void closePanel();
	void reloadPanel();
	void drawPanel();
	bool canLeavePanel();
	void showFile(const std::string &macPath);
	void explain(const std::string &problem);
	const ShelfMachine *find(const std::string &macPath) const;

	const std::vector<std::string> &options_;
	DeskWindow window_;
	desk::Ui ui_;
	MachineTextures textures_;
	LauncherView view_;
	std::optional<MachinePanel> panel_; // instead of the shelves
	std::vector<ShelfMachine> machines_;
	std::map<std::string, std::string> problems_; // why a start failed, by path
	std::vector<StartingMac> starting_;
	uint64_t lastUpdate_ = 0;
	bool isDone_ = false;
};
} // namespace

/* ── The machines ─────────────────────────────────────── */

/* The templates "Macintosh II" and "Macintosh II, System 6" are both a Macintosh II: the line
   below says which System they have */
static std::string TitleOf(const MacFileEntry &entry, bool isTemplate)
{
	const std::string model(ModelTitle(entry.model));
	return isTemplate && entry.name.starts_with(model + ", ") ? model : entry.name;
}

static std::string SubtitleOf(const MacFileEntry &entry, const std::string &title)
{
	const std::string model(ModelTitle(entry.model));
	const std::string version = SystemVersionText(KnownSystemVersion(entry.filePath));
	return title == model && !version.empty() ? "System " + version : model;
}

/* The user's machines first, by name, then the templates, from the 128K to the Mac II */
void LauncherApp::scan()
{
	machines_.clear();
	const auto add = [&](const std::string &folder, bool isTemplate)
	{
		std::vector<MacFileEntry> entries = ScanMacDirectory(folder);
		if (isTemplate) std::ranges::stable_sort(entries, {}, &MacFileEntry::model);
		for (MacFileEntry &entry : entries)
		{
			ValidateMacEntry(entry, DataDir());
			ShelfMachine machine;
			machine.isTemplate = isTemplate;
			machine.title = TitleOf(entry, isTemplate);
			machine.subtitle = SubtitleOf(entry, machine.title);
			machine.entry = std::move(entry);
			machines_.push_back(std::move(machine));
		}
	};
	add(MachinesDir(), false);
	add(TemplatesDir(), true);
	updateStates();
}

void LauncherApp::updateStates()
{
	lastUpdate_ = SDL_GetTicks();
	for (ShelfMachine &machine : machines_)
	{
		const std::string &path = machine.entry.filePath;
		machine.isOn = !machine.isTemplate && RunningMac(path).has_value();
		machine.isStarting = std::ranges::any_of(starting_, [&](const StartingMac &m) { return m.macPath() == path; });
		const auto problem = problems_.find(path);
		machine.problem = problem != problems_.end() ? problem->second : machine.entry.validationError;
		/* The card says which machine it is */
		if (machine.problem.starts_with(path + ": ")) machine.problem.erase(0, path.size() + 2);
		if (!machine.problem.empty())
			machine.problem[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(machine.problem[0])));
		const auto used = LastUsed(path);
		machine.lastUsed = used ? LastUsedText(*used, std::time(nullptr)) : "";
	}
}

const ShelfMachine *LauncherApp::find(const std::string &macPath) const
{
	const auto it = std::ranges::find(machines_, macPath, [](const ShelfMachine &m) { return m.entry.filePath; });
	return it == machines_.end() ? nullptr : &*it;
}

void LauncherApp::selectLastUsed()
{
	std::time_t latest = 0;
	for (const ShelfMachine &machine : machines_)
		if (const auto used = LastUsed(machine.entry.filePath); used && *used > latest)
		{
			latest = *used;
			view_.select(machine.entry.filePath);
		}
}

/* ── What the user asks ───────────────────────────────── */

void LauncherApp::explain(const std::string &problem)
{
	ShowBox(window_.sdl(), "maxivmac", problem.c_str());
}

void LauncherApp::handle(const LauncherRequest &request)
{
	using enum LauncherRequest::Kind;
	switch (request.kind)
	{
		case None: return;
		case Start: return startOrShow(request.path);
		case Edit: return edit(request.path);
		case ShowFile: return showFile(request.path);
		case Copy: return copy(request.path);
		case LauncherRequest::Kind::OpenFolder:
			if (!UiScript::get().isActive()) ::OpenFolder(request.path);
			return;
		case Delete: return remove(request.path);
		case NewFrom:
			if (const ShelfMachine *machine = find(request.path)) openPanel(MachineEdit::fromTemplate(machine->entry));
			return;
		case NewEmpty: return openPanel(MachineEdit::empty());
	}
}

void LauncherApp::startOrShow(const std::string &macPath)
{
	const ShelfMachine *machine = find(macPath);
	if (const auto processID = RunningMac(macPath)) return AskMac(*processID, MacRequest::Show);
	if (machine && (machine->isStarting || !machine->entry.validationError.empty())) return;
	problems_.erase(macPath);
	std::vector<std::string> options = options_;
	std::erase_if(options, [](const std::string &o) { return o.starts_with("--ui-script="); });
	if (const std::string &script = UiScript::get().scriptOfMacs(); !script.empty())
		options.push_back("--ui-script=" + script);
	starting_.push_back(StartingMac::start(macPath, options));
	updateStates();
}

void LauncherApp::pollStarting()
{
	const size_t before = starting_.size();
	std::erase_if(starting_,
				  [&](StartingMac &mac)
				  {
					  const auto state = mac.poll();
					  if (state == StartingMac::State::Starting) return false;
					  if (state == StartingMac::State::Runs) AskMac(mac.processID(), MacRequest::Show);
					  if (!mac.problem().empty())
					  {
						  problems_[mac.macPath()] = mac.problem();
						  if (panel_ && panel_->edit().entry().filePath == mac.macPath()) panel_->tell(ui_, mac.problem());
						  view_.select(mac.macPath());
						  /* A double-click on one that has no card */
						  if (!find(mac.macPath())) explain(mac.problem());
					  }
					  return true;
				  });
	if (starting_.size() != before) updateStates();
}

void LauncherApp::showFile(const std::string &macPath)
{
	if (!UiScript::get().isActive()) OpenInTextEditor(MachineJsonPath(macPath));
}

void LauncherApp::edit(const std::string &macPath)
{
	/* The panel of a Mac that is on is in its own process */
	if (const auto processID = RunningMac(macPath)) return AskMac(*processID, MacRequest::Edit);
	MacFileEntry entry;
	std::string problem;
	if (!ParseMacFile(macPath, entry, problem)) return explain(problem);
	openPanel(MachineEdit(std::move(entry)));
}

/* ── The edit panel ───────────────────────────────────── */

void LauncherApp::openPanel(MachineEdit edit)
{
	ui_.closeAllPopups();
	panel_.emplace(std::move(edit));
}

void LauncherApp::closePanel()
{
	ui_.closeAllPopups();
	panel_.reset();
	scan();
}

void LauncherApp::drawPanel()
{
	const std::string before = panel_->edit().entry().filePath;
	const ShelfMachine *machine = panel_->edit().isNew() ? nullptr : find(before);
	panel_->setMacState(machine && machine->isOn, machine && machine->isStarting);
	const MachinePanel::Result result = panel_->draw(ui_, textures_, window_.scale(), window_.sdl());
	if (result == MachinePanel::Result::None) return;
	if (result == MachinePanel::Result::Cancelled) return closePanel();
	if (result == MachinePanel::Result::ShowMac) return startOrShow(before);
	if (result == MachinePanel::Result::Delete)
	{
		remove(before);
		if (!find(before)) closePanel();
		return;
	}
	const std::string path = panel_->savedPath();
	problems_.erase(path);
	view_.select(path);
	closePanel();
	if (result == MachinePanel::Result::Saved) return;

	/* It stays, to change the Mac again after a try */
	edit(path);
	startOrShow(path);
	const ShelfMachine *saved = find(path);
	if (panel_ && saved) panel_->tell(ui_, saved->problem);
}

/* The file may have been changed in a text editor.  What the user changed here wins. */
void LauncherApp::reloadPanel()
{
	if (!panel_ || panel_->edit().isNew() || panel_->edit().isChanged()) return;
	const MacFileEntry &shown = panel_->edit().entry();
	MacFileEntry entry;
	std::string problem;
	if (!ParseMacFile(shown.filePath, entry, problem) || entry.rawContent == shown.rawContent) return;
	openPanel(MachineEdit(std::move(entry)));
}

bool LauncherApp::canLeavePanel()
{
	if (!panel_ || !panel_->edit().isChanged()) return true;
	const std::string question = "Quit without saving \"" + panel_->edit().name + "\"?";
	return AskBox(window_.sdl(), question.c_str(), "Your changes will be lost.", "Quit");
}

void LauncherApp::copy(const std::string &macPath)
{
	const ShelfMachine *machine = find(macPath);
	if (!machine) return;
	const std::string name = machine->isTemplate ? "My " + machine->entry.name : machine->entry.name;
	const auto copied = CopyMachine(macPath, FreeMachineName(name));
	if (!copied) return explain(copied.error());
	scan();
	view_.select(*copied);
}

void LauncherApp::remove(const std::string &macPath)
{
	const ShelfMachine *machine = find(macPath);
	if (!machine) return;
	const std::string question = "Move \"" + machine->entry.name + "\" to the Trash?";
	const char *const detail = machine->entry.folder.empty()
								   ? "Its disks stay where they are."
								   : "The disks inside it go with it. Those that are elsewhere stay.";
	if (!AskBox(window_.sdl(), question.c_str(), detail, "Move to Trash")) return;
	const std::string problem = TrashMachine(macPath);
	if (!problem.empty()) explain(problem);
	problems_.erase(macPath);
	scan();
}

/* ── Frames ───────────────────────────────────────────── */

void LauncherApp::handleEvents()
{
	SDL_Event event;
	while (SDL_PollEvent(&event))
	{
		window_.handleEvent(event);
		if (event.type == SDL_EVENT_QUIT) isDone_ = canLeavePanel();
		/* A machine may have been renamed in the Finder meanwhile */
		if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
		{
			scan();
			reloadPanel();
		}
		/* Also a double-click on a machine, on macOS */
		if (event.type != SDL_EVENT_DROP_FILE || !event.drop.data) continue;
		if (IsMachinePath(event.drop.data))
			startOrShow(event.drop.data);
		else if (panel_)
			panel_->drop(ui_, event.drop.data, event.drop.x, event.drop.y);
	}
}

void LauncherApp::drawFrame()
{
	UiScript &script = UiScript::get();
	window_.prepare(ui_);
	window_.beginFrame();
	script.nextFrame();
	if (script.wantsQuit()) isDone_ = true;
	if (std::string shot = script.takeShot(); !shot.empty()) window_.capture(std::move(shot));
	window_.newFrame();
	ui_.begin();
	LauncherRequest request;
	if (panel_)
		drawPanel();
	else
		request = view_.draw(ui_, textures_, window_.scale(), machines_);
	ui_.end();
	window_.endFrame();
	handle(request);
}

int LauncherApp::run()
{
	if (const std::string problem = window_.open("maxivmac", static_cast<int>(desk::kWidth),
												 static_cast<int>(desk::kHeight), UiScript::get().isActive());
		!problem.empty())
	{
		fprintf(stderr, "Error: no window: %s\n", problem.c_str());
		return kExitCannotStart;
	}
	if (UiScript::get().isActive()) SetTrash(UserDataDir() + "/trash");
	scan();
	selectLastUsed();
	while (!isDone_)
	{
		static constexpr uint64_t kUpdateMs = 500;
		ExitIfStopped();
		handleEvents();
		drawFrame();
		pollStarting();
		if (SDL_GetTicks() - lastUpdate_ > kUpdateMs) updateStates();
		SDL_Delay(8);
	}
	window_.with([this] { textures_.clear(); });
	return 0;
}

int RunLauncher(const std::vector<std::string> &options)
{
	if (DataDir().empty())
	{
		fprintf(stderr, "Error: maxivmac data directory not found (use --datadir=DIR). Looked in:\n");
		for (const auto &candidate : DataDirCandidates(""))
			fprintf(stderr, "  %s\n", candidate.c_str());
		return kExitCannotStart;
	}
	SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "0");
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return kExitCannotStart;
	}
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
	if (DataDirIsInstalled(DataDir())) (void)AdoptOldDisks();
	const int status = LauncherApp(options).run();
	SDL_Quit();
	return status;
}
