/*
	cmd_util.h — Shared helpers for command handlers: guest memory without
	side effects, and argument parsing that reports what it doesn't understand.
*/
#pragma once

#include "debugger/cmd_parser.h"
#include "debugger/debugger.h"
#include "debugger/expr.h"

#include <cstdint>
#include <string>
#include <vector>

// Read 1, 2 or 4 bytes (big-endian) from RAM or ROM.  False if there is a device
// or nothing at the address: reading a device can change its state.
bool PeekMem(uint32_t addr, int bytes, uint32_t &out);

// Registers and memory of the running machine, for ExprEval and ExprCheck.
ExprContext LiveContext();

// Evaluate an expression.  On failure reports the error and returns false;
// what names the argument, e.g. "address".
bool EvalArg(Debugger &dbg, const std::string &text, const char *what, uint32_t &out);

// An address to break or wait on: a trap name, or an expression.
struct Location
{
	uint32_t addr = 0;
	uint16_t trapWord = 0; // 0: use addr
	int subtrapSelector = -1; // of a dispatch trap
};
bool ParseLocation(Debugger &dbg, const std::string &text, Location &out);

// Check that nothing is left at args[i].  Reports an error otherwise.
bool ExpectEnd(Debugger &dbg, const std::vector<Token> &args, size_t i);

// The only argument is a count (absent: 1).
bool ParseCount(Debugger &dbg, const std::vector<Token> &args, uint32_t &out);

// The only argument is a breakpoint or watchpoint number.
bool ParseId(Debugger &dbg, const std::vector<Token> &args, const char *usage, uint32_t &out);

// args[i] is on or off.
bool ParseOnOff(Debugger &dbg, const std::vector<Token> &args, size_t i, bool &out);

// Optional percentage ("95", "99.5%") at args[i], the last argument.
bool ParsePercent(Debugger &dbg, const std::vector<Token> &args, size_t i, float &out);
