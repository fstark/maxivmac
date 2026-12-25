// Script commands — wait, fail for automated scripting.
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_util.h"
#include "debugger/cmd_script.h"
#include "debugger/bp_screen.h"
#include "debugger/script_keymap.h"
#include "debugger/settings.h"
#include "debugger/duration.h"

#include "core/machine.h"
#include "core/main.h"
#include "core/ict_scheduler.h"
#include "core/rig.h"
#include "cpu/trap_tracer.h"
#include "guest/guest_dialog.h"
#include "platform/platform.h"
#include "platform/keycodes.h"
#include "platform/common/event_queue.h"
#include "util/macroman.h"
#include "util/time_limit.h"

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
	dbg.error("text matching needs the trap definitions, and none are loaded\n"
			  "       (data directory not found; use --datadir=DIR)");
	return false;
}

void CmdWait(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		dbg.usage("wait text \"pattern\" [timeout]\n"
				  "       wait screen \"ref.png\" [timeout] [pct]\n"
				  "       wait for <duration>\n"
				  "       wait off [timeout]\n"
				  "       wait <addr|symbol> [timeout]\n"
				  "       wait trap <name> [timeout]\n"
				  "Durations: 5s, 500ms (emulated time), or scaled cycles (1M, 100k, 40000000)");
		return;
	}

	const uint64_t hz = ScriptCyclesPerSecond();

	// Timeout at args[i], up to the last argument: a duration (5s, 500ms, 1M, 100k,
	// off), or the default.  0 = none.  Sets i to the argument after it.
	ScaledCycleCount budget = 0;
	auto parseTimeout = [&](size_t &i)
	{
		uint64_t cycles = 0;
		const size_t n = ParseDurationArg(args, i, hz, cycles);
		i += n;
		budget = n ? cycles : ScriptDefaultTimeout();
	};
	auto hasArg = [&](size_t i) { return i < args.size() && !args[i].isEnd(); };

	Debugger::Breakpoint bp;
	bp.enabled = true;
	bp.temporary = true;
	bp.scriptOwned = true;

	if (args[0].isWord("text"))
	{
		if (!hasArg(1))
		{
			dbg.usage("wait text \"pattern\" [timeout]");
			return;
		}
		size_t i = 2;
		parseTimeout(i);
		if (!ExpectEnd(dbg, args, i) || !RequireTextCapture(dbg)) return;
		bp.kind = Debugger::Breakpoint::Kind::Text;
		bp.textPattern = args[1].text;
	}
	else if (args[0].isWord("screen"))
	{
		if (!hasArg(1))
		{
			dbg.usage("wait screen \"ref.png\" [timeout] [pct]");
			return;
		}
		bp.kind = Debugger::Breakpoint::Kind::Screen;
		size_t i = 2;
		parseTimeout(i);
		// The threshold comes after the timeout
		if (i > 2 ? !ParsePercent(dbg, args, i, bp.screenMatcher.threshold)
				  : !ExpectEnd(dbg, args, i))
			return;
		if (!LoadReferenceImage(dbg, args[1].text, bp.screenMatcher)) return;
	}
	else if (args[0].isWord("off"))
	{
		bp.kind = Debugger::Breakpoint::Kind::PowerOff;
		size_t i = 1;
		parseTimeout(i);
		if (!ExpectEnd(dbg, args, i)) return;
	}
	else if (args[0].isWord("for"))
	{
		uint64_t cycles = 0;
		const size_t n = ParseDurationArg(args, 1, hz, cycles);
		if (n == 0)
		{
			dbg.usage("wait for <duration>  (e.g. 5s, 500ms, 1M)");
			return;
		}
		if (!ExpectEnd(dbg, args, 1 + n)) return;
		const uint32_t id = dbg.setCycleBreak(g_ict.getCurrent() + cycles, true);
		dbg.io().write("Waiting %s (bp %u)...\n", DescribeDuration(cycles, hz).c_str(), id);
		dbg.setRunning();
		return;
	}
	else
	{
		// Address, symbol or trap
		const bool trapOnly = args[0].isWord("trap");
		size_t i = trapOnly ? 1 : 0;
		if (!hasArg(i))
		{
			dbg.usage("wait trap <name> [timeout]");
			return;
		}
		const std::string name = TakeGlued(args, i);
		Location loc;
		if (!ParseLocation(dbg, name, loc)) return;
		if (trapOnly && loc.trapWord == 0)
		{
			dbg.error("'%s' is not a trap", name.c_str());
			return;
		}
		bp.kind =
			loc.trapWord ? Debugger::Breakpoint::Kind::Trap : Debugger::Breakpoint::Kind::Address;
		bp.address = loc.addr;
		bp.trapWord = loc.trapWord;
		bp.subtrapSelector = loc.subtrapSelector;
		parseTimeout(i);
		if (!ExpectEnd(dbg, args, i)) return;
	}

	bp.timeoutAt = budget ? g_ict.getCurrent() + budget : 0;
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

void AbortScript(Debugger &dbg, const char *kind, int line, const std::string &message)
{
	if (line > 0)
		dbg.io().write("%s (line %d): %s\n", kind, line, message.c_str());
	else
		dbg.io().write("%s: %s\n", kind, message.c_str());

	// Next to the script.  Without a line there may be no script: name it for
	// what happened.
	const std::string name = "fail-" + (line > 0 ? std::to_string(line) : "screenshot") + ".png";
	const auto path = std::filesystem::absolute(dbg.scriptRelative(name));
	if (SaveScreenshot(path)) dbg.io().write("Screenshot saved: %s\n", path.string().c_str());

	if (dbg.scriptMode()) std::exit(1);
	dbg.dropScripts();
}

void CmdFail(Debugger &dbg, const std::vector<Token> &args)
{
	const std::string msg = JoinTokens(args, 0);
	AbortScript(dbg, "FAIL", dbg.currentScriptLine(), msg.empty() ? "script failed" : msg);
}

void CheckScriptTimeouts()
{
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	const ScaledCycleCount now = g_ict.getCurrent();
	for (auto &bp : dbg->breakpoints())
	{
		if (!bp.scriptOwned || !bp.enabled || bp.timeoutAt == 0 || now < bp.timeoutAt) continue;
		const int line = bp.scriptLine;
		const std::string what = "wait (bp " + std::to_string(bp.id) + ") expired after " +
								 DescribeDuration(bp.timeoutBudget, ScriptCyclesPerSecond());
		AbortScript(*dbg, "TIMEOUT", line, what);
		return;
	}
}

void CheckScriptQuit()
{
	auto *dbg = Debugger::instance();
	if (dbg && dbg->scriptMode() && (dbg->hasPendingScript() || dbg->scriptWaitPending()))
		AbortScript(*dbg, "FAIL", 0, "the emulator quit before the end of the script");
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

void CheckTimeLimit()
{
	if (!TimeLimitReached()) return;
	std::string detail;
	auto *dbg = Debugger::instance();
	if (dbg && !GetLaunchConfig().dbgScripts.empty())
	{
		const auto path = std::filesystem::absolute(dbg->scriptRelative("time-limit.png"));
		detail = WaitingAt(*dbg) +
				 (SaveScreenshot(path) ? ": screenshot saved: " : ": cannot save screenshot ") +
				 path.string();
	}
	ReportTimeLimit(detail.c_str());
	std::exit(kTimeLimitStatus);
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
			dbg.error("unexpected '%s' (expected hold%s <duration>)", args[i].text.c_str(),
					  allowGap ? " or gap" : "");
			return false;
		}
		uint64_t cycles = 0;
		const size_t n = ParseDurationArg(args, i + 1, hz, cycles);
		if (n == 0 || cycles == 0)
		{
			dbg.error("'%s' needs a duration, e.g. %s 100ms", args[i].text.c_str(),
					  args[i].text.c_str());
			return false;
		}
		(isHold ? kt.hold : kt.gap) = cycles;
		i += 1 + n;
	}
	return true;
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
		dbg.usage("guest type \"text\" [hold <duration>] [gap <duration>]");
		return;
	}

	KeyTiming kt = DefaultKeyTiming();
	if (!ParseKeyTiming(dbg, args, 1, kt, true)) return;

	// Convert UTF-8 argument to MacRoman for key lookup
	std::string macRoman = MacRomanFromUTF8(args[0].text);
	if (std::ranges::count(macRoman, '?') != std::ranges::count(args[0].text, '?'))
	{
		dbg.error("\"%s\" has characters that a Mac doesn't have", args[0].text.c_str());
		return;
	}
	for (uint8_t ch : macRoman)
		if (CharToKey(ch).keycode == 0xFF)
		{
			dbg.error("no single key types '%s'", UTF8FromMacRoman({&ch, 1}).c_str());
			return;
		}

	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = NextKeyTime(kt.gap);
	for (uint8_t ch : macRoman)
	{
		const KeySpec ks = CharToKey(ch);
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
		dbg.usage(usage);
		return false;
	}
	size_t next = 0;
	spec = TakeGlued(args, next);
	ks = ParseKeySpec(spec);
	if (ks.keycode == 0xFF)
	{
		dbg.error("unknown key '%s'", spec.c_str());
		return false;
	}
	if (kt) return ParseKeyTiming(dbg, args, next, *kt, false);
	return ExpectEnd(dbg, args, next);
}

void CmdKey(Debugger &dbg, const std::vector<Token> &args)
{
	std::string spec;
	KeySpec ks;
	KeyTiming kt = DefaultKeyTiming();
	if (!ParseKeyArgs(dbg, args,
					  "guest key <keyspec> [hold <duration>]  (e.g. cmd-S, return, "
					  "escape hold 500ms)",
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
	if (!ParseKeyArgs(dbg, args, "guest keydown <keyspec>  (e.g. shift, escape, cmd-Q)", spec, ks,
					  nullptr))
		return;
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = PushPress(NextKeyTime(tick), ks, tick);
	SettleUntil(dbg, t + 3 * tick, ("keydown " + spec).c_str());
}

void CmdKeyUp(Debugger &dbg, const std::vector<Token> &args)
{
	std::string spec;
	KeySpec ks;
	if (!ParseKeyArgs(dbg, args, "guest keyup <keyspec>  (e.g. shift, escape, cmd-Q)", spec, ks,
					  nullptr))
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
	if (args.empty() || args[0].isEnd())
	{
		dbg.usage("guest launch \"path\"");
		return;
	}
	if (!ExpectEnd(dbg, args, 1)) return;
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
		dbg.usage("guest click button \"title\"\n       guest click <x> <y>");
		return;
	}

	int16_t clickH, clickV;

	if (args[0].isWord("button"))
	{
		if (args.size() < 2 || args[1].isEnd())
		{
			dbg.usage("guest click button \"title\"");
			return;
		}
		if (!ExpectEnd(dbg, args, 2)) return;
		auto dlg = guest::readFrontDialog();
		if (!dlg)
		{
			dbg.error("front window is not a dialog");
			return;
		}
		auto *btn = guest::findButton(*dlg, args[1].text);
		if (!btn)
		{
			dbg.error("no button matching \"%s\"", args[1].text.c_str());
			return;
		}
		auto pt = guest::itemCenter(*dlg, *btn);
		clickH = pt.h;
		clickV = pt.v;
		dbg.io().write("click button \"%s\" at (%d,%d)\n", btn->text.c_str(), clickH, clickV);
	}
	else if (args[0].isNumber() && args.size() >= 2 && args[1].isNumber())
	{
		if (!ExpectEnd(dbg, args, 2)) return;
		clickH = static_cast<int16_t>(args[0].numValue);
		clickV = static_cast<int16_t>(args[1].numValue);
		dbg.io().write("click at (%d,%d)\n", clickH, clickV);
	}
	else
	{
		dbg.usage("guest click button \"title\"\n       guest click <x> <y>");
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

// Parse an optional "<x> <y>", the only arguments.  Returns false after an error.
static bool ParseOptionalPoint(Debugger &dbg, const std::vector<Token> &args, bool &given, int &h,
							   int &v)
{
	given = ParsePoint(args, 0, h, v);
	return ExpectEnd(dbg, args, given ? 2 : 0);
}

void CmdMouseDown(Debugger &dbg, const std::vector<Token> &args)
{
	const ScaledCycleCount tick = CyclesPerGuestTick();
	ScaledCycleCount t = g_ict.getCurrent();
	int h = 0, v = 0;
	bool given;
	if (!ParseOptionalPoint(dbg, args, given, h, v)) return;
	char what[64];
	if (given)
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
		dbg.usage("guest mousemove <x> <y>");
		return;
	}
	if (!ExpectEnd(dbg, args, 2)) return;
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
	bool given;
	if (!ParseOptionalPoint(dbg, args, given, h, v)) return;
	char what[64];
	if (given)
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
		dbg.usage("guest drag <x1> <y1> <x2> <y2> [steps]");
		return;
	}
	int steps = 8;
	const bool hasSteps = args.size() > 4 && args[4].isNumber();
	if (hasSteps) steps = std::max(1, static_cast<int>(args[4].numValue));
	if (!ExpectEnd(dbg, args, hasSteps ? 5 : 4)) return;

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
