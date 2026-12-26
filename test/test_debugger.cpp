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

static bool TestRead(uint32_t addr, int bytes, uint32_t &out)
{
	if (addr + bytes > sizeof(s_testMem)) return false;
	out = 0;
	for (int i = 0; i < bytes; ++i)
		out = (out << 8) | s_testMem[addr + i];
	return true;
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
	ctx.read = TestRead;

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
	CHECK(ParseNumber("$FFFFFFFFFFFFFFFF", val));
	CHECK(val == UINT64_MAX);
}

TEST_CASE("a number that doesn't fit is refused, not cut")
{
	uint64_t val = 7;
	CHECK_FALSE(ParseNumber("18446744073709551616", val));
	CHECK_FALSE(ParseNumber("$10000000000000000", val));
	CHECK(val == 7);
	uint32_t val32 = 7;
	CHECK(ParseNumber("0xFFFFFFFF", val32));
	CHECK(val32 == UINT32_MAX);
	CHECK_FALSE(ParseNumber("0x100000004", val32));

	CHECK_FALSE(Tokenize("18446744073709551616")[0].isNumber());
	CHECK_FALSE(ParseFmtSpec("99999999999x").valid);

	ExprContext ctx{};
	std::string err;
	for (const char *text : {"0x100000004", "$100000004", "4294967300", "d0 + 4294967300"})
	{
		CHECK_FALSE(ExprEval(text, ctx, val32, err));
		CHECK(err.find("doesn't fit in 32 bits") != std::string::npos);
	}
	CHECK(ExprEval("$FFFFFFFF", ctx, val32, err));
	CHECK(val32 == UINT32_MAX);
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

/* ── Examine format, as CmdExamine takes it from the line ──────── */

static FmtSpec ExamineFormat(std::string_view input, std::string &rest)
{
	auto args = Tokenize(input);
	size_t i = 1; // past the '/'
	std::string fmt = JoinTokens(args, 0, 1) == "/" ? TakeGlued(args, i) : "";
	rest = JoinTokens(args, i);
	return ParseFmtSpec(fmt);
}

TEST_CASE("examine format stops at the space before the address")
{
	std::string rest;
	auto f = ExamineFormat("/2wx $082C", rest);
	CHECK(f.valid);
	CHECK(f.count == 2);
	CHECK(f.size == 'w');
	CHECK(f.format == 'x');
	CHECK(rest == "$082C");

	f = ExamineFormat("/10i pc", rest);
	CHECK(f.count == 10);
	CHECK(f.format == 'i');
	CHECK(rest == "pc");

	f = ExamineFormat("/x (a0 + 4)", rest);
	CHECK(f.format == 'x');
	CHECK(rest == "(a0 + 4)");
}

TEST_CASE("examine format rejects unknown letters")
{
	CHECK_FALSE(ParseFmtSpec("4z").valid);
	CHECK_FALSE(ParseFmtSpec("xb").valid); // size comes first
	CHECK(ParseFmtSpec("").valid);
}

/* ── Raw text of an expression ─────────────────────── */

TEST_CASE("join tokens keeps the spacing")
{
	CHECK(JoinTokens(Tokenize("(a0).w  ==  $10"), 0) == "(a0).w == $10");
	CHECK(JoinTokens(Tokenize("*(a0 + 4).l = 1"), 1, 7) == "(a0 + 4).l");
}

TEST_CASE("tokenize keeps characters it doesn't know")
{
	auto t = Tokenize("Macintosh:App ??");
	REQUIRE(t.size() == 6);
	CHECK(t[1].isOperator(":"));
	CHECK(t[3].isOperator("?"));
	CHECK(t[4].glued);
	CHECK_FALSE(t[0].quoted);
	CHECK(Tokenize("\"a\"")[0].quoted);
}

/* ── Conditions are checked when they are set ──────── */

TEST_CASE("condition validation")
{
	EnsureSymbolsInit();
	std::string err;
	CHECK(ExprValidate("d0 == 0 && (a0 + 22).w == $8300", err));
	CHECK(ExprValidate("(a0).w & 1", err));
	CHECK_FALSE(ExprValidate("d0 == 0 && nosuch == 1", err)); // after a false comparison
	CHECK(err.find("nosuch") != std::string::npos);
	CHECK_FALSE(ExprValidate("d0", err));
	CHECK_FALSE(ExprValidate("d0 = 1", err));
	CHECK_FALSE(ExprValidate("d0 == 1 garbage", err));
	CHECK_FALSE(ExprValidate("(a0).x == 1", err));
	CHECK_FALSE(ExprValidate("", err));
}

TEST_CASE("condition from a command line, with a size suffix")
{
	auto ctx = MakeTestCtx();
	std::string err;
	CHECK(ExprCheck(JoinTokens(Tokenize("(a0).w == $DEAD"), 0), ctx, err));
	CHECK(err.empty());
}

TEST_CASE("reading where there is no memory is an error, not 0")
{
	auto ctx = MakeTestCtx();
	uint32_t val = 0;
	std::string err;
	CHECK_FALSE(ExprEval("($50F00000)", ctx, val, err));
	CHECK(err.find("$50F00000") != std::string::npos);
}

/* ── find patterns ─────────────────────────────────── */

static std::vector<int> FindPattern(std::string_view line, std::string *err = nullptr)
{
	std::string e;
	auto p = ParseFindPattern(Tokenize(line), 0, e);
	if (err) *err = e;
	return p;
}

TEST_CASE("find patterns: the documented examples")
{
	CHECK(FindPattern("4E56 0000") == std::vector<int>{0x4E, 0x56, 0, 0});
	CHECK(FindPattern("A9A0") == std::vector<int>{0xA9, 0xA0});
	CHECK(FindPattern("\"Fi\"") == std::vector<int>{'F', 'i'});
	CHECK(FindPattern("48E7 ?? ?? 2F00") == std::vector<int>{0x48, 0xE7, -1, -1, 0x2F, 0});
	CHECK(FindPattern("$41") == std::vector<int>{0x41});
	CHECK(FindPattern("0x4142") == std::vector<int>{0x41, 0x42});
	CHECK(FindPattern("\"\xC3\xA9\"") == std::vector<int>{0x8E}); // é
}

TEST_CASE("find patterns: errors")
{
	std::string err;
	CHECK(FindPattern("4E5", &err).empty());
	CHECK(FindPattern("Finder", &err).empty()); // not quoted
	CHECK(err.find("Finder") != std::string::npos);
	CHECK(FindPattern("", &err).empty());
	CHECK_FALSE(err.empty());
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
	CHECK_FALSE(SettingSetString("confirm", "on"));
	CHECK(SettingSetString("disk-cost", "5ms,250"));
	CHECK(SettingFormat("disk-cost", s));
	CHECK(s == "5ms,250");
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

TEST_CASE("duration too long is refused, not wrapped")
{
	uint64_t c = 7;
	const uint64_t hz = 501'000'000;
	for (const char *text : {"40000000000s", "99999999999999999999", "18446744073709551615",
							 "9223372036855M", "-5s", " 5s", "+5s"})
		CHECK_FALSE(ParseDuration(text, hz, c));
	for (const char *text : {"40000000000s", "99999999999999999999s", "$FFFFFFFFFFFFFFFF"})
		CHECK(ParseDurationArg(Tokenize(text), 0, hz, c) == 0);
	CHECK(c == 7);

	// Milliseconds go as far as seconds
	uint64_t s = 0;
	REQUIRE(ParseDuration("10000000000s", hz, s));
	CHECK(ParseDuration("10000000000000ms", hz, c));
	CHECK(c == s);
	CHECK(ParseDuration("1500ms", hz, c));
	CHECK(c == 751'500'000);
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
