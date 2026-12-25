/*
	cmd_checkpoint.cpp — checkpoint, restore
*/
#include "core/config_loader.h"
#include "core/main.h"
#include "core/state_recorder.hpp"
#include "debugger/checkpoint.h"
#include "debugger/cmd_util.h"
#include "debugger/debugger.h"

#include <algorithm>

void CmdCheckpoint(Debugger &dbg, const std::vector<Token> &args)
{
	const bool named = !args.empty() && !args[0].isEnd();
	if (!ExpectEnd(dbg, args, named ? 1 : 0)) return;
	if (!GetLaunchConfig().headless)
		dbg.error("checkpoints need --headless");
	else if (g_recorder.active())
		dbg.error("checkpoints don't work with --record, --verify or a trace file");
	else if (!GetLaunchConfig().audioOutPath.empty())
		dbg.error("checkpoints don't work with --audio-out");
	else if (dbg.inBreakpointCommands())
		dbg.error("checkpoint can't be used in a breakpoint's commands");
	else
		dbg.checkpoint(named ? args[0].text : std::to_string(Checkpoints().size() + 1));
}

void CmdRestore(Debugger &dbg, const std::vector<Token> &args)
{
	const bool named = !args.empty() && !args[0].isEnd();
	if (!ExpectEnd(dbg, args, named ? 1 : 0)) return;
	const auto &names = Checkpoints();
	if (names.empty())
		dbg.error("no checkpoint yet");
	else if (dbg.inBreakpointCommands())
		dbg.error("restore can't be used in a breakpoint's commands");
	else if (named && std::ranges::find(names, args[0].text) == names.end())
	{
		std::string all;
		for (const auto &n : names)
			all += (all.empty() ? "\"" : ", \"") + n + "\"";
		dbg.error("no checkpoint \"%s\"; there is %s", args[0].text.c_str(), all.c_str());
	}
	else
		dbg.restoreCheckpoint(named ? args[0].text : names.back());
}
