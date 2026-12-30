/*
	machine_panel.h — the edit panel: the Mac on its desk, with what is plugged into it

	See docs/specs/MACHINES.md, section 4.  Nothing on the page is a control: a click on a thing
	opens a popup with its settings.  The rules are in launcher/machine_edit.h.
*/

#pragma once

#include "launcher/machine_edit.h"
#include "platform/desk_ui.h"
#include "platform/file_dialog.h"
#include "platform/machine_textures.h"

#include <SDL3/SDL.h>
#include <functional>
#include <string>

class MachinePanel
{
public:
	enum class Result
	{
		None,
		Cancelled,
		Saved,
		SavedToStart, // and the panel stays, to change it again after a try
		ShowMac,	  // that is on
		Delete		  // the whole machine
	};

	// "isOn": it is the panel of a running Mac, which can't be renamed
	explicit MachinePanel(MachineEdit edit, bool isOn = false) : edit_(std::move(edit)), isOn_(isOn) {}

	Result draw(desk::Ui &ui, MachineTextures &textures, float scale, SDL_Window *window);
	// In the launcher: what its Mac does now
	void setMacState(bool isRunning, bool isStarting) { isRunning_ = isRunning, isStarting_ = isStarting; }
	// Something that the user must know
	void tell(desk::Ui &ui, const std::string &text) { say(ui, text); }
	// A file or a folder dropped at this place of the window
	void drop(desk::Ui &ui, const std::string &path, float x, float y);

	const MachineEdit &edit() const { return edit_; }
	const std::string &savedPath() const { return savedPath_; }

private:
	enum class Wanted // from the file dialog
	{
		Nothing,
		Drive,
		HardDisk,
		Disc,
		Folder
	};

	struct Picture
	{
		desk::Rect all, mac, screen;
		bool hasMonitor; // beside or on the Mac
	};
	static Picture pictureOf(const MacFileEntry &entry);

	/* What is on the desk */
	void drawTop(desk::Ui &ui, SDL_Window *window, Result &result);
	void drawMac(desk::Ui &ui, MachineTextures &textures, float scale);
	void drawTexts(desk::Ui &ui);
	void drawDrives(desk::Ui &ui);
	void drawDrive(desk::Ui &ui, size_t index, const desk::Rect &rect);
	void drawScsi(desk::Ui &ui);
	void drawDevice(desk::Ui &ui, int id, const desk::Rect &rect);
	void drawCable(desk::Ui &ui);
	void drawTips(desk::Ui &ui);
	void drawBottom(desk::Ui &ui);
	desk::Mouse thing(desk::Ui &ui, const char *name, const desk::Rect &rect, float rounding, const char *popup, int at = -1);

	/* Popups */
	void drawPopups(desk::Ui &ui, SDL_Window *window);
	float monitorPopup(desk::Ui &ui, float x, float y, float width);
	float videoMemoryChoices(desk::Ui &ui, float x, float y, float width);
	float bestScreen(desk::Ui &ui, float x, float y, float width);
	void sizesInfo(desk::Ui &ui, const char *name, float middleX, float middleY, ImU32 background);
	float sizesPopup(desk::Ui &ui, float x, float y, float width) const;
	float sizePopup(desk::Ui &ui, float x, float y, float width);
	float macPopup(desk::Ui &ui, float x, float y, float width);
	float drivePopup(desk::Ui &ui, float x, float y, float width);
	float addDrivePopup(desk::Ui &ui, SDL_Window *window, float x, float y, float width);
	float devicePopup(desk::Ui &ui, SDL_Window *window, float x, float y, float width);
	float addDevicePopup(desk::Ui &ui, SDL_Window *window, float x, float y, float width);
	float newDiskPopup(desk::Ui &ui, float x, float y, float width);
	float networkPopup(desk::Ui &ui, float x, float y, float width);
	float portPopup(desk::Ui &ui, float x, float y, float width);
	float foldersPopup(desk::Ui &ui, SDL_Window *window, float x, float y, float width);
	float speedPopup(desk::Ui &ui, float x, float y, float width);
	float batteryPopup(desk::Ui &ui, float x, float y, float width);
	float tipsPopup(desk::Ui &ui, float x, float y, float width);
	float drawNote(desk::Ui &ui, float x, float y, float width, const std::string &note) const;

	void open(desk::Ui &ui, const char *popup, int at = -1);
	void say(desk::Ui &ui, const std::string &text); // in the popup that is open, or a new one
	void ask(SDL_Window *window, Wanted wanted);
	void useAnswer(desk::Ui &ui);
	std::string diskDetail(const std::string &image) const;
	bool drawKeepBadge(desk::Ui &ui, const std::string &file, float x, float y, bool keepsChanges,
					   const std::function<std::string(bool)> &change);
	static desk::Rect driveRect(size_t index);
	desk::Rect scsiRect(int id) const;

	MachineEdit edit_;
	bool isOn_;
	bool isRunning_ = false, isStarting_ = false; // for the launcher
	std::string savedPath_;
	FileDialog dialog_;
	Wanted wanted_ = Wanted::Nothing;
	int wantedAt_ = -1;
	int at_ = -1; // the drive or the SCSI ID of the popup
	size_t openTip_ = 0;
	std::string note_;
	std::string width_, height_, hostPort_, guestPort_, diskSize_; // that are typed
	bool isPortOpen_ = false;
};
