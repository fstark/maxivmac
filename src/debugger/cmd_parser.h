/*
	cmd_parser.h — Tokenizer and command dispatch for debugger
*/
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct Token
{
	enum class Kind
	{
		Word,
		Number,
		Operator,
		End
	};
	Kind kind;
	std::string text;
	uint64_t numValue; // valid when kind == Number
	bool glued = false; // no whitespace between this token and the previous one ("5s" → 5, s)
	bool quoted = false; // came from "..." (kind is Word)

	bool isWord() const { return kind == Kind::Word; }
	bool isWord(std::string_view s) const { return kind == Kind::Word && text == s; }
	bool isNumber() const { return kind == Kind::Number; }
	bool isNumberUpTo(uint64_t max) const { return isNumber() && numValue <= max; }
	bool isOperator() const { return kind == Kind::Operator; }
	bool isOperator(std::string_view s) const { return kind == Kind::Operator && text == s; }
	bool isEnd() const { return kind == Kind::End; }
};

// Tokenize a command line into tokens.
// Returns vector of tokens for parsing by command handlers, ending with an End token.
// A character that starts no other token becomes a one-character Operator.
std::vector<Token> Tokenize(std::string_view line);

// Put tokens [from, to) back together as they were typed: a space only where
// there was one.  Stops at the End token.
std::string JoinTokens(const std::vector<Token> &args, size_t from, size_t to = SIZE_MAX);

// Take args[i] and the tokens glued to it as one text ("$400+4", "4E56", "??"),
// and advance i past them.  Spaces inside parentheses don't end it: "(a0 + 4)".
// Empty at the end.
std::string TakeGlued(const std::vector<Token> &args, size_t &i);

// Try to parse a token as a hex/decimal number.  Returns true on success.
// Supports $hex, 0xhex, and decimal formats.  A number that doesn't fit is refused.
bool ParseNumber(std::string_view text, uint64_t &outVal);

// The same for 32 bits.
inline bool ParseNumber(std::string_view text, uint32_t &outVal)
{
	uint64_t v;
	if (!ParseNumber(text, v) || v > UINT32_MAX) return false;
	outVal = static_cast<uint32_t>(v);
	return true;
}

class Debugger; // forward

struct CmdEntry
{
	std::string_view name;
	std::string_view shortcut; // empty if none
	void (*handler)(Debugger &dbg, const std::vector<Token> &args);
	std::string_view helpBrief;
	std::string_view helpFull;
	std::string_view category; // "Execution", "Breakpoints", etc.
};

class DbgIO; // forward

// Find the CmdEntry matching the first token (prefix match).
// Returns nullptr if no match or ambiguous (error printed via io).
// Performs prefix matching on command names and shortcuts.
const CmdEntry *DispatchCommand(std::string_view input, const CmdEntry *table, int tableSize,
								DbgIO *io = nullptr);

/* ── Format spec for the x (examine) command ───────── */

struct FmtSpec
{
	int count = 1;
	char size = 'w';   /* b, w, l */
	char format = 'x'; /* x, d, s, p, i, t */
	bool valid = true; /* false if the text has anything else */
};

// Parse format specification for the x (examine) command.
// Format: [count][size][format] where size is b/w/l and format is x/d/s/p/i/t.
FmtSpec ParseFmtSpec(const std::string &spec);

/* ── Pattern for the find command ──────────────────── */

// Parse the tokens from args[i] on into bytes, -1 for a ?? wildcard.  Accepts
// hex digits ("4E56 0000", "$A9A0", "48E7 ?? ??") and "quoted text".
// On error returns an empty vector and sets outErr.
std::vector<int> ParseFindPattern(const std::vector<Token> &args, size_t i, std::string &outErr);
