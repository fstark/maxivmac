/*
	cmd_break.cpp — Breakpoint and watchpoint commands
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"
#include "debugger/duration.h"
#include "debugger/symbols.h"
#include "debugger/settings.h"
#include "debugger/bp_text.h"
#include "debugger/bp_screen.h"

#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "cpu/trap_counter.h"
#include "cpu/trap_tracer.h"
#include "debugger/cmd_script.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <string_view>

/* Parse a watchpoint value condition at args[i]: "if val <op> <value>".  None is
   fine; anything else is an error. */
static bool ParseValCond(Debugger &dbg, const std::vector<Token> &args, size_t i,
						 Debugger::Watchpoint &wp)
{
	if (i >= args.size() || args[i].isEnd()) return true;
	if (!args[i].isWord("if")) return ExpectEnd(dbg, args, i);

	static constexpr std::string_view kOps[] = {"==", "!=", "<", ">", "<=", ">=", "&"};
	if (i + 3 < args.size() && args[i + 1].isWord("val") && args[i + 2].isOperator())
	{
		for (size_t op = 0; op < std::size(kOps); ++op)
		{
			if (args[i + 2].text != kOps[op]) continue;
			if (!EvalArg(dbg, JoinTokens(args, i + 3), "value", wp.valCondValue)) return false;
			if (wp.length != 1 && wp.length != 2 && wp.length != 4)
			{
				dbg.error("a value condition needs a length of 1, 2 or 4, not %u", wp.length);
				return false;
			}
			if (wp.length < 4 && wp.valCondValue >> (8 * wp.length) != 0)
			{
				dbg.error("the value $%X doesn't fit in %u byte(s)", wp.valCondValue, wp.length);
				return false;
			}
			wp.valCondOp = static_cast<uint8_t>(op);
			wp.hasValCond = true;
			return true;
		}
	}
	dbg.error("expected 'if val <op> <value>', with == != < > <= >= or &");
	return false;
}

/* break screen/text/off: false if args isn't one of these */
static bool BreakOnEvent(Debugger &dbg, const std::vector<Token> &args)
{
	Debugger::Breakpoint bp;
	bp.enabled = true;

	if (args[0].isWord("text"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.usage("break text \"pattern\"");
			return true;
		}
		if (!ExpectEnd(dbg, args, 2) || !RequireTextCapture(dbg)) return true;
		bp.kind = Debugger::Breakpoint::Kind::Text;
		bp.textPattern = args[1].text;
		const uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: text \"%s\"\n", id, args[1].text.c_str());
		return true;
	}

	if (args[0].isWord("off"))
	{
		if (!ExpectEnd(dbg, args, 1)) return true;
		bp.kind = Debugger::Breakpoint::Kind::PowerOff;
		const uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: power-off\n", id);
		return true;
	}

	if (args[0].isWord("screen"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.usage("break screen \"ref.png\" [threshold%]");
			return true;
		}
		bp.kind = Debugger::Breakpoint::Kind::Screen;
		if (!LoadReferenceImage(dbg, args[1].text, bp.screenMatcher) ||
			!ParsePercent(dbg, args, 2, bp.screenMatcher.threshold))
			return true;
		const float threshold = bp.screenMatcher.threshold;
		const uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: screen \"%s\" (threshold %.1f%%)\n", id,
					   args[1].text.c_str(), threshold);
		return true;
	}
	return false;
}

/* break #<insn> and break cycle <N> */
static bool BreakOnCount(Debugger &dbg, const std::vector<Token> &args)
{
	if (args[0].isOperator("#"))
	{
		const bool negative = args.size() >= 2 && args[1].isOperator("-");
		const size_t i = negative ? 2 : 1;
		if (i >= args.size() || !args[i].isNumber())
		{
			dbg.usage("break #<N> or break #-<N>");
			return true;
		}
		if (!ExpectEnd(dbg, args, i + 1)) return true;

		uint64_t n = args[i].numValue;
		if (negative)
		{
			if (n > g_instructionCount)
			{
				dbg.error("only %" PRIu64 " instructions have run", g_instructionCount);
				return true;
			}
			n = g_instructionCount - n;
		}
		const uint32_t id = dbg.setInsnBreak(n);
		dbg.io().write("Breakpoint %u at instruction #%" PRIu64 "\n", id, n);
		return true;
	}

	if (args[0].isWord("cycle"))
	{
		const bool relative = args.size() >= 2 && args[1].isOperator("+");
		const size_t i = relative ? 2 : 1;
		if (i >= args.size() || !args[i].isNumberUpTo(kMaxDuration))
		{
			dbg.usage("break cycle <N> or break cycle +<N>");
			return true;
		}
		if (!ExpectEnd(dbg, args, i + 1)) return true;
		const ScaledCycleCount target = (relative ? g_ict.getCurrent() : 0) + args[i].numValue;
		const uint32_t id = dbg.setCycleBreak(target);
		dbg.io().write("Breakpoint %u at cycle %" PRIu64 "\n", id, target);
		return true;
	}
	return false;
}

void CmdBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.usage("break <location> [if <cond>]\n"
				  "       break #<insn>   Break at instruction number\n"
				  "       break cycle <N> Break at cycle number\n"
				  "       break text \"pattern\"  Break on text match\n"
				  "       break screen \"ref.png\" [threshold%]  Break on screen match\n"
				  "       break off       Break on power-off");
		return;
	}
	if (BreakOnEvent(dbg, args) || BreakOnCount(dbg, args)) return;

	size_t ifIdx = 0;
	while (!args[ifIdx].isEnd() && !(ifIdx > 0 && args[ifIdx].isWord("if")))
		++ifIdx;

	Location loc;
	if (!ParseLocation(dbg, JoinTokens(args, 0, ifIdx), loc)) return;

	std::string condition;
	if (!args[ifIdx].isEnd())
	{
		condition = JoinTokens(args, ifIdx + 1);
		std::string err;
		if (!ExprValidate(condition, err))
		{
			dbg.error("condition: %s", err.c_str());
			return;
		}
	}

	const uint32_t id = dbg.addBreakpoint(loc.addr, loc.trapWord, loc.subtrapSelector, condition);

	if (loc.subtrapSelector >= 0)
	{
		dbg.io().write("Breakpoint %u on subtrap %s ($%04X sel $%02X)\n", id,
					   SymbolsSubtrapName(loc.trapWord, loc.subtrapSelector), loc.trapWord,
					   loc.subtrapSelector);
	}
	else if (loc.trapWord)
	{
		dbg.io().write("Breakpoint %u on trap %s ($%04X)\n", id, SymbolsTrapName(loc.trapWord),
					   loc.trapWord);
	}
	else
	{
		auto sym = SymbolsAtAddress(loc.addr);
		if (!sym.empty())
			dbg.io().write("Breakpoint %u at $%08X (%.*s)\n", id, loc.addr,
						   static_cast<int>(sym.size()), sym.data());
		else
			dbg.io().write("Breakpoint %u at $%08X\n", id, loc.addr);
	}

	if (!condition.empty()) dbg.io().write("  condition: %s\n", condition.c_str());
}

static void DoWatch(Debugger &dbg, const std::vector<Token> &args, char mode)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.usage(mode == 'R'	? "rwatch <addr> [len] [if val <op> <value>]"
				  : mode == 'A' ? "awatch <addr> [len] [if val <op> <value>]"
								: "watch <addr> [len] [if val <op> <value>]");
		return;
	}

	Debugger::Watchpoint wp;
	wp.mode = mode;
	wp.length = 1;
	size_t i = 0;
	if (!EvalArg(dbg, TakeGlued(args, i), "address", wp.address)) return;

	/* A global has its own size */
	const uint16_t size = SymbolsSizeAt(wp.address);
	if (args[0].isWord() && i == 1 && size > 0) wp.length = size;

	if (i < args.size() && !args[i].isEnd() && !args[i].isWord("if"))
	{
		static constexpr uint32_t kMaxLength = 0x10000;
		if (!EvalArg(dbg, TakeGlued(args, i), "length", wp.length)) return;
		if (wp.length == 0 || wp.length > kMaxLength)
		{
			dbg.error("the length must be 1 to %u", kMaxLength);
			return;
		}
	}
	if (!ParseValCond(dbg, args, i, wp)) return;

	const uint32_t addr = wp.address;
	const uint32_t last = addr + wp.length - 1;
	const uint32_t id = dbg.addWatchpoint(std::move(wp));

	const char *modeStr = (mode == 'W') ? "write" : (mode == 'R') ? "read" : "access";
	auto sym = SymbolsAtAddress(addr);
	if (!sym.empty())
		dbg.io().write("Watchpoint %u: %s $%08X-%08X (%.*s)\n", id, modeStr, addr, last,
					   static_cast<int>(sym.size()), sym.data());
	else
		dbg.io().write("Watchpoint %u: %s $%08X-%08X\n", id, modeStr, addr, last);
}

void CmdWatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'W');
}

void CmdRwatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'R');
}

void CmdAwatch(Debugger &dbg, const std::vector<Token> &args)
{
	DoWatch(dbg, args, 'A');
}

void CmdDelete(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		/* Delete all — check if confirmation is required */
		bool confirm = false;
		SettingGetBool("confirm", confirm);
		if (confirm)
		{
			dbg.io().write("Delete all breakpoints and watchpoints? (y/n) ");
			dbg.io().flush();
			dbg.io().endResponse();
			std::string answer;
			if (!dbg.io().readLine(answer)) return;
			if (!answer.starts_with('y') && !answer.starts_with('Y'))
			{
				dbg.io().write("Not confirmed.\n");
				return;
			}
		}

		int count = 0;
		while (!dbg.breakpoints().empty())
		{
			dbg.deleteById(dbg.breakpoints().front().id);
			++count;
		}
		while (!dbg.watchpoints().empty())
		{
			dbg.deleteById(dbg.watchpoints().front().id);
			++count;
		}
		dbg.io().write("Deleted %d breakpoints/watchpoints\n", count);
		return;
	}

	uint32_t id;
	if (!ParseId(dbg, args, "delete [<id>]", id)) return;
	if (dbg.deleteById(id))
		dbg.io().write("Deleted %u\n", id);
	else
		dbg.error("no breakpoint or watchpoint %u", id);
}

static void SetEnabled(Debugger &dbg, const std::vector<Token> &args, bool enable)
{
	uint32_t id;
	if (!ParseId(dbg, args, enable ? "enable <id>" : "disable <id>", id)) return;
	if (dbg.enableById(id, enable))
		dbg.io().write("%s %u\n", enable ? "Enabled" : "Disabled", id);
	else
		dbg.error("no breakpoint or watchpoint %u", id);
}

void CmdDisable(Debugger &dbg, const std::vector<Token> &args)
{
	SetEnabled(dbg, args, false);
}

void CmdEnable(Debugger &dbg, const std::vector<Token> &args)
{
	SetEnabled(dbg, args, true);
}

/* Read command lines up to "end": the script's next lines, or typed ones */
static bool ReadCommandList(Debugger &dbg, std::vector<std::string> &out)
{
	auto isEnd = [](const std::string &s)
	{
		const size_t b = s.find_first_not_of(" \t\r");
		const size_t e = s.find_last_not_of(" \t\r");
		return b != std::string::npos && s.compare(b, e - b + 1, "end") == 0;
	};

	std::string line;
	if (dbg.inScript())
	{
		while (dbg.readScriptLine(line))
		{
			if (isEnd(line)) return true;
			out.push_back(line);
		}
		return false;
	}

	dbg.io().write("One command per line; 'end' to finish.\n");
	for (;;)
	{
		dbg.io().write("> ");
		dbg.io().endResponse();
		dbg.io().flush();
		if (!dbg.io().readLine(line)) return false;
		if (isEnd(line)) return true;
		out.push_back(line);
	}
}

void CmdCommands(Debugger &dbg, const std::vector<Token> &args)
{
	/* Without a number: the latest one */
	uint32_t id = 0;
	if (args.empty() || args[0].isEnd())
	{
		if (!dbg.breakpoints().empty()) id = dbg.breakpoints().back().id;
		if (!dbg.watchpoints().empty()) id = std::max(id, dbg.watchpoints().back().id);
	}
	else if (!ParseId(dbg, args, "commands [<id>]", id))
		return;

	std::vector<std::string> *target = nullptr;
	for (auto &bp : dbg.breakpoints())
		if (bp.id == id) target = &bp.commands;
	for (auto &wp : dbg.watchpoints())
		if (wp.id == id) target = &wp.commands;
	if (!target)
	{
		dbg.error("no breakpoint or watchpoint %u", id);
		return;
	}

	std::vector<std::string> cmds;
	if (!ReadCommandList(dbg, cmds))
	{
		dbg.error("'commands %u' has no 'end'", id);
		return;
	}
	*target = std::move(cmds);
	dbg.io().write("Breakpoint %u: %zu command(s)\n", id, target->size());
}

void CmdIgnore(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || !args[0].isNumberUpTo(UINT32_MAX) || !args[1].isNumberUpTo(UINT32_MAX))
	{
		dbg.usage("ignore <id> <count>");
		return;
	}
	if (!ExpectEnd(dbg, args, 2)) return;

	const uint32_t id = args[0].numValue;
	uint32_t *target = nullptr;
	for (auto &bp : dbg.breakpoints())
		if (bp.id == id) target = &bp.ignoreCount;
	for (auto &wp : dbg.watchpoints())
		if (wp.id == id) target = &wp.ignoreCount;
	if (!target)
	{
		dbg.error("no breakpoint or watchpoint %u", id);
		return;
	}
	*target = args[1].numValue;
	dbg.io().write("Will ignore the next %u hits of %u.\n", *target, id);
}

void CmdTbreak(Debugger &dbg, const std::vector<Token> &args)
{
	/* Create a regular breakpoint, then mark it temporary.  Count breakpoints
	   already are, and aren't in the list. */
	const size_t before = dbg.breakpoints().size();
	CmdBreak(dbg, args);
	if (dbg.breakpoints().size() > before) dbg.breakpoints().back().temporary = true;
}

void CmdShowtext(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		// Toggle
		bool now = !ScriptShowTextGet();
		ScriptShowTextSet(now);
		dbg.io().write("showtext %s\n", now ? "on" : "off");
		return;
	}
	bool on;
	if (!ParseOnOff(dbg, args, 0, on)) return;
	ScriptShowTextSet(on);
	dbg.io().write("showtext %s\n", on ? "on" : "off");
	if (ScriptShowTextGet() && g_trapDefs.size() == 0)
		dbg.io().write("Warning: no trap definitions loaded, no text will be captured "
					   "(data directory not found; use --datadir=DIR)\n");
}

void CmdScreenshot(Debugger &dbg, const std::vector<Token> &args)
{
	std::string name = JoinTokens(args, 0);
	if (name.empty())
	{
		dbg.usage("guest screenshot <filename>");
		return;
	}
	if (name.find('.') == std::string::npos) name += ".png";
	// Relative names go next to the running script (#8)
	const std::string path = dbg.scriptRelative(name).string();
	if (SaveScreenshot(path))
		dbg.io().write("Screenshot saved: %s\n", path.c_str());
	else
		dbg.error("cannot save the screenshot to '%s'", path.c_str());
}
