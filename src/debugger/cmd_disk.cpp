/*
	cmd_disk.cpp — Debugger command: insert a disk, keep or discard its changes
*/

#include "debugger/cmd_util.h"
#include "debugger/dbg_io.h"
#include "debugger/debugger.h"
#include "platform/common/disk_io.h"
#include "platform/common/mac_disk_box.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

static void ListDisks(DbgIO &io)
{
	const std::vector<MountedDisk> disks = MountedDisks();
	if (disks.empty()) io.write("no disks\n");
	for (const MountedDisk &disk : disks)
		io.write("drive %d: %s, %s\n", static_cast<int>(disk.driveNo), disk.name.c_str(),
				 disk.isLocked		 ? "locked"
				 : disk.keepsChanges ? "changes kept"
									 : "changes discarded");
}

static void ListBox(DbgIO &io)
{
	const DiskBox &box = TheDiskBox();
	for (size_t i = 0; i < box.disks().size(); i++)
	{
		const DiskBox::Disk &disk = box.disks()[i];
		const std::string place = disk.drive ? box.drives()[*disk.drive].name : "in the box";
		io.write("%s, %s%s\n", disk.label.c_str(), place.c_str(), box.chosen() == i ? ", chosen" : "");
	}
	if (const std::string message = box.message(); !message.empty()) io.write("%s\n", message.c_str());
}

/* As with a click in the window of the box */
static void CommandBox(Debugger &dbg, const std::vector<Token> &args)
{
	const DiskBox &box = TheDiskBox();
	const std::string verb = args[1].isEnd() ? "" : args[1].text;
	const std::string name = verb.empty() || args[2].isEnd() ? "" : JoinTokens(args, 2);
	if (!HasDiskBox()) return dbg.error("only a Mac from a .mac file has a box of disks");
	if (verb == "disk")
	{
		const auto disk = std::ranges::find(box.disks(), name, &DiskBox::Disk::label);
		if (disk == box.disks().end()) return dbg.error("there is no disk \"%s\" in the box", name.c_str());
		ClickDisk(static_cast<size_t>(disk - box.disks().begin()));
	}
	else if (verb == "drive")
	{
		const auto drive = std::ranges::find(box.drives(), name, &DiskBox::Drive::name);
		if (drive == box.drives().end()) return dbg.error("there is no drive \"%s\"", name.c_str());
		ClickDrive(static_cast<size_t>(drive - box.drives().begin()));
	}
	else if (verb == "next" && (name == "on" || name == "off"))
		TheDiskBox().setInsertsNext(name == "on");
	else if (verb == "asked" && (name == "on" || name == "off"))
		TheDiskBox().setInsertsAsked(name == "on");
	else if (!verb.empty())
		return dbg.usage("guest disk box [disk <name> | drive <name> | next on|off | asked on|off]");
	ListBox(dbg.io());
}

void CmdDisk(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string sub = args.empty() ? "" : args[0].text;
	if (sub == "list" && args[1].isEnd())
	{
		ListDisks(dbg.io());
	}
	else if (sub == "box")
	{
		CommandBox(dbg, args);
	}
	else if (sub == "insert" && !args[1].isEnd())
	{
		if (Sony_Insert1(JoinTokens(args, 1).c_str(), false))
			ListDisks(dbg.io());
		else
			dbg.error("the disk was not inserted");
	}
	else if (sub == "keep" && args[1].isNumberUpTo(UINT16_MAX))
	{
		bool keep = false;
		if (!ParseOnOff(dbg, args, 2, keep)) return;
		const std::string reason = SetKeepsChanges(static_cast<DriveIndex>(args[1].numValue), keep);
		if (!reason.empty())
			dbg.error("%s", reason.c_str());
		else
			ListDisks(dbg.io());
	}
	else
	{
		dbg.usage("guest disk list | insert <path> | keep <drive> on|off | box ...");
	}
}
