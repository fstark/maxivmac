/*
	cmd_trace.cpp — Trace control commands
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"
#include "debugger/symbols.h"

/* trace traps [+|-]<name>...: all names must be known before anything changes */
static void TraceTrapNames(Debugger &dbg, const std::vector<Token> &args)
{
	struct Change
	{
		bool adding;
		std::string name;
		uint16_t trapWord;
		int selector; // -1: the whole trap
	};
	std::vector<Change> changes;
	bool incremental = false; /* any +/- prefix: add to or remove from the filter */

	for (size_t i = 1; i < args.size() && !args[i].isEnd(); ++i)
	{
		Change c{true, {}, 0, -1};
		if (args[i].isOperator("+") || args[i].isOperator("-"))
		{
			incremental = true;
			c.adding = args[i].isOperator("+");
			++i;
		}
		c.name = args[i].text;
		uint32_t addr;
		if (args[i].isEnd() || !SymbolsResolve(c.name, addr, c.trapWord, c.selector) ||
			c.trapWord == 0)
		{
			dbg.error("unknown trap '%s'", c.name.c_str());
			return;
		}
		changes.push_back(std::move(c));
	}

	if (!incremental) dbg.removeAllTraps();
	for (auto &c : changes)
	{
		const char sign = c.adding ? '+' : '-';
		if (c.selector >= 0)
		{
			c.adding ? dbg.addSubtrap(c.trapWord, static_cast<uint16_t>(c.selector))
					 : dbg.removeSubtrap(c.trapWord, static_cast<uint16_t>(c.selector));
			dbg.io().write("  %c filter: %s ($%04X sel $%02X)\n", sign, c.name.c_str(), c.trapWord,
						   c.selector);
		}
		else
		{
			c.adding ? dbg.addTrap(c.trapWord) : dbg.removeTrap(c.trapWord);
			dbg.io().write("  %c filter: %s ($%04X)\n", sign, c.name.c_str(), c.trapWord);
		}
	}
	dbg.setTraceTraps(true);
	dbg.io().write("Trap tracing enabled (filtered)\n");
}

void CmdTrace(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.size() < 2 || args[0].isEnd() || args[1].isEnd())
	{
		dbg.usage("trace <traps|insn|io> <on|off|names...>");
		return;
	}

	auto &target = args[0].text;
	const bool isTraps = target == "traps";
	if (!isTraps && target != "insn" && target != "io")
	{
		dbg.error("unknown trace target '%s'. Use: traps, insn, io", target.c_str());
		return;
	}
	if (isTraps && !args[1].isWord("on") && !args[1].isWord("off"))
	{
		TraceTrapNames(dbg, args);
		return;
	}

	bool on;
	if (!ParseOnOff(dbg, args, 1, on)) return;
	if (isTraps)
	{
		on ? dbg.addAllTraps() : dbg.removeAllTraps();
		dbg.setTraceTraps(on);
		dbg.io().write(on ? "Trap tracing enabled (all traps)\n" : "Trap tracing disabled\n");
	}
	else if (target == "insn")
	{
		dbg.setTraceInsn(on);
		dbg.io().write("Instruction tracing %s\n", on ? "enabled" : "disabled");
	}
	else
	{
		dbg.setTraceIO(on);
		dbg.io().write("I/O tracing %s\n", on ? "enabled" : "disabled");
	}
}
