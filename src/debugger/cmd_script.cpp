// Script commands — wait, fail for automated scripting.
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "debugger/symbols.h"
#include "debugger/bp_screen.h"
#include "debugger/script_keymap.h"
#include "debugger/settings.h"
#include "debugger/duration.h"

#include "core/machine.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "cpu/trap_tracer.h"
#include "guest/guest_dialog.h"
#include "platform/platform.h"
#include "platform/keycodes.h"
#include "platform/common/event_queue.h"
#include "util/macroman.h"

#include <algorithm>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstdlib>

ScaledCycleCount ScriptDefaultTimeout()
{
	uint64_t v = 0;
	SettingGetUInt64("default-timeout", v);
	return v;
}

uint64_t ScriptCyclesPerSecond()
{
	// Same tick length as the main loop (CYCLES_SCALED_PER_TICK in main.cpp),
	// at the Mac's 60.147 Hz tick rate.
	const uint64_t clockMult = g_rig ? static_cast<uint64_t>(g_rig->config().clockMult) : 1;
	return 130240ULL * clockMult * kCycleScale * 60147 / 1000;
}

// Scaled cycles per guest tick at the current speed.  The mouse and keyboard
// devices take at most one event per 60 Hz tick, and a speed multiplier runs 2^speed ticks'
// worth of CPU per tick, so spacing events by guest ticks keeps them apart
// and gives the guest's own clock (Ticks, VBL tasks) the same time at any speed.
static ScaledCycleCount CyclesPerGuestTick()
{
	const uint64_t clockMult = g_rig ? static_cast<uint64_t>(g_rig->config().clockMult) : 1;
	const uint64_t base = 130240ULL * clockMult * kCycleScale;
	const unsigned shift = (g_speedValue == 0xFF) ? 6u : std::min<unsigned>(g_speedValue, 6u);
	return base << shift;
}

bool RequireTextCapture(Debugger &dbg)
{
	if (g_trapDefs.size() > 0) return true;
	dbg.io().write("Error: text matching needs the trap definitions, and none are loaded\n"
				   "       (data directory not found; use --datadir=DIR)\n");
	if (dbg.scriptMode())
	{
		dbg.io().write("FAIL: text matching unavailable\n");
		std::exit(1);
	}
	return false;
}

void CmdWait(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: wait text \"pattern\" [timeout]\n");
		dbg.io().write("       wait screen \"ref.png\" [timeout] [pct]\n");
		dbg.io().write("       wait for <duration>\n");
		dbg.io().write("       wait off [timeout]\n");
		dbg.io().write("       wait <addr|symbol> [timeout]\n");
		dbg.io().write("       wait trap <name> [timeout]\n");
		dbg.io().write("Durations: 5s, 500ms (emulated time), or scaled cycles (1M, 100k, 40000000)\n");
		return;
	}

	const uint64_t hz = ScriptCyclesPerSecond();

	// Determine cycle budget (0 = no timeout)
	// Supports human-readable durations: 5s, 500ms, 1M, 100k, off.
	// Sets *consumed to the number of tokens the budget used (0 if absent).
	ScaledCycleCount budget = 0;
	auto parseBudget = [&](size_t argIdx, size_t *consumed = nullptr) -> ScaledCycleCount
	{
		uint64_t cycles = 0;
		size_t n = ParseDurationArg(args, argIdx, hz, cycles);
		if (consumed) *consumed = n;
		budget = n ? cycles : ScriptDefaultTimeout();
		return budget;
	};

	auto computeDeadline = [&](ScaledCycleCount cycles) -> ScaledCycleCount
	{
		if (cycles == 0) return 0; // infinite
		return g_ict.getCurrent() + cycles;
	};

	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.temporary = true;
	bp.scriptOwned = true;

	if (args[0].isWord("text"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: wait text \"pattern\" [timeout]\n");
			return;
		}
		if (!RequireTextCapture(dbg)) return;
		bp.kind = Debugger::Breakpoint::Kind::Text;
		bp.textPattern = args[1].text;
		bp.timeoutAt = computeDeadline(parseBudget(2));
	}
	else if (args[0].isWord("screen"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: wait screen \"ref.png\" [timeout] [pct]\n");
			return;
		}
		bp.kind = Debugger::Breakpoint::Kind::Screen;
		if (!bp.screenMatcher.loadReference(dbg.scriptRelative(args[1].text)))
		{
			dbg.io().write("Error: cannot load reference PNG '%s'\n", args[1].text.c_str());
			return;
		}
		size_t used = 0;
		bp.timeoutAt = computeDeadline(parseBudget(2, &used));
		// Optional threshold, after the budget
		size_t pctIdx = 2 + used;
		if (used > 0 && pctIdx < args.size() && args[pctIdx].isNumber())
			bp.screenMatcher.threshold = static_cast<float>(args[pctIdx].numValue);
	}
	else if (args[0].isWord("off"))
	{
		bp.kind = Debugger::Breakpoint::Kind::PowerOff;
		bp.timeoutAt = computeDeadline(parseBudget(1));
	}
	else if (args[0].isWord("for"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: wait for <duration>\n");
			return;
		}
		uint64_t forCycles = 0;
		if (!ParseDurationArg(args, 1, hz, forCycles))
		{
			dbg.io().write("Cannot parse duration '%s'\n", args[1].text.c_str());
			return;
		}
		ScaledCycleCount target = g_ict.getCurrent() + forCycles;
		uint32_t id = dbg.setCycleBreak(target, true);
		dbg.io().write("Waiting %s (bp %u)...\n", DescribeDuration(forCycles, hz).c_str(), id);
		dbg.setRunning();
		return;
	}
	else if (args[0].isWord("trap"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: wait trap <name> [timeout]\n");
			return;
		}
		uint32_t addr = 0;
		uint16_t trapWord = 0;
		uint16_t subtrapSel = 0;
		if (!SymbolsResolve(args[1].text, addr, trapWord, subtrapSel))
		{
			dbg.io().write("Cannot resolve '%s'\n", args[1].text.c_str());
			return;
		}
		bp.kind = Debugger::Breakpoint::Kind::Trap;
		bp.trapWord = trapWord;
		bp.subtrapSelector = subtrapSel;
		bp.timeoutAt = computeDeadline(parseBudget(2));
	}
	else
	{
		// Address or symbol
		uint32_t addr = 0;
		uint16_t trapWord = 0;
		uint16_t subtrapSel = 0;
		if (args[0].isNumber())
		{
			addr = args[0].numValue;
		}
		else if (args[0].isWord())
		{
			if (!SymbolsResolve(args[0].text, addr, trapWord, subtrapSel))
			{
				dbg.io().write("Cannot resolve '%s'\n", args[0].text.c_str());
				return;
			}
		}
		if (trapWord != 0)
		{
			bp.kind = Debugger::Breakpoint::Kind::Trap;
			bp.trapWord = trapWord;
			bp.subtrapSelector = subtrapSel;
		}
		else
		{
			bp.kind = Debugger::Breakpoint::Kind::Address;
			bp.address = addr;
		}
		bp.timeoutAt = computeDeadline(parseBudget(1));
	}

	bp.timeoutBudget = bp.timeoutAt ? budget : 0;
	bp.scriptLine = dbg.currentScriptLine();
	uint32_t id = dbg.addBreakpoint(std::move(bp));
	if (budget == 0)
		dbg.io().write("Waiting (bp %u, no timeout)...\n", id);
	else
		dbg.io().write("Waiting (bp %u, timeout %s)...\n", id,
					   DescribeDuration(budget, hz).c_str());
	dbg.setRunning();
}

// Failure screenshot: <script-dir>/fail-<line>.png, or <script-dir>/<fallback>
// when there is no script line (e.g. `fail` in breakpoint commands).  Without
// a script, the script dir is the current directory (#8).
static void SaveFailureScreenshot(Debugger &dbg, int line, const char *fallback)
{
	std::filesystem::path path = dbg.scriptRelative(
		line > 0 ? "fail-" + std::to_string(line) + ".png" : std::string(fallback));
	if (SaveScreenshot(path))
		dbg.io().write("Screenshot saved: %s\n", path.string().c_str());
}

void CmdFail(Debugger &dbg, const std::vector<Token> &args)
{
	std::string msg = "script failed";
	if (!args.empty() && !args[0].isEnd()) msg = args[0].text;

	int line = dbg.currentScriptLine();
	if (line > 0)
		dbg.io().write("FAIL (line %d): %s\n", line, msg.c_str());
	else
		dbg.io().write("FAIL: %s\n", msg.c_str());

	SaveFailureScreenshot(dbg, line, "fail-screenshot.png");

	std::exit(1);
}

void CheckScriptTimeouts()
{
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	auto &bps = dbg->breakpoints();
	ScaledCycleCount now = g_ict.getCurrent();

	for (size_t i = 0; i < bps.size(); ++i)
	{
		auto &bp = bps[i];
		if (!bp.scriptOwned) continue;
		if (!bp.enabled) continue;
		if (bp.timeoutAt == 0) continue;
		if (now < bp.timeoutAt) continue;

		// Timeout fired!
		if (bp.scriptLine > 0)
			dbg->io().write("TIMEOUT (line %d): wait (bp %u) expired after %s\n", bp.scriptLine,
							bp.id,
							DescribeDuration(bp.timeoutBudget, ScriptCyclesPerSecond()).c_str());
		else
			dbg->io().write("TIMEOUT: wait (bp %u) expired after %s\n", bp.id,
							DescribeDuration(bp.timeoutBudget, ScriptCyclesPerSecond()).c_str());

		SaveFailureScreenshot(*dbg, bp.scriptLine, "timeout-screenshot.png");

		uint32_t bpId = bp.id;
		dbg->deleteById(bpId);

		// In headless/scripting mode, exit with error
		std::exit(1);
	}
}

/* ── Watchdog signals (#9) ──────────────────────────── */

static volatile std::sig_atomic_t s_sigUsr1 = 0;
static volatile std::sig_atomic_t s_sigTerm = 0;

#ifndef _WIN32
static void OnSigUsr1(int)
{
	s_sigUsr1 = 1;
}

static void OnSigTerm(int)
{
	if (s_sigTerm)
	{
		// Second SIGTERM before a tick handled the first: give up now
		std::signal(SIGTERM, SIG_DFL);
		std::raise(SIGTERM);
		return;
	}
	s_sigTerm = 1;
}

static void InstallHandler(int sig, void (*fn)(int))
{
	struct sigaction sa = {};
	sa.sa_handler = fn;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;
	sigaction(sig, &sa, nullptr);
}
#endif

void InstallScriptSignalHandlers(bool handleTerm)
{
#ifndef _WIN32
	InstallHandler(SIGUSR1, OnSigUsr1);
	if (handleTerm) InstallHandler(SIGTERM, OnSigTerm);
#else
	(void)handleTerm;
#endif
}

// " (script waiting at line N)", or "" — to say where a stuck script is
static std::string WaitingAt(Debugger &dbg)
{
	for (auto &bp : dbg.breakpoints())
		if (bp.scriptOwned && bp.enabled && bp.scriptLine > 0)
			return " (script waiting at line " + std::to_string(bp.scriptLine) + ")";
	return {};
}

void CheckScriptSignals()
{
	if (!s_sigUsr1 && !s_sigTerm) return;
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	if (s_sigUsr1)
	{
		s_sigUsr1 = 0;
		static int s_count = 0;
		auto path = dbg->scriptRelative("signal-" + std::to_string(++s_count) + ".png");
		bool ok = SaveScreenshot(path);
		dbg->io().write("SIGUSR1%s: %s %s\n", WaitingAt(*dbg).c_str(),
						ok ? "screenshot saved:" : "cannot save screenshot", path.string().c_str());
	}

	if (s_sigTerm)
	{
		auto path = dbg->scriptRelative("killed.png");
		bool ok = SaveScreenshot(path);
		dbg->io().write("SIGTERM%s: %s %s\n", WaitingAt(*dbg).c_str(),
						ok ? "screenshot saved:" : "cannot save screenshot", path.string().c_str());
		dbg->io().flush();
		std::fflush(stderr);
		std::exit(128 + SIGTERM);
	}
}

/* ── Keyboard: type, key, keydown, keyup (#37) ─────── */

// Key timing is in guest ticks, so a key is held for the same guest time at
// any speed and on any model.  Code that polls the keyboard (GetKeys, the
// KeyMap global, a VBL task) looks once per tick, and a real key press lasts
// 3-9 ticks.  Successive key events are a tick apart: the keyboard takes at
// most one per tick.
static constexpr unsigned kKeyHoldTicks = 6; // ~100 ms
static constexpr unsigned kKeyGapTicks = 6;	 // between the keys of `guest type`

struct KeyTiming
{
	ScaledCycleCount hold;
	ScaledCycleCount gap;
};

static KeyTiming DefaultKeyTiming()
{
	const ScaledCycleCount tick = CyclesPerGuestTick();
	return {kKeyHoldTicks * tick, kKeyGapTicks * tick};
}

// Parse "[hold <duration>] [gap <duration>]" from args[i] on.  `5s` and
// `100ms` are guest time (60.15 ticks per second at the current speed); plain
// numbers are scaled cycles.
static bool ParseKeyTiming(Debugger &dbg, const std::vector<Token> &args, size_t i, KeyTiming &kt,
						   bool allowGap)
{
	const uint64_t hz = CyclesPerGuestTick() * 60147 / 1000;
	while (i < args.size() && !args[i].isEnd())
	{
		const bool isHold = args[i].isWord("hold");
		const bool isGap = allowGap && args[i].isWord("gap");
		if (!isHold && !isGap)
		{
			dbg.io().write("Error: unexpected '%s' (expected hold%s <duration>)\n",
						   args[i].text.c_str(), allowGap ? " or gap" : "");
			return false;
		}
		uint64_t cycles = 0;
		const size_t n = ParseDurationArg(args, i + 1, hz, cycles);
		if (n == 0 || cycles == 0)
		{
			dbg.io().write("Error: '%s' needs a duration, e.g. %s 100ms\n", args[i].text.c_str(),
						   args[i].text.c_str());
			return false;
		}
		(isHold ? kt.hold : kt.gap) = cycles;
		i += 1 + n;
	}
	return true;
}

// The tokenizer splits "cmd-shift-S" into glued tokens: rejoin them.  Sets
// *next to the first token after the spec.
static std::string KeySpecText(const std::vector<Token> &args, size_t *next)
{
	std::string spec;
	size_t i = 0;
	for (; i < args.size() && !args[i].isEnd(); ++i)
	{
		if (i > 0 && !args[i].glued) break;
		spec += args[i].text;
	}
	*next = i;
	return spec;
}

static void PushKey(ScaledCycleCount t, uint8_t key, bool down)
{
	EventQ_Push({t, EvtQElKind::Key, {.press = {key, down}}});
}

static constexpr struct
{
	uint8_t mask;
	uint8_t key;
} kModifierKeys[] = {
	{kModCmd, MKC_Command},
	{kModShift, MKC_Shift},
	{kModOption, MKC_Option},
	{kModCtrl, MKC_Control},
};

// Press the modifiers at t, then the key a tick later.  Returns the time of
// the last event.
static ScaledCycleCount PushPress(ScaledCycleCount t, const KeySpec &ks, ScaledCycleCount tick)
{
	if (ks.modifiers)
	{
		for (const auto &m : kModifierKeys)
			if (ks.modifiers & m.mask) PushKey(t, m.key, true);
		t += tick;
	}
	PushKey(t, ks.keycode, true);
	return t;
}

// Release the key at t, then the modifiers a tick later.  Returns the time of
// the last event.
static ScaledCycleCount PushRelease(ScaledCycleCount t, const KeySpec &ks, ScaledCycleCount tick)
{
	PushKey(t, ks.keycode, false);
	if (ks.modifiers)
	{
		t += tick;
		for (auto it = std::rbegin(kModifierKeys); it != std::rend(kModifierKeys); ++it)
			if (ks.modifiers & it->mask) PushKey(t, it->key, false);
	}
	return t;
}

// When the next key may start: now, or `gap` after the key events still
// queued, so that keys from successive commands follow each other.
static ScaledCycleCount NextKeyTime(ScaledCycleCount gap)
{
	const ScaledCycleCount latest = EventQ_LatestKeyTime();
	return latest > g_ict.nextCount ? latest + gap : latest;
}

static void SettleUntil(Debugger &dbg, ScaledCycleCount target, const char *what);

void CmdType(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: guest type \"text\" [hold <duration>] [gap <duration>]\n");
		return;
	}

	KeyTiming kt = DefaultKeyTiming();
	if (!ParseKeyTiming(dbg, args, 1, kt, true)) return;

	// Convert UTF-8 argument to MacRoman for key lookup
	std::string macRoman = MacRomanFromUTF8(args[0].text);
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = NextKeyTime(kt.gap);

	for (uint8_t ch : macRoman)
	{
		auto [keycode, needShift] = CharToMacKey(ch);
		if (keycode == 0xFF) continue; // unmappable

		const KeySpec ks{keycode, static_cast<uint8_t>(needShift ? kModShift : 0)};
		t = PushPress(t, ks, tick);
		t = PushRelease(t + kt.hold, ks, tick);
		t += kt.gap;
	}

	dbg.io().write("type \"%s\"\n", args[0].text.c_str());
}

// Parse "<keyspec> [hold ...]" into ks; prints the error and returns false
// if the key is unknown.
static bool ParseKeyArgs(Debugger &dbg, const std::vector<Token> &args, const char *usage,
						 std::string &spec, KeySpec &ks, KeyTiming *kt)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("%s", usage);
		return false;
	}
	size_t next = 0;
	spec = KeySpecText(args, &next);
	ks = ParseKeySpec(spec);
	if (ks.keycode == 0xFF)
	{
		dbg.io().write("Error: cannot resolve key '%s'\n", spec.c_str());
		return false;
	}
	if (kt) return ParseKeyTiming(dbg, args, next, *kt, false);
	if (next < args.size() && !args[next].isEnd())
	{
		dbg.io().write("Error: unexpected '%s'\n", args[next].text.c_str());
		return false;
	}
	return true;
}

void CmdKey(Debugger &dbg, const std::vector<Token> &args)
{
	std::string spec;
	KeySpec ks;
	KeyTiming kt = DefaultKeyTiming();
	if (!ParseKeyArgs(dbg, args,
					  "Usage: guest key <keyspec> [hold <duration>]  (e.g. cmd-S, return, "
					  "escape hold 500ms)\n",
					  spec, ks, &kt))
		return;

	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = PushPress(NextKeyTime(tick), ks, tick);
	PushRelease(t + kt.hold, ks, tick);

	dbg.io().write("Key: %s\n", spec.c_str());
}

// keydown/keyup wait until the events have reached the guest, like the mouse
// commands, so the next command sees the key held (or released).
void CmdKeyDown(Debugger &dbg, const std::vector<Token> &args)
{
	std::string spec;
	KeySpec ks;
	if (!ParseKeyArgs(dbg, args, "Usage: guest keydown <keyspec>  (e.g. shift, escape, cmd-Q)\n",
					  spec, ks, nullptr))
		return;
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = PushPress(NextKeyTime(tick), ks, tick);
	SettleUntil(dbg, t + 3 * tick, ("keydown " + spec).c_str());
}

void CmdKeyUp(Debugger &dbg, const std::vector<Token> &args)
{
	std::string spec;
	KeySpec ks;
	if (!ParseKeyArgs(dbg, args, "Usage: guest keyup <keyspec>  (e.g. shift, escape, cmd-Q)\n",
					  spec, ks, nullptr))
		return;
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = PushRelease(NextKeyTime(tick), ks, tick);
	SettleUntil(dbg, t + 3 * tick, ("keyup " + spec).c_str());
}

void CmdClearKeys(Debugger &dbg, const std::vector<Token> &)
{
	EventQ_ClearFutureKeys();
	dbg.io().write("Cleared pending key events\n");
}

/* ── Guest commands ────────────────────────────────── */

#include "core/extn_extfs.h"

void CmdLaunch(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty())
	{
		dbg.io().write("Usage: launch \"path\"\n");
		return;
	}
	auto path = MacRomanFromUTF8(args[0].text);
	ExtFS_QueueGuestCmd(1, path);
	dbg.io().write("Queued launch: %s\n", args[0].text.c_str());
}

void CmdExitToShell(Debugger &, const std::vector<Token> &)
{
	ExtFS_QueueGuestCmd(2);
}

void CmdShutdown(Debugger &, const std::vector<Token> &)
{
	ExtFS_QueueGuestCmd(3);
}

void CmdReset(Debugger &, const std::vector<Token> &)
{
	g_wantMacReset = true;
}

void CmdClick(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.io().write("Usage: click button \"title\"\n");
		dbg.io().write("       click <x> <y>\n");
		return;
	}

	int16_t clickH, clickV;

	if (args[0].isWord("button"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.io().write("Usage: click button \"title\"\n");
			return;
		}
		auto dlg = guest::readFrontDialog();
		if (!dlg)
		{
			dbg.io().write("Error: front window is not a dialog\n");
			return;
		}
		auto *btn = guest::findButton(*dlg, args[1].text);
		if (!btn)
		{
			dbg.io().write("Error: no button matching \"%s\"\n", args[1].text.c_str());
			return;
		}
		auto pt = guest::itemCenter(*dlg, *btn);
		clickH = pt.h;
		clickV = pt.v;
		dbg.io().write("click button \"%s\" at (%d,%d)\n", btn->text.c_str(), clickH, clickV);
	}
	else if (args[0].isNumber() && args.size() >= 2 && args[1].isNumber())
	{
		clickH = static_cast<int16_t>(args[0].numValue);
		clickV = static_cast<int16_t>(args[1].numValue);
		dbg.io().write("click at (%d,%d)\n", clickH, clickV);
	}
	else
	{
		dbg.io().write("Usage: click button \"title\"\n");
		dbg.io().write("       click <x> <y>\n");
		return;
	}

	// Inject mouse position + button down/up
	ScaledCycleCount t = g_ict.getCurrent();
	EventQ_Push({t, EvtQElKind::MousePos, {.pos = {clickH, clickV}}});
	EventQ_Push({t + 40000, EvtQElKind::MouseButton, {.press = {0, true}}});
	EventQ_Push({t + 120000, EvtQElKind::MouseButton, {.press = {0, false}}});
}

/* ── Mouse: press, move, release, drag (#15) ───────── */

static void PushMousePos(ScaledCycleCount t, int h, int v)
{
	EventQ_Push({t, EvtQElKind::MousePos, {.pos = {static_cast<int16_t>(h), static_cast<int16_t>(v)}}});
}

static void PushMouseButton(ScaledCycleCount t, bool down)
{
	EventQ_Push({t, EvtQElKind::MouseButton, {.press = {0, down}}});
}

// Suspend the script until the queued mouse events have reached the guest.
static void SettleUntil(Debugger &dbg, ScaledCycleCount target, const char *what)
{
	uint32_t id = dbg.setCycleBreak(target, true);
	dbg.io().write("%s (bp %u)...\n", what, id);
	dbg.setRunning();
}

// Parse "<x> <y>" at args[i].  Returns false if absent.
static bool ParsePoint(const std::vector<Token> &args, size_t i, int &h, int &v)
{
	if (i + 1 >= args.size() || !args[i].isNumber() || !args[i + 1].isNumber()) return false;
	h = static_cast<int>(args[i].numValue);
	v = static_cast<int>(args[i + 1].numValue);
	return true;
}

void CmdMouseDown(Debugger &dbg, const std::vector<Token> &args)
{
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = g_ict.getCurrent();
	int h = 0, v = 0;
	char what[64];
	if (ParsePoint(args, 0, h, v))
	{
		PushMousePos(t, h, v);
		t += tick;
		std::snprintf(what, sizeof(what), "mousedown at (%d,%d)", h, v);
	}
	else
		std::snprintf(what, sizeof(what), "mousedown");
	PushMouseButton(t, true);
	SettleUntil(dbg, t + 5 * tick, what); // the press locks the queue for 4 ticks
}

void CmdMouseMove(Debugger &dbg, const std::vector<Token> &args)
{
	int h = 0, v = 0;
	if (!ParsePoint(args, 0, h, v))
	{
		dbg.io().write("Usage: guest mousemove <x> <y>\n");
		return;
	}
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = g_ict.getCurrent();
	PushMousePos(t, h, v);
	char what[64];
	std::snprintf(what, sizeof(what), "mousemove to (%d,%d)", h, v);
	SettleUntil(dbg, t + 2 * tick, what);
}

void CmdMouseUp(Debugger &dbg, const std::vector<Token> &args)
{
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = g_ict.getCurrent();
	int h = 0, v = 0;
	char what[64];
	if (ParsePoint(args, 0, h, v))
	{
		PushMousePos(t, h, v);
		t += 2 * tick;
		std::snprintf(what, sizeof(what), "mouseup at (%d,%d)", h, v);
	}
	else
		std::snprintf(what, sizeof(what), "mouseup");
	PushMouseButton(t, false);
	SettleUntil(dbg, t + 5 * tick, what);
}

void CmdDrag(Debugger &dbg, const std::vector<Token> &args)
{
	int h1, v1, h2, v2;
	if (!ParsePoint(args, 0, h1, v1) || !ParsePoint(args, 2, h2, v2))
	{
		dbg.io().write("Usage: guest drag <x1> <y1> <x2> <y2> [steps]\n");
		return;
	}
	int steps = 8;
	if (args.size() > 4 && args[4].isNumber()) steps = static_cast<int>(args[4].numValue);
	if (steps < 1) steps = 1;

	// Press at the start, hold so the guest can react (a menu draws), move in
	// steps two ticks apart, hold, then release at the end.
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = g_ict.getCurrent();
	PushMousePos(t, h1, v1);
	t += tick;
	PushMouseButton(t, true);
	t += 6 * tick; // the press locks the queue for 4 ticks
	for (int i = 1; i <= steps; ++i)
	{
		PushMousePos(t, h1 + (h2 - h1) * i / steps, v1 + (v2 - v1) * i / steps);
		t += 2 * tick;
	}
	t += 2 * tick;
	PushMouseButton(t, false);

	char what[96];
	std::snprintf(what, sizeof(what), "drag (%d,%d) -> (%d,%d)", h1, v1, h2, v2);
	SettleUntil(dbg, t + 5 * tick, what);
}

static const char *itemTypeName(guest::DialogItemType t)
{
	switch (t)
	{
		case guest::DialogItemType::Button:
			return "button";
		case guest::DialogItemType::CheckBox:
			return "checkbox";
		case guest::DialogItemType::RadioButton:
			return "radio";
		case guest::DialogItemType::ResControl:
			return "control";
		case guest::DialogItemType::StaticText:
			return "static";
		case guest::DialogItemType::EditText:
			return "edit";
		case guest::DialogItemType::Icon:
			return "icon";
		case guest::DialogItemType::Picture:
			return "picture";
		case guest::DialogItemType::UserItem:
			return "user";
	}
	return "?";
}

void CmdDialog(Debugger &dbg, const std::vector<Token> &)
{
	auto dlg = guest::readFrontDialog();
	if (!dlg)
	{
		dbg.io().write("Front window is not a dialog (or no windows open)\n");
		return;
	}

	dbg.io().write("Dialog @ $%08X  origin=(%d,%d)  portRect=(%d,%d,%d,%d)  default=%d\n",
				   dlg->windowPtr, dlg->origin.h, dlg->origin.v, dlg->portRect.top,
				   dlg->portRect.left, dlg->portRect.bottom, dlg->portRect.right, dlg->defaultItem);
	dbg.io().write("  %zu items:\n", dlg->items.size());

	for (const auto &item : dlg->items)
	{
		dbg.io().write("  #%d  %-8s  %s  (%d,%d,%d,%d)", item.index, itemTypeName(item.type),
					   item.enabled ? "en" : "DIS", item.bounds.top, item.bounds.left,
					   item.bounds.bottom, item.bounds.right);
		if (!item.text.empty()) dbg.io().write("  \"%s\"", item.text.c_str());
		dbg.io().write("\n");
	}
}
