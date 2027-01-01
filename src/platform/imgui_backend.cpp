/*
	imgui_backend.cpp — ImGui + SDL3 + OpenGL3 backend implementation

	Renders the emulator's ARGB8888 framebuffer as a GL texture inside
	an ImGui window.  SDL3 handles windowing, input, and audio; Dear
	ImGui provides the UI chrome (menu bar, viewport, future debug
	windows).
*/

#include "platform/imgui_backend.h"
#include "platform/emulator_shell.h"
#include "platform/sdl_keyboard.h"
#include "platform/sdl_sound.h"
#include "platform/platform.h"
#include "platform/ui_math.h"
#include "platform/window_icon.h"
#include "config/mac_file.h"
#include "config/mac_file_write.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "core/speed.h"
#include "platform/common/disk_io.h"
#include "platform/common/mac_disk_box.h"
#include "platform/gl_texture.h"
#include "core/emulation_config.h"

#include <filesystem>

/* Forward declarations to avoid pulling in the full osglu_common.h
   include chain (which depends on emulator config macros). */
extern void InitKeyCodes();
extern bool g_requestMacOff;
extern bool g_speedStopped;

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_opengl3.h>

#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h> /* full GL 3.x — superset of gl.h */
extern "C" long platformPasteboardChangeCount();
extern "C" void platformRemoveMenuKeyEquivalents();
#elif defined(_WIN32)
#include <GL/gl.h>
#include <GL/glext.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#include "platform/crt_effect.h"

#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>

#include "platform/host_pasteboard.h"
#include "platform/system_clipboard.h"
#include "platform/ui_script.h"
#include "launcher/entry_picture.h"
#include "launcher/keep_template.h"
#include "launcher/snapshots.h"
#include "util/stop_signal.h"
#include "stb_image_write.h"

/* ── Shortcut table ──────────────────────────────────── */

struct ShortcutEntry
{
	SDL_Scancode scancode;
	UIAction action;
};

static constexpr std::array kShortcuts = {
	ShortcutEntry{SDL_SCANCODE_F, UIAction::ToggleFullscreen},
	ShortcutEntry{SDL_SCANCODE_P, UIAction::ToggleScaling},
	ShortcutEntry{SDL_SCANCODE_Z, UIAction::Zoom},
	ShortcutEntry{SDL_SCANCODE_S, UIAction::Screenshot},
	ShortcutEntry{SDL_SCANCODE_RIGHT, UIAction::SpeedUp},
	ShortcutEntry{SDL_SCANCODE_LEFT, UIAction::SpeedDown},
	ShortcutEntry{SDL_SCANCODE_I, UIAction::InsertDisk},
	ShortcutEntry{SDL_SCANCODE_D, UIAction::ShowDisks},
	ShortcutEntry{SDL_SCANCODE_T, UIAction::MountToolDisk},
	ShortcutEntry{SDL_SCANCODE_R, UIAction::Reboot},
	ShortcutEntry{SDL_SCANCODE_N, UIAction::Interrupt},
	ShortcutEntry{SDL_SCANCODE_Q, UIAction::PowerOff},
};

/* ── Overlay key ─────────────────────────────────────── */

static bool IsOverlayKey(SDL_Scancode scancode)
{
	switch (GetEmulatorConfig().overlayKey)
	{
		case OverlayKey::Ctrl:
			return scancode == SDL_SCANCODE_LCTRL || scancode == SDL_SCANCODE_RCTRL;
		case OverlayKey::RightCtrl:
			return scancode == SDL_SCANCODE_RCTRL;
		case OverlayKey::RightOption:
			return scancode == SDL_SCANCODE_RALT;
		case OverlayKey::RightCommand:
			return scancode == SDL_SCANCODE_RGUI;
	}
	return false;
}

/* ── init / shutdown ─────────────────────────────────── */

bool ImGuiBackend::init(EmulatorShell *shell)
{
	shell_ = shell;

#if defined(__APPLE__)
	/* Disable SDL's Ctrl+Click → right-click emulation so that Ctrl+Click
	   while the overlay is open reaches ImGui as a plain left-click.
	   Must be set before SDL_Init. */
	SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "0");
#endif

	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO))
	{
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return false;
	}

#if defined(__APPLE__)
	/* Strip Cmd+Q and Cmd+W from the macOS menu bar so they flow
	   through SDL as normal key events and reach the guest. */
	platformRemoveMenuKeyEquivalents();
#endif

	/* Request OpenGL 3.2 Core (minimum for ImGui) */
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

	InitKeyCodes();
	GetHostPasteboard().attach(MakeSystemClipboard());
	return true;
}

void ImGuiBackend::shutdown()
{
	if (effect_) { effect_->shutdown(); effect_.reset(); }
	if (emuTextureId_)
	{
		glDeleteTextures(1, &emuTextureId_);
		emuTextureId_ = 0;
	}
	ImGui_ImplOpenGL3_Shutdown();
	ImGui_ImplSDL3_Shutdown();
	ImGui::DestroyContext();

	if (glContext_)
	{
		SDL_GL_DestroyContext(glContext_);
		glContext_ = nullptr;
	}
	if (window_)
	{
		SDL_DestroyWindow(window_);
		window_ = nullptr;
	}
	SDL_Quit();
}

/* ── run loop ────────────────────────────────────────── */

void ImGuiBackend::runLoop()
{
	if (!shell_) return;

	while (!shell_->shouldQuit())
	{
		/* PeekPending → Peek timer transition */
		if (overlayMode_ == OverlayMode::PeekPending &&
			(SDL_GetTicks() - ctrlDownTick_) >= kPeekThresholdMs)
		{
			overlayMode_ = OverlayMode::Peek;
		}

		/* Clipboard change detection — use native changeCount on
		   macOS (zero-cost integer compare), fall back to SDL event
		   on other platforms. */
#if defined(__APPLE__)
		{
			static long s_lastChangeCount = 0;
			long cc = platformPasteboardChangeCount();
			if (cc != s_lastChangeCount)
			{
				s_lastChangeCount = cc;
				GetHostPasteboard().onClipboardUpdate();
			}
		}
#endif

		ExitIfStopped();

		/* 1. Poll SDL events — feed to ImGui first */
		SDL_Event event;
		while (SDL_PollEvent(&event))
		{
			if (panel_.handleEvent(event)) continue;
			/* With another window open, it isn't the last one: no SDL_EVENT_QUIT comes */
			if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) executeAction(UIAction::PowerOff);
			ImGui_ImplSDL3_ProcessEvent(&event);

#if !defined(__APPLE__)
			if (event.type == SDL_EVENT_CLIPBOARD_UPDATE)
			{
				GetHostPasteboard().onClipboardUpdate();
				continue;
			}
#endif

			/* --- Overlay key state machine --- */
			if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
				IsOverlayKey(event.key.scancode))
			{
				switch (overlayMode_)
				{
					case OverlayMode::Hidden:
						overlayMode_ = OverlayMode::PeekPending;
						ctrlDownTick_ = SDL_GetTicks();
						shell_->forceShowCursor();
						break;
					case OverlayMode::Sticky:
						overlayMode_ = OverlayMode::Hidden;
						break;
					default:
						break;
				}
				continue;
			}
			if (event.type == SDL_EVENT_KEY_UP && IsOverlayKey(event.key.scancode))
			{
				switch (overlayMode_)
				{
					case OverlayMode::PeekPending:
						overlayMode_ = OverlayMode::Sticky; // tap → sticky
						break;
					case OverlayMode::Peek:
						overlayMode_ = OverlayMode::Hidden; // hold released → dismiss
						break;
					default:
						break;
				}
				continue;
			}
			/* Escape dismisses all overlay modes */
			if (overlayMode_ != OverlayMode::Hidden && event.type == SDL_EVENT_KEY_DOWN &&
				event.key.scancode == SDL_SCANCODE_ESCAPE)
			{
				overlayMode_ = OverlayMode::Hidden;
				continue;
			}
			if (drawer_.isOpen() && event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE)
			{
				toggleDrawer();
				continue;
			}
			/* Shortcut dispatch while overlay is visible.
			   Works with or without Ctrl held (so bare keys work in sticky mode). */
			if (overlayMode_ != OverlayMode::Hidden && event.type == SDL_EVENT_KEY_DOWN &&
				!event.key.repeat && !IsOverlayKey(event.key.scancode))
			{
				UIAction action = UIAction::None;
				if ((event.key.mod & (SDL_KMOD_LSHIFT | SDL_KMOD_RSHIFT)) &&
					event.key.scancode == SDL_SCANCODE_S)
				{
					action = UIAction::SaveScreenshot;
				}
				else
				{
					/* Digit keys: 0=pause toggle, 1-6=speed presets, 9=Max */
					int digit = -1;
					if (event.key.scancode == SDL_SCANCODE_0)
						digit = 0;
					else if (event.key.scancode >= SDL_SCANCODE_1 &&
					         event.key.scancode <= SDL_SCANCODE_9)
						digit = event.key.scancode - SDL_SCANCODE_1 + 1;

					if (digit >= 0)
					{
						if (digit == 0)
							g_speedStopped = !g_speedStopped;
						else if (digit >= 1 && digit <= 6)
							g_speed = kSpeedPresets[digit - 1];
						else if (digit == 9)
							g_speed = kMaxSpeed;
						continue;
					}
					for (const auto &s : kShortcuts)
					{
						if (event.key.scancode == s.scancode)
						{
							action = s.action;
							break;
						}
					}
				}
				if (action != UIAction::None)
				{
					executeAction(action);
					continue;
				}
			}

			/* Integer-snap resize logic (skip when OS-maximized) */
			if (event.type == SDL_EVENT_WINDOW_RESIZED && !snapping_ &&
				!(SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED))
			{
				snapWindowIfNeeded();
				continue;
			}

			if (!imGuiConsumedEvent(event))
			{
				if (overlayMode_ != OverlayMode::Hidden)
				{
					/* A click outside the overlay panel dismisses it; the click
					   is forwarded to the emulator naturally below.  Other input
					   is discarded, except releases: the guest may have seen the
					   key or button go down. */
					if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
						overlayMode_ = OverlayMode::Hidden;
					else if (event.type == SDL_EVENT_KEY_DOWN ||
							 event.type == SDL_EVENT_MOUSE_MOTION ||
							 event.type == SDL_EVENT_MOUSE_WHEEL)
						continue;
				}

				if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) leaveDrawer(); // back to the Mac

				/* The Mac repeats a key by itself.  This one can be the D of Ctrl-D, that it didn't see. */
				if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat) continue;

				PlatformEvent pe = translateSdlEvent(event);
				const bool click = pe.type != PlatformEvent::Type::None;

				/* A right-click is a Control-click.  Control is always released,
				   even if the guest never got the click. */
				const bool rightButton = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
										  event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
										 event.button.button == SDL_BUTTON_RIGHT;
				PlatformEvent control;
				control.macKeyCode = MKC_Control;
				if (rightButton && click && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
				{
					control.type = PlatformEvent::Type::KeyDown;
					shell_->dispatchEvent(control);
				}
				if (click) shell_->dispatchEvent(pe);
				if (rightButton && event.type == SDL_EVENT_MOUSE_BUTTON_UP)
				{
					control.type = PlatformEvent::Type::KeyUp;
					shell_->dispatchEvent(control);
				}
			}
		}

		pollOtherMacs();
		shell_->setPanelInFront(panel_.hasFocus());
		drawWindowedState();
		if (const auto saved = panel_.update()) applyNow(*saved);
		takeChosenFile();
	}
	panel_.close();
}

/* ── Per-state draw paths ────────────────────────────── */

void ImGuiBackend::drawWindowedState()
{
	/* Process saved tasks (disk inserts etc.) */
	shell_->processSavedTasks();
	if (overlayMode_ != OverlayMode::Hidden) shell_->forceShowCursor();
	if (shell_->shouldQuit()) return;

	/* Handle speed-stopped state: throttle frame rate but keep rendering
	   so the overlay remains responsive. */
	if (shell_->isSpeedStopped())
	{
		SDL_Delay(16);
		/* fall through to render path */
	}
	else
	{
		/* Run emulation ticks */
		if (!shell_->tickIsDue())
		{
			SDL_Delay(shell_->getDelayMs());
			return;
		}
		if (shell_->tickIsDue() && !shell_->shouldQuit()) shell_->runOneTick();
	}

	/* Upload emulator framebuffer to GL texture */
	uploadFramebuffer();

	/* ImGui frame */
	followDisks();
	loadFontsOverMac();
	ImGui_ImplOpenGL3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	followScript();
	ImGui::NewFrame();

	drawEmulatorViewport();
	drawOverMac();

	/* Control overlay */
	if (overlayMode_ != OverlayMode::Hidden)
	{
		UIState requested = uiState_;
		overlay_.draw(uiState_, shell_, this, requested);
		if (requested != uiState_)
		{
			switch (requested)
			{
				case UIState::Windowed:
					enterWindowed();
					break;
				case UIState::Fullscreen:
					enterFullscreen();
					break;
				default:
					break;
			}
			overlayMode_ = OverlayMode::Hidden;
		}
	}

	ImGui::Render();

	/* Render */
	int displayW, displayH;
	SDL_GetWindowSizeInPixels(window_, &displayW, &displayH);
	glViewport(0, 0, displayW, displayH);
	if (uiState_ == UIState::Fullscreen)
		glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	else
		glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
	if (!panel_.isOpen())
		if (const std::string shot = UiScript::get().takeShot(); !shot.empty())
			SaveFrame(shot, displayW, displayH);
	SDL_GL_SwapWindow(window_);

	/* Only now, as it can open a box */
	if (const auto choice = overlay_.takeKeepChoice()) keepChanges(choice->driveNo, choice->keep);
	if (std::exchange(pendingKeepTemplate_, false)) keepTemplate();
	if (std::exchange(pendingEdit_, false)) editMac();
}

bool ImGuiBackend::keepChanges(DriveIndex driveNo, bool keep)
{
	/* The release of the overlay key goes to the box */
	if (overlayMode_ == OverlayMode::Peek) overlayMode_ = OverlayMode::Hidden;
	if (!keep)
	{
		std::string question = "Everything the Mac wrote to ";
		for (const MountedDisk &disk : MountedDisks())
			if (disk.driveNo == driveNo) question += '"' + disk.name + '"';
		question += " since it was inserted will be lost when you close this Mac, and so will "
					"everything it writes from now on.\n\nThe disk image stays as it was.";
		if (!confirm("Discard the changes to this disk?", question.c_str(), "Discard")) return false;
	}
	const std::string reason = SetKeepsChanges(driveNo, keep);
	if (!reason.empty()) showMessageBox("Keep changes", reason.c_str());
	return reason.empty();
}

void ImGuiBackend::drawFullscreenState()
{
	/* Placeholder — will be implemented in Phase 4 */
	drawWindowedState();
}

/* ── Other Macs ──────────────────────────────────────── */

void ImGuiBackend::startDroppedMac(const char *macPath)
{
	if (const auto processID = RunningMac(macPath))
		AskMac(*processID, MacRequest::Show);
	else
	{
		const std::string &userDir = GetLaunchConfig().userDir;
		const std::vector<std::string> options = {"--userdir=" + userDir};
		starting_.push_back(StartingMac::start(macPath, userDir.empty() ? std::vector<std::string>{} : options));
	}
}

void ImGuiBackend::pollOtherMacs()
{
	static constexpr uint64_t kPeriodMs = 200;
	if (SDL_GetTicks() - lastRequestTick_ < kPeriodMs) return;
	lastRequestTick_ = SDL_GetTicks();

	const MacRequest request = TakeMacRequest();
	if (request != MacRequest::None) comeToFront();
	if (request == MacRequest::Edit && canEditMac()) editMac();

	std::string problem;
	std::erase_if(starting_,
				  [&](StartingMac &mac)
				  {
					  const auto state = mac.poll();
					  if (state == StartingMac::State::Runs) AskMac(mac.processID(), MacRequest::Show);
					  if (state == StartingMac::State::Failed) problem = mac.problem();
					  return state != StartingMac::State::Starting;
				  });
	if (!problem.empty()) showMessageBox("Cannot start", problem.c_str());
}

void ImGuiBackend::comeToFront()
{
	if (UiScript::get().isActive())
	{
		printf("shown\n");
		return;
	}
	if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window_);
	SDL_ShowWindow(window_);
	SDL_RaiseWindow(window_);
}

void ImGuiBackend::followScript()
{
	UiScript &script = UiScript::get();
	if (!panel_.isOpen()) script.nextFrame(); // the other window does it, for itself
	if (script.wantsQuit()) g_requestMacOff = true;
	const std::string action = script.takeAction();
	if (action == "keep") executeAction(UIAction::KeepTemplate);
	if (action == "restart") executeAction(UIAction::Reboot);
	if (action == "panel") executeAction(UIAction::EditMac);
	if (action == "disks") executeAction(UIAction::ShowDisks);
	if (action == "zoom") executeAction(UIAction::Zoom);
	if (action == "overlay") overlayMode_ = OverlayMode::Sticky;
}

/* Each Mac is a process, so it has its own icon there */
void ImGuiBackend::showPictureInDock()
{
	MacFileEntry entry;
	std::string error;
	const std::string &path = GetLaunchConfig().macFilePath;
	if (path.empty() || !ParseMacFile(path, entry, error)) return;
	ValidateMacEntry(entry, DataDir());
	constexpr int kSize = 256;
	Pixels picture = PictureOf(entry, kSize, 2);
	SetWindowIcon(window_, picture);
}

void ImGuiBackend::keepTemplate()
{
	overlayMode_ = OverlayMode::Hidden;
	const auto kept = KeepTemplate();
	if (!kept) return showMessageBox("Keep this Mac", kept.error().c_str());
	const std::string name = std::filesystem::path(*kept).stem().string();
	shell_->setTitle(name);
	showPictureInDock();
	showMessageBox("Keep this Mac", ("It is now one of your Macs, \"" + name +
									 "\". What it writes to its disks is kept.")
										.c_str());
}

/* ── The edit panel ──────────────────────────────────── */

bool ImGuiBackend::canEditMac() const
{
	return !GetLaunchConfig().macFilePath.empty() && !IsTryingTemplate();
}

/* It shows the Mac as it is now: saving also saves what was changed in the overlay */
void ImGuiBackend::editMac()
{
	overlayMode_ = OverlayMode::Hidden;
	const LaunchConfig &launch = GetLaunchConfig();
	MacFileEntry entry;
	std::string problem;
	if (!ParseMacFile(launch.macFilePath, entry, problem)) return showMessageBox("Edit", problem.c_str());
	if (uiState_ == UIState::Fullscreen) enterWindowed(); // the panel would be behind it

	MachineEdit edit(std::move(entry));
	if (g_speed != edit.speed()) edit.setSpeed(g_speed);
	for (size_t i = 0; i < edit.entry().drives.size() && !launch.discardDisks; i++)
		for (const MountedDisk &disk : MountedDisks())
			if (disk.path == edit.fullPath(edit.entry().drives[i].image)) edit.setDriveKeepsChanges(i, disk.keepsChanges);
	problem = panel_.open(std::move(edit));
	if (!problem.empty()) showMessageBox("Edit", problem.c_str());
}

/* What can change while the Mac runs: its speed, its disks, and whether it keeps their changes.
   The rest waits until it is started again. */
void ImGuiBackend::applyNow(const RunningPanel::Saved &saved)
{
	const auto speedOf = [](const MacFileEntry &entry) { return entry.speed.value_or(EmulatorConfig{}.speed); };
	if (speedOf(saved.after) != speedOf(saved.before)) g_speed = speedOf(saved.after);

	MacFileEntry done = saved.after;
	for (MacDrive &drive : done.drives)
	{
		const std::string path = ResolveMacPath(DataDir(), drive.image, done.folder);
		const auto mounted = MountedDisks();
		const auto disk = std::ranges::find(mounted, path, &MountedDisk::path);
		const auto before = std::ranges::find(saved.before.drives, drive.image, &MacDrive::image);
		const bool isNew = before == saved.before.drives.end();
		if (isNew && disk == mounted.end())
		{
			if (!drive.keepChanges) SetDiscardDisk(path);
			shell_->insertDiskOrRom(path.c_str(), false);
			continue;
		}
		/* Only what was changed in the panel: --discard-disks isn't in the file */
		const bool isChanged = isNew || before->keepChanges != drive.keepChanges;
		const bool isMounted = disk != mounted.end(); // or the Mac ejected it
		if (!isChanged || !isMounted || disk->keepsChanges == drive.keepChanges) continue;
		if (!keepChanges(disk->driveNo, drive.keepChanges)) drive.keepChanges = !drive.keepChanges;
	}
	/* After a refusal, or Cancel, the file must not say otherwise */
	if (done.drives == saved.after.drives) return;
	if (const std::string problem = WriteMacFile(saved.after, done); !problem.empty())
		showMessageBox("Edit", problem.c_str());
}

/* ── The disks, over the Mac ─────────────────────────── */

/* Not before they are needed.  Again if the window went to another kind of display. */
void ImGuiBackend::loadFontsOverMac()
{
	const float density = SDL_GetWindowPixelDensity(window_);
	const float scale = density > 0 ? density : 1;
	if (overMacScale_ == scale || (!drawer_.isVisible() && !toast_.isVisible())) return;
	overMacScale_ = scale;
	ImGui_ImplOpenGL3_DestroyFontsTexture(); // the next frame makes it again
	ImFontAtlas *fonts = ImGui::GetIO().Fonts;
	fonts->Clear();
	fonts->AddFontDefault(); // the first one is that of the overlay
	overMac_.addFonts(scale);
}

void ImGuiBackend::tell(const DiskNotices::Notice &notice)
{
	if (notice.opensDrawer) drawer_.open(DiskNotices::Drawer::OpenedByItself);
	if (notice.closesDrawer) drawer_.closeSoon();
	if (!notice.words.empty()) toast_.show(notice.words);
}

void ImGuiBackend::followDisks()
{
	if (!HasDiskBox()) return;
	for (const DiskNews &news : TakeDiskNews())
		tell(notices_.add(news, drawer_.state(), SDL_GetTicks()));
	tell(notices_.wait(drawer_.state(), HasHardDisk(), SDL_GetTicks()));
}

void ImGuiBackend::drawOverMac()
{
	if (overMacScale_ == 0) return; // opened in this frame: its fonts come with the next one
	const std::string key = std::string(OverlayKeyLabel(GetEmulatorConfig().overlayKey)) + "-D";
	const bool isBelowOverlay = overlayMode_ == OverlayMode::Sticky || overlayMode_ == OverlayMode::Peek;
	if (isBelowOverlay)
		drawer_.forgetDrag();
	else if (drawer_.draw(overMac_, key))
		fileDialog_.openImage(window_);
	if (drawer_.hasMouse()) shell_->releaseCursor();
	toast_.draw(overMac_, key + ": disks");
}

void ImGuiBackend::toggleDrawer()
{
	overlayMode_ = OverlayMode::Hidden;
	if (!drawer_.isOpen()) return drawer_.open(DiskNotices::Drawer::OpenedByUser);
	TheDiskBox().chooseNone();
	drawer_.close();
}

/* The disk that was chosen still waits: what has to come out can need a click in the Mac */
void ImGuiBackend::leaveDrawer()
{
	if (!drawer_.isOpen()) return;
	DiskBox &box = TheDiskBox();
	const auto chosen = box.chosen();
	drawer_.close();
	if (!chosen) return;
	if (box.isGoingIn(*chosen)) return;
	bool isForEmptyDrive = false; // none will come out for it
	for (size_t i = 0; i < box.drives().size(); i++)
		isForEmptyDrive |= box.offerOf(i) == DiskBox::Offer::Insert;
	if (isForEmptyDrive || !box.isReadable(*chosen)) return box.chooseNone();
	toast_.show(box.disks()[*chosen].label + " goes in when a disk comes out");
}

/* ── State transitions ───────────────────────────────── */

void ImGuiBackend::enterWindowed()
{
	if (uiState_ == UIState::Fullscreen)
	{
		SDL_SetWindowFullscreen(window_, false);
		if (savedWinW_ > 0 && savedWinH_ > 0)
		{
			SDL_SetWindowSize(window_, savedWinW_, savedWinH_);
			SDL_SetWindowPosition(window_, savedWinX_, savedWinY_);
		}
	}
	if (shell_) shell_->setFullscreenHint(false);
	uiState_ = UIState::Windowed;
}

void ImGuiBackend::enterFullscreen()
{
	if (uiState_ != UIState::Fullscreen)
	{
		SDL_GetWindowPosition(window_, &savedWinX_, &savedWinY_);
		SDL_GetWindowSize(window_, &savedWinW_, &savedWinH_);
		SDL_SetWindowFullscreen(window_, true);
	}
	if (shell_) shell_->setFullscreenHint(true);
	uiState_ = UIState::Fullscreen;
}

/* ── event translation ───────────────────────────────── */

bool ImGuiBackend::imGuiConsumedEvent(const SDL_Event &event) const
{
	switch (event.type)
	{
		case SDL_EVENT_MOUSE_MOTION:
			/* Mouse position is always forwarded to the emulator so
			   the guest cursor tracks the host even when an ImGui
			   window is on top.  translateSdlEvent sets positionOnly
			   when the viewport is not hovered. */
			return false;
		case SDL_EVENT_KEY_DOWN:
			if (drawer_.hasMouse()) return false; // there is nothing to type there
			[[fallthrough]];
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_WHEEL:
			/* Forward to the emulator only when the emulator viewport
			   is hovered (from the previous frame).  In Windowed the
			   viewport fills the window, so this is always true.
			   The overlay is the only UI that can appear on top. */
			return !emuViewportHovered_;
		default:
			return false;
	}
}

PlatformEvent ImGuiBackend::translateSdlEvent(SDL_Event &event)
{
	PlatformEvent pEvt;

	/* Helper: test if window-space coordinates fall inside the
	   emulator viewport and compute emulator-pixel coords.
	   When the image is scaled (e.g. 2× in fullscreen), map from
	   display-pixel space back to emulator-pixel space so the
	   shell receives coordinates in [0, emuTexW_) × [0, emuTexH_). */
	auto mouseInEmuView = [&](float wx, float wy, float &ex, float &ey) -> bool
	{
		float relX = wx - emuViewOriginX_;
		float relY = wy - emuViewOriginY_;
		if (emuViewW_ > 0 && emuViewH_ > 0)
		{
			ex = relX * emuTexW_ / emuViewW_;
			ey = relY * emuTexH_ / emuViewH_;
		}
		else
		{
			ex = relX;
			ey = relY;
		}
		return ex >= 0 && ey >= 0 && ex < emuTexW_ && ey < emuTexH_;
	};

	switch (event.type)
	{
		case SDL_EVENT_QUIT:
			/* Window close button quits. Cmd+Q is not routed here
			   (intercepted by macOS menu handling). */
			g_requestMacOff = true;
			break;
		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			pEvt.type = PlatformEvent::Type::FocusGained;
			break;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			SDL_CaptureMouse(false);
			pEvt.type = PlatformEvent::Type::FocusLost;
			break;
		case SDL_EVENT_WINDOW_MOUSE_ENTER:
			pEvt.type = PlatformEvent::Type::MouseEnter;
			break;
		case SDL_EVENT_WINDOW_MOUSE_LEAVE:
			pEvt.type = PlatformEvent::Type::MouseLeave;
			showCursor();
			break;
		case SDL_EVENT_WINDOW_RESIZED:
			pEvt.type = PlatformEvent::Type::WindowResized;
			break;
		case SDL_EVENT_MOUSE_MOTION:
		{
			if (relativeMouseMode_)
			{
				pEvt.type = PlatformEvent::Type::MouseMove;
				pEvt.isRelative = true;
				pEvt.dx = event.motion.xrel;
				pEvt.dy = event.motion.yrel;
			}
			else if (overlayMode_ == OverlayMode::Hidden)
			{
				bool inView = mouseInEmuView(event.motion.x, event.motion.y, pEvt.x, pEvt.y);
				if (emuViewportHovered_)
				{
					/* Viewport is topmost — normal cursor-hiding path. */
					pEvt.type = PlatformEvent::Type::MouseMove;
				}
				else if (inView)
				{
					/* Mouse is over the guest area but an ImGui window
					   is on top: forward position so the guest cursor
					   tracks the host, but keep the host cursor visible
					   for the overlapping UI. */
					pEvt.type = PlatformEvent::Type::MouseMove;
					pEvt.positionOnly = true;
				}
				/* Otherwise mouse is outside the guest area entirely
				   (e.g. in a debug panel) — don't update the guest. */
			}
			break;
		}
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			SDL_CaptureMouse(true);
			if (relativeMouseMode_)
			{
				pEvt.type = PlatformEvent::Type::MouseButtonDown;
				pEvt.isRelative = true;
			}
			else if (mouseInEmuView(event.button.x, event.button.y, pEvt.x, pEvt.y))
			{
				pEvt.type = PlatformEvent::Type::MouseButtonDown;
			}
			break;
		case SDL_EVENT_MOUSE_BUTTON_UP:
			SDL_CaptureMouse(false);
			if (relativeMouseMode_)
			{
				pEvt.type = PlatformEvent::Type::MouseButtonUp;
				pEvt.isRelative = true;
			}
			else if (g_mouseButtonState)
			{
				/* Even outside the guest screen, or the button would stay down;
				   the shell clamps the position. */
				(void)mouseInEmuView(event.button.x, event.button.y, pEvt.x, pEvt.y);
				pEvt.type = PlatformEvent::Type::MouseButtonUp;
			}
			break;
		case SDL_EVENT_KEY_DOWN:
		{
			uint8_t mkc = SDLScan2MacKeyCode(event.key.scancode);
			if (mkc != 0xFF)
			{
				pEvt.type = PlatformEvent::Type::KeyDown;
				pEvt.macKeyCode = mkc;
			}
			break;
		}
		case SDL_EVENT_KEY_UP:
		{
			uint8_t mkc = SDLScan2MacKeyCode(event.key.scancode);
			if (mkc != 0xFF)
			{
				pEvt.type = PlatformEvent::Type::KeyUp;
				pEvt.macKeyCode = mkc;
			}
			break;
		}
		case SDL_EVENT_MOUSE_WHEEL:
			pEvt.type = PlatformEvent::Type::MouseWheel;
			pEvt.wheelX = event.wheel.x;
			pEvt.wheelY = event.wheel.y;
			break;
		case SDL_EVENT_DROP_FILE:
			if (event.drop.data && IsMachinePath(event.drop.data))
			{
				startDroppedMac(event.drop.data);
				break;
			}
			pEvt.type = PlatformEvent::Type::FileDrop;
			pEvt.filePath = event.drop.data;
			break;
		default:
			break;
	}

	return pEvt;
}

/* ── GL texture upload ───────────────────────────────── */

void ImGuiBackend::setTextureFilter(TextureFilter f)
{
	if (textureFilter_ == f) return;
	textureFilter_ = f;
	if (emuTextureId_)
	{
		GLenum glFilter = (f == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
		glBindTexture(GL_TEXTURE_2D, emuTextureId_);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, glFilter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, glFilter);
	}
}

void ImGuiBackend::setScalingMode(ScalingMode m)
{
	if (scalingMode_ == m) return;
	scalingMode_ = m;
	snapWindowIfNeeded();
}

void ImGuiBackend::snapWindowIfNeeded(int maxScale)
{
	if (!window_ || emuTexW_ == 0 || emuTexH_ == 0) return;
	if (uiState_ != UIState::Windowed) return;
	if (scalingMode_ != ScalingMode::PixelPerfect) return;
	snapWindowToScale(maxScale);
}

void ImGuiBackend::snapWindowToScale(int maxScale)
{
	int displayMax = getMaxFittingScale();
	if (displayMax > 0)
		maxScale = std::min(maxScale, displayMax);

	int w, h;
	SDL_GetWindowSize(window_, &w, &h);

	auto snap = ComputeIntegerSnap(w, h, emuTexW_, emuTexH_, maxScale);
	if (snap.width != w || snap.height != h)
	{
		snapping_ = true;
		SDL_SetWindowSize(window_, snap.width, snap.height);
		snapping_ = false;
	}
	currentScale_ = snap.scale;
}

int ImGuiBackend::getMaxFittingScale() const
{
	if (!window_ || emuTexW_ == 0 || emuTexH_ == 0) return 0;
	SDL_Rect usable;
	SDL_DisplayID did = SDL_GetDisplayForWindow(window_);
	if (!did || !SDL_GetDisplayUsableBounds(did, &usable)) return 0;
	return std::min(std::max(1, usable.w / emuTexW_),
				   std::max(1, usable.h / emuTexH_));
}

/* ── Action dispatch ─────────────────────────────────── */

void ImGuiBackend::executeAction(UIAction action)
{
	switch (action)
	{
		case UIAction::ToggleFullscreen:
			if (uiState_ == UIState::Fullscreen)
				enterWindowed();
			else
				enterFullscreen();
			overlayMode_ = OverlayMode::Hidden;
			break;
		case UIAction::ToggleScaling:
			setScalingMode(scalingMode_ == ScalingMode::PixelPerfect ? ScalingMode::Stretched
																	 : ScalingMode::PixelPerfect);
			break;
		case UIAction::Zoom:
			toggleZoom();
			break;
		case UIAction::Screenshot:
			captureScreenshot();
			break;
		case UIAction::SaveScreenshot:
			captureScreenshotToFile();
			break;
		case UIAction::SaveIconSnapshot:
			saveIconSnapshot();
			break;
		case UIAction::RemoveIconSnapshot:
			removeIconSnapshot();
			break;
		case UIAction::SpeedUp:
			g_speed = FasterSpeed(g_speed);
			break;
		case UIAction::SpeedDown:
			g_speed = SlowerSpeed(g_speed);
			break;
		case UIAction::SpeedReset:
			g_speed = 1;
			break;
		case UIAction::TogglePaused:
			g_speedStopped = !g_speedStopped;
			break;
		case UIAction::InsertDisk:
			/* Peek mode: dismiss immediately (Ctrl is held; overlay goes regardless).
			   Sticky mode: keep overlay open until dialog resolves. */
			if (overlayMode_ == OverlayMode::Peek || overlayMode_ == OverlayMode::PeekPending)
				overlayMode_ = OverlayMode::Hidden;
			fileDialog_.openImage(window_);
			break;
		case UIAction::MountToolDisk:
			mountToolDisk();
			break;
		case UIAction::Reboot:
			g_requestMacReset = true;
			overlayMode_ = OverlayMode::Hidden;
			break;
		case UIAction::PowerOff:
			g_requestMacOff = panel_.canClose();
			break;
		case UIAction::Interrupt:
			g_wantMacInterrupt = true;
			break;
		case UIAction::EditMac:
			pendingEdit_ = canEditMac(); // after the frame, as it opens a window
			break;
		case UIAction::ShowDisks:
			if (HasDiskBox()) toggleDrawer();
			break;
		case UIAction::KeepTemplate:
			pendingKeepTemplate_ = true; // after the frame, as it opens a box
			break;
		default:
			break;
	}
}

void ImGuiBackend::mountToolDisk()
{
	if (!isToolDiskAvailable())
	{
		overlay_.flash("Tool Disk not found", 2000);
		return;
	}

	/* Check if already mounted */
	if (isToolDiskMounted())
	{
		overlay_.flash("Tool Disk already mounted", 2000);
		return;
	}

	shell_->insertDiskOrRom(ToolDiskPath().c_str(), false);
	if (isToolDiskMounted()) overlay_.flash("Tool Disk mounted", 1500);
}

bool ImGuiBackend::isToolDiskAvailable() const
{
	return std::filesystem::exists(ToolDiskPath());
}

bool ImGuiBackend::isToolDiskMounted() const
{
	return std::ranges::any_of(MountedDisks(), &MountedDisk::isLocked);
}

static void pngWriteCallback(void *context, void *data, int size)
{
	auto *buf = static_cast<std::vector<uint8_t> *>(context);
	auto *bytes = static_cast<const uint8_t *>(data);
	buf->insert(buf->end(), bytes, bytes + size);
}

static std::vector<uint8_t> buildScreenshotPng(const uint32_t *src, int w, int h)
{
	std::vector<uint8_t> rgba(w * h * 4);
	for (int i = 0; i < w * h; ++i)
	{
		uint32_t px = src[i];
		rgba[i * 4 + 0] = (px >> 16) & 0xFF;
		rgba[i * 4 + 1] = (px >> 8) & 0xFF;
		rgba[i * 4 + 2] = px & 0xFF;
		rgba[i * 4 + 3] = 0xFF;
	}
	std::vector<uint8_t> pngBuf;
	stbi_write_png_to_func(pngWriteCallback, &pngBuf, w, h, 4, rgba.data(), w * 4);
	return pngBuf;
}

void ImGuiBackend::captureScreenshot()
{
	if (!shell_ || !shell_->getFramebuffer()) return;
	auto png = buildScreenshotPng(
		reinterpret_cast<const uint32_t *>(shell_->getFramebuffer()), emuTexW_, emuTexH_);
	if (!png.empty())
	{
		GetHostPasteboard().copyFromHost({}, std::move(png));
		overlay_.flash("Screenshot copied to clipboard", 2000);
	}
}

bool ImGuiBackend::canSaveIconSnapshot() const
{
	return shell_ && shell_->getFramebuffer() && !GetLaunchConfig().macFilePath.empty();
}

bool ImGuiBackend::hasIconSnapshot() const
{
	return !GetLaunchConfig().macFilePath.empty() && HasSnapshot(GetLaunchConfig().macFilePath);
}

void ImGuiBackend::saveIconSnapshot()
{
	if (!canSaveIconSnapshot()) return;
	auto png = buildScreenshotPng(
		reinterpret_cast<const uint32_t *>(shell_->getFramebuffer()), emuTexW_, emuTexH_);
	if (SaveSnapshot(GetLaunchConfig().macFilePath, png))
	{
		overlay_.flash("Screen saved as the launcher icon", 2000);
		showPictureInDock();
	}
	else
		overlay_.flash("Could not save the launcher icon", 3000);
}

void ImGuiBackend::removeIconSnapshot()
{
	if (GetLaunchConfig().macFilePath.empty()) return;
	if (RemoveSnapshot(GetLaunchConfig().macFilePath))
	{
		overlay_.flash("Launcher icon reset", 2000);
		showPictureInDock();
	}
}

struct ScreenshotSaveContext
{
	ImGuiBackend *backend;
	std::vector<uint8_t> png;
};

static void screenshotSaveCallback(void *userdata, const char *const *filelist, int /*filter*/)
{
	auto *ctx = static_cast<ScreenshotSaveContext *>(userdata);
	if (filelist && filelist[0])
	{
		FILE *f = fopen(filelist[0], "wb");
		if (f)
		{
			fwrite(ctx->png.data(), 1, ctx->png.size(), f);
			fclose(f);
			ctx->backend->flashOverlay("Screenshot saved", 2000);
		}
	}
	delete ctx;
}

void ImGuiBackend::captureScreenshotToFile()
{
	if (!shell_ || !shell_->getFramebuffer()) return;
	auto *ctx = new ScreenshotSaveContext;
	ctx->backend = this;
	ctx->png = buildScreenshotPng(
		reinterpret_cast<const uint32_t *>(shell_->getFramebuffer()), emuTexW_, emuTexH_);
	if (ctx->png.empty()) { delete ctx; return; }
	static const SDL_DialogFileFilter filters[] = {
		{"PNG Image", "png"}, {"All Files", "*"}
	};
	SDL_ShowSaveFileDialog(screenshotSaveCallback, ctx, window_, filters, 2, "screenshot.png");
}

/* The overlay stays after Cancel */
void ImGuiBackend::takeChosenFile()
{
	const auto path = fileDialog_.poll();
	if (!path) return;
	shell_->insertDiskOrRom(path->c_str(), false);
	hideOverlay();
}

void ImGuiBackend::uploadFramebuffer()
{
	if (!shell_ || !shell_->isFramebufferDirty()) return;

	glBindTexture(GL_TEXTURE_2D, emuTextureId_);
	GLenum glFilter = (textureFilter_ == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, glFilter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, glFilter);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, emuTexW_, emuTexH_, GL_BGRA,
					GL_UNSIGNED_INT_8_8_8_8_REV, shell_->getFramebuffer());
	shell_->clearDirtyFlag();
}

/* ── CRT effect + ImGui drawing ─────────────────────── */

void ImGuiBackend::setEffect(std::unique_ptr<RenderEffect> e)
{
	if (effect_) effect_->shutdown();
	effect_ = std::move(e);
	if (effect_) effect_->init();
}

void ImGuiBackend::displayEmulatorImage(float w, float h)
{
	ImVec2 pos = ImGui::GetCursorScreenPos();
	emuViewOriginX_ = pos.x;
	emuViewOriginY_ = pos.y;
	emuViewW_ = w;
	emuViewH_ = h;

	GLuint texId = emuTextureId_;
	if (effect_)
	{
		const ImGuiIO &io = ImGui::GetIO();
		int physW = std::max(1, (int)(w * io.DisplayFramebufferScale.x));
		int physH = std::max(1, (int)(h * io.DisplayFramebufferScale.y));
		texId = effect_->process(emuTextureId_, emuTexW_, emuTexH_, physW, physH);
	}
	ImGui::Image((ImTextureID)(intptr_t)texId, ImVec2(w, h));
}

void ImGuiBackend::drawViewportWindowed()
{
	ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	ImGui::SetNextWindowPos(ImVec2(0, 0));
	ImGui::SetNextWindowSize(displaySize);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
							 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
							 ImGuiWindowFlags_NoBringToFrontOnFocus |
							 ImGuiWindowFlags_NoSavedSettings;
	emuViewportHovered_ = false;

	/* Both modes need black background when window exceeds content */
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));

	if (ImGui::Begin("Macintosh", nullptr, flags))
	{
		emuViewportHovered_ = ImGui::IsWindowHovered();
		if (scalingMode_ == ScalingMode::PixelPerfect)
		{
			/* Largest integer scale that fits the window */
			int scaleX = std::max(1, static_cast<int>(displaySize.x) / emuTexW_);
			int scaleY = std::max(1, static_cast<int>(displaySize.y) / emuTexH_);
			int scale = std::min(scaleX, scaleY);
			float viewW = static_cast<float>(emuTexW_ * scale);
			float viewH = static_cast<float>(emuTexH_ * scale);
			float offsetX = (displaySize.x - viewW) * 0.5f;
			float offsetY = (displaySize.y - viewH) * 0.5f;
			ImGui::SetCursorPos(ImVec2(offsetX, offsetY));
			displayEmulatorImage(viewW, viewH);
		}
		else
		{
			auto vp = ComputeStretchedViewport(displaySize.x, displaySize.y, emuTexW_, emuTexH_);
			ImGui::SetCursorPos(ImVec2(vp.x, vp.y));
			displayEmulatorImage(vp.w, vp.h);
		}
	}
	ImGui::End();
	ImGui::PopStyleColor();
}

void ImGuiBackend::drawViewportFullscreen()
{
	ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	ImGui::SetNextWindowPos(ImVec2(0, 0));
	ImGui::SetNextWindowSize(displaySize);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
							 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar |
							 ImGuiWindowFlags_NoSavedSettings |
							 ImGuiWindowFlags_NoBringToFrontOnFocus;
	/* In CRT mode the barrel distortion produces black corners, so the
	   surrounding area must also be black to avoid a visible seam.    */
	ImVec4 bgColor = effect_ ? effect_->surroundColor()
	                         : ImVec4(0.102f, 0.102f, 0.102f, 1.0f);
	ImGui::PushStyleColor(ImGuiCol_WindowBg, bgColor);
	emuViewportHovered_ = false;
	if (ImGui::Begin("##FullscreenViewport", nullptr, flags))
	{
		emuViewportHovered_ = ImGui::IsWindowHovered();
		auto vp = ComputeStretchedViewport(displaySize.x, displaySize.y, emuTexW_, emuTexH_);
		float scaledW = vp.w;
		float scaledH = vp.h;

		if (scalingMode_ == ScalingMode::PixelPerfect)
		{
			int intScale = static_cast<int>(scaledW / emuTexW_);
			if (intScale >= 1)
			{
				float intW = emuTexW_ * intScale;
				float intH = emuTexH_ * intScale;
				if (intW <= displaySize.x && intH <= displaySize.y)
				{
					scaledW = intW;
					scaledH = intH;
				}
			}
		}

		float offsetX = (displaySize.x - scaledW) * 0.5f;
		float offsetY = (displaySize.y - scaledH) * 0.5f;
		ImGui::SetCursorPos(ImVec2(offsetX, offsetY));
		displayEmulatorImage(scaledW, scaledH);
	}
	ImGui::End();
	ImGui::PopStyleColor();
}

void ImGuiBackend::drawEmulatorViewport()
{
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

	switch (uiState_)
	{
		case UIState::Fullscreen:
			drawViewportFullscreen();
			break;
		default:
			drawViewportWindowed();
			break;
	}

	ImGui::PopStyleVar(2);
}

/* ── Window ──────────────────────────────────────────── */

bool ImGuiBackend::createWindow(const char *title, int width, int height, bool fullscreen)
{
	int winW = width;
	int winH = height;

	Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
	if (fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
	const bool isScripted = UiScript::get().isActive();
	if (isScripted) flags |= SDL_WINDOW_HIDDEN;

	window_ = SDL_CreateWindow(title, winW, winH, flags);
	if (!window_)
	{
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		return false;
	}
	SetMaxivmacIcon(window_); // until showPictureInDock() has that of the Mac

	overMacScale_ = 0;
	glContext_ = SDL_GL_CreateContext(window_);
	if (!glContext_)
	{
		fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return false;
	}
	SDL_GL_MakeCurrent(window_, glContext_);
	SDL_GL_SetSwapInterval(isScripted ? 0 : 1); // nothing shows a hidden window

	/* Initialize ImGui */
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO &io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
	io.ConfigWindowsMoveFromTitleBarOnly = true;
#if defined(__APPLE__)
	/* Disable ImGui's built-in Ctrl+Left-click → Right-click conversion.
	   We use Ctrl as the overlay activation key, so Ctrl+Click must reach
	   overlay buttons as a plain left-click. */
	io.ConfigMacOSXBehaviors = false;
#endif
	ImGui::StyleColorsDark();

	ImGui_ImplSDL3_InitForOpenGL(window_, glContext_);
	ImGui_ImplOpenGL3_Init("#version 150");

	/* Create GL texture for emulator framebuffer.
	   Use actual emulator resolution (g_screenWidth/Height), not the
	   window size which may include magnification scaling. */
	emuTexW_ = g_screenWidth;
	emuTexH_ = g_screenHeight;
	glGenTextures(1, &emuTextureId_);
	glBindTexture(GL_TEXTURE_2D, emuTextureId_);
	{
		GLenum glFilter = (textureFilter_ == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, glFilter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, glFilter);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, emuTexW_, emuTexH_, 0, GL_BGRA,
				 GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);

	if (effect_) effect_->init();

	/* Load tool disk icon (must be in the emulator's GL context) */
	{
		std::string iconPath = ResolveDataDir("") + "/defaults/floppy-color.png";
		overlay_.setToolDiskIcon(loadPngTexture(iconPath.c_str()));
	}

	showPictureInDock();
	return true;
}

void ImGuiBackend::destroyWindow()
{
	if (effect_) effect_->shutdown();
	if (emuTextureId_)
	{
		glDeleteTextures(1, &emuTextureId_);
		emuTextureId_ = 0;
	}
	if (glContext_)
	{
		SDL_GL_DestroyContext(glContext_);
		glContext_ = nullptr;
	}
	if (window_)
	{
		SDL_DestroyWindow(window_);
		window_ = nullptr;
	}
}

bool ImGuiBackend::recreateWindow(const char *title, int width, int height, bool fullscreen)
{
	destroyWindow();
	return createWindow(title, width, height, fullscreen);
}

void ImGuiBackend::setWindowTitle(const char *title)
{
	SDL_SetWindowTitle(window_, title);
}

void ImGuiBackend::getWindowSize(int *w, int *h)
{
	if (window_)
		SDL_GetWindowSize(window_, w, h);
	else
	{
		*w = 0;
		*h = 0;
	}
}

void ImGuiBackend::getWindowPosition(int *x, int *y)
{
	if (window_)
		SDL_GetWindowPosition(window_, x, y);
	else
	{
		*x = 0;
		*y = 0;
	}
}

void ImGuiBackend::setWindowPosition(int x, int y)
{
	if (window_) SDL_SetWindowPosition(window_, x, y);
}

void ImGuiBackend::setFullscreen(bool fullscreen)
{
	if (window_) SDL_SetWindowFullscreen(window_, fullscreen);
}

void ImGuiBackend::clearScreen()
{
	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	if (window_) SDL_GL_SwapWindow(window_);
}

/* ── Cursor ──────────────────────────────────────────── */

void ImGuiBackend::showCursor()
{
	if (!SDL_CursorVisible()) SDL_ShowCursor();
}
void ImGuiBackend::hideCursor()
{
	if (SDL_CursorVisible()) SDL_HideCursor(); // the panel may have shown it
}

void ImGuiBackend::setMouseGrab(bool grab)
{
	if (window_)
	{
		SDL_SetWindowMouseGrab(window_, grab);
		SDL_SetWindowRelativeMouseMode(window_, grab);
		relativeMouseMode_ = grab;
	}
}

/* ── Audio ───────────────────────────────────────────── */

bool ImGuiBackend::audioInit()
{
	return GetEmulatorConfig().soundEnabled ? SoundInit() : true;
}
void ImGuiBackend::audioStart()
{
	if (GetEmulatorConfig().soundEnabled) SoundStart();
}
void ImGuiBackend::audioStop()
{
	if (GetEmulatorConfig().soundEnabled) SoundStop();
}
void ImGuiBackend::audioShutdown()
{
	if (GetEmulatorConfig().soundEnabled) SoundUnInit();
}

/* ── Keyboard ────────────────────────────────────────── */

void ImGuiBackend::disableKeyRepeat()
{
	DisableKeyRepeat();
}
void ImGuiBackend::restoreKeyRepeat()
{
	RestoreKeyRepeat();
}

/* ── Dialog ──────────────────────────────────────────── */

void ImGuiBackend::showMessageBox(const char *title, const char *message)
{
	ShowBox(window_, title, message);
}

bool ImGuiBackend::confirm(const char *title, const char *message, const char *action)
{
	return AskBox(window_, title, message, action);
}

bool ImGuiBackend::getDisplayBounds(PlatformDisplayBounds *bounds)
{
	SDL_DisplayID did = SDL_GetPrimaryDisplay();
	if (did == 0) return false;
	const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(did);
	if (!mode) return false;
	bounds->w = mode->w;
	bounds->h = mode->h;
	return true;
}

void ImGuiBackend::onResolutionChanged(uint16_t newW, uint16_t newH)
{
	/* Recreate GL texture at the new resolution */
	emuTexW_ = newW;
	emuTexH_ = newH;

	if (emuTextureId_)
	{
		glDeleteTextures(1, &emuTextureId_);
		emuTextureId_ = 0;
	}
	glGenTextures(1, &emuTextureId_);
	glBindTexture(GL_TEXTURE_2D, emuTextureId_);
	{
		GLenum glFilter = (textureFilter_ == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, glFilter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, glFilter);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, newW, newH, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV,
				 nullptr);

	/* Resize SDL window only in Windowed mode.  Fullscreen handles
	   the new resolution automatically via aspect-ratio scaling. */
	if (uiState_ == UIState::Windowed)
		snapWindowToScale(2);
}

/* ── Zoom (custom maximize: largest Pixel Perfect, centered) ── */

void ImGuiBackend::toggleZoom()
{
	if (!window_ || emuTexW_ == 0 || emuTexH_ == 0) return;
	if (uiState_ != UIState::Windowed) return;

	int maxScale = getMaxFittingScale();
	if (maxScale <= 0) return;

	/* Current effective integer scale (floor of window/texture ratio) */
	int curW, curH;
	SDL_GetWindowSize(window_, &curW, &curH);
	int curScale = std::min(std::max(1, curW / emuTexW_),
						   std::max(1, curH / emuTexH_));

	/* Cycle: 1 → 2 → … → max → 1 */
	int nextScale = (curScale % maxScale) + 1;

	int newW = emuTexW_ * nextScale;
	int newH = emuTexH_ * nextScale;
	SDL_Rect usable;
	SDL_DisplayID did = SDL_GetDisplayForWindow(window_);
	SDL_GetDisplayUsableBounds(did, &usable);
	int cx = usable.x + (usable.w - newW) / 2;
	int cy = usable.y + (usable.h - newH) / 2;
	snapping_ = true;
	SDL_SetWindowSize(window_, newW, newH);
	SDL_SetWindowPosition(window_, cx, cy);
	snapping_ = false;
	currentScale_ = nextScale;
}

/* ── Paths ───────────────────────────────────────────── */

const char *ImGuiBackend::getAppParent()
{
	return SDL_GetBasePath();
}

char *ImGuiBackend::getPrefDir(const char *org, const char *app)
{
	return SDL_GetPrefPath(org, app);
}

void ImGuiBackend::freePath(void *path)
{
	SDL_free(path);
}
