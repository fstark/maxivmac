/*
	cmd_disk.cpp — Debugger command: insert a disk, keep or discard its changes
*/

#include "debugger/cmd_util.h"
#include "debugger/dbg_io.h"
#include "debugger/debugger.h"
#include "platform/common/disk_io.h"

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

void CmdDisk(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string sub = args.empty() ? "" : args[0].text;
	if (sub == "list" && args[1].isEnd())
	{
		ListDisks(dbg.io());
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
		dbg.usage("guest disk list | insert <path> | keep <drive> on|off");
	}
}
