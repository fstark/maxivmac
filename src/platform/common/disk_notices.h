/*
	disk_notices.h — what is said about the disks that go in and come out: when the drawer opens
	by itself, when it closes, and the words that pass at the top of the screen

	Only the rules.  See docs/features/DISK_BOX.md.
*/

#pragma once

#include "platform/common/disk_box.h"

#include <cstdint>
#include <optional>
#include <string>

struct DiskNews
{
	enum class Kind : uint8_t
	{
		Inserted,	   // for the reason below
		CameOut,	   // and nothing took its place
		NothingToStart,
		CannotGive,	   // the disk that the Mac asks for
		MustChoose,	   // a drive, or what to eject, for the disk that the user just gave
		SwitchedOff,   // what came out was on purpose
		Restarts,	   // the same
	};
	Kind kind;
	std::string label = {}; // of the disk
	DiskBox::Reason reason = DiskBox::Reason::User;
};

class DiskNotices
{
public:
	// The state of the drawer
	enum class Drawer : uint8_t
	{
		Closed,
		OpenedByUser,
		OpenedByItself
	};
	struct Notice
	{
		bool opensDrawer = false, closesDrawer = false;
		std::string words = {}; // that pass, if there are any
	};

	// Times are in milliseconds
	Notice add(const DiskNews &news, Drawer drawer, uint64_t now);
	// At each frame: some things are only said if nothing else happens
	Notice wait(Drawer drawer, bool hasHardDisk, uint64_t now);

private:
	struct Empty
	{
		std::string label; // what came out
		bool isNeeded;	   // the Mac can't go on
		uint64_t since;
	};
	std::optional<Empty> empty_;
	bool isOff_ = false;
};
