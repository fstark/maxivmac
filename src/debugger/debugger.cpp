/*
	debugger.cpp — Debugger singleton, state machine, and command loop
*/

#include "debugger/debugger.h"
#include "guest/guest_screen.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/expr.h"
#include "debugger/script_suspend.h"
#include "debugger/cmd_script.h"
#include "debugger/checkpoint.h"
#include "core/saved_pram.h"
#include "core/extn_extfs.h"
#include "platform/common/disk_io.h"
#include "debugger/cmd_util.h"
#include "debugger/settings.h"

#include "core/main.h"
#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "cpu/m68k.h"
#include "cpu/trap_counter.h"
#include "cpu/trap_tracer.h"
#include "cpu/disasm.h"
#include "util/time_limit.h"

#include <algorithm>
#include <bitset>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <utility>

/* ── Forward declarations for command handlers ──────── */

void CmdRun(Debugger &dbg, const std::vector<Token> &args);
void CmdContinue(Debugger &dbg, const std::vector<Token> &args);
void CmdStep(Debugger &dbg, const std::vector<Token> &args);
void CmdNext(Debugger &dbg, const std::vector<Token> &args);
void CmdFinish(Debugger &dbg, const std::vector<Token> &args);
void CmdUntil(Debugger &dbg, const std::vector<Token> &args);
void CmdBreak(Debugger &dbg, const std::vector<Token> &args);
void CmdTbreak(Debugger &dbg, const std::vector<Token> &args);
void CmdDelete(Debugger &dbg, const std::vector<Token> &args);
void CmdDisable(Debugger &dbg, const std::vector<Token> &args);
void CmdEnable(Debugger &dbg, const std::vector<Token> &args);
void CmdWatch(Debugger &dbg, const std::vector<Token> &args);
void CmdRwatch(Debugger &dbg, const std::vector<Token> &args);
void CmdAwatch(Debugger &dbg, const std::vector<Token> &args);
void CmdCommands(Debugger &dbg, const std::vector<Token> &args);
void CmdIgnore(Debugger &dbg, const std::vector<Token> &args);
void CmdExamine(Debugger &dbg, const std::vector<Token> &args);
void CmdPrint(Debugger &dbg, const std::vector<Token> &args);
void CmdSet(Debugger &dbg, const std::vector<Token> &args);
void CmdShow(Debugger &dbg, const std::vector<Token> &args);
void CmdFind(Debugger &dbg, const std::vector<Token> &args);
void CmdDisas(Debugger &dbg, const std::vector<Token> &args);
void CmdTrace(Debugger &dbg, const std::vector<Token> &args);
void CmdInfo(Debugger &dbg, const std::vector<Token> &args);
void CmdLog(Debugger &dbg, const std::vector<Token> &args);
void CmdDiag(Debugger &dbg, const std::vector<Token> &args);
void CmdBacktrace(Debugger &dbg, const std::vector<Token> &args);
void CmdHelp(Debugger &dbg, const std::vector<Token> &args);
void CmdQuit(Debugger &dbg, const std::vector<Token> &args);
void CmdExit(Debugger &dbg, const std::vector<Token> &args);
void CmdSource(Debugger &dbg, const std::vector<Token> &args);
void CmdGuest(Debugger &dbg, const std::vector<Token> &args);
void CmdWait(Debugger &dbg, const std::vector<Token> &args);
void CmdFail(Debugger &dbg, const std::vector<Token> &args);
void CmdClose(Debugger &dbg, const std::vector<Token> &args);
void CmdCheckpoint(Debugger &dbg, const std::vector<Token> &args);
void CmdRestore(Debugger &dbg, const std::vector<Token> &args);

static void CmdInterrupt(Debugger &dbg, const std::vector<Token> &args)
{
	if (!ExpectEnd(dbg, args, 0)) return;
	if (dbg.isStopped())
		dbg.io().write("The guest is already stopped.\n");
	else
		dbg.stop("interrupted");
}

static void CmdDebugger(Debugger &dbg, const std::vector<Token> &)
{
	dbg.io().write("[script break — type 'continue' to resume]\n");
	dbg.setScriptMode(false); // override auto-exit
	dbg.requestScriptBreak();
}

/* ── Command table ──────────────────────────────────── */

static CmdEntry s_commands[] = {
	{"run", "r", CmdRun, "Resume execution (alias: continue, c)",
	 "run | continue [&]\n  Resume execution from current PC until next breakpoint or Ctrl-C.\n"
	 "  With &, a debug client gets the prompt back at once.\n",
	 "Execution"},
	{"continue", "c", CmdContinue, "Resume execution (alias: run, r)",
	 "continue | run [&]\n  Resume execution from current PC until next breakpoint or Ctrl-C.\n"
	 "  With &, a debug client gets the prompt back at once.\n",
	 "Execution"},
	{"interrupt", "", CmdInterrupt, "Stop a guest running in the background",
	 "interrupt\n  Stop the guest, after 'continue &' or when a client left it running.\n",
	 "Execution"},
	{"next", "n", CmdNext, "Execute N instructions, stepping over calls",
	 "next [N]\n  Execute N instructions (default 1), stepping over JSR/BSR/A-line traps.\n",
	 "Execution"},
	{"step", "s", CmdStep, "Execute N instructions, stepping into calls",
	 "step [N]\n  Execute N instructions (default 1), stepping into calls.\n", "Execution"},
	{"finish", "fin", CmdFinish, "Run until current function/trap returns",
	 "finish\n  Run until the current frame returns (SP >= saved SP and RTS/RTE/RTD).\n"
	 "  Works with A-line trap calls: stops when the trap handler returns to caller.\n",
	 "Execution"},
	{"until", "u", CmdUntil, "Run until address", "until <addr>\n  Run until PC reaches <addr>.\n",
	 "Execution"},
	{"break", "b", CmdBreak, "Set breakpoint",
	 "break <location> [if <cond>]\n  Set a breakpoint at address, trap name, or global name.\n"
	 "  Optional 'if <cond>' adds a condition evaluated on hit.\n",
	 "Breakpoints"},
	{"tbreak", "tb", CmdTbreak, "Set temporary breakpoint",
	 "tbreak <location> [if <cond>]\n  Set a one-shot breakpoint (deleted after first hit).\n",
	 "Breakpoints"},
	{"delete", "d", CmdDelete, "Delete breakpoint/watchpoint",
	 "delete [id]\n  Delete breakpoint/watchpoint by ID.  No args = delete all.\n", "Breakpoints"},
	{"disable", "", CmdDisable, "Disable breakpoint/watchpoint",
	 "disable <id>\n  Disable breakpoint or watchpoint without removing it.\n", "Breakpoints"},
	{"enable", "", CmdEnable, "Enable breakpoint/watchpoint",
	 "enable <id>\n  Re-enable a disabled breakpoint or watchpoint.\n", "Breakpoints"},
	{"watch", "", CmdWatch, "Set write watchpoint",
	 "watch <addr> [len] [if val <op> <value>]\n  Break on write to address range.\n",
	 "Breakpoints"},
	{"rwatch", "", CmdRwatch, "Set read watchpoint",
	 "rwatch <addr> [len] [if val <op> <value>]\n  Break on read from address range.\n",
	 "Breakpoints"},
	{"awatch", "", CmdAwatch, "Set access watchpoint",
	 "awatch <addr> [len] [if val <op> <value>]\n  Break on read or write to address range.\n",
	 "Breakpoints"},
	{"commands", "", CmdCommands, "Set auto-execute commands on breakpoint",
	 "commands [<id>]\n  Enter commands to execute when breakpoint <id> fires (default: the "
	 "latest).\n"
	 "  Type 'end' to finish.  Use 'continue' to auto-resume.\n",
	 "Breakpoints"},
	{"ignore", "", CmdIgnore, "Skip next N breakpoint hits",
	 "ignore <id> <count>\n  Skip the next <count> hits of breakpoint <id>.\n", "Breakpoints"},
	{"x", "", CmdExamine, "Examine memory",
	 "x[/FMT] <addr>\n  FMT = [count][size][format]\n"
	 "  size: b(byte) w(word) l(long)\n"
	 "  format: x(hex) d(dec) s(C string) p(Pascal string) i(insn)\n"
	 "x/t <addr> <TypeName> [variant]\n  Show a Mac OS structure.\n"
	 "  Bytes with no memory behind them (devices) show as --.\n",
	 "Memory"},
	{"print", "p", CmdPrint, "Evaluate and print expression",
	 "print <expr>\n  Evaluate expression and print result as hex.\n", "Memory"},
	{"set", "", CmdSet, "Set register, memory, or setting",
	 "set <target> = <value>\n  target: register name, or *<addr>[.b/.w/.l] for memory (default: "
	 "byte).\n"
	 "set <setting> <value>\n  Set a debugger setting (e.g. set confirm on).\n",
	 "Memory"},
	{"show", "", CmdShow, "Show debugger settings",
	 "show [<name>]\n  Show one or all debugger settings.\n", "Information"},
	{"find", "", CmdFind, "Search memory",
	 "find[/N] <start> <end> <pattern>\n  Search memory for hex bytes (4E56 ?? 0000) or a "
	 "\"string\".\n"
	 "  Stops after N matches (default 64).\n",
	 "Memory"},
	{"disas", "", CmdDisas, "Disassemble address range",
	 "disas <start> [<end> | +<len>]\n  Disassemble instructions in range.\n"
	 "  Default range: 64 bytes from start.\n",
	 "Memory"},
	{"trace", "", CmdTrace, "Control tracing",
	 "trace <traps|insn|io> <on|off|names...>\n  Enable/disable trace output.\n", "Tracing"},
	{"diag", "", CmdDiag, "Control diagnostic traces",
	 "diag [<subsystem> <on|off>]\n  Toggle subsystem traces. 'diag' lists all.\n"
	 "  diag all on/off — toggle everything.\n",
	 "Tracing"},
	{"info", "i", CmdInfo, "Show info about debugger state",
	 "info <break|reg|traps|globals|symbol|insn|via|scrap|console|time>\n  Show various debugger "
	 "information.\n"
	 "  info mmu [addr]: the MMU of a 68030, or the physical address of a logical one.\n"
	 "  info time: CPU cycles since the start, Ticks, and cycles since the last info time.\n",
	 "Information"},
	{"log", "", CmdLog, "Show guest log / log to file",
	 "log [N]\n  Show last N guest log lines (default 20).\n"
	 "log grep <pattern>\n  Show guest log lines matching pattern.\n"
	 "log file <path>\n  Mirror all debugger output to <path> (append mode).\n"
	 "log file off\n  Stop logging to file.\n"
	 "log file\n  Show current log file status.\n",
	 "Information"},
	{"backtrace", "bt", CmdBacktrace, "Heuristic stack backtrace",
	 "backtrace\n  Scan stack for return addresses (heuristic, best-effort).\n", "Information"},
	{"help", "h", CmdHelp, "Show help",
	 "help [command]\n  Show command list or detailed help for a command.\n", "Other"},
	{"source", "so", CmdSource, "Execute commands from a file",
	 "source <path>\n  Read and execute debugger commands from a file.\n", "Scripting"},
	{"checkpoint", "", CmdCheckpoint, "Remember the state of the whole Mac",
	 "checkpoint [\"name\"]\n  Remember the state of the Mac, to come back with `restore`.  From "
	 "then\n"
	 "  on, what the Mac writes to its disks is lost at the end.\n"
	 "  Shared folders are not part of it.  Needs --headless.\n",
	 "Scripting"},
	{"restore", "", CmdRestore, "Go back to a checkpoint",
	 "restore [\"name\"]\n  Go back to a checkpoint (default: the latest).  The script goes on "
	 "with\n"
	 "  its next line.  Checkpoints taken after that one are gone.\n",
	 "Scripting"},
	{"quit", "q", CmdQuit, "Quit emulator", "quit\n  Exit the emulator immediately.\n", "Other"},
	{"exit", "", CmdExit, "Exit with optional code",
	 "exit [code]\n  Exit the emulator with the given exit code, 0 to 255 (default 0).\n", "Scripting"},
	{"guest", "g", CmdGuest, "Guest interaction commands",
	 "guest <subcommand> [args...]\n  Interact with the guest OS.\n"
	 "  Subcommands: drive, showtext, screenshot, type, key,\n"
	 "  clearkeys, launch, exittoshell, shutdown, click, dialog, clipboard.\n"
	 "  Use 'help guest <subcmd>' for detailed subcommand help.\n",
	 "Guest"},
	{"wait", "", CmdWait, "Wait for condition",
	 "wait text \"pattern\" [timeout]\n  Resume until text appears (script suspends).\n"
	 "wait screen \"ref.png\" [timeout] [pct]\n  Resume until screen matches reference.\n"
	 "wait for <duration>\n  Resume for a fixed amount of emulated time.\n"
	 "wait off [timeout]\n  Resume until guest power-off.\n"
	 "wait <addr|symbol> [timeout]\n  Resume until address is reached.\n"
	 "wait trap <name> [timeout]\n  Resume until trap fires.\n"
	 "wait script\n  From a client: until the running script is over.\n"
	 "  Durations: 5s, 500ms (emulated time), off, or scaled cycles\n"
	 "  (68K cycles x 64: 1M, 100k, 40000000).\n",
	 "Scripting"},
	{"close", "", CmdClose, "Close the window, as the user does",
	 "close\n  The Mac flushes its disks, then the emulator quits with the code 0, as when the\n"
	 "  user closes the window.  The last command of a script.\n",
	 "Scripting"},
	{"fail", "", CmdFail, "Abort with error",
	 "fail [\"message\"]\n  Print error, save screenshot, and stop the script.  Unless there is a\n"
	 "  prompt to return to, exit with code 1.\n",
	 "Scripting"},

	{"debugger", "", CmdDebugger, "Break from script to interactive prompt",
	 "debugger\n  Pause script execution and drop to the interactive debugger.\n"
	 "  The remaining script lines are saved; type 'continue' to resume.\n",
	 "Scripting"},
};

static constexpr int kNumCommands = sizeof(s_commands) / sizeof(s_commands[0]);

/* ── SIGINT handling ────────────────────────────────── */

static volatile sig_atomic_t s_interrupted = 0;

static void SignalHandler(int)
{
	s_interrupted = 1;
}

/* ── Debugger::Impl ─────────────────────────────────── */

enum class DbgState
{
	Stopped,
	Running,
	Stepping
};

struct Debugger::Impl
{
	DbgState state = DbgState::Stopped;
	uint32_t stepsRemaining = 0;

	/* Next/finish/until state */
	bool finishing = false;
	uint32_t finishSP = 0;
	bool nextInsn = false; /* `next` over a plain instruction: stop at the next one */
	bool nexting = false;  /* `next` over a call: stop when it returns */
	uint32_t nextSP = 0;
	uint32_t nextPC = 0;		/* address after the call */
	uint32_t nextRemaining = 0; /* steps to go, with this one */
	uint32_t untilAddr = 0;

	/* Breakpoints */
	uint32_t nextBpId = 1;
	std::vector<Debugger::Breakpoint> breakpoints;
	std::vector<Debugger::Watchpoint> watchpoints;

	/* Instruction-count breakpoint (0 = disabled) */
	uint32_t insnBreakId = 0;
	InstructionCount insnBreakCount = 0;
	bool insnBreakScriptOwned = false;

	/* Cycle-count breakpoint (0 = disabled) */
	uint32_t cycleBreakId = 0;
	ScaledCycleCount cycleBreakCount = 0;
	bool cycleBreakScriptOwned = false;

	/* Trace flags */
	bool trTraps = false;
	bool trInsn = false;
	bool trIO = false;
	std::bitset<65536> trapFilter;

	/* Last command (for empty-line repeat) */
	std::string lastLine;

	/* Suspended scripts.  The one to resume is last; a script that sourced it
	   comes before it.  suspendBase: where executeCommands inserts. */
	std::vector<PendingScript> pending;
	size_t suspendBase = 0;
	bool scriptBreak = false;	  /* the current line was `debugger` */
	bool promptRequested = false; /* ... and the scripts must wait for `continue` */
	bool scriptMode = false;

	/* Script being run by executeCommands (null outside a script) */
	const std::vector<std::string> *runLines = nullptr;
	size_t runIdx = 0;
	int runFirstLine = 0;
	std::string scriptDir;
	bool inBpCommands = false;

	/* The command being run called error(); and AbortScript has dealt with it */
	bool failed = false;
	bool aborted = false;

	/* Address of the current instruction, for watchpoints; and whether memory is
	   being read by the debugger rather than by the guest */
	uint32_t currentPC = 0;
	bool ownAccess = true;

	/* I/O transport */
	std::unique_ptr<DbgIO> io;
	bool clientConnected = false;
	bool answerDue = false;	 /* the client has sent a command and is waiting */
	bool liveWait = false;	 /* its command waits, and the guest was running: run on after it */
	bool background = false; /* the command was `continue &` */
	bool waitScript = false; /* it was `wait script`: answer when the script is over */
	bool resumed = false;	 /* the last line made the guest run, or wait */

	std::optional<std::string> restoreTo; /* the last line was `restore` */
	bool restored = false;				  /* or `checkpoint`, and we are back there */
};

/* ── Singleton ──────────────────────────────────────── */

bool g_debuggerActive = false;
bool g_watchpointActive = false;
static Debugger *s_instance = nullptr;

void dbg_printf(const char *fmt, ...)
{
	std::va_list ap;
	va_start(ap, fmt);
	if (s_instance)
		s_instance->io().vwrite(fmt, ap);
	else
		std::vprintf(fmt, ap);
	va_end(ap);
}

Debugger::Debugger()
{
	impl_ = new Impl();
}

Debugger *Debugger::instance()
{
	return s_instance;
}

void Debugger::create()
{
	create(nullptr);
}

void Debugger::create(DbgIO *io)
{
	if (s_instance) return;
	s_instance = new Debugger();

	if (io)
		s_instance->impl_->io.reset(io);
	else
		s_instance->impl_->io = CreateStdioIO();

	SymbolsInit();
	SettingsInit();
	SettingSetBool("unthrottled", GetLaunchConfig().unthrottled);

	std::signal(SIGINT, SignalHandler);

	auto &out = *s_instance->impl_->io;
	out.idle = CheckScriptSignals;
	out.write("maxivmac debugger — type 'help' for commands\n");
}

/* ── I/O accessor ───────────────────────────────────── */

DbgIO &Debugger::io()
{
	return *impl_->io;
}

/* ── Errors ─────────────────────────────────────────── */

void Debugger::error(const char *fmt, ...)
{
	impl_->failed = true;
	impl_->io->write("Error: ");
	std::va_list ap;
	va_start(ap, fmt);
	impl_->io->vwrite(fmt, ap);
	va_end(ap);
	impl_->io->write("\n");
}

void Debugger::usage(const char *text)
{
	impl_->failed = true;
	impl_->io->write("Usage: %s\n", text);
}

void Debugger::setFailed()
{
	impl_->failed = true;
}

/* ── State queries ──────────────────────────────────── */

bool Debugger::isRunning() const
{
	return impl_->state == DbgState::Running;
}

bool Debugger::isStopped() const
{
	return impl_->state == DbgState::Stopped;
}

void Debugger::stop(std::string_view reason)
{
	impl_->state = DbgState::Stopped;
	impl_->finishing = false;
	impl_->nextInsn = false;
	impl_->nexting = false;
	impl_->nextRemaining = 0;
	impl_->untilAddr = 0;
	if (!reason.empty())
		impl_->io->write("[%.*s]\n", static_cast<int>(reason.size()), reason.data());
}

void Debugger::guestError(const std::string &msg)
{
	if (impl_->scriptMode) AbortScript(*this, "FAIL", 0, msg);
	stop("Error: " + msg);
	setFailed();
}

void Debugger::guestFatal(const std::string &msg)
{
	if (impl_->scriptMode) AbortScript(*this, "GUEST FATAL", 0, msg);
	stop("GUEST FATAL: " + msg);
}

void Debugger::requestScriptBreak()
{
	impl_->scriptBreak = true;
}

void Debugger::setScriptMode(bool on)
{
	impl_->scriptMode = on;
}

bool Debugger::scriptMode() const
{
	return impl_->scriptMode;
}

bool Debugger::hasPendingScript() const
{
	return !impl_->pending.empty();
}

int Debugger::pendingScriptLinesRemaining() const
{
	int n = 0;
	for (auto &ps : impl_->pending)
		n += static_cast<int>(ps.lines.size()) - ps.nextLine;
	return n;
}

void Debugger::setRunning()
{
	impl_->state = DbgState::Running;
	impl_->resumed = true;
}

void Debugger::runInBackground()
{
	impl_->background = true;
	setRunning();
}

void Debugger::setStepping(uint32_t n)
{
	impl_->stepsRemaining = n;
	impl_->state = DbgState::Stepping;
	impl_->resumed = true;
}

void Debugger::setFinishing(uint32_t savedSP)
{
	impl_->finishing = true;
	impl_->finishSP = savedSP;
	setRunning();
}

void Debugger::setUntil(uint32_t addr)
{
	impl_->untilAddr = addr;
	setRunning();
}

uint32_t Debugger::setInsnBreak(InstructionCount insnNumber, bool scriptOwned)
{
	impl_->insnBreakId = impl_->nextBpId++;
	impl_->insnBreakCount = insnNumber;
	impl_->insnBreakScriptOwned = scriptOwned;
	return impl_->insnBreakId;
}

uint32_t Debugger::insnBreakId() const
{
	return impl_->insnBreakId;
}
InstructionCount Debugger::insnBreakCount() const
{
	return impl_->insnBreakCount;
}

uint32_t Debugger::setCycleBreak(ScaledCycleCount cycleNumber, bool scriptOwned)
{
	impl_->cycleBreakId = impl_->nextBpId++;
	impl_->cycleBreakCount = cycleNumber;
	impl_->cycleBreakScriptOwned = scriptOwned;
	return impl_->cycleBreakId;
}

uint32_t Debugger::cycleBreakId() const
{
	return impl_->cycleBreakId;
}
ScaledCycleCount Debugger::cycleBreakCount() const
{
	return impl_->cycleBreakCount;
}

/* ── Breakpoint/watchpoint management ───────────────── */

static void RecalcWatchpointFlag(const std::vector<Debugger::Watchpoint> &watchpoints)
{
	bool any = false;
	for (auto &wp : watchpoints)
		if (wp.enabled)
		{
			any = true;
			break;
		}
	g_watchpointActive = any;
	if (any) m68k_InvalidateMATC();
}

uint32_t Debugger::addBreakpoint(uint32_t addr, uint16_t trapWord, const std::string &condition)
{
	return addBreakpoint(addr, trapWord, 0, condition);
}

uint32_t Debugger::addBreakpoint(uint32_t addr, uint16_t trapWord, int subtrapSelector,
								 const std::string &condition)
{
	Breakpoint bp;
	bp.id = impl_->nextBpId++;
	bp.enabled = true;
	bp.address = addr;
	bp.trapWord = trapWord;
	bp.subtrapSelector = subtrapSelector;
	bp.condition = condition;
	bp.kind = (addr != 0) ? Breakpoint::Kind::Address : Breakpoint::Kind::Trap;
	impl_->breakpoints.push_back(std::move(bp));
	return impl_->breakpoints.back().id;
}

uint32_t Debugger::addBreakpoint(Breakpoint bp)
{
	bp.id = impl_->nextBpId++;
	impl_->breakpoints.push_back(std::move(bp));
	return impl_->breakpoints.back().id;
}

static void ReadContents(const Debugger::Watchpoint &wp, std::vector<uint8_t> &out)
{
	out.assign(wp.length, 0);
	for (uint32_t i = 0; i < wp.length; ++i)
		(void)m68k_peekByte(wp.address + i, out[i]);
}

uint32_t Debugger::addWatchpoint(Watchpoint wp)
{
	wp.id = impl_->nextBpId++;
	wp.enabled = true;
	ReadContents(wp, wp.contents);
	impl_->watchpoints.push_back(std::move(wp));
	RecalcWatchpointFlag(impl_->watchpoints);
	return impl_->watchpoints.back().id;
}

bool Debugger::deleteById(uint32_t id)
{
	if (impl_->insnBreakId == id && impl_->insnBreakCount != 0)
	{
		impl_->insnBreakId = 0;
		impl_->insnBreakCount = 0;
		impl_->insnBreakScriptOwned = false;
		return true;
	}
	if (impl_->cycleBreakId == id && impl_->cycleBreakCount != 0)
	{
		impl_->cycleBreakId = 0;
		impl_->cycleBreakCount = 0;
		impl_->cycleBreakScriptOwned = false;
		return true;
	}
	for (auto it = impl_->breakpoints.begin(); it != impl_->breakpoints.end(); ++it)
	{
		if (it->id == id)
		{
			impl_->breakpoints.erase(it);
			return true;
		}
	}
	for (auto it = impl_->watchpoints.begin(); it != impl_->watchpoints.end(); ++it)
	{
		if (it->id == id)
		{
			impl_->watchpoints.erase(it);
			RecalcWatchpointFlag(impl_->watchpoints);
			return true;
		}
	}
	return false;
}

bool Debugger::enableById(uint32_t id, bool enable)
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.id == id)
		{
			bp.enabled = enable;
			return true;
		}
	}
	for (auto &wp : impl_->watchpoints)
	{
		if (wp.id == id)
		{
			wp.enabled = enable;
			ReadContents(wp, wp.contents);
			RecalcWatchpointFlag(impl_->watchpoints);
			return true;
		}
	}
	return false;
}

const Debugger::Breakpoint *Debugger::lookupByAddr(uint32_t addr) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.address == addr && bp.address != 0) return &bp;
	}
	return nullptr;
}

const Debugger::Breakpoint *Debugger::lookupByTrap(uint16_t trapWord) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.trapWord == trapWord && bp.trapWord != 0 && bp.subtrapSelector < 0)
			return &bp;
	}
	return nullptr;
}

const Debugger::Breakpoint *Debugger::lookupBySubtrap(uint16_t trapWord, uint16_t selector) const
{
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.enabled && bp.trapWord == trapWord && bp.subtrapSelector == selector) return &bp;
	}
	return nullptr;
}

const std::vector<Debugger::Breakpoint> &Debugger::breakpoints() const
{
	return impl_->breakpoints;
}

std::vector<Debugger::Breakpoint> &Debugger::breakpoints()
{
	return impl_->breakpoints;
}

std::vector<Debugger::Watchpoint> &Debugger::watchpoints()
{
	return impl_->watchpoints;
}

bool Debugger::shouldFire(Breakpoint &bp)
{
	if (!bp.enabled) return false;
	if (!bp.condition.empty())
	{
		std::string err;
		if (!ExprCheck(bp.condition, LiveContext(), err)) return false;
	}
	if (bp.ignoreCount > 0)
	{
		--bp.ignoreCount;
		return false;
	}
	return true;
}

bool Debugger::fire(uint32_t id)
{
	bool scriptOwned = false;
	bool temporary = false;
	std::vector<std::string> cmds;
	for (auto &bp : impl_->breakpoints)
		if (bp.id == id)
		{
			scriptOwned = bp.scriptOwned;
			temporary = bp.temporary;
			cmds = bp.commands;
		}
	for (auto &wp : impl_->watchpoints)
		if (wp.id == id) cmds = wp.commands;
	if (temporary) deleteById(id);

	stop("");

	/* The commands decide whether to resume */
	if (!cmds.empty() && runBreakpointCommands(cmds)) return true;
	return scriptOwned && waitOver();
}

/* What a script or a client was waiting for has happened */
bool Debugger::waitOver()
{
	if (tryResumeScript())
	{
		/* It may have left the guest running */
		if (impl_->waitScript && impl_->answerDue && !hasPendingScript() && !scriptWaitPending())
			answerRunning();
		return true;
	}
	if (!impl_->liveWait || impl_->promptRequested) return false;

	/* The client asked while the guest was running: leave it running */
	impl_->liveWait = false;
	impl_->state = DbgState::Running;
	if (impl_->answerDue) answerRunning();
	return true;
}

/* ── Trace flags ────────────────────────────────────── */

bool Debugger::traceTraps() const
{
	return impl_->trTraps;
}
bool Debugger::traceInsn() const
{
	return impl_->trInsn;
}
bool Debugger::traceIO() const
{
	return impl_->trIO;
}

void Debugger::setTraceTraps(bool on)
{
	impl_->trTraps = on;
	g_tracer.setIO(on ? impl_->io.get() : nullptr);
	g_tracer.enable(on);
}

void Debugger::setTraceInsn(bool on)
{
	impl_->trInsn = on;
}
void Debugger::setTraceIO(bool on)
{
	impl_->trIO = on;
}

bool Debugger::trapInFilter(uint16_t tw) const
{
	return impl_->trapFilter.test(tw);
}

void Debugger::addTrap(uint16_t tw)
{
	impl_->trapFilter.set(tw);
	g_tracer.addTrap(tw);
}

void Debugger::removeTrap(uint16_t tw)
{
	impl_->trapFilter.reset(tw);
	g_tracer.removeTrap(tw);
}

void Debugger::addAllTraps()
{
	impl_->trapFilter.set();
	g_tracer.addAllTraps();
}

void Debugger::removeAllTraps()
{
	impl_->trapFilter.reset();
	g_tracer.removeAllTraps();
}

void Debugger::addSubtrap(uint16_t trapWord, uint16_t selector)
{
	impl_->trapFilter.set(trapWord);
	g_tracer.addSubtrap(trapWord, selector);
}

void Debugger::removeSubtrap(uint16_t trapWord, uint16_t selector)
{
	g_tracer.removeSubtrap(trapWord, selector);
}

std::vector<uint16_t> Debugger::trapsEnabled() const
{
	std::vector<uint16_t> result;
	for (int i = 0, n = trap_dict_size(); i < n; ++i)
	{
		uint16_t tw = trap_dict_entry(i).trapWord;
		if (impl_->trapFilter.test(tw)) result.push_back(tw);
	}
	return result;
}

std::vector<uint16_t> Debugger::trapsDisabled() const
{
	std::vector<uint16_t> result;
	for (int i = 0, n = trap_dict_size(); i < n; ++i)
	{
		uint16_t tw = trap_dict_entry(i).trapWord;
		if (!impl_->trapFilter.test(tw)) result.push_back(tw);
	}
	return result;
}

/* ── Command table access ───────────────────────────── */

CmdEntry *Debugger::commandTable()
{
	return s_commands;
}

int Debugger::commandTableSize() const
{
	return kNumCommands;
}

/* ── Running command lines ──────────────────────────── */

/* False for a blank line or a comment */
static bool HasCommand(std::string_view line)
{
	const auto p = line.find_first_not_of(" \t\r");
	return p != std::string_view::npos && line[p] != '#';
}

/* Run one line.  False if it failed. */
bool Debugger::runLine(std::string_view line)
{
	impl_->failed = false;
	impl_->aborted = false;
	impl_->resumed = false;

	if (!HasCommand(line)) return true;

	auto tokens = Tokenize(line);
	// A comment after the command: "wait for 5s  # settle", but not "break #100"
	for (size_t i = 1; i + 1 < tokens.size(); ++i)
		if (tokens[i].isOperator("#") && !tokens[i].glued &&
			(tokens[i + 1].isEnd() || !tokens[i + 1].glued))
		{
			tokens.erase(tokens.begin() + static_cast<std::ptrdiff_t>(i), tokens.end() - 1);
			break;
		}
	auto *entry = DispatchCommand(tokens[0].text, s_commands, kNumCommands, impl_->io.get());
	if (!entry)
	{
		impl_->failed = true;
		return false;
	}
	std::vector<Token> args(tokens.begin() + 1, tokens.end());
	entry->handler(*this, args);
	return !impl_->failed;
}

bool Debugger::executeCommands(const std::vector<std::string> &cmds, int firstLine)
{
	/* Nesting (`source` inside a script): save the outer script's cursor */
	const auto *savedLines = impl_->runLines;
	size_t savedIdx = impl_->runIdx;
	int savedFirst = impl_->runFirstLine;
	auto restore = [&]()
	{
		impl_->runLines = savedLines;
		impl_->runIdx = savedIdx;
		impl_->runFirstLine = savedFirst;
	};
	if (!savedLines) impl_->suspendBase = impl_->pending.size();
	impl_->runLines = &cmds;
	impl_->runFirstLine = firstLine;

	for (impl_->runIdx = 0; impl_->runIdx < cmds.size(); ++impl_->runIdx)
	{
		const size_t i = impl_->runIdx; // commands may advance runIdx (readScriptLine)
		if (!runLine(cmds[i]))
		{
			if (!impl_->aborted)
				AbortScript(*this, "FAIL", firstLine ? firstLine + static_cast<int>(i) : 0,
							cmds[i]);
			restore();
			return false;
		}
		if (impl_->restored)
		{
			/* The script to go on with is the one that asked to come back */
			restore();
			return true;
		}
		if (impl_->resumed || impl_->scriptBreak || impl_->restoreTo)
		{
			// Suspended: keep the remaining lines.  A script that sourced this one
			// does the same next, and goes before it.
			const int next = static_cast<int>(impl_->runIdx) + 1;
			if (std::any_of(cmds.begin() + next, cmds.end(), HasCommand))
				impl_->pending.insert(impl_->pending.begin() +
										  static_cast<std::ptrdiff_t>(impl_->suspendBase),
									  PendingScript{cmds, next, firstLine, impl_->scriptDir});
			restore();
			if (impl_->restoreTo && !savedLines) goBack();
			if (impl_->scriptBreak) impl_->promptRequested = true;
			if (!savedLines) impl_->scriptBreak = false;
			return true;
		}
	}
	restore();

	// Script-mode auto-exit: if nothing is left to run, exit cleanly
	if (!savedLines && impl_->pending.empty() && impl_->scriptMode &&
		impl_->state == DbgState::Stopped)
	{
		impl_->io->write("[script completed]\n");
		std::exit(0);
	}
	return true;
}

bool Debugger::tryResumeScript()
{
	impl_->promptRequested = false;
	impl_->resumed = false;
	while (!impl_->pending.empty())
	{
		// Remaining lines only: they are copied, as running them may suspend again
		PendingScript ps = std::move(impl_->pending.back());
		impl_->pending.pop_back();
		std::vector<std::string> remaining(ps.lines.begin() + ps.nextLine, ps.lines.end());
		impl_->scriptDir = ps.scriptDir;
		if (!executeCommands(remaining, ps.firstLine ? ps.firstLine + ps.nextLine : 0)) break;
		if (std::exchange(impl_->restored, false)) continue;
		if (impl_->resumed) return true;
		// Finished: carry on with the script that sourced it, unless `debugger`
		// asked for the prompt or another script's `wait` is still to come
		if (impl_->promptRequested || scriptWaitPending()) break;
	}
	return false;
}

void Debugger::dropScripts()
{
	impl_->pending.clear();
	std::erase_if(impl_->breakpoints, [](const Breakpoint &bp) { return bp.scriptOwned; });
	if (impl_->cycleBreakScriptOwned) deleteById(impl_->cycleBreakId);
	if (impl_->insnBreakScriptOwned) deleteById(impl_->insnBreakId);
	impl_->liveWait = false;
	stop("");
	impl_->failed = true;
	impl_->aborted = true;
}

/* ── Checkpoints ─────────────────────────────────────── */

/* What the process that goes back passes on: which scripts to go on with, and
   its client */
static void Put(std::string &out, std::string_view s)
{
	out += std::to_string(s.size()) + ":";
	out += s;
}

static std::string Take(const std::string &in, size_t &pos)
{
	const size_t colon = in.find(':', pos);
	if (colon == std::string::npos) return {};
	const size_t size = std::stoul(in.substr(pos, colon - pos));
	pos = colon + 1 + size;
	return in.substr(colon + 1, size);
}

void Debugger::checkpoint(const std::string &name)
{
	Handover handover;
	std::string error;
	PrepareDisksForCheckpoint();
	auto inKeeper = [this]()
	{
		impl_->io->closeClient();
		PauseTimeLimit();
	};
	const auto result = TakeCheckpoint(name, inKeeper, handover, error);
	if (result == CheckpointResult::Failed)
	{
		this->error("%s", error.c_str());
		return;
	}
	SetDiskCheckpoint(Checkpoints().size());
	ResumeTimeLimit();
	ExtFS_ReopenFiles();
	if (result == CheckpointResult::Taken)
	{
		impl_->io->write("Checkpoint \"%s\"\n", name.c_str());
		return;
	}

	size_t pos = 0;
	auto take = [&]() { return Take(handover.state, pos); };
	impl_->io->adoptClient(handover.fd, take());
	impl_->clientConnected = handover.fd >= 0;
	impl_->answerDue = take() == "1";
	impl_->pending.clear();
	for (int n = std::stoi(take()); n > 0; --n)
	{
		PendingScript ps;
		ps.nextLine = std::stoi(take());
		ps.firstLine = std::stoi(take());
		ps.scriptDir = take();
		ps.lines.resize(std::stoul(take()));
		for (auto &line : ps.lines)
			line = take();
		impl_->pending.push_back(std::move(ps));
	}
	impl_->scriptBreak = false;
	impl_->promptRequested = false;
	impl_->liveWait = false;
	impl_->restored = true;
	s_interrupted = 0;
	impl_->io->write("Restored \"%s\"\n", name.c_str());
	PramWentBack();
}

void Debugger::restoreCheckpoint(const std::string &name)
{
	impl_->restoreTo = name;
	if (!impl_->runLines)
	{
		impl_->pending.clear(); /* the client gave the command, not a script */
		goBack();
	}
}

void Debugger::goBack()
{
	Handover handover;
	std::string unread;
	handover.fd = impl_->io->releaseClient(unread);
	auto put = [&](std::string_view s) { Put(handover.state, s); };
	put(unread);
	put(impl_->answerDue ? "1" : "0");
	put(std::to_string(impl_->pending.size()));
	for (const auto &ps : impl_->pending)
	{
		put(std::to_string(ps.nextLine));
		put(std::to_string(ps.firstLine));
		put(ps.scriptDir);
		put(std::to_string(ps.lines.size()));
		for (const auto &line : ps.lines)
			put(line);
	}
	/* The latest of that name */
	const auto &names = Checkpoints();
	const auto latest = std::find(names.rbegin(), names.rend(), *impl_->restoreTo);
	DropDisksAfterCheckpoint(static_cast<size_t>(names.rend() - latest));
	RestoreCheckpoint(*impl_->restoreTo, handover);
}

/* After a command from the prompt that may have been `checkpoint` */
void Debugger::continueRestored()
{
	if (std::exchange(impl_->restored, false)) tryResumeScript();
}

/* ── Source file ─────────────────────────────────────── */

static bool LoadScript(Debugger &dbg, const std::filesystem::path &path,
					   std::vector<std::string> &lines)
{
	std::ifstream in(path);
	if (!in)
	{
		dbg.error("cannot open the script '%s'", path.string().c_str());
		return false;
	}
	for (std::string line; std::getline(in, line);)
		lines.push_back(line);
	return true;
}

static std::string ScriptDirOf(const std::filesystem::path &path)
{
	std::error_code ec;
	auto abs = std::filesystem::absolute(path, ec);
	return ec ? std::string{} : abs.parent_path().string();
}

bool SourceFile(Debugger &dbg, std::string_view path)
{
	// In a script, relative to that script
	const std::filesystem::path p =
		dbg.inScript() ? dbg.scriptRelative(path) : std::filesystem::path(path);
	std::vector<std::string> cmds;
	if (!LoadScript(dbg, p, cmds)) return false;

	const std::string savedDir = dbg.scriptRelative("").string();
	dbg.setScriptDir(ScriptDirOf(p));
	const bool ok = dbg.executeCommands(cmds, 1);
	if (dbg.inScript()) dbg.setScriptDir(savedDir);
	return ok;
}

void Debugger::runScripts(const std::vector<std::string> &paths)
{
	// Suspend them all before their first line, the first one on top
	for (auto it = paths.rbegin(); it != paths.rend(); ++it)
	{
		PendingScript ps;
		if (!LoadScript(*this, *it, ps.lines))
		{
			AbortScript(*this, "FAIL", 0, "no script to run");
			return;
		}
		ps.firstLine = 1;
		ps.scriptDir = ScriptDirOf(*it);
		impl_->pending.push_back(std::move(ps));
	}
	tryResumeScript();
}

/* ── Script context ──────────────────────────────────── */

bool Debugger::runBreakpointCommands(const std::vector<std::string> &cmds)
{
	bool savedIn = impl_->inBpCommands;
	const auto *savedLines = impl_->runLines; // breakpoint commands don't read script lines
	impl_->inBpCommands = true;
	impl_->runLines = nullptr;

	for (auto &line : cmds)
	{
		if (!runLine(line))
		{
			if (!impl_->aborted) AbortScript(*this, "FAIL", 0, line);
			break;
		}
		if (impl_->state != DbgState::Stopped) break; // like gdb: resuming ends the list
	}

	impl_->scriptBreak = false;
	impl_->runLines = savedLines;
	impl_->inBpCommands = savedIn;
	return impl_->state != DbgState::Stopped;
}

bool Debugger::inBreakpointCommands() const
{
	return impl_->inBpCommands;
}

bool Debugger::readScriptLine(std::string &out)
{
	if (!impl_->runLines || impl_->runIdx + 1 >= impl_->runLines->size()) return false;
	++impl_->runIdx;
	out = (*impl_->runLines)[impl_->runIdx];
	return true;
}

bool Debugger::inScript() const
{
	return impl_->runLines != nullptr;
}

int Debugger::currentScriptLine() const
{
	if (!impl_->runLines || impl_->runFirstLine == 0) return 0;
	return impl_->runFirstLine + static_cast<int>(impl_->runIdx);
}

void Debugger::setScriptDir(std::string dir)
{
	impl_->scriptDir = std::move(dir);
}

std::filesystem::path Debugger::scriptRelative(const std::filesystem::path &p) const
{
	if (p.is_absolute() || impl_->scriptDir.empty()) return p;
	return std::filesystem::path(impl_->scriptDir) / p;
}

bool Debugger::scriptWaitPending() const
{
	if (impl_->cycleBreakCount != 0 && impl_->cycleBreakScriptOwned) return true;
	if (impl_->insnBreakCount != 0 && impl_->insnBreakScriptOwned) return true;
	for (auto &bp : breakpoints())
		if (bp.scriptOwned && bp.enabled) return true;
	return false;
}

/* ── Command loop ───────────────────────────────────── */

void Debugger::commandLoop()
{
	std::string line;
	auto &out = *impl_->io;

	/* Script-mode auto-exit: if the script is exhausted and we've
	   returned to the command loop, exit cleanly. */
	if (impl_->scriptMode && impl_->pending.empty())
	{
		impl_->io->write("[script completed]\n");
		std::exit(0);
	}

	/* For socket mode: ensure a client is connected */
	auto accept = [&]()
	{
		if (!out.acceptClient()) return false;
		impl_->clientConnected = true;
		impl_->answerDue = true;
		impl_->failed = false; /* not this client's */
		return true;
	};
	if (out.isSocket() && !impl_->clientConnected && !accept()) return;
	impl_->liveWait = false;

	while (impl_->state == DbgState::Stopped)
	{
		/* Show PC and current instruction */
		{
			uint32_t pc = m68k_getPC_public();
			writeInstruction(pc);
		}

		out.write("(dbg) ");
		/* A client that is at its prompt sees this with its next answer */
		if (impl_->answerDue || !out.isSocket()) out.endResponse(!impl_->failed);
		impl_->answerDue = false;
		impl_->waitScript = false;
		out.flush();

		if (!out.readLine(line))
		{
			if (out.isSocket())
			{
				/* Client disconnected — wait for new client */
				out.closeClient();
				impl_->clientConnected = false;
				if (!accept()) return;
				continue;
			}
			out.write("\n");
			if (impl_->scriptMode)
			{
				/* The script stopped here without expecting to */
				AbortScript(*this, "FAIL", 0, "stopped before the end of the script");
			}
			std::exit(0);
		}

		impl_->answerDue = true;
		s_interrupted = 0; /* Ctrl-C at the prompt */

		/* Empty line repeats last command */
		if (line.empty())
			line = impl_->lastLine;
		else
			impl_->lastLine = line;

		runLine(line);
		continueRestored();
		if (impl_->background)
		{
			impl_->background = false;
			answerRunning();
		}
	}
}

/* Answer a client while the guest runs */
void Debugger::answerRunning()
{
	impl_->io->write("[running]\n(dbg) ");
	impl_->io->endResponse(!impl_->failed);
	impl_->answerDue = false;
	impl_->waitScript = false;
}

void Debugger::waitForScript()
{
	impl_->waitScript =
		impl_->state != DbgState::Stopped && (hasPendingScript() || scriptWaitPending());
}

/*
	The guest stays paused while a command runs, and goes on afterwards.  A
	command that waits is answered when the wait is over.  Once the guest has
	stopped, commandLoop takes over, at the next instruction.
*/
void Debugger::pollClient()
{
	auto &io = *impl_->io;
	if (!io.isSocket() || impl_->state == DbgState::Stopped) return;

	impl_->ownAccess = true;
	if (!impl_->clientConnected && io.pollClient() == DbgIO::Poll::Ready)
	{
		impl_->clientConnected = true;
		impl_->failed = false;
		answerRunning();
	}

	std::string line;
	while (impl_->clientConnected && impl_->state != DbgState::Stopped)
	{
		const auto got = io.pollLine(line);
		if (got == DbgIO::Poll::Nothing) break;
		if (got == DbgIO::Poll::Closed)
		{
			io.closeClient();
			impl_->clientConnected = false;
			impl_->answerDue = false;
			break;
		}
		if (impl_->answerDue)
		{
			/* It is waiting for the guest: all it can do is to give up */
			if (line == "interrupt") stop("interrupted");
			continue;
		}

		impl_->answerDue = true;
		runLine(line);
		continueRestored();
		if (impl_->state == DbgState::Stopped || impl_->waitScript) break;
		if (impl_->resumed && !impl_->background)
			impl_->liveWait = scriptWaitPending();
		else
			answerRunning();
		impl_->background = false;
	}
	impl_->ownAccess = false;
}

/* ── CPU hooks ──────────────────────────────────────── */

/* "$00400E2A: 4E75  RTS" */
static std::string DescribeInstruction(uint32_t pc)
{
	uint32_t opcode = 0;
	(void)PeekMem(pc, 2, opcode);
	char start[32];
	std::snprintf(start, sizeof(start), "$%08X: %04X  ", pc, opcode);
	uint32_t disasmPC = pc;
	return start + Disassemble(disasmPC);
}

void Debugger::writeInstruction(uint32_t pc)
{
	impl_->io->write("%s\n", DescribeInstruction(pc).c_str());
}

static bool IsCall(uint32_t pc)
{
	uint32_t opcode = 0;
	(void)PeekMem(pc, 2, opcode);
	return (opcode & 0xFF00) == 0x6100 || /* BSR */
		   (opcode & 0xFFC0) == 0x4E80 || /* JSR */
		   (opcode & 0xF000) == 0xA000;	  /* A-line trap */
}

void Debugger::next(uint32_t count)
{
	const uint32_t pc = m68k_getPC_public();
	if (!IsCall(pc))
	{
		impl_->nextRemaining = count;
		impl_->nexting = false;
		impl_->nextInsn = true;
		impl_->state = DbgState::Running;
		return;
	}
	uint32_t d[8], a[8];
	m68k_getRegs(d, a);
	uint32_t after = pc;
	(void)Disassemble(after);
	impl_->nextRemaining = count;
	impl_->nextInsn = false;
	impl_->nexting = true;
	impl_->nextSP = a[7];
	impl_->nextPC = after;
	impl_->state = DbgState::Running;
}

bool Debugger::instructionHook(uint32_t pc)
{
	impl_->ownAccess = true;
	const bool stopped = checkInstruction(pc);
	impl_->currentPC = m68k_getPC_public();
	impl_->ownAccess = false;
	return stopped;
}

bool Debugger::checkInstruction(uint32_t pc)
{
	/* Prompt, unless a breakpoint's commands or a script resumed the CPU */
	auto prompt = [this]()
	{
		if (impl_->state == DbgState::Stopped) commandLoop();
		return true;
	};

	/* SIGINT check */
	if (s_interrupted)
	{
		s_interrupted = 0;
		stop("interrupted");
		return prompt();
	}

	/* Watchpoints hit by the previous instruction */
	if (g_watchpointActive && checkWatchpoints()) return prompt();

	/* Already stopped → enter command loop */
	if (impl_->state == DbgState::Stopped) return prompt();

	/* Stepping mode */
	if (impl_->state == DbgState::Stepping)
	{
		if (--impl_->stepsRemaining == 0)
		{
			stop("step completed");
			return prompt();
		}
		writeInstruction(pc);
	}

	/* Until check */
	if (impl_->untilAddr != 0 && pc == impl_->untilAddr)
	{
		stop("until reached");
		return prompt();
	}

	/* Finish check: SP >= saved SP and RTS/RTD/RTE */
	if (impl_->finishing)
	{
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		if (a[7] >= impl_->finishSP)
		{
			uint32_t opcode = 0;
			(void)PeekMem(pc, 2, opcode);
			if (opcode == 0x4E75 || opcode == 0x4E74 || opcode == 0x4E73)
			{
				stop("finish completed");
				return prompt();
			}
		}
	}

	/* Next check.  A routine may drop its arguments before it returns, so the
	   stack alone isn't enough.  Some callers put data after the call: accept
	   an address a little further. */
	if (impl_->nextInsn || impl_->nexting)
	{
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		if (impl_->nextInsn || (a[7] >= impl_->nextSP && pc - impl_->nextPC < 64))
		{
			if (impl_->nextRemaining <= 1)
			{
				stop("next completed");
				return prompt();
			}
			writeInstruction(pc);
			next(impl_->nextRemaining - 1);
		}
	}

	/* Instruction-count breakpoint */
	if (impl_->insnBreakCount != 0 && g_instructionCount >= impl_->insnBreakCount)
	{
		const bool wasScriptOwned = impl_->insnBreakScriptOwned;
		impl_->io->write("Breakpoint %u at instruction #%" PRIu64 "\n", impl_->insnBreakId,
						 impl_->insnBreakCount);
		deleteById(impl_->insnBreakId); /* one-shot */
		stop("");
		if (wasScriptOwned) waitOver();
		return prompt();
	}

	/* Cycle-count breakpoint */
	if (impl_->cycleBreakCount != 0 && g_ict.getCurrent() >= impl_->cycleBreakCount)
	{
		const bool wasScriptOwned = impl_->cycleBreakScriptOwned;
		impl_->io->write("Breakpoint %u at cycle %" PRIu64 "\n", impl_->cycleBreakId,
						 impl_->cycleBreakCount);
		deleteById(impl_->cycleBreakId); /* one-shot */
		stop("");
		if (wasScriptOwned) waitOver();
		return prompt();
	}

	/* Address breakpoints */
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.kind != Breakpoint::Kind::Address || bp.address != pc || !shouldFire(bp)) continue;
		impl_->io->write("Breakpoint %u at $%08X\n", bp.id, pc);
		fire(bp.id);
		return prompt();
	}

	/* Instruction tracing */
	if (impl_->trInsn)
	{
		uint32_t opcode = 0;
		(void)PeekMem(pc, 2, opcode);
		uint32_t disasmPC = pc;
		auto disasm = Disassemble(disasmPC);
		uint32_t d[8], a[8];
		m68k_getRegs(d, a);
		impl_->io->write("%" PRIu64 " %08X: %04X  %-30s D=%08X %08X %08X %08X %08X %08X %08X %08X "
						 "A=%08X %08X %08X %08X %08X %08X %08X %08X\n",
						 g_instructionCount, pc, opcode, disasm.c_str(), d[0], d[1], d[2], d[3],
						 d[4], d[5], d[6], d[7], a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
	}

	return false;
}

/* If the CPU is still stopped afterwards, the next instructionHook prompts. */
bool Debugger::trapHook(uint16_t trapWord)
{
	impl_->ownAccess = true;

	uint32_t regs[16];
	m68k_getRegs(regs, regs + 8);

	const int selector = g_tracer.selectorOf(trapWord);

	bool stopped = false;
	for (auto &bp : impl_->breakpoints)
	{
		if (bp.kind != Breakpoint::Kind::Trap || bp.trapWord != trapWord) continue;
		if (bp.subtrapSelector >= 0 && bp.subtrapSelector != selector) continue;
		if (!shouldFire(bp)) continue;

		if (bp.subtrapSelector >= 0)
			impl_->io->write("Breakpoint %u on subtrap %s ($%04X sel $%02X)\n", bp.id,
							 SymbolsSubtrapName(bp.trapWord, bp.subtrapSelector), trapWord,
							 bp.subtrapSelector);
		else
			impl_->io->write("Breakpoint %u on trap %s ($%04X)\n", bp.id, SymbolsTrapName(trapWord),
							 trapWord);
		fire(bp.id);
		stopped = true;
		break;
	}

	guest::g_screenTracker.onTrap(trapWord, regs[8], regs[13], regs[15]);

	/* Text in the trap's parameters: may fire text breakpoints */
	g_tracer.captureTextParams(trapWord);

	impl_->ownAccess = false;
	return stopped;
}

/* Stopped, the next instructionHook prompts: at the start of the handler */
void Debugger::addressErrorHook(uint32_t pc, const std::string &what)
{
	impl_->ownAccess = true;
	const std::string msg = what + "\n  by " + DescribeInstruction(pc);
	bool stops = true;
	SettingGetBool("stop-on-address-error", stops);
	if (stops)
		guestFatal(msg);
	else
		impl_->io->write("%s\n", msg.c_str());
	impl_->ownAccess = false;
}

void Debugger::haltHook(const std::string &why)
{
	guestFatal("the CPU halted: double fault after an " + why);
}

/* ── Watchpoints ────────────────────────────────────── */

/* Called in the middle of an instruction, which may access the memory in several
   parts: only take note.  checkWatchpoints reports after the instruction. */
void Debugger::memoryHook(uint32_t addr, uint32_t size, char direction)
{
	if (impl_->ownAccess) return;
	for (auto &wp : impl_->watchpoints)
	{
		if (!wp.enabled || (wp.mode != 'A' && wp.mode != direction)) continue;
		if (addr >= wp.address + wp.length || addr + size <= wp.address) continue;
		if (wp.pending != 'W') wp.pending = direction;
	}
}

static bool ValCondMet(const Debugger::Watchpoint &wp, uint32_t val)
{
	switch (wp.valCondOp)
	{
		case 0:
			return val == wp.valCondValue;
		case 1:
			return val != wp.valCondValue;
		case 2:
			return val < wp.valCondValue;
		case 3:
			return val > wp.valCondValue;
		case 4:
			return val <= wp.valCondValue;
		case 5:
			return val >= wp.valCondValue;
		case 6:
			return (val & wp.valCondValue) != 0;
	}
	return false;
}

/* "$0002", or the first bytes of something longer than a long */
static std::string DescribeContents(const std::vector<uint8_t> &bytes)
{
	static constexpr size_t kMaxShown = 16;
	const bool isNumber = bytes.size() == 1 || bytes.size() == 2 || bytes.size() == 4;
	std::string out = isNumber ? "$" : "";
	char buf[8];
	for (size_t i = 0; i < bytes.size() && i < kMaxShown; ++i)
	{
		std::snprintf(buf, sizeof(buf), isNumber || i == 0 ? "%02X" : " %02X", bytes[i]);
		out += buf;
	}
	return bytes.size() > kMaxShown ? out + " ..." : out;
}

bool Debugger::checkWatchpoints()
{
	uint32_t hit = 0;
	for (auto &wp : impl_->watchpoints)
	{
		if (!wp.pending) continue;
		const char direction = wp.pending;
		wp.pending = 0;

		const std::vector<uint8_t> before = std::move(wp.contents);
		ReadContents(wp, wp.contents);

		if (wp.hasValCond)
		{
			uint32_t val = 0;
			for (uint8_t b : wp.contents)
				val = (val << 8) | b;
			if (!ValCondMet(wp, val)) continue;
		}
		if (wp.ignoreCount > 0)
		{
			--wp.ignoreCount;
			continue;
		}

		auto sym = SymbolsAtAddress(wp.address);
		impl_->io->write("Watchpoint %u: %s $%08X", wp.id,
						 direction == 'W' ? "write to" : "read of", wp.address);
		if (!sym.empty()) impl_->io->write(" (%.*s)", static_cast<int>(sym.size()), sym.data());
		impl_->io->write(" by the instruction at $%08X\n", impl_->currentPC);
		if (direction == 'W')
			impl_->io->write("  old value: %s\n  new value: %s\n", DescribeContents(before).c_str(),
							 DescribeContents(wp.contents).c_str());
		else
			impl_->io->write("  value: %s\n", DescribeContents(wp.contents).c_str());
		if (hit == 0) hit = wp.id;
	}
	if (hit == 0) return false;
	fire(hit);
	return true;
}
