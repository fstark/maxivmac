/*
	cmd_drive.cpp — Debugger command: mount/unmount/list shared drives
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"
#include "core/extn_extfs.h"
#include "core/rig.h"

#include <climits>

void CmdDrive(Debugger &dbg, const std::vector<Token> &args)
{
	auto &io = dbg.io();
	const std::string sub = args.empty() ? "" : args[0].text;

	if (sub == "mount" && !args[1].isEnd())
	{
		const std::string path = JoinTokens(args, 1);
		const int slot = ExtFSMountDrive(path);
		if (slot < 0)
			dbg.error("cannot mount '%s': not a directory, or no free slot", path.c_str());
		else
		{
			g_rig->askToWake();
			io.write("mounted slot %d\n", slot);
		}
	}
	else if (sub == "unmount" && args[1].isNumberUpTo(INT_MAX))
	{
		if (!ExpectEnd(dbg, args, 2)) return;
		const int slot = static_cast<int>(args[1].numValue);
		if (!ExtFSUnmountDrive(slot))
			dbg.error("slot %d is not mounted", slot);
		else
			io.write("unmounted slot %d\n", slot);
	}
	else if (sub == "list" && args[1].isEnd())
	{
		auto printLine = [](void *ctx, const char *line)
		{ static_cast<DbgIO *>(ctx)->write("%s\n", line); };
		ExtFSDriveList(printLine, &io);
	}
	else
	{
		dbg.usage("guest drive mount <path> | unmount <slot> | list");
	}
}
