/*
	imgui_backend.h — ImGui + SDL3 + OpenGL3 implementation of PlatformBackend

	Renders the emulator viewport as a GL texture in an ImGui window,
	with a menu bar and (eventually) debug windows. Uses SDL3 for
	windowing/input and OpenGL3 for rendering.
*/

#ifndef IMGUI_BACKEND_H
#define IMGUI_BACKEND_H

#include "platform/platform_backend.h"
#include "platform/common/disk_notices.h"
#include "platform/disk_drawer.h"
#include "platform/file_dialog.h"
#include "platform/imgui_overlay.h"
#include "platform/render_effect.h"
#include "platform/running_panel.h"
#include "platform/toast.h"
#include "core/config_loader.h"
#include "launcher/running_macs.h"
#include <SDL3/SDL.h>
#include <memory>

typedef unsigned int GLuint;

/* UI state machine — determines what the backend draws each frame. */
enum class UIState
{
	Windowed,	// Running emulation in a window (no chrome)
	Fullscreen, // Running emulation fullscreen
};

/* Scaling mode for the emulator viewport. */
enum class ScalingMode : uint8_t
{
	PixelPerfect,
	Stretched
};

/* Actions that can be triggered by shortcuts or overlay buttons. */
enum class UIAction : uint8_t
{
	None,
	ToggleFullscreen,
	ToggleScaling,
	Zoom,
	Screenshot,
	SaveScreenshot,
	SaveIconSnapshot,	// current screen becomes the launcher icon
	RemoveIconSnapshot, // launcher icon goes back to the stylised desktop
	SpeedUp,
	SpeedDown,
	SpeedReset,
	TogglePaused,
	InsertDisk,
	MountToolDisk,
	Reboot,
	PowerOff,
	Interrupt,
	EditMac,	  // opens the edit panel
	ShowDisks,	  // or hides them: the drawer
	KeepTemplate, // the template that is tried becomes a machine of the user
};

/* GL texture filter for the emulator viewport. */
enum class TextureFilter
{
	Nearest,
	Linear
};

class ImGuiBackend : public PlatformBackend
{
public:
	ImGuiBackend() = default;
	~ImGuiBackend() override = default;

	bool init(EmulatorShell *shell) override;
	void shutdown() override;
	void runLoop() override;

	bool createWindow(const char *title, int width, int height, bool fullscreen) override;
	void destroyWindow() override;
	bool recreateWindow(const char *title, int width, int height, bool fullscreen) override;
	void setWindowTitle(const char *title) override;
	void getWindowSize(int *w, int *h) override;
	void getWindowPosition(int *x, int *y) override;
	void setWindowPosition(int x, int y) override;
	void setFullscreen(bool fullscreen) override;
	void clearScreen() override;

	void showCursor() override;
	void hideCursor() override;
	void setMouseGrab(bool grab) override;

	bool audioInit() override;
	void audioStart() override;
	void audioStop() override;
	void audioShutdown() override;

	void disableKeyRepeat() override;
	void restoreKeyRepeat() override;

	void showMessageBox(const char *title, const char *message) override;
	bool confirm(const char *title, const char *message, const char *action) override;
	bool getDisplayBounds(PlatformDisplayBounds *bounds) override;
	void onResolutionChanged(uint16_t newW, uint16_t newH) override;

	const char *getAppParent() override;
	char *getPrefDir(const char *org, const char *app) override;
	void freePath(void *path) override;

	/* UI state transitions */
	void setUIState(UIState state) { uiState_ = state; }
	UIState getUIState() const { return uiState_; }
	void enterWindowed();
	void enterFullscreen();

	/* GL texture filter */
	void setTextureFilter(TextureFilter f);
	TextureFilter textureFilter() const { return textureFilter_; }

	/* Scaling mode */
	ScalingMode scalingMode() const { return scalingMode_; }
	void setScalingMode(ScalingMode m);

	/* Post-process effect (null = plain pass-through) */
	void setEffect(std::unique_ptr<RenderEffect> e);
	bool hasEffect() const { return effect_ != nullptr; }

	/* Action dispatch (used by overlay and shortcuts) */
	void executeAction(UIAction action);

	/* A template can only be kept, and a Mac described by options has no file */
	bool canEditMac() const;

	/* Launcher icon snapshot: only for machines started from a .mac file. */
	bool canSaveIconSnapshot() const;
	bool hasIconSnapshot() const;

	/* Tool Disk state queries (used by overlay) */
	bool isToolDiskMounted() const;
	bool isToolDiskAvailable() const;

	/* Dismiss the overlay (callable from async callbacks) */
	void hideOverlay() { overlayMode_ = OverlayMode::Hidden; }
	void flashOverlay(const char *msg, uint32_t ms) { overlay_.flash(msg, ms); }

	/* Shell accessor (for file dialog callback) */
	EmulatorShell *shell() { return shell_; }

private:
	EmulatorShell *shell_ = nullptr;
	SDL_Window *window_ = nullptr;
	SDL_GLContext glContext_ = nullptr;
	GLuint emuTextureId_ = 0;
	int emuTexW_ = 0;
	int emuTexH_ = 0;
	float emuViewOriginX_ = 0;
	float emuViewOriginY_ = 0;
	float emuViewW_ = 0;
	float emuViewH_ = 0;
	bool relativeMouseMode_ = false;
	bool emuViewportHovered_ = false;
	TextureFilter textureFilter_ = TextureFilter::Linear;
	ScalingMode scalingMode_ = ScalingMode::PixelPerfect;
	std::unique_ptr<RenderEffect> effect_;
	bool snapping_ = false;
	int currentScale_ = 2;

	/* UI state */
	UIState uiState_ = UIState::Windowed;
	enum class OverlayMode : uint8_t
	{
		Hidden,
		PeekPending,
		Peek,
		Sticky
	};
	OverlayMode overlayMode_ = OverlayMode::Hidden;
	uint64_t ctrlDownTick_ = 0;
	static constexpr uint64_t kPeekThresholdMs = 250;

	/* Overlay */
	ControlOverlay overlay_;
	bool pendingKeepTemplate_ = false;

	/* Saved window geometry for returning from fullscreen */
	int savedWinX_ = 0, savedWinY_ = 0;
	int savedWinW_ = 0, savedWinH_ = 0;

	/* Zoom — cycles through integer scales 1× … max× (no saved state needed) */

	PlatformEvent translateSdlEvent(SDL_Event &event);
	bool imGuiConsumedEvent(const SDL_Event &event) const;
	void uploadFramebuffer();
	void drawEmulatorViewport();
	void drawViewportWindowed();
	void drawViewportFullscreen();
	void displayEmulatorImage(float w, float h);

	/* Several Macs at once (launcher/running_macs.h) */
	std::vector<StartingMac> starting_; // machines dropped on this one
	uint64_t lastRequestTick_ = 0;
	void startDroppedMac(const char *macPath);
	void pollOtherMacs();
	void comeToFront();
	void followScript(); // --ui-script
	void showPictureInDock();

	/* The edit panel of this Mac */
	RunningPanel panel_;
	bool pendingEdit_ = false;
	FileDialog fileDialog_;
	void editMac();
	void applyNow(const RunningPanel::Saved &saved);

	/* The disks of this Mac, over its screen */
	DiskDrawer drawer_;
	DiskNotices notices_;
	Toast toast_;
	desk::Ui overMac_; // what both are drawn with
	float overMacScale_ = 0;
	void loadFontsOverMac();
	void followDisks();
	void tell(const DiskNotices::Notice &notice);
	void drawOverMac();
	void toggleDrawer();
	void leaveDrawer();

	/* Per-state draw dispatchers */
	void drawWindowedState();
	void drawFullscreenState();

	/* Actions / shortcuts */
	void captureScreenshot();
	void captureScreenshotToFile();
	void saveIconSnapshot();
	void removeIconSnapshot();
	void takeChosenFile();
	void mountToolDisk();
	void keepTemplate();
	bool keepChanges(DriveIndex driveNo, bool keep);
	void toggleZoom();

	/* Snap window to nearest integer scale that fits the display.
	   snapWindowIfNeeded: only acts in Windowed + PixelPerfect mode.
	   snapWindowToScale:  unconditional workhorse. */
	void snapWindowIfNeeded(int maxScale = 999);
	void snapWindowToScale(int maxScale = 999);

	/* Largest integer scale where guest×scale fits the usable display area.
	   Returns 0 if display bounds cannot be queried. */
	int getMaxFittingScale() const;

};

#endif /* IMGUI_BACKEND_H */
