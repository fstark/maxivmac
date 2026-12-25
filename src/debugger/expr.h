/*
	expr.h — Expression evaluator for debugger

	Recursive-descent parser for value and condition expressions
	used by print, breakpoint conditions, and other commands.
*/
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Register and memory read context — caller supplies this to decouple from CPU.
struct ExprContext
{
	uint32_t dregs[8]; // D0-D7
	uint32_t aregs[8]; // A0-A7
	uint32_t pc;
	uint16_t sr;
	// Read 1, 2 or 4 bytes.  False if the address has no memory behind it (a
	// device, or nothing).
	bool (*read)(uint32_t addr, int bytes, uint32_t &outVal);
};

// Evaluate a value expression (for `print`).
// Returns true on success, sets outVal.  On error, sets outErr.
// Supports: registers (d0-d7, a0-a7, sp, pc, sr), hex (0x/$), decimals, symbols, dereference.
bool ExprEval(std::string_view text, const ExprContext &ctx, uint32_t &outVal, std::string &outErr);

// Evaluate a condition expression (for breakpoint conditions).
// Returns true if the condition is satisfied.
// On parse error, sets outErr and returns false.
// Supports comparison operators: ==, !=, <, >, <=, >=, &
bool ExprCheck(std::string_view text, const ExprContext &ctx, std::string &outErr);

// Check the syntax and the names of a condition, without reading memory.
// Returns false and sets outErr if ExprCheck could never evaluate it.
bool ExprValidate(std::string_view text, std::string &outErr);

// Parse a single value (register, hex, decimal, global name).
// Advances *pos past the consumed token.
// Returns true on success.
bool ExprParseValue(std::string_view text, int &pos, const ExprContext &ctx, uint32_t &outVal,
					std::string &outErr);
