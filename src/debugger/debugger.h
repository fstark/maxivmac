/*
	debugger.h — Public debugger interface

	The only header included outside src/debugger/.
*/
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifndef MAXIVMAC_PRINTF_FORMAT_STYLE
#if defined(__MINGW32__) && defined(__GNUC__) && !defined(__clang__)
#define MAXIVMAC_PRINTF_FORMAT_STYLE gnu_printf
#else
#define MAXIVMAC_PRINTF_FORMAT_STYLE printf
#endif
#endif

#include "debugger/bp_screen.h"

/* InstructionCount = uint64_t; canonical definition in core/machine.h */
using InstructionCount = uint64_t;

/* ScaledCycleCount = uint64_t; canonical definition in core/ict_scheduler.h */
using ScaledCycleCount = uint64_t;

class DbgIO;

class Debugger
{
public:
	static Debugger *instance();
	static void create();
	static void create(DbgIO *io); // takes ownership

	// I/O accessor (used by cmd_*.cpp to write output)
	DbgIO &io();

	// Report that the current command failed: prints "Error: ..." and a newline.
	// A script stops there; the debug client exits with status 1.
	void error(const char *fmt, ...) __attribute__((format(MAXIVMAC_PRINTF_FORMAT_STYLE, 2, 3)));
	// The same for wrong arguments: prints "Usage: " and the text.
	void usage(const char *text);
	// Mark the command as failed without printing.
	void setFailed();

	// CPU hooks
	bool instructionHook(uint32_t pc);
	bool trapHook(uint16_t trapWord);
	void memoryHook(uint32_t addr, uint32_t size, char direction);
	// The instruction at pc made an address error; its handler comes next.
	void addressErrorHook(uint32_t pc, const std::string &what);
	// The CPU has halted, until a reset.
	void haltHook(const std::string &why);

	bool isRunning() const;
	bool isStopped() const;
	void stop(std::string_view reason);
	void guestError(const std::string &msg); // a command to the guest failed
	void guestFatal(const std::string &msg); // the guest gave up: stop, or fail the script
	void requestScriptBreak();

	// State control (used by cmd_exec.cpp)
	void setRunning();
	void setStepping(uint32_t n);
	void setFinishing(uint32_t savedSP);
	void next(uint32_t count); // step, over calls
	void setUntil(uint32_t addr);
	void runInBackground(); // answer at once; the client may go on giving commands

	// Called once per tick: commands from a client while the guest runs.
	void pollClient();

	// Instruction-count breakpoint
	uint32_t setInsnBreak(InstructionCount insnNumber, bool scriptOwned = false);
	uint32_t insnBreakId() const;
	InstructionCount insnBreakCount() const;

	// Cycle-count breakpoint
	uint32_t setCycleBreak(ScaledCycleCount cycleNumber, bool scriptOwned = false);
	uint32_t cycleBreakId() const;
	ScaledCycleCount cycleBreakCount() const;

	// Breakpoint/watchpoint management (used by cmd_break.cpp)
	struct Breakpoint
	{
		uint32_t id = 0;
		bool enabled = true;
		bool temporary = false;	  // deleted after first hit (tbreak, wait)
		bool scriptOwned = false; // created by `wait` — auto-resumes script

		// Condition type — exactly one is active:
		enum class Kind
		{
			Address,
			Trap,
			Text,
			Screen,
			PowerOff
		};
		Kind kind = Kind::Address;

		uint32_t address = 0;		  // PC address (Kind::Address)
		uint16_t trapWord = 0;		  // trap word (Kind::Trap)
		int subtrapSelector = -1;	  // routine of a dispatch trap (Kind::Trap)

		std::string textPattern;	 // UTF-8 substring (Kind::Text)
		ScreenMatcher screenMatcher; // reference image (Kind::Screen)

		std::string condition;			   // raw condition text
		std::vector<std::string> commands; // auto-execute on hit
		uint32_t ignoreCount = 0;		   // remaining hits to skip

		int scriptLine = 0; // script line of the `wait` that created it (0 = none)

		// Timeout: scaled-cycle deadline (0 = no timeout)
		ScaledCycleCount timeoutAt = 0;
		ScaledCycleCount timeoutBudget = 0; // budget the deadline came from (for messages)
	};

	struct Watchpoint
	{
		uint32_t id = 0;
		bool enabled = false;
		uint32_t address = 0;
		uint32_t length = 0;
		char mode = 'A'; // 'W', 'R', 'A'
		bool hasValCond = false;
		uint8_t valCondOp = 0; // 0=eq,1=ne,2=lt,3=gt,4=le,5=ge,6=and
		uint32_t valCondValue = 0;
		std::vector<std::string> commands; // auto-execute on hit
		uint32_t ignoreCount = 0;		   // remaining hits to skip

		std::vector<uint8_t> contents; // as last seen, to show the old value
		char pending = 0;			   // 'R' or 'W': hit by the current instruction
	};

	uint32_t addBreakpoint(uint32_t addr, uint16_t trapWord, const std::string &condition);
	uint32_t addBreakpoint(uint32_t addr, uint16_t trapWord, int subtrapSelector,
						   const std::string &condition);
	uint32_t addBreakpoint(Breakpoint bp); // direct insert (scripting)
	uint32_t addWatchpoint(Watchpoint wp);
	bool deleteById(uint32_t id);
	bool enableById(uint32_t id, bool enable);
	const Breakpoint *lookupByAddr(uint32_t addr) const;
	const Breakpoint *lookupByTrap(uint16_t trapWord) const;
	const Breakpoint *lookupBySubtrap(uint16_t trapWord, uint16_t selector) const;
	const std::vector<Breakpoint> &breakpoints() const;
	std::vector<Breakpoint> &breakpoints();
	std::vector<Watchpoint> &watchpoints();

	// A breakpoint's event happened: check its condition and ignore count.
	static bool shouldFire(Breakpoint &bp);
	// Stop for a breakpoint or watchpoint, run its commands, and resume the
	// script that was waiting for it.  False if still stopped.
	bool fire(uint32_t id);

	// Trace flags (used by cmd_trace.cpp)
	bool traceTraps() const;
	bool traceInsn() const;
	bool traceIO() const;
	void setTraceTraps(bool on);
	void setTraceInsn(bool on);
	void setTraceIO(bool on);
	bool trapInFilter(uint16_t tw) const;
	void addTrap(uint16_t tw);
	void removeTrap(uint16_t tw);
	void addAllTraps();
	void removeAllTraps();
	void addSubtrap(uint16_t trapWord, uint16_t selector);
	void removeSubtrap(uint16_t trapWord, uint16_t selector);
	std::vector<uint16_t> trapsEnabled() const;
	std::vector<uint16_t> trapsDisabled() const;

	// Run script lines (a sourced file, or the rest of a suspended script).
	// firstLine is the file line number of cmds[0] (0 = not from a file).
	// Suspends into the pending script when a line resumes the CPU.
	// Stops at the first line that fails.  False if one did.
	bool executeCommands(const std::vector<std::string> &cmds, int firstLine = 0);

	// Run the --dbg-script files one after the other.
	void runScripts(const std::vector<std::string> &paths);

	// Give up the running and suspended scripts, after a failure.  In script
	// mode the emulator exits with an error status.  See AbortScript.
	void dropScripts();

	// Run a breakpoint's auto-commands.  The caller has already stopped the
	// debugger.  Leaves any pending script alone.  Returns true if the commands
	// resumed execution (continue, step, wait...), false if still stopped.
	bool runBreakpointCommands(const std::vector<std::string> &cmds);
	bool inBreakpointCommands() const;

	// For multi-line commands (`commands N` ... `end`) run from a script:
	// take the script's next line.  False outside a script or at its end.
	bool readScriptLine(std::string &out);
	bool inScript() const;

	// File line number of the script line being run (0 if none).
	int currentScriptLine() const;

	// Directory of the running script (set by SourceFile).  Relative paths
	// in script commands (screenshots, reference images) resolve against it.
	void setScriptDir(std::string dir);
	std::filesystem::path scriptRelative(const std::filesystem::path &p) const;

	// True while a script `wait` (or `wait for`) is still pending.
	bool scriptWaitPending() const;

	// `wait script`: the client is answered when the running script is over.
	void waitForScript();

	// Checkpoints of the whole emulator (cmd_checkpoint.cpp).  Restoring happens
	// when the scripts that ask for it are suspended: they go on afterwards.
	void checkpoint(const std::string &name);
	void restoreCheckpoint(const std::string &name);

	// Carry on with the suspended script, if any.
	// Returns true if the CPU was resumed (caller should return immediately).
	bool tryResumeScript();

	// Script-mode flag: when true, auto-exit at script EOF.
	void setScriptMode(bool on);
	bool scriptMode() const;

	// Pending script state (for info script display)
	bool hasPendingScript() const;
	int pendingScriptLinesRemaining() const;

	// Command table access (used by cmd_help.cpp)
	struct CmdEntry *commandTable();
	int commandTableSize() const;

private:
	Debugger();
	void commandLoop();
	bool runLine(std::string_view line);
	bool checkInstruction(uint32_t pc);
	bool checkWatchpoints();
	void writeInstruction(uint32_t pc);
	bool waitOver();
	void answerRunning();
	void goBack();
	void continueRestored();
	struct Impl;
	Impl *impl_;
};

extern bool g_debuggerActive;
extern bool g_watchpointActive;

/* Printf that routes to the debugger log file when active,
   otherwise falls through to stdout. */
void dbg_printf(const char *fmt, ...)
	__attribute__((format(MAXIVMAC_PRINTF_FORMAT_STYLE, 1, 2)));

// Load and execute every line of a .dbg script file.  False if it can't be
// read or a line failed; the error has been reported.
bool SourceFile(Debugger &dbg, std::string_view path);
