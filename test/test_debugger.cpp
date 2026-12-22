/*
	test_debugger — Unit tests for the debugger subsystem:
	symbol tables, expression evaluator, tokenizer, and dispatch.
*/

#include <doctest/doctest.h>
#include "debugger/symbols.h"
#include "debugger/expr.h"
#include "debugger/cmd_parser.h"
#include "debugger/settings.h"
#include "debugger/duration.h"
#include "cpu/trap_tracer.h"
#include "lang/type_registry.h"
#include "lang/global_registry.h"

#include <cstring>

/* ════════════════════════════════════════════════════════
   Symbol table tests
   ════════════════════════════════════════════════════════ */

static bool s_symbolsReady = false;

static void EnsureSymbolsInit()
{
	if (!s_symbolsReady)
	{
		g_typeRegistry().load("data/debug/types.def");
		g_globalRegistry().load("data/debug/globals.def", g_typeRegistry());
		g_trapDefs.load("data/debug/traps.def");
		SymbolsInit();
		s_symbolsReady = true;
	}
}

TEST_CASE("symbol init counts")
{
	EnsureSymbolsInit();
	CHECK(SymbolsTrapCount() > 100);
	CHECK(SymbolsGlobalCount() > 50);
}

TEST_CASE("symbol trap lookup by name")
{
	EnsureSymbolsInit();
	uint32_t addr;
	uint16_t tw;
	CHECK(SymbolsResolve("GetResource", addr, tw));
	CHECK(tw == 0xA9A0);
	CHECK(addr == 0);
}

TEST_CASE("symbol global lookup by name")
{
	EnsureSymbolsInit();
	uint32_t addr;
	uint16_t tw;
	CHECK(SymbolsResolve("CurApRefNum", addr, tw));
	CHECK(addr == 0x0900);
	CHECK(tw == 0);
}

TEST_CASE("symbol reverse lookup")
{
	EnsureSymbolsInit();
	auto name = SymbolsAtAddress(0x0900);
	CHECK(!name.empty());
	CHECK(name == "CurApRefNum");
}

TEST_CASE("symbol prefix search traps")
{
	EnsureSymbolsInit();
	std::vector<SymbolEntry> results;
	SymbolsSearch("GetR", 't', results, 10);
	CHECK(results.size() > 0);
	bool found = false;
	for (auto &e : results)
	{
		if (e.name == "GetResource") found = true;
	}
	CHECK(found);
}

TEST_CASE("symbol prefix search globals")
{
	EnsureSymbolsInit();
	std::vector<SymbolEntry> results;
	SymbolsSearch("CurAp", 'g', results, 10);
	CHECK(results.size() > 0);
}

TEST_CASE("symbol size at address")
{
	EnsureSymbolsInit();
	uint16_t sz = SymbolsSizeAt(0x0900);
	CHECK(sz > 0);
}

/* ════════════════════════════════════════════════════════
   Expression evaluator tests
   ════════════════════════════════════════════════════════ */

static uint8_t s_testMem[256] = {};

static uint32_t TestReadLong(uint32_t addr)
{
	if (addr + 3 >= sizeof(s_testMem)) return 0;
	return (uint32_t(s_testMem[addr]) << 24) | (uint32_t(s_testMem[addr + 1]) << 16) |
		   (uint32_t(s_testMem[addr + 2]) << 8) | uint32_t(s_testMem[addr + 3]);
}
static uint16_t TestReadWord(uint32_t addr)
{
	if (addr + 1 >= sizeof(s_testMem)) return 0;
	return (uint16_t(s_testMem[addr]) << 8) | uint16_t(s_testMem[addr + 1]);
}
static uint8_t TestReadByte(uint32_t addr)
{
	if (addr >= sizeof(s_testMem)) return 0;
	return s_testMem[addr];
}

static ExprContext MakeTestCtx()
{
	EnsureSymbolsInit();
	ExprContext ctx{};
	ctx.dregs[0] = 0x00001000;
	ctx.dregs[1] = 0x00002000;
	ctx.aregs[0] = 0x00000010; /* point into our test memory */
	ctx.aregs[7] = 0x0000FF00;
	ctx.pc = 0x00400000;
	ctx.sr = 0x2700;
	ctx.readLong = TestReadLong;
	ctx.readWord = TestReadWord;
	ctx.readByte = TestReadByte;

	/* Set up test memory: long at offset 0x10 = 0xDEADBEEF */
	s_testMem[0x10] = 0xDE;
	s_testMem[0x11] = 0xAD;
	s_testMem[0x12] = 0xBE;
	s_testMem[0x13] = 0xEF;
	return ctx;
}

TEST_CASE("expr register d0")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("d0", ctx, val, err));
	CHECK(val == 0x1000);
}

TEST_CASE("expr register a0")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("a0", ctx, val, err));
	CHECK(val == 0x10);
}

TEST_CASE("expr hex literal $")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("$1234", ctx, val, err));
	CHECK(val == 0x1234);
}

TEST_CASE("expr hex literal 0x")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("0xFF", ctx, val, err));
	CHECK(val == 255);
}

TEST_CASE("expr decimal")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("42", ctx, val, err));
	CHECK(val == 42);
}

TEST_CASE("expr arithmetic")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("a0 + 4", ctx, val, err));
	CHECK(val == 0x14);
}

TEST_CASE("expr dereference")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0)", ctx, val, err));
	CHECK(val == 0xDEADBEEF);
}

TEST_CASE("expr pc")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("pc", ctx, val, err));
	CHECK(val == 0x00400000);
}

TEST_CASE("expr sp alias")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("sp", ctx, val, err));
	CHECK(val == 0x0000FF00);
}

TEST_CASE("expr condition true")
{
	auto ctx = MakeTestCtx();
	ctx.dregs[0] = 0;
	std::string err;
	CHECK(ExprCheck("d0 == 0", ctx, err));
}

TEST_CASE("expr condition false")
{
	auto ctx = MakeTestCtx();
	ctx.dregs[0] = 5;
	std::string err;
	CHECK_FALSE(ExprCheck("d0 == 0", ctx, err));
}

TEST_CASE("expr compound condition")
{
	auto ctx = MakeTestCtx();
	ctx.dregs[0] = 0;
	ctx.aregs[0] = 0x2000;
	std::string err;
	CHECK(ExprCheck("d0 == 0 && a0 > $1000", ctx, err));
}

TEST_CASE("expr dereference .b")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0).b", ctx, val, err));
	CHECK(val == 0xDE);
}

TEST_CASE("expr dereference .w")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0).w", ctx, val, err));
	CHECK(val == 0xDEAD);
}

TEST_CASE("expr dereference .l explicit")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0).l", ctx, val, err));
	CHECK(val == 0xDEADBEEF);
}

TEST_CASE("expr dereference offset .w")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0 + 2).w", ctx, val, err));
	CHECK(val == 0xBEEF);
}

TEST_CASE("expr dereference no suffix defaults to long")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK(ExprEval("(a0)", ctx, val, err));
	CHECK(val == 0xDEADBEEF);
}

TEST_CASE("expr condition with .w dereference")
{
	auto ctx = MakeTestCtx();
	std::string err;
	CHECK(ExprCheck("(a0 + 2).w == $BEEF", ctx, err));
}

TEST_CASE("expr error unknown name")
{
	auto ctx = MakeTestCtx();
	uint32_t val;
	std::string err;
	CHECK_FALSE(ExprEval("bogus_name_xyz", ctx, val, err));
	CHECK(!err.empty());
}

/* ════════════════════════════════════════════════════════
   Tokenizer tests
   ════════════════════════════════════════════════════════ */

TEST_CASE("tokenize break command")
{
	auto tokens = Tokenize("break $4000 if d0 == 0");
	REQUIRE(tokens.size() >= 7);
	CHECK(tokens[0].kind == Token::Kind::Word);
	CHECK(tokens[0].text == "break");
	CHECK(tokens[1].kind == Token::Kind::Number);
	CHECK(tokens[1].numValue == 0x4000);
	CHECK(tokens[2].kind == Token::Kind::Word);
	CHECK(tokens[2].text == "if");
	CHECK(tokens[3].kind == Token::Kind::Word);
	CHECK(tokens[3].text == "d0");
	CHECK(tokens[4].kind == Token::Kind::Operator);
	CHECK(tokens[4].text == "==");
	CHECK(tokens[5].kind == Token::Kind::Number);
	CHECK(tokens[5].numValue == 0);
}

TEST_CASE("tokenize empty string")
{
	auto tokens = Tokenize("");
	REQUIRE(tokens.size() == 1);
	CHECK(tokens[0].kind == Token::Kind::End);
}

TEST_CASE("tokenize operators")
{
	auto tokens = Tokenize("&& <= >=");
	REQUIRE(tokens.size() >= 3);
	CHECK(tokens[0].text == "&&");
	CHECK(tokens[1].text == "<=");
	CHECK(tokens[2].text == ">=");
}

TEST_CASE("tokenize break #-N syntax")
{
	auto toks = Tokenize("# - 50000");
	REQUIRE(toks.size() >= 3);
	CHECK(toks[0].kind == Token::Kind::Operator);
	CHECK(toks[0].text == "#");
	CHECK(toks[1].kind == Token::Kind::Operator);
	CHECK(toks[1].text == "-");
	CHECK(toks[2].kind == Token::Kind::Number);
	CHECK(toks[2].numValue == 50000);
}

TEST_CASE("tokenize 0x hex")
{
	auto tokens = Tokenize("0xFF");
	REQUIRE(tokens.size() >= 1);
	CHECK(tokens[0].kind == Token::Kind::Number);
	CHECK(tokens[0].numValue == 0xFF);
}

TEST_CASE("tokenize quoted string")
{
	auto tokens = Tokenize("launch \"Macintosh:Think C:THINK C 5.0\"");
	REQUIRE(tokens.size() >= 2);
	CHECK(tokens[0].kind == Token::Kind::Word);
	CHECK(tokens[0].text == "launch");
	CHECK(tokens[1].kind == Token::Kind::Word);
	CHECK(tokens[1].text == "Macintosh:Think C:THINK C 5.0");
}

TEST_CASE("tokenize quoted string with spaces only")
{
	auto tokens = Tokenize("type \"hello world\"");
	REQUIRE(tokens.size() >= 2);
	CHECK(tokens[1].text == "hello world");
}

TEST_CASE("tokenize empty quoted string")
{
	auto tokens = Tokenize("fail \"\"");
	REQUIRE(tokens.size() >= 2);
	CHECK(tokens[1].kind == Token::Kind::Word);
	CHECK(tokens[1].text == "");
}

TEST_CASE("tokenize quoted string preserves operators")
{
	auto tokens = Tokenize("wait text \"a + b = c\"");
	REQUIRE(tokens.size() >= 3);
	CHECK(tokens[2].text == "a + b = c");
}

TEST_CASE("ParseNumber handles 64-bit values")
{
	uint64_t val = 0;
	CHECK(ParseNumber("4614455813800", val));
	CHECK(val == 4614455813800ULL);
}

/* ════════════════════════════════════════════════════════
   Dispatch tests
   ════════════════════════════════════════════════════════ */

static void DummyHandler1(class Debugger &, const std::vector<Token> &) {}
static void DummyHandler2(class Debugger &, const std::vector<Token> &) {}
static void DummyHandler3(class Debugger &, const std::vector<Token> &) {}

TEST_CASE("dispatch exact match")
{
	CmdEntry table[] = {
		{"break", "b", DummyHandler1, "Set breakpoint", "", ""},
		{"continue", "c", DummyHandler2, "Continue", "", ""},
		{"backtrace", "bt", DummyHandler3, "Backtrace", "", ""},
	};
	auto *cmd = DispatchCommand("break", table, 3);
	CHECK(cmd != nullptr);
	CHECK(cmd->handler == DummyHandler1);
}

TEST_CASE("dispatch shortcut match")
{
	CmdEntry table[] = {
		{"break", "b", DummyHandler1, "Set breakpoint", "", ""},
		{"continue", "c", DummyHandler2, "Continue", "", ""},
	};
	auto *cmd = DispatchCommand("c", table, 2);
	CHECK(cmd != nullptr);
	CHECK(cmd->handler == DummyHandler2);
}

TEST_CASE("dispatch prefix match")
{
	CmdEntry table[] = {
		{"break", "b", DummyHandler1, "Set breakpoint", "", ""},
		{"continue", "c", DummyHandler2, "Continue", "", ""},
	};
	auto *cmd = DispatchCommand("cont", table, 2);
	CHECK(cmd != nullptr);
	CHECK(cmd->handler == DummyHandler2);
}

TEST_CASE("dispatch unknown")
{
	CmdEntry table[] = {
		{"break", "b", DummyHandler1, "Set breakpoint", "", ""},
	};
	auto *cmd = DispatchCommand("xyz", table, 1);
	CHECK(cmd == nullptr);
}

/* ════════════════════════════════════════════════════════
   ParseFmtSpec tests (x command format string)
   ════════════════════════════════════════════════════════ */

TEST_CASE("ParseFmtSpec defaults")
{
	auto f = ParseFmtSpec("");
	CHECK(f.count == 1);
	CHECK(f.size == 'w');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec count only")
{
	auto f = ParseFmtSpec("4");
	CHECK(f.count == 4);
	CHECK(f.size == 'w');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec size only")
{
	auto f = ParseFmtSpec("b");
	CHECK(f.count == 1);
	CHECK(f.size == 'b');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec format only")
{
	/* 'x' is ambiguous (could be format), but parser checks size first.
	   'd' is unambiguously a format char. */
	auto f = ParseFmtSpec("d");
	CHECK(f.count == 1);
	CHECK(f.size == 'w');
	CHECK(f.format == 'd');
}

TEST_CASE("ParseFmtSpec count + size")
{
	auto f = ParseFmtSpec("4b");
	CHECK(f.count == 4);
	CHECK(f.size == 'b');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec count + size + format")
{
	auto f = ParseFmtSpec("2wx");
	CHECK(f.count == 2);
	CHECK(f.size == 'w');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec size + format")
{
	auto f = ParseFmtSpec("ld");
	CHECK(f.count == 1);
	CHECK(f.size == 'l');
	CHECK(f.format == 'd');
}

TEST_CASE("ParseFmtSpec count + format (no size)")
{
	auto f = ParseFmtSpec("3d");
	CHECK(f.count == 3);
	CHECK(f.size == 'w');
	CHECK(f.format == 'd');
}

TEST_CASE("ParseFmtSpec large count")
{
	auto f = ParseFmtSpec("16bx");
	CHECK(f.count == 16);
	CHECK(f.size == 'b');
	CHECK(f.format == 'x');
}

TEST_CASE("ParseFmtSpec instruction format")
{
	auto f = ParseFmtSpec("10i");
	CHECK(f.count == 10);
	CHECK(f.format == 'i');
}

/* ── Tokenizer + FmtSpec reassembly simulation ──────── */

/* Helper: simulate the format reassembly logic from CmdExamine.
   Tokenizes "/<fmt> <addr>" and returns the reassembled fmt string. */
static std::string ReassembleFmt(std::string_view input)
{
	auto args = Tokenize(input);
	int argIdx = 0;

	/* Skip leading / */
	if (!args.empty() && args[0].kind == Token::Kind::Operator && args[0].text == "/") ++argIdx;

	auto isFmtChar = [](char c)
	{
		return c == 'b' || c == 'w' || c == 'l' || c == 'x' || c == 'd' || c == 's' || c == 'i' ||
			   c == 't';
	};
	auto allFmtChars = [&](const std::string &s)
	{
		for (char c : s)
			if (!isFmtChar(c)) return false;
		return !s.empty();
	};

	std::string fmtStr;
	while (argIdx < static_cast<int>(args.size()))
	{
		auto &tok = args[argIdx];
		if (tok.kind == Token::Kind::End) break;
		if (tok.kind == Token::Kind::Number && fmtStr.empty())
		{
			fmtStr += tok.text;
			++argIdx;
			continue;
		}
		if (tok.kind == Token::Kind::Word && allFmtChars(tok.text))
		{
			fmtStr += tok.text;
			++argIdx;
			continue;
		}
		break;
	}
	return fmtStr;
}

TEST_CASE("reassemble x/wx")
{
	CHECK(ReassembleFmt("/wx $082C") == "wx");
}

TEST_CASE("reassemble x/2wx — the reported bug")
{
	CHECK(ReassembleFmt("/2wx $082C") == "2wx");
}

TEST_CASE("reassemble x/4b")
{
	CHECK(ReassembleFmt("/4b $400000") == "4b");
}

TEST_CASE("reassemble x/2bx")
{
	CHECK(ReassembleFmt("/2bx $08CE") == "2bx");
}

TEST_CASE("reassemble x/10i")
{
	CHECK(ReassembleFmt("/10i pc") == "10i");
}

TEST_CASE("reassemble bare format x/x")
{
	CHECK(ReassembleFmt("/x $1000") == "x");
}

TEST_CASE("reassemble stops at address token")
{
	/* After format chars, a $ hex address should not be consumed */
	auto fmt = ReassembleFmt("/2wx $082C");
	auto parsed = ParseFmtSpec(fmt);
	CHECK(parsed.count == 2);
	CHECK(parsed.size == 'w');
	CHECK(parsed.format == 'x');
}

/* ════════════════════════════════════════════════════════
   Settings tests
   ════════════════════════════════════════════════════════ */

TEST_CASE("settings init and get bool")
{
	SettingsInit();
	bool v = true;
	CHECK(SettingGetBool("confirm", v));
	CHECK(v == false);
}

TEST_CASE("settings set and get bool")
{
	SettingsInit();
	CHECK(SettingSetBool("confirm", true));
	bool v = false;
	CHECK(SettingGetBool("confirm", v));
	CHECK(v == true);
}

TEST_CASE("settings init and get uint64")
{
	SettingsInit();
	uint64_t v = 0;
	CHECK(SettingGetUInt64("default-timeout", v));
	CHECK(v == 0); // infinite by default (3b15175)
}

TEST_CASE("settings set and get uint64")
{
	SettingsInit();
	CHECK(SettingSetUInt64("default-timeout", 12345));
	uint64_t v = 0;
	CHECK(SettingGetUInt64("default-timeout", v));
	CHECK(v == 12345);
}

TEST_CASE("settings format bool")
{
	SettingsInit();
	std::string out;
	CHECK(SettingFormat("confirm", out));
	CHECK(out == "off");
	SettingSetBool("confirm", true);
	CHECK(SettingFormat("confirm", out));
	CHECK(out == "on");
}

TEST_CASE("settings format uint64")
{
	SettingsInit();
	std::string out;
	CHECK(SettingFormat("default-timeout", out));
	CHECK(out == "0");
}

TEST_CASE("settings unknown name returns false")
{
	SettingsInit();
	bool b;
	CHECK_FALSE(SettingGetBool("nonexistent", b));
	uint64_t u;
	CHECK_FALSE(SettingGetUInt64("nonexistent", u));
	std::string s;
	CHECK_FALSE(SettingFormat("nonexistent", s));
}

TEST_CASE("settings type mismatch returns false")
{
	SettingsInit();
	uint64_t u;
	CHECK_FALSE(SettingGetUInt64("confirm", u));
	bool b;
	CHECK_FALSE(SettingGetBool("default-timeout", b));
}

/* ════════════════════════════════════════════════════════
   Duration parser tests
   ════════════════════════════════════════════════════════ */

TEST_CASE("duration parse seconds")
{
	uint64_t c;
	CHECK(ParseDuration("5s", 8'000'000, c));
	CHECK(c == 40'000'000);
}

TEST_CASE("duration parse milliseconds")
{
	uint64_t c;
	CHECK(ParseDuration("500ms", 8'000'000, c));
	CHECK(c == 4'000'000);
}

TEST_CASE("duration parse M suffix")
{
	uint64_t c;
	CHECK(ParseDuration("5M", 8'000'000, c));
	CHECK(c == 5'000'000);
}

TEST_CASE("duration parse k suffix")
{
	uint64_t c;
	CHECK(ParseDuration("100k", 8'000'000, c));
	CHECK(c == 100'000);
}

TEST_CASE("duration parse raw number")
{
	uint64_t c;
	CHECK(ParseDuration("40000000", 8'000'000, c));
	CHECK(c == 40'000'000);
}

TEST_CASE("duration parse off")
{
	uint64_t c = 999;
	CHECK(ParseDuration("off", 8'000'000, c));
	CHECK(c == 0);
}

TEST_CASE("duration parse none")
{
	uint64_t c = 999;
	CHECK(ParseDuration("none", 8'000'000, c));
	CHECK(c == 0);
}

TEST_CASE("duration parse invalid")
{
	uint64_t c;
	CHECK_FALSE(ParseDuration("", 8'000'000, c));
	CHECK_FALSE(ParseDuration("abc", 8'000'000, c));
	CHECK_FALSE(ParseDuration("5x", 8'000'000, c));
}

TEST_CASE("duration format seconds")
{
	CHECK(FormatDuration(40'000'000, 8'000'000) == "5s");
}

TEST_CASE("duration format milliseconds")
{
	CHECK(FormatDuration(4'000'000, 8'000'000) == "500ms");
}

TEST_CASE("duration format M suffix")
{
	CHECK(FormatDuration(5'000'000, 7'833'600) == "5M");
}

TEST_CASE("duration format off")
{
	CHECK(FormatDuration(0, 8'000'000) == "off");
}

/* ════════════════════════════════════════════════════════
   Duration arguments (tokenized) — issue #3
   ════════════════════════════════════════════════════════ */

TEST_CASE("tokenize marks glued tokens")
{
	auto t = Tokenize("wait for 3s 500 ms");
	// wait, for, 3, s, 500, ms, End
	REQUIRE(t.size() == 7);
	CHECK_FALSE(t[0].glued);
	CHECK_FALSE(t[1].glued);
	CHECK(t[2].isNumber());
	CHECK_FALSE(t[2].glued);
	CHECK(t[3].isWord("s"));
	CHECK(t[3].glued);
	CHECK_FALSE(t[4].glued);
	CHECK_FALSE(t[5].glued);
}

TEST_CASE("tokenize quoted string then glued word")
{
	auto t = Tokenize("\"a\"b");
	REQUIRE(t.size() == 3);
	CHECK(t[1].glued);
}

TEST_CASE("tokenize x/10i still splits count and format")
{
	auto t = Tokenize("x/10i $400");
	REQUIRE(t.size() == 6);
	CHECK(t[2].isNumber());
	CHECK(t[2].numValue == 10);
	CHECK(t[3].isWord("i"));
}

TEST_CASE("duration arg rejoins number and unit")
{
	auto t = Tokenize("3s");
	uint64_t c = 0;
	CHECK(ParseDurationArg(t, 0, 1000, c) == 2);
	CHECK(c == 3000);

	t = Tokenize("500ms");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 2);
	CHECK(c == 500);

	t = Tokenize("5M");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 2);
	CHECK(c == 5'000'000);
}

TEST_CASE("duration arg raw numbers")
{
	uint64_t c = 0;
	auto t = Tokenize("40000000");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 1);
	CHECK(c == 40'000'000);

	t = Tokenize("0x100");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 1);
	CHECK(c == 0x100);

	t = Tokenize("$100");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 1);
	CHECK(c == 0x100);
}

TEST_CASE("duration arg off and absent")
{
	uint64_t c = 7;
	auto t = Tokenize("off");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 1);
	CHECK(c == 0);

	c = 7;
	t = Tokenize("");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 0);
	CHECK(c == 7);
}

TEST_CASE("duration arg number followed by separate word")
{
	// "3 s" is not "3s": the number stands alone, the word is left
	uint64_t c = 0;
	auto t = Tokenize("3 s");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 1);
	CHECK(c == 3);
}

TEST_CASE("duration arg rejects unknown unit")
{
	uint64_t c = 7;
	auto t = Tokenize("5x");
	CHECK(ParseDurationArg(t, 0, 1000, c) == 0);
	CHECK(c == 7);
}

TEST_CASE("duration describe")
{
	CHECK(DescribeDuration(0, 1000) == "off");
	CHECK(DescribeDuration(2500, 1000) == "2500 scaled cycles (~2.50s)");
}
