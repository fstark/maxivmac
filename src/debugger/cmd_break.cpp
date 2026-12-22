/*
	cmd_break.cpp — Breakpoint and watchpoint commands
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/settings.h"
#include "debugger/bp_text.h"
#include "debugger/bp_screen.h"

#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "cpu/trap_counter.h"
#include "cpu/trap_tracer.h"
#include "debugger/cmd_script.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

/* Parse a watchpoint value condition: "if val <op> <value>" */
static bool ParseValCond(DbgIO &io, const std::vector<Token> &args, int startIdx, bool &hasValCond,
						 uint8_t &valCondOp, uint32_t &valCondValue)
{
	hasValCond = false;
	valCondOp = 0;
	valCondValue = 0;

	/* Look for "if" "val" <op> <value> */
	int i = startIdx;
	auto end = static_cast<int>(args.size());
	while (i < end && !args[i].isEnd())
	{
		if (args[i].isWord("if"))
		{
			++i;
			if (i < end && args[i].isWord("val"))
			{
				++i;
				if (i < end && args[i].isOperator())
				{
					auto &op = args[i].text;
					if (op == "==")
						valCondOp = 0;
					else if (op == "!=")
						valCondOp = 1;
					else if (op == "<")
						valCondOp = 2;
					else if (op == ">")
						valCondOp = 3;
					else if (op == "<=")
						valCondOp = 4;
					else if (op == ">=")
						valCondOp = 5;
					else if (op == "&")
						valCondOp = 6;
					else
					{
						io.write("Unknown watchpoint operator '%s'\n", op.c_str());
						return false;
					}
					++i;
					if (i < end && args[i].isNumber())
					{
						valCondValue = args[i].numValue;
						hasValCond = true;
						return true;
					}
					io.write("Expected value after operator\n");
					return false;
				}
			}
			io.write("Expected 'val <op> <value>' after 'if'\n");
			return false;
		}
		++i;
	}
	return true;
}

void CmdBreak(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: break <location> [if <cond>]\n");
		dbg.io().write("       break #<insn>   Break at instruction number\n");
		dbg.io().write("       break text \"pattern\"  Break on text match\n");
		dbg.io().write("       break off       Break on power-off\n");
		return;
	}

	/* break text "pattern" — text breakpoint */
	if (args[0].isWord("text"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: break text \"pattern\"\n");
			return;
		}
		if (!RequireTextCapture(dbg)) return;
		Debugger::Breakpoint bp;
		bp.enabled = true;
		bp.kind = Debugger::Breakpoint::Kind::Text;
		bp.textPattern = args[1].text;
		uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: text \"%s\"\n", id,
					   dbg.breakpoints().back().textPattern.c_str());
		return;
	}

	/* break off — power-off breakpoint */
	if (args[0].isWord("off"))
	{
		Debugger::Breakpoint bp;
		bp.enabled = true;
		bp.kind = Debugger::Breakpoint::Kind::PowerOff;
		uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: power-off\n", id);
		return;
	}

	/* break screen "ref.png" [threshold%] — screen breakpoint */
	if (args[0].isWord("screen"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: break screen \"ref.png\" [threshold%%]\n");
			return;
		}
		Debugger::Breakpoint bp;
		bp.enabled = true;
		bp.kind = Debugger::Breakpoint::Kind::Screen;
		if (!bp.screenMatcher.loadReference(args[1].text))
		{
			dbg.io().write("Error: cannot load reference PNG '%s'\n", args[1].text.c_str());
			return;
		}
		if (args.size() >= 3 && args[2].isNumber())
			bp.screenMatcher.threshold = static_cast<float>(args[2].numValue);
		uint32_t id = dbg.addBreakpoint(std::move(bp));
		dbg.io().write("Breakpoint %u: screen \"%s\" (threshold %.1f%%)\n", id,
					   args[1].text.c_str(), dbg.breakpoints().back().screenMatcher.threshold);
		return;
	}

	/* break #N or break #-N — instruction-count breakpoint */
	if (args[0].isOperator("#") && args.size() >= 2)
	{
		bool negative = false;
		size_t numIdx = 1;

		if (args[1].isOperator("-") && args.size() >= 3 && args[2].isNumber())
		{
			negative = true;
			numIdx = 2;
		}
		else if (!args[1].isNumber())
		{
			dbg.io().write("Usage: break #<N> or break #-<N>\n");
			return;
		}

		uint32_t n = args[numIdx].numValue;
		if (negative)
		{
			if (n > g_instructionCount)
			{
				dbg.io().write("Error: offset %u exceeds current insn count %" PRIu64 "\n", n,
							   g_instructionCount);
				return;
			}
			n = static_cast<uint32_t>(g_instructionCount - n);
			dbg.io().write("(resolved to instruction #%u)\n", n);
		}
		uint32_t id = dbg.setInsnBreak(n);
		dbg.io().write("Breakpoint %u at instruction #%u\n", id, n);
		return;
	}

	/* break cycle <N> or break cycle +<N> — cycle-count breakpoint */
	if (args[0].isWord("cycle") && args.size() >= 2)
	{
		ScaledCycleCount target = 0;
		if (args[1].isOperator("+") && args.size() >= 3 && args[2].isNumber())
		{
			target = g_ict.getCurrent() + args[2].numValue;
		}
		else if (args[1].isNumber())
		{
			target = args[1].numValue;
		}
		else
		{
			dbg.io().write("Usage: break cycle <N> or break cycle +<N>\n");
			return;
		}
		uint32_t id = dbg.setCycleBreak(target);
		dbg.io().write("Breakpoint %u at cycle %" PRIu64 "\n", id, target);
		return;
	}

	uint32_t addr = 0;
	uint16_t trapWord = 0;
	uint16_t subtrapSelector = 0;

	if (args[0].isNumber())
	{
		addr = args[0].numValue;
	}
	else if (args[0].isWord())
	{
		if (!SymbolsResolve(args[0].text, addr, trapWord, subtrapSelector))
		{
			dbg.io().write("Cannot resolve '%s'\n", args[0].text.c_str());
			return;
		}
	}
	else
	{
		dbg.io().write("Expected address or symbol name\n");
		return;
	}

	/* Parse optional condition */
	std::string condition;
	for (size_t i = 1; i < args.size(); ++i)
	{
		if (args[i].isWord("if"))
		{
			/* Capture everything after "if" as the condition */
			for (size_t j = i + 1; j < args.size(); ++j)
			{
				if (args[j].isEnd()) break;
				if (!condition.empty()) condition += ' ';
				condition += args[j].text;
			}
			break;
		}
	}

	uint32_t id = dbg.addBreakpoint(addr, trapWord, subtrapSelector, condition);

	if (subtrapSelector != 0)
	{
		dbg.io().write("Breakpoint %u on subtrap %s ($%04X sel $%02X)\n", id,
					   SymbolsSubtrapName(trapWord, subtrapSelector), trapWord, subtrapSelector);
	}
	else if (trapWord)
	{
		dbg.io().write("Breakpoint %u on trap %s ($%04X)\n", id, SymbolsTrapName(trapWord),
					   trapWord);
	}
	else
	{
		auto sym = SymbolsAtAddress(addr);
		if (!sym.empty())
			dbg.io().write("Breakpoint %u at $%08X (%.*s)\n", id, addr,
						   static_cast<int>(sym.size()), sym.data());
		else
			dbg.io().write("Breakpoint %u at $%08X\n", id, addr);
	}

	if (!condition.empty()) dbg.io().write("  condition: %s\n", condition.c_str());
}

static void DoWatch(Debugger &dbg, const std::vector<Token> &args, char mode)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: %cwatch <addr> [len] [if val <op> <value>]\n",
					   mode == 'R' ? 'r' : (mode == 'A' ? 'a' : ' '));
		return;
	}

	uint32_t addr = 0;
	uint32_t len = 1;
	int nextArg = 1;

	if (args[0].isNumber())
	{
		addr = args[0].numValue;
	}
	else if (args[0].isWord())
	{
		uint16_t tw;
		if (!SymbolsResolve(args[0].text, addr, tw))
		{
			dbg.io().write("Cannot resolve '%s'\n", args[0].text.c_str());
			return;
		}
		/* Auto-detect size from global */
		uint16_t sz = SymbolsSizeAt(addr);
		if (sz > 0) len = sz;
	}

	/* Optional explicit length */
	if (nextArg < static_cast<int>(args.size()) && args[nextArg].isNumber())
	{
		len = args[nextArg].numValue;
		++nextArg;
	}

	bool hasValCond;
	uint8_t valCondOp;
	uint32_t valCondValue;
	if (!ParseValCond(dbg.io(), args, nextArg, hasValCond, valCondOp, valCondValue)) return;

	uint32_t id = dbg.addWatchpoint(addr, len, mode, hasValCond, valCondOp, valCondValue);

	const char *modeStr = (mode == 'W') ? "write" : (mode == 'R') ? "read" : "access";
	auto sym = SymbolsAtAddress(addr);
	if (!sym.empty())
		dbg.io().write("Watchpoint %u: %s $%08X-%08X (%.*s)\n", id, modeStr, addr, addr + len,
					   static_cast<int>(sym.size()), sym.data());
	else
		dbg.io().write("Watchpoint %u: %s $%08X-%08X\n", id, modeStr, addr, addr + len);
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
			char buf[64];
			if (!dbg.io().readLine(buf, sizeof(buf))) return;
			if (buf[0] != 'y' && buf[0] != 'Y')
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

	if (args[0].isNumber())
	{
		if (dbg.deleteById(args[0].numValue))
			dbg.io().write("Deleted %u\n", args[0].numValue);
		else
			dbg.io().write("No breakpoint/watchpoint with id %u\n", args[0].numValue);
	}
}

void CmdDisable(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		dbg.io().write("Usage: disable <id>\n");
		return;
	}
	if (dbg.enableById(args[0].numValue, false))
		dbg.io().write("Disabled %u\n", args[0].numValue);
	else
		dbg.io().write("No breakpoint/watchpoint with id %u\n", args[0].numValue);
}

void CmdEnable(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		dbg.io().write("Usage: enable <id>\n");
		return;
	}
	if (dbg.enableById(args[0].numValue, true))
		dbg.io().write("Enabled %u\n", args[0].numValue);
	else
		dbg.io().write("No breakpoint/watchpoint with id %u\n", args[0].numValue);
}

void CmdCommands(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || !args[0].isNumber())
	{
		dbg.io().write("Usage: commands <id>\n");
		return;
	}

	uint32_t id = args[0].numValue;

	/* Find the breakpoint */
	bool found = false;
	for (auto &bp : const_cast<std::vector<Debugger::Breakpoint> &>(dbg.breakpoints()))
	{
		if (bp.id == id)
		{
			bp.commands.clear();
			auto isEnd = [](const std::string &s)
			{
				size_t b = s.find_first_not_of(" \t\r");
				size_t e = s.find_last_not_of(" \t\r");
				return b != std::string::npos && s.compare(b, e - b + 1, "end") == 0;
			};

			if (dbg.inScript())
			{
				// In a script, the command list is the script's next lines (#5)
				std::string line;
				bool ended = false;
				while (dbg.readScriptLine(line))
				{
					if (isEnd(line))
					{
						ended = true;
						break;
					}
					bp.commands.push_back(line);
				}
				if (!ended) dbg.io().write("Warning: 'commands %u' has no 'end'\n", id);
				dbg.io().write("Breakpoint %u: %zu command(s)\n", id, bp.commands.size());
			}
			else
			{
				dbg.io().write("Enter commands for breakpoint %u, one per line.\n", id);
				dbg.io().write("Type 'end' to finish.\n");

				char buf[1024];
				while (dbg.io().readLine(buf, sizeof(buf)))
				{
					size_t len = std::strlen(buf);
					if (len > 0 && buf[len - 1] == '\n') buf[len - 1] = '\0';
					if (isEnd(buf)) break;
					bp.commands.push_back(buf);
				}
			}
			found = true;
			break;
		}
	}

	if (!found) dbg.io().write("No breakpoint with id %u\n", id);
}

void CmdIgnore(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || !args[0].isNumber() || !args[1].isNumber())
	{
		dbg.io().write("Usage: ignore <breakpoint-id> <count>\n");
		return;
	}

	uint32_t id = args[0].numValue;
	uint32_t count = args[1].numValue;

	for (auto &bp : dbg.breakpoints())
	{
		if (bp.id == id)
		{
			bp.ignoreCount = count;
			dbg.io().write("Will ignore next %u crossings of breakpoint %u.\n", count, id);
			return;
		}
	}
	dbg.io().write("No breakpoint %u.\n", id);
}

void CmdTbreak(Debugger &dbg, const std::vector<Token> &args)
{
	// Create a regular breakpoint, then mark it temporary
	CmdBreak(dbg, args);
	// The breakpoint just created is the last one in the vector
	auto &bps = dbg.breakpoints();
	if (!bps.empty()) bps.back().temporary = true;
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
	if (args[0].isWord("on"))
		ScriptShowTextSet(true);
	else if (args[0].isWord("off"))
		ScriptShowTextSet(false);
	else
	{
		dbg.io().write("Usage: showtext [on|off]\n");
		return;
	}
	dbg.io().write("showtext %s\n", ScriptShowTextGet() ? "on" : "off");
	if (ScriptShowTextGet() && g_trapDefs.size() == 0)
		dbg.io().write("Warning: no trap definitions loaded, no text will be captured "
					   "(data directory not found; use --datadir=DIR)\n");
}

void CmdScreenshot(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: screenshot <filename>\n");
		return;
	}
	std::string name = args[0].text;
	if (name.find('.') == std::string::npos) name += ".png";
	// Relative names go next to the running script (#8)
	std::string path = dbg.scriptRelative(name).string();
	if (SaveScreenshot(path))
		dbg.io().write("Screenshot saved: %s\n", path.c_str());
	else
		dbg.io().write("Error: failed to save screenshot to '%s'\n", path.c_str());
}
