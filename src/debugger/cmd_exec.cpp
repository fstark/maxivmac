/*
	cmd_exec.cpp — Execution commands: run, continue, step, stepi, next, finish, until
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"

#include "core/machine.h"
#include "cpu/m68k.h"

void CmdRun(Debugger &dbg, const std::vector<Token> &args)
{
	const bool background = !args.empty() && args[0].isOperator("&");
	if (!ExpectEnd(dbg, args, background ? 1 : 0)) return;
	if (background && !dbg.io().isSocket())
	{
		dbg.error("'&' needs --debugserver: here, press Ctrl-C to stop the guest");
		return;
	}
	if (background) dbg.runInBackground();
	// Resume a suspended script, unless this is a breakpoint's command list,
	// or the script is waiting on its own condition (the wait resumes it).
	if (!dbg.inBreakpointCommands() && !dbg.inScript() && !dbg.scriptWaitPending() &&
		dbg.hasPendingScript())
	{
		dbg.tryResumeScript();
		return;
	}
	if (background) return;
	dbg.io().write("[running]\n");
	dbg.setRunning();
}

void CmdContinue(Debugger &dbg, const std::vector<Token> &args)
{
	CmdRun(dbg, args);
}

/* Stepping starts from the current instruction */
static bool RequireStopped(Debugger &dbg)
{
	if (dbg.isStopped()) return true;
	dbg.error("the guest is running: 'interrupt' it first");
	return false;
}

void CmdStep(Debugger &dbg, const std::vector<Token> &args)
{
	uint32_t n;
	if (ParseCount(dbg, args, n) && RequireStopped(dbg)) dbg.setStepping(n);
}

void CmdNext(Debugger &dbg, const std::vector<Token> &args)
{
	uint32_t n;
	if (ParseCount(dbg, args, n) && RequireStopped(dbg)) dbg.next(n);
}

void CmdFinish(Debugger &dbg, const std::vector<Token> &args)
{
	if (!ExpectEnd(dbg, args, 0) || !RequireStopped(dbg)) return;
	uint32_t d[8], a[8];
	m68k_getRegs(d, a);
	dbg.io().write("[finishing, SP=$%08X]\n", a[7]);
	dbg.setFinishing(a[7]);
}

void CmdUntil(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string text = JoinTokens(args, 0);
	if (text.empty())
	{
		dbg.usage("until <addr>");
		return;
	}
	Location loc;
	if (!ParseLocation(dbg, text, loc)) return;
	if (loc.trapWord != 0)
	{
		dbg.error("'%s' is a trap: use 'wait trap %s'", text.c_str(), text.c_str());
		return;
	}
	dbg.io().write("[running until $%08X]\n", loc.addr);
	dbg.setUntil(loc.addr);
}

void CmdSource(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string path = JoinTokens(args, 0);
	if (path.empty())
	{
		dbg.usage("source <path>");
		return;
	}
	if (!SourceFile(dbg, path)) dbg.setFailed();
}
