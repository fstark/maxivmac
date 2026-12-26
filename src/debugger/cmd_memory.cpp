/*
	cmd_memory.cpp — Memory examination, modification, and search commands
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"
#include "debugger/settings.h"
#include "debugger/duration.h"
#include "debugger/cmd_script.h"

#include "core/machine.h"
#include "core/main.h"
#include "core/rig.h"
#include "cpu/m68k.h"
#include "cpu/disasm.h"
#include "devices/sony.h"
#include "lang/type_registry.h"
#include "platform/common/tick_timer.h"
#include "platform/platform.h"
#include "util/macroman.h"

#include <cctype>
#include <cstdio>

/* Text at addr, up to maxLen bytes; stops at a zero byte if zeroEnds */
static std::string ReadText(uint32_t addr, uint32_t maxLen, bool zeroEnds)
{
	std::string out;
	for (uint32_t i = 0; i < maxLen; ++i)
	{
		uint32_t c;
		if (!PeekMem(addr + i, 1, c) || (zeroEnds && c == 0)) break;
		const auto byte = static_cast<uint8_t>(c);
		if (c >= 0x20 && c != 0x7F)
		{
			out += UTF8FromMacRoman({&byte, 1});
			continue;
		}
		char buf[8];
		std::snprintf(buf, sizeof(buf), "\\x%02X", c);
		out += buf;
	}
	return out;
}

void CmdExamine(Debugger &dbg, const std::vector<Token> &args)
{
	FmtSpec fmt;
	size_t i = 0;

	/* /FMT: everything up to the next space, e.g. "/4bx" */
	if (!args.empty() && args[0].isOperator("/"))
	{
		++i;
		const std::string text = TakeGlued(args, i);
		fmt = ParseFmtSpec(text);
		if (!fmt.valid)
		{
			dbg.error("format '/%s': expected [count][b|w|l][x|d|s|p|i|t]", text.c_str());
			return;
		}
	}
	if (i >= args.size() || args[i].isEnd())
	{
		dbg.usage("x[/FMT] <addr>");
		return;
	}

	/* With /t, a type name follows the address */
	const std::string addrText = fmt.format == 't' ? TakeGlued(args, i) : JoinTokens(args, i);
	uint32_t addr;
	if (!EvalArg(dbg, addrText, "address", addr)) return;

	/* Disassembly mode */
	if (fmt.format == 'i')
	{
		uint32_t pc = addr;
		for (int i = 0; i < fmt.count; ++i)
		{
			uint32_t thisPC = pc;
			auto text = Disassemble(pc);
			dbg.io().write("$%08X: %s\n", thisPC, text.c_str());
		}
		return;
	}

	/* C and Pascal strings */
	if (fmt.format == 's' || fmt.format == 'p')
	{
		const bool pascal = fmt.format == 'p';
		uint32_t len;
		if (!PeekMem(addr, 1, len))
		{
			dbg.error("no memory at $%08X (a device, or nothing)", addr);
			return;
		}
		const std::string text =
			pascal ? ReadText(addr + 1, len, false) : ReadText(addr, 256, true);
		dbg.io().write("$%08X: \"%s\"\n", addr, text.c_str());
		return;
	}

	/* Type-aware structured dump */
	if (fmt.format == 't')
	{
		if (args[i].isEnd())
		{
			dbg.usage("x/t <addr> <TypeName> [variant]");
			return;
		}
		const std::string typeName = args[i++].text;
		const std::string variant = args[i].isEnd() ? "" : args[i++].text;
		if (!ExpectEnd(dbg, args, i)) return;

		auto &tr = g_typeRegistry();
		if (!tr.has(typeName))
		{
			dbg.error("unknown type '%s'", typeName.c_str());
			return;
		}
		uint32_t unused;
		if (!PeekMem(addr, 1, unused))
		{
			dbg.error("no memory at $%08X (a device, or nothing)", addr);
			return;
		}

		dbg.io().write("%s", tr.format(typeName, addr, variant).c_str());
		return;
	}

	/* Hex/decimal dump */
	int bytesPerUnit = (fmt.size == 'b') ? 1 : (fmt.size == 'l') ? 4 : 2;
	int perRow = (fmt.size == 'b') ? 16 : (fmt.size == 'l') ? 4 : 8;

	for (int i = 0; i < fmt.count; ++i)
	{
		if (i % perRow == 0)
		{
			if (i > 0) dbg.io().write("\n");
			dbg.io().write("$%08X:", addr + i * bytesPerUnit);
		}

		uint32_t val;
		if (!PeekMem(addr + i * bytesPerUnit, bytesPerUnit, val))
		{
			dbg.io().write(" %.*s", bytesPerUnit * 2, "--------");
			continue;
		}

		if (fmt.format == 'd')
		{
			dbg.io().write(" %u", val);
		}
		else
		{
			if (bytesPerUnit == 1)
				dbg.io().write(" %02X", val);
			else if (bytesPerUnit == 2)
				dbg.io().write(" %04X", val);
			else
				dbg.io().write(" %08X", val);
		}
	}
	dbg.io().write("\n");
}

void CmdPrint(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string text = JoinTokens(args, 0);
	if (text.empty())
	{
		dbg.usage("print <expr>");
		return;
	}
	uint32_t val;
	std::string err;
	if (ExprEval(text, LiveContext(), val, err))
		dbg.io().write("$%08X (%u)\n", val, val);
	else
		dbg.error("%s", err.c_str());
}

/* set *<addr>[.b/.w/.l] = <value> */
static void SetMemory(Debugger &dbg, std::string target, uint32_t val)
{
	int bytes = 1;
	if (target.size() > 2 && target[target.size() - 2] == '.')
	{
		switch (target.back())
		{
			case 'b':
			case 'B':
				break;
			case 'w':
			case 'W':
				bytes = 2;
				break;
			case 'l':
			case 'L':
				bytes = 4;
				break;
			default:
				dbg.error("expected .b, .w or .l at the end of '%s'", target.c_str());
				return;
		}
		target.resize(target.size() - 2);
	}

	/* The * already means "the memory at": here outer parentheses only group */
	if (target.starts_with('('))
	{
		int depth = 0;
		size_t close = 0;
		for (; close < target.size(); ++close)
		{
			if (target[close] == '(') ++depth;
			if (target[close] == ')' && --depth == 0) break;
		}
		if (close == target.size() - 1) target = target.substr(1, target.size() - 2);
	}

	uint32_t addr;
	if (!EvalArg(dbg, target, "address", addr)) return;
	if (bytes < 4 && val >> (8 * bytes) != 0)
	{
		dbg.error("$%X doesn't fit in %d byte(s): use .w or .l", val, bytes);
		return;
	}

	if (bytes == 1)
		put_vm_byte(addr, static_cast<uint8_t>(val));
	else if (bytes == 2)
		put_vm_word(addr, static_cast<uint16_t>(val));
	else
		put_vm_long(addr, val);
	m68k_refetch();

	/* A device keeps what it wants, but memory must have changed */
	uint32_t now;
	if (PeekMem(addr, bytes, now) && now != val)
	{
		dbg.error("$%08X can't be written (ROM?)", addr);
		return;
	}
	dbg.io().write("$%08X <- $%0*X\n", addr, bytes * 2, val);
}

/* set <register> = <value> */
static void SetRegister(Debugger &dbg, const std::string &name, uint32_t val)
{
	std::string reg;
	for (char c : name)
		reg += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

	if (reg == "sp") reg = "a7";
	if (reg.size() == 2 && (reg[0] == 'd' || reg[0] == 'a') && reg[1] >= '0' && reg[1] <= '7')
		m68k_setReg((reg[0] == 'a' ? 8 : 0) + (reg[1] - '0'), val);
	else if (reg == "pc")
	{
		if (val & 1)
		{
			dbg.error("the PC can't be odd");
			return;
		}
		m68k_setPC_public(val);
	}
	else if (reg == "sr")
	{
		if (val > 0xFFFF)
		{
			dbg.error("$%X doesn't fit in SR", val);
			return;
		}
		m68k_setSR_public(static_cast<uint16_t>(val));
	}
	else
	{
		dbg.error("'%s' is not a register.  To set memory: set *<addr>[.b/.w/.l] = <value>",
				  name.c_str());
		return;
	}
	dbg.io().write("%s = $%0*X\n", reg.c_str(), reg == "sr" ? 4 : 8, val);
}

// "set disk-cost", the only setting with a text value
static void SetDiskCost(Debugger &dbg, const std::string &text)
{
	const auto cost = ParseDiskCost(text);
	auto *sony = g_rig ? g_rig->findDevice<SonyDevice>() : nullptr;
	if (!cost)
		dbg.error("expected e.g. 5ms,250 or off, not '%s'", text.c_str());
	else if (!GetLaunchConfig().diskCost || !sony)
		dbg.error("start the emulator with --disk-cost=off to be able to change it");
	else
	{
		sony->setDiskCost(*cost);
		SettingSetString("disk-cost", FormatDiskCost(*cost));
		dbg.io().write("disk-cost = %s\n", FormatDiskCost(*cost).c_str());
	}
}

// "set unthrottled on/off": stop or start following real time
static bool SetUnthrottled(Debugger &dbg, bool on)
{
	if (!GetLaunchConfig().headless)
	{
		dbg.error("'set unthrottled' needs --headless");
		return false;
	}
	g_skipThrottle = on;
	/* Forget the ticks run ahead of real time, or a tick would always be due */
	if (!on) g_trueEmulatedTime = g_onTrueTime;
	return true;
}

void CmdSet(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.usage("set <register> = <value>\n"
				  "       set *<addr>[.b/.w/.l] = <value>\n"
				  "       set <setting> <value>");
		return;
	}

	/* Check if this is a settings command: no '=' sign and first token
	   matches a known setting name. */
	bool hasEquals = false;
	for (auto &tok : args)
	{
		if (tok.isOperator("=")) { hasEquals = true; break; }
		if (tok.isEnd()) break;
	}

	if (!hasEquals && args[0].isWord() && !args[0].isOperator("*"))
	{
		/* Reconstruct hyphenated setting name (tokenizer splits on '-') */
		std::string name;
		int valueIdx = 1; /* index of value token */
		{
			name = args[0].text;
			int i = 1;
			while (i + 1 < static_cast<int>(args.size()) &&
				   args[i].isOperator("-") && args[i + 1].isWord())
			{
				name += '-';
				name += args[i + 1].text;
				i += 2;
			}
			valueIdx = i;
		}
		auto &defs = SettingsList();
		for (auto &d : defs)
		{
			if (d.name != name) continue;
			/* Found a matching setting */
			if (valueIdx >= static_cast<int>(args.size()) || args[valueIdx].isEnd())
			{
				std::string val;
				SettingFormat(name, val);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   val.c_str());
				return;
			}
			switch (d.type)
			{
			case SettingType::Bool:
			{
				bool v;
				if (args[valueIdx].isWord("on") || args[valueIdx].isWord("true") || args[valueIdx].isWord("yes") ||
					(args[valueIdx].isNumber() && args[valueIdx].numValue != 0))
					v = true;
				else if (args[valueIdx].isWord("off") || args[valueIdx].isWord("false") || args[valueIdx].isWord("no") ||
						 (args[valueIdx].isNumber() && args[valueIdx].numValue == 0))
					v = false;
				else
				{
					dbg.error("expected on/off for '%.*s'", static_cast<int>(d.name.size()),
							  d.name.data());
					return;
				}
				if (name == "unthrottled" && !SetUnthrottled(dbg, v)) return;
				SettingSetBool(name, v);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   v ? "on" : "off");
				return;
			}
			case SettingType::UInt64:
			{
				// Durations (5s, 500ms, 5M, 100k, off) or raw scaled cycles
				const uint64_t hz = ScriptCyclesPerSecond();
				uint64_t cycles = 0;
				const size_t n = ParseDurationArg(args, static_cast<size_t>(valueIdx), hz, cycles);
				if (n == 0)
				{
					dbg.error("expected number or duration for '%.*s'",
							  static_cast<int>(d.name.size()), d.name.data());
					return;
				}
				if (!ExpectEnd(dbg, args, static_cast<size_t>(valueIdx) + n)) return;
				SettingSetUInt64(name, cycles);
				dbg.io().write("%.*s = %s\n",
							   static_cast<int>(d.name.size()), d.name.data(),
							   DescribeDuration(cycles, hz).c_str());
				return;
			}
			case SettingType::String:
			{
				SetDiskCost(dbg, JoinTokens(args, static_cast<size_t>(valueIdx)));
				return;
			}
			}
		}
	}

	/* <target> = <value> */
	size_t eq = 0;
	while (!args[eq].isEnd() && !args[eq].isOperator("="))
		++eq;
	if (args[eq].isEnd())
	{
		dbg.error("'%s' is not a setting, and there is no '='", JoinTokens(args, 0).c_str());
		return;
	}
	uint32_t val;
	if (!EvalArg(dbg, JoinTokens(args, eq + 1), "value", val)) return;

	if (args[0].isOperator("*"))
		SetMemory(dbg, JoinTokens(args, 1, eq), val);
	else
		SetRegister(dbg, JoinTokens(args, 0, eq), val);
}

void CmdFind(Debugger &dbg, const std::vector<Token> &args)
{
	size_t i = 0;
	uint32_t maxFound = 64;
	if (!args.empty() && args[0].isOperator("/"))
	{
		if (!args[1].isNumberUpTo(UINT32_MAX) || args[1].numValue == 0)
		{
			dbg.error("find/%s: expected a number of matches", args[1].text.c_str());
			return;
		}
		maxFound = args[1].numValue;
		i = 2;
	}

	const std::string startText = TakeGlued(args, i);
	const std::string endText = TakeGlued(args, i);
	if (endText.empty())
	{
		dbg.usage("find[/N] <start> <end> <pattern>");
		return;
	}
	uint32_t start, end;
	if (!EvalArg(dbg, startText, "start", start) || !EvalArg(dbg, endText, "end", end)) return;

	std::string err;
	const std::vector<int> pattern = ParseFindPattern(args, i, err);
	if (pattern.empty())
	{
		dbg.error("pattern: %s", err.c_str());
		return;
	}

	uint32_t found = 0;
	for (uint64_t addr = start; addr + pattern.size() <= end && found < maxFound; ++addr)
	{
		bool match = true;
		for (size_t j = 0; j < pattern.size() && match; ++j)
		{
			uint32_t b;
			match = PeekMem(static_cast<uint32_t>(addr + j), 1, b) &&
					(pattern[j] == -1 || static_cast<int>(b) == pattern[j]);
		}
		if (!match) continue;

		dbg.io().write("$%08X:", static_cast<uint32_t>(addr));
		for (uint32_t j = 0; j < pattern.size() && j < 16; ++j)
		{
			uint32_t b;
			(void)PeekMem(static_cast<uint32_t>(addr) + j, 1, b);
			dbg.io().write(" %02X", b);
		}
		dbg.io().write("\n");
		++found;
	}

	if (found == 0)
		dbg.io().write("Pattern not found\n");
	else
		dbg.io().write("%u match%s%s\n", found, found == 1 ? "" : "es",
					   found == maxFound ? " (stopped there: find/N for more)" : "");
}

void CmdDisas(Debugger &dbg, const std::vector<Token> &args)
{
	size_t i = 0;
	const std::string startText = TakeGlued(args, i);
	if (startText.empty())
	{
		dbg.usage("disas <start> [<end> | +<len>]");
		return;
	}
	uint32_t start;
	if (!EvalArg(dbg, startText, "start", start)) return;

	uint32_t end = start + 64; /* default: 64 bytes */
	if (!args[i].isEnd())
	{
		const bool isLength = args[i].isOperator("+");
		if (isLength) ++i;
		if (!EvalArg(dbg, TakeGlued(args, i), isLength ? "length" : "end", end)) return;
		if (isLength) end += start;
		if (!ExpectEnd(dbg, args, i)) return;
	}

	/* Disassemble from start until we reach or pass end */
	uint32_t pc = start;
	while (pc < end)
	{
		uint32_t thisPC = pc;
		auto text = Disassemble(pc); /* pc advanced past insn */
		dbg.io().write("$%08X: %s\n", thisPC, text.c_str());
		if (pc == thisPC) break; /* safety: avoid infinite loop */
	}
}

void CmdShow(Debugger &dbg, const std::vector<Token> &args)
{
	if (!args.empty() && args[0].isWord() && !args[0].isEnd())
	{
		/* Show a specific setting */
		const std::string name = JoinTokens(args, 0); /* the tokenizer splits on '-' */
		std::string val;
		if (SettingFormat(name, val))
		{
			dbg.io().write("%s = %s\n", name.c_str(), val.c_str());
		}
		else
		{
			dbg.error("unknown setting '%s'", name.c_str());
		}
		return;
	}

	/* Show all settings */
	auto &defs = SettingsList();
	for (auto &d : defs)
	{
		std::string val;
		SettingFormat(d.name, val);
		dbg.io().write("%-21.*s = %-10s  %.*s\n",
					   static_cast<int>(d.name.size()), d.name.data(),
					   val.c_str(),
					   static_cast<int>(d.help.size()), d.help.data());
	}
}
