// Script commands — public declarations for wait/timeout/fail.
#pragma once

#include "guest/guest_types.h"
#include "util/exit_status.h"

#include <cstdint>
#include <string>

using ScaledCycleCount = uint64_t;

// Check all scriptOwned breakpoints for timeout expiry.
// Called from the tick handler (60 Hz).
void CheckScriptTimeouts();

// Signals for watchdogs (#9), POSIX only:
//   SIGUSR1 — save <script-dir>/signal-<n>.png and keep running
//   SIGTERM — (script mode) save <script-dir>/killed.png, flush, exit 143;
//             a second SIGTERM terminates at once
// The handlers only set flags; CheckScriptSignals() does the work at the
// next tick.
void InstallScriptSignalHandlers(bool handleTerm);
void CheckScriptSignals();

// --time-limit: when it is reached, save <script-dir>/time-limit.png if there is a
// script, and exit with status 124.  Called at each tick, with or without a debugger.
void CheckTimeLimit();

// Get/set the default timeout budget for wait commands (scaled cycles, 0 = none).
ScaledCycleCount ScriptDefaultTimeout();

class Debugger;

// Queue mouse events.  The script waits until the guest has seen them, except
// for a single click.
void DragMouse(Debugger &dbg, guest::Point from, guest::Point to, int steps, int holdTicks,
			   const std::string &what);
void ClickMouse(Debugger &dbg, guest::Point at, bool twice);

// A script can't go on.  Prints "<kind> (line N): <message>" (line 0: unknown) and
// saves fail-<line>.png next to the script.  In script mode exits with status.
// Otherwise stops the guest and drops the scripts, for the prompt to take over.
void AbortScript(Debugger &dbg, const char *kind, int line, const std::string &message,
				 ExitStatus status = kExitFailed);

// The emulator is about to quit: in script mode, fail if a script isn't finished.
void CheckScriptQuit();

// Text matching (wait text, break text, showtext) needs the trap
// definitions from data/debug/traps.def.  Returns true if they are loaded.
// Otherwise reports an error, rather than letting a script wait forever (#7).
bool RequireTextCapture(Debugger &dbg);

// Scaled cycles (g_ict units) per emulated second for the running model.
// Used to convert durations such as "5s" in scripts.
uint64_t ScriptCyclesPerSecond();
