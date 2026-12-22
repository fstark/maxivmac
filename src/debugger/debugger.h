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

	// CPU hooks
	bool instructionHook(uint32_t pc);
	bool trapHook(uint16_t trapWord);
	bool memoryHook(uint32_t addr, uint32_t size, char direction, uint32_t oldVal, uint32_t newVal);

	bool isRunning() const;
	bool isStopped() const;
	void stop(std::string_view reason);
	void requestScriptBreak();

	// State control (used by cmd_exec.cpp)
	void setRunning();
	void setStepping(uint32_t n);
	void setFinishing(uint32_t savedSP);
	void setNexting(uint32_t savedSP, uint32_t count = 1);
	void setUntil(uint32_t addr);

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
		uint16_t subtrapSelector = 0; // subtrap selector (Kind::Trap)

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
	};

	uint32_t addBreakpoint(uint32_t addr, uint16_t trapWord, const std::string &condition);
	uint32_t addBreakpoint(uint32_t addr, uint16_t trapWord, uint16_t subtrapSelector,
						   const std::string &condition);
	uint32_t addBreakpoint(Breakpoint bp); // direct insert (scripting)
	uint32_t addWatchpoint(uint32_t addr, uint32_t len, char mode, bool hasValCond,
						   uint8_t valCondOp, uint32_t valCondValue);
	bool deleteById(uint32_t id);
	bool enableById(uint32_t id, bool enable);
	const Breakpoint *lookupByAddr(uint32_t addr) const;
	const Breakpoint *lookupByTrap(uint16_t trapWord) const;
	const Breakpoint *lookupBySubtrap(uint16_t trapWord, uint16_t selector) const;
	const std::vector<Breakpoint> &breakpoints() const;
	std::vector<Breakpoint> &breakpoints();
	const std::vector<Watchpoint> &watchpoints() const;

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
	void executeCommands(const std::vector<std::string> &cmds, int firstLine = 0);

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

	// Script resume check: resumes a pending script when a scriptOwned BP fires.
	// Returns true if the CPU was resumed (caller should return immediately).
	bool tryResumeScript(const Breakpoint *firedBp);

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
	struct Impl;
	Impl *impl_;
};

extern bool g_debuggerActive;
extern bool g_watchpointActive;

/* Printf that routes to the debugger log file when active,
   otherwise falls through to stdout. */
void dbg_printf(const char *fmt, ...)
	__attribute__((format(MAXIVMAC_PRINTF_FORMAT_STYLE, 1, 2)));

// Load and execute every line of a .dbg script file.
bool SourceFile(Debugger &dbg, std::string_view path);
