// Script commands — public declarations for wait/timeout/fail.
#pragma once

#include <cstdint>

using ScaledCycleCount = uint64_t;

// Check all scriptOwned breakpoints for timeout expiry.
// Called from the tick handler (60 Hz).
void CheckScriptTimeouts();

// Get/set the default timeout budget for wait commands (scaled cycles, 0 = none).
ScaledCycleCount ScriptDefaultTimeout();

// Scaled cycles (g_ict units) per emulated second for the running model.
// Used to convert durations such as "5s" in scripts.
uint64_t ScriptCyclesPerSecond();
