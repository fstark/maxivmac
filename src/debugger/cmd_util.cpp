/*
	cmd_util.cpp — Shared helpers for command handlers
*/

#include "debugger/cmd_util.h"
#include "debugger/symbols.h"

#include "core/machine.h"
#include "cpu/m68k.h"

#include <cstdlib>

bool PeekMem(uint32_t addr, int bytes, uint32_t &out)
{
	out = 0;
	for (int i = 0; i < bytes; ++i)
	{
		uint8_t b;
		if (!m68k_peekByte(addr + static_cast<uint32_t>(i), b)) return false;
		out = (out << 8) | b;
	}
	return true;
}

ExprContext LiveContext()
{
	ExprContext ctx{};
	m68k_getRegs(ctx.dregs, ctx.aregs);
	ctx.pc = m68k_getPC_public();
	ctx.sr = m68k_getSR_public();
	ctx.read = PeekMem;
	return ctx;
}

bool EvalArg(Debugger &dbg, const std::string &text, const char *what, uint32_t &out)
{
	std::string err;
	if (ExprEval(text, LiveContext(), out, err)) return true;
	dbg.error("%s '%s': %s", what, text.c_str(), err.c_str());
	return false;
}

bool ParseLocation(Debugger &dbg, const std::string &text, Location &out)
{
	out = {};
	if (SymbolsResolve(text, out.addr, out.trapWord, out.subtrapSelector)) return true;
	out = {};
	if (!EvalArg(dbg, text, "location", out.addr)) return false;
	if (out.addr != 0) return true;
	dbg.error("location '%s' is address 0", text.c_str());
	return false;
}

bool ExpectEnd(Debugger &dbg, const std::vector<Token> &args, size_t i)
{
	if (i >= args.size() || args[i].isEnd()) return true;
	dbg.error("unexpected '%s'", JoinTokens(args, i).c_str());
	return false;
}

bool ParseCount(Debugger &dbg, const std::vector<Token> &args, uint32_t &out)
{
	out = 1;
	if (args.empty() || args[0].isEnd()) return true;
	if (!args[0].isNumberUpTo(UINT32_MAX) || args[0].numValue == 0)
	{
		dbg.error("'%s' is not a count", args[0].text.c_str());
		return false;
	}
	out = args[0].numValue;
	return ExpectEnd(dbg, args, 1);
}

bool ParseId(Debugger &dbg, const std::vector<Token> &args, const char *usage, uint32_t &out)
{
	if (args.empty() || !args[0].isNumberUpTo(UINT32_MAX))
	{
		dbg.usage(usage);
		return false;
	}
	out = args[0].numValue;
	return ExpectEnd(dbg, args, 1);
}

bool ParseOnOff(Debugger &dbg, const std::vector<Token> &args, size_t i, bool &out)
{
	const bool present = i < args.size() && !args[i].isEnd();
	if (present && (args[i].isWord("on") || args[i].isWord("off")))
	{
		out = args[i].isWord("on");
		return ExpectEnd(dbg, args, i + 1);
	}
	dbg.error("expected on or off%s%s%s", present ? ", not '" : "",
			  present ? args[i].text.c_str() : "", present ? "'" : "");
	return false;
}

bool ParsePercent(Debugger &dbg, const std::vector<Token> &args, size_t i, float &out)
{
	if (i >= args.size() || args[i].isEnd()) return true;
	std::string text = JoinTokens(args, i);
	if (text.back() == '%') text.pop_back();
	char *end = nullptr;
	const float v = std::strtof(text.c_str(), &end);
	if (text.empty() || *end != '\0' || !(v > 0 && v <= 100))
	{
		dbg.error("'%s' is not a percentage", JoinTokens(args, i).c_str());
		return false;
	}
	out = v;
	return true;
}
