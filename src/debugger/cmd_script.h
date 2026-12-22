// Script commands — public declarations for wait/timeout/fail.
#pragma once

#include <cstdint>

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

// Get/set the default timeout budget for wait commands (scaled cycles, 0 = none).
ScaledCycleCount ScriptDefaultTimeout();

class Debugger;

// Text matching (wait text, break text, showtext) needs the trap
// definitions from data/debug/traps.def.  Returns true if they are loaded.
// Otherwise prints an error and, in script mode, exits with status 1
// rather than letting the script wait forever (#7).
bool RequireTextCapture(Debugger &dbg);

// Scaled cycles (g_ict units) per emulated second for the running model.
// Used to convert durations such as "5s" in scripts.
uint64_t ScriptCyclesPerSecond();
