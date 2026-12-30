/*
	launcher_view.h — the shelves with the Macs, and the card of the selected one

	See docs/specs/MACHINES.md.  It draws, and says what the user asked: the launcher
	(launcher_app.h) does it.
*/

#pragma once

#include "config/mac_file.h"
#include "platform/desk_ui.h"
#include "platform/machine_textures.h"

#include <string>
#include <vector>

struct ShelfMachine
{
	MacFileEntry entry;
	std::string title;	  // its name, or the Mac that a template is
	std::string subtitle; // its model, or its System if the model is its name
	bool isTemplate = false;
	bool isOn = false;		 // it runs
	bool isStarting = false; // not yet
	std::string problem;	 // why it can't start
	std::string lastUsed;	 // "Last used yesterday"

	bool isReadable() const { return !entry.rawContent.empty(); } // its file can be used
};

struct LauncherRequest
{
	enum class Kind
	{
		None,
		Start, // or show
		Edit,
		ShowFile,
		Copy, // Duplicate, Make it mine
		OpenFolder, // its path is that of the folder
		Delete,
		NewFrom, // a template
		NewEmpty
	};
	Kind kind = Kind::None;
	std::string path;
};

class LauncherView
{
public:
	LauncherRequest draw(desk::Ui &ui, MachineTextures &textures, float scale,
						 const std::vector<ShelfMachine> &machines);

	const std::string &selected() const { return selected_; }
	void select(std::string path)
	{
		selected_ = std::move(path);
		mustReveal_ = true;
	}

private:
	struct Frame; // what draw() got
	void drawShelves(Frame &frame);
	void drawShelf(Frame &frame, float &y, const char *title, bool isTemplates);
	void drawMachine(Frame &frame, const ShelfMachine &machine, float x, float floor, float pictureSize);
	void drawNewMac(Frame &frame, float x, float floor);
	void drawCard(Frame &frame, const ShelfMachine &machine);
	void drawButtons(Frame &frame, const ShelfMachine &machine, float y);
	float drawRows(Frame &frame, const ShelfMachine &machine, float y);
	void drawPopups(Frame &frame);
	void handleKeys(Frame &frame);

	std::string selected_;
	bool mustReveal_ = true;
	float scroll_ = 0, contentHeight_ = 0;
};
