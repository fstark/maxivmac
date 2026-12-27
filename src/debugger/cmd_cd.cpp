/*
	cmd_cd.cpp — Debugger command: insert, change and eject the disc of a CD-ROM drive
*/

#include "debugger/cmd_util.h"
#include "debugger/dbg_io.h"
#include "debugger/debugger.h"
#include "platform/common/cd_drives.h"

#include <string>
#include <vector>

static void ListDrives(DbgIO &io)
{
	const std::vector<CdDrive> drives = CdDrives();
	if (drives.empty()) io.write("no CD-ROM drives\n");
	for (const CdDrive &drive : drives)
		io.write("ID %d: %s\n", drive.id, drive.path.empty() ? "no disc" : drive.path.c_str());
}

void CmdCd(Debugger &dbg, const std::vector<Token> &args)
{
	static constexpr int kMaxId = 6;
	const std::string sub = args.empty() ? "" : args[0].text;
	const bool hasId = !sub.empty() && args[1].isNumberUpTo(kMaxId);
	const int id = hasId ? static_cast<int>(args[1].numValue) : 0;
	std::string problem;
	if (sub == "insert" && hasId && !args[2].isEnd())
		problem = InsertDisc(id, JoinTokens(args, 2));
	else if (sub == "eject" && hasId && args[2].isEnd())
		problem = EjectDisc(id);
	else if (sub != "list" || !args[1].isEnd())
	{
		dbg.usage("guest cd list | insert <id> <path> | eject <id>");
		return;
	}
	if (!problem.empty())
		dbg.error("%s", problem.c_str());
	else
		ListDrives(dbg.io());
}
