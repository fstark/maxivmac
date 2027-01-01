/*
	PROGram MAIN.
*/

#include "core/memory_size.h"
#include "core/common.h"

#include "devices/egret.h"
#include "devices/v8.h"
#include "devices/ethernet.h"
#include "devices/via.h"
#include "devices/via2.h"
#include "devices/iwm.h"
#include "devices/scc.h"
#include "devices/rtc.h"
#include "devices/rom.h"
#include "devices/scsi.h"
#include "devices/sony.h"
#include "devices/screen.h"
#include "devices/video.h"
#include "devices/keyboard.h"
#include "devices/pmu.h"
#include "devices/adb.h"
#include "devices/sound.h"
#include "devices/asc.h"
#include "devices/mouse.h"


#include "core/main.h"
#include "core/diag.h"
#include "core/config_loader.h"
#include "config/mac_file.h"
#include "platform/common/keyboard_map.h"
#include "platform/common/tick_timer.h"
#include "platform/sdl_sound.h"
#include "platform/version.h"
#include "util/exit_status.h"
#include "util/stop_signal.h"
#include "util/time_limit.h"
#include "core/saved_pram.h"
#include "core/rig.h"
#include "core/speed.h"
#include "core/machine_config.h"
#include "core/emulator_config.h"
#include "core/ict_scheduler.h"
#include "core/state_recorder.hpp"
#include "core/md5.h"
#include "core/extn_system.h"
#include "launcher/state_file.h"
#include "cpu/cpu.h"
#include "cpu/m68k.h"
#include "cpu/trap_tracer.h"
#include "guest/flush_volumes.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/bp_screen.h"
#include "debugger/cmd_script.h"
#include "debugger/settings.h"
#include "debugger/symbols.h"
#include "lang/type_registry.h"
#include "lang/global_registry.h"

#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

/*
	REPORT_ABNORMAL_ID unused 0x1002 - 0x10FF
*/

ICTScheduler g_ict;

// Process interrupt-button and reset-button requests once per tick.
static void InterruptReset_Update()
{
	SetInterruptButton(false);
	/*
		in case has been set. so only stays set
		for 60th of a second.
	*/

	if (g_wantMacInterrupt)
	{
		SetInterruptButton(true);
		g_wantMacInterrupt = false;
	}
	if (g_wantMacReset)
	{
		g_rig->start();
		g_wantMacReset = false;
	}
}

// Route audio sub-tick to the active sound device.
static void SubTickNotify(int SubTick)
{
	if (g_rig->config().emClassicSnd)
	{
		if (auto *d = g_rig->findDevice<SoundDevice>()) d->subTick(SubTick);
	}
	else if (g_rig->config().emASC)
	{
		if (auto *d = g_rig->findDevice<ASCDevice>()) d->subTick(SubTick);
	}
	else
	{
		UNUSED(SubTick);
	}
}

#define CYCLES_SCALED_PER_TICK (130240UL * g_rig->config().clockMult * kCycleScale)
#define CYCLES_SCALED_PER_SUB_TICK (CYCLES_SCALED_PER_TICK / kNumSubTicks)

static void PollNetwork()
{
	EthernetPoll();
	if (auto *scsi = g_rig->findDevice<SCSIDevice>()) scsi->tick();
}

static uint16_t s_subTickCounter;

// Advance sub-tick counter; reschedule unless final sub-tick.
static void SubTickTaskDo()
{
	SubTickNotify(s_subTickCounter);
	PollNetwork();
	++s_subTickCounter;
	if (s_subTickCounter < (kNumSubTicks - 1))
	{
		/*
			final SubTick handled by SubTickTaskEnd,
			since CYCLES_SCALED_PER_SUB_TICK * kNumSubTicks
			might not equal CYCLES_SCALED_PER_TICK.
		*/

		g_ict.add(kICT_SubTick, CYCLES_SCALED_PER_SUB_TICK);
	}
}

static void SubTickTaskStart()
{
	s_subTickCounter = 0;
	g_ict.add(kICT_SubTick, CYCLES_SCALED_PER_SUB_TICK);
}

static void SubTickTaskEnd()
{
	SubTickNotify(kNumSubTicks - 1);
	PollNetwork();
}

static int s_ticksSinceSecond = 0;

/*
	Begin-of-tick processing: advance the real-time clock,
	poll mouse/keyboard/ADB, fire VBI, update Sony,
	and start the sub-tick chain.
*/
static void SixtiethSecondNotify()
{
	if (g_clockFollowsHost)
	{
		g_curMacDateInSeconds = HostMacSeconds();
	}
	else if (++s_ticksSinceSecond >= 60)
	{
		s_ticksSinceSecond = 0;
		g_curMacDateInSeconds++;
	}
	if (auto *d = g_rig->findDevice<MouseDevice>(); d && !g_rig->isAsleep()) d->update();
	InterruptReset_Update();
	if (g_rig->isAsleep())
	{
		g_rig->findDevice<RTCDevice>()->updateAsleep();
		SavePramAfterChange();
		/* A real one doesn't wake for a disk, a CD or a shared folder, but our user expects a black
		   screen to react */
		const bool hasNewDisk = g_rig->findDevice<SonyDevice>()->hasNewDisk();
		const bool isTime = g_rig->findDevice<PMUDevice>()->isTimeToWake();
		/* To quit or to reboot, the Mac has to write its files first */
		if (isTime || hasNewDisk || g_rig->isWakeWanted() || guest::IsFlushing()) g_rig->wake();
		SubTickTaskStart();
		return;
	}
	if (g_rig->config().emClassicKbrd)
		if (auto *d = g_rig->findDevice<KeyboardDevice>()) d->update();
	if (g_rig->config().emADB)
		if (auto *d = g_rig->findDevice<ADBDevice>()) d->update();

	if (auto *d = g_rig->findDevice<VIA1Device>())
		d->iCA1_PulseNtfy(); /* Vertical Blanking Interrupt */
	if (auto *d = g_rig->findDevice<SonyDevice>()) d->update();

	if (auto *d = g_rig->findDevice<SCCDevice>()) d->serialTick();
	if (auto *d = g_rig->findDevice<RTCDevice>())
	{
		d->interrupt();
		SavePramAfterChange();
	}
	if (g_rig->config().emVidCard)
		if (auto *d = g_rig->findDevice<VideoDevice>()) d->update();
	if (auto *d = g_rig->findDevice<V8Device>()) d->update();
	if (auto *d = g_rig->findDevice<EgretDevice>()) d->update();
	if (auto *d = g_rig->findDevice<PMUDevice>()) d->update();

	SubTickTaskStart();
}

// End-of-tick: flush final sub-tick, update mouse and screen.
static void SixtiethEndNotify()
{
	SubTickTaskEnd();
	if (auto *d = g_rig->findDevice<MouseDevice>()) d->endTickNotify();
	if (auto *d = g_rig->findDevice<ScreenDevice>()) d->endTickNotify();
	// Scripting: check screen breakpoints once per tick
	if (g_debuggerActive)
	{
		CheckScreenBreakpoints();
		CheckScriptTimeouts();
		CheckScriptSignals();
		if (auto *dbg = Debugger::instance()) dbg->pollClient();
	}
	ExitIfStopped();
	CheckTimeLimit();
}

static void SetTimerSlowdown(uint32_t slowdown)
{
	if (auto *d = g_rig->findDevice<VIA1Device>()) d->setTimerSlowdown(slowdown);
	if (auto *d = g_rig->findDevice<VIA2Device>()) d->setTimerSlowdown(slowdown);
}

static bool PlayingStartupSound()
{
	const auto *asc = g_rig->findDevice<ASCDevice>();
	return asc && asc->playingStartupSound();
}

// Allocate RAM, VidROM, and VidMem buffers per machine config.
bool EmulationReserveAlloc()
{
	const auto &cfg = g_rig->config();
	if (!AllocBlock(&g_ram, cfg.ramSize() + RAMSafetyMarginFudge, false)) return false;
	if (cfg.emVidCard)
		if (!AllocBlock(&g_vidROM, cfg.vidROMSize, false)) return false;
	if (cfg.includeVidMem)
		if (!AllocBlock(&g_vidMem, cfg.vidMemSize + RAMSafetyMarginFudge, true)) return false;
	return true;
}

void EmulationFreeAlloc()
{
	free(g_ram);
	g_ram = nullptr;
	free(g_vidROM);
	g_vidROM = nullptr;
	free(g_vidMem);
	g_vidMem = nullptr;
}

/*
	Wire the ICT scheduler to the CPU, register all device
	task handlers, initialize RTC/g_rom/Video, build the
	address space, and start the Mac.
*/
bool InitEmulation()
{
	if (DataDir().empty())
	{
		std::fprintf(
			stderr, "Warning: maxivmac data directory not found (use --datadir=DIR). Looked in:\n");
		for (auto &c : DataDirCandidates(""))
			std::fprintf(stderr, "  %s\n", c.c_str());
		std::fprintf(stderr, "Trap names, low-memory globals and guest text capture are "
							 "unavailable.\n");
	}

	/* Load type definitions for structured memory display (must precede trap defs) */
	{
		auto &tr = g_typeRegistry();
		tr.init({get_vm_byte, get_vm_word, get_vm_long});
		int n = tr.load(DataPath("debug/types.def"));
		int e = tr.loadErrors(DataPath("debug/errors.def"));
		if (n > 0) std::fprintf(stderr, "type_registry: loaded %d types, %d error codes\n", n, e);
	}

	/* Load low-memory global definitions (must follow type registry) */
	{
		int n = g_globalRegistry().load(DataPath("debug/globals.def"), g_typeRegistry());
		if (n > 0) std::fprintf(stderr, "global_registry: loaded %d globals\n", n);
	}

	/* Load external trap definitions for the hierarchical tracer */
	{
		int n = g_trapDefs.load(DataPath("debug/traps.def"));
		int e = g_trapDefs.loadErrors(DataPath("debug/errors.def"));
		if (n > 0) std::fprintf(stderr, "trap_defs: loaded %d traps, %d error codes\n", n, e);
	}

	/* Print symbol counts to the debugger console, now that all registries are loaded */
	if (auto *dbg = Debugger::instance())
	{
		dbg->io().write("Loaded %d trap symbols, %d low-memory globals\n", SymbolsTrapCount(),
						SymbolsGlobalCount());
	}

	/* Wire ICT scheduler to CPU cycle counters */
	g_ict.setCycleAccessors([]() { return g_cpu.getCyclesRemaining(); },
							[](int32_t n) { g_cpu.setCyclesRemaining(n); });

	/* Register ICT task handlers */
	g_ict.registerTask(kICT_SubTick, SubTickTaskDo);
	if (g_rig->config().emClassicKbrd)
	{
		g_ict.registerTask(kICT_Kybd_ReceiveEndCommand,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<KeyboardDevice>())
								   d->receiveEndCommand();
						   });
		g_ict.registerTask(kICT_Kybd_ReceiveCommand,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<KeyboardDevice>())
								   d->receiveCommand();
						   });
	}
	if (g_rig->config().emADB)
		g_ict.registerTask(kICT_ADB_NewState,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<ADBDevice>()) d->doNewState();
						   });
	if (g_rig->config().emV8)
		g_ict.registerTask(kICT_Egret,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<EgretDevice>()) d->doTask();
						   });
	if (g_rig->config().emPMU)
		g_ict.registerTask(kICT_PMU_Task,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<PMUDevice>()) d->doTask();
						   });
	if (g_rig->config().emVIA1)
	{
		g_ict.registerTask(kICT_VIA1_Timer1Check,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<VIA1Device>()) d->doTimer1Check();
						   });
		g_ict.registerTask(kICT_VIA1_Timer2Check,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<VIA1Device>()) d->doTimer2Check();
						   });
	}
	if (g_rig->config().emVIA2)
	{
		g_ict.registerTask(kICT_VIA2_Timer1Check,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<VIA2Device>()) d->doTimer1Check();
						   });
		g_ict.registerTask(kICT_VIA2_Timer2Check,
						   []()
						   {
							   if (auto *d = g_rig->findDevice<VIA2Device>()) d->doTimer2Check();
						   });
	}

	bool ok = true;
	if (ok && g_rig->config().emRTC)
	{
		auto *rtc = g_rig->findDevice<RTCDevice>();
		ok = rtc ? rtc->init() : false;
		if (ok) LoadPram();
	}
	if (ok)
	{
		auto *rom = g_rig->findDevice<ROMDevice>();
		ok = rom ? rom->init() : false;
	}
	if (ok && g_rig->config().emVidCard)
	{
		auto *vid = g_rig->findDevice<VideoDevice>();
		ok = vid ? vid->init() : false;
	}
	if (ok) ok = AddrSpac_Init();
	if (ok)
	{
		g_rig->start();
		return true;
	}
	return false;
}

/*
	Run the CPU for n cycles, interleaving ICT task dispatch.
	Each iteration runs until the next scheduled task, then
	checks and dispatches due tasks before continuing.
*/
static void m68k_go_nCycles_1(uint32_t n)
{
	uint32_t n2;
	ScaledCycleCount StopiCount = g_ict.nextCount + n;
	do
	{
		g_ict.doCurrentTasks();
		n2 = g_ict.doGetNext(n);
		g_ict.nextCount += n2;
		g_cpu.go_nCycles(n2);
		n = static_cast<uint32_t>(StopiCount - g_ict.nextCount);
	} while (n != 0);
}

/*
	At Max speed, how long a tick may keep the host busy.  A tick is due every
	16.6 ms; the rest is left for events, drawing and sound.
*/
static constexpr auto kMaxSpeedBudget = std::chrono::milliseconds(12);

/*
	Emulate one 60 Hz tick: run SixtiethSecondNotify, execute the
	cycle budget, then SixtiethEndNotify.
*/
static void DoEmulateOneTick()
{
	{
		uint32_t NewQuietTime = g_quietTime + 1;

		if (NewQuietTime > g_quietTime)
		{
			/* if not overflow */
			g_quietTime = NewQuietTime;
		}
	}
	{
		uint32_t NewQuietSubTicks = g_quietSubTicks + kNumSubTicks;

		if (NewQuietSubTicks > g_quietSubTicks)
		{
			/* if not overflow */
			g_quietSubTicks = NewQuietSubTicks;
		}
	}

	SixtiethSecondNotify();

	m68k_go_nCycles_1(CYCLES_SCALED_PER_TICK);

	SixtiethEndNotify();
}

/*
	Run extra sub-ticks for the speed multiplier (anything over 1x), and return
	how many.
*/
static uint32_t DoEmulateExtraTime(std::chrono::steady_clock::time_point tickStart)
{
	uint32_t done = 0;
	auto moreToDo = [tickStart, &done]()
	{
		if (g_speed == kMaxSpeed)
			return std::chrono::steady_clock::now() - tickStart < kMaxSpeedBudget;
		return done < kNumSubTicks * (g_speed - 1u);
	};

	while (moreToDo())
	{
		uint32_t NewQuietSubTicks = g_quietSubTicks + 1;

		if (NewQuietSubTicks > g_quietSubTicks)
		{
			/* if not overflow */
			g_quietSubTicks = NewQuietSubTicks;
		}
		m68k_go_nCycles_1(CYCLES_SCALED_PER_SUB_TICK);
		++done;
	}
	return done;
}

void RunEmulatedTicksToTrueTime()
{
	/* Run exactly one tick plus its extra-time sub-ticks (speed
	   multiplier).  The backend calls this once per tick; there
	   is no catch-up loop.  If the host falls behind wall-clock
	   time, ticks are simply dropped. */

	static MaxSpeedTimers maxSpeedTimers;

	const auto tickStart = std::chrono::steady_clock::now();
	const uint8_t speed = PlayingStartupSound() ? 1 : g_speed;
	const uint32_t slowdown = speed == kMaxSpeed ? maxSpeedTimers.slowdown() : speed;
	SetTimerSlowdown(slowdown);
	DoEmulateOneTick();
	if (speed != 1 && !PlayingStartupSound()) /* it may have just started */
	{
		const uint32_t extra = DoEmulateExtraTime(tickStart);
		if (speed == kMaxSpeed)
			maxSpeedTimers.tickDone(slowdown, 1 + static_cast<double>(extra) / kNumSubTicks);
	}

	DoneWithDrawingForTick();
}

/* MainEventLoop has been removed — the backend now drives the loop. */

static std::unique_ptr<Rig> s_rig;
static LaunchConfig s_launchConfig;
static MachineConfig s_machineConfig;
static EmulatorConfig s_emulatorConfig;

const LaunchConfig &GetLaunchConfig()
{
	return s_launchConfig;
}

// FReD: this is extrelemy error-prone. We need to come with a better way to make sure we have
// arguments lost. It seems logical at some point that both ways (the commmand line and the
// selector) should have the exact same configuration elements without having to make sure we
// copy/past/update several places.
/* When booted from a .mac file, remember the System version the guest INIT
   reports, so the launcher can draw the right desktop in the icon. */
static void rememberGuestSystem()
{
	if (s_launchConfig.macFilePath.empty()) return;
	SetInitIdentListener(
		[](const InitInfo &info)
		{
			NoteSystemVersion(s_launchConfig.macFilePath,
							  static_cast<uint16_t>(info.systemVersion()));
		});
}

/* When verifying, the machine is the one the golden file was recorded on */
static void UseGoldenModel(const StateRecorder::HeaderInfo &golden)
{
	if (s_launchConfig.modelExplicit) return; /* the recorder refuses another one */
	s_launchConfig.model = static_cast<MacModel>(golden.modelId);
	s_launchConfig.modelExplicit = true;
}

/* Before the machine is configured */
static void UseGoldenScreen(const StateRecorder::HeaderInfo &golden)
{
	s_launchConfig.screenW = golden.screenWidth;
	s_launchConfig.screenH = golden.screenHeight;
	s_launchConfig.screenDepth = golden.screenDepth;
}

static void UseGoldenSettings(const StateRecorder::HeaderInfo &golden)
{
	SetMemory(s_machineConfig, golden.ramSize / 1024);
	s_emulatorConfig.speed = golden.speed; /* where g_speed comes from */
	g_skipThrottle = true;
}

/* Set up what --record, --verify and --trace ask for on the configured machine */
static void StartRecorder()
{
	StateRecorder::Config rc;

	if (!s_launchConfig.recordPath.empty())
	{
		rc.mode = RecorderMode::Record;
		rc.goldenPath = s_launchConfig.recordPath;
	}
	if (!s_launchConfig.verifyPath.empty())
	{
		rc.mode = RecorderMode::Verify;
		rc.goldenPath = s_launchConfig.verifyPath;
	}

	if (!s_launchConfig.tracePath.empty())
	{
		rc.textLog = TextLog::CpuAndIo;
		rc.textPath = s_launchConfig.tracePath;
	}
	if (!s_launchConfig.traceCpuPath.empty())
	{
		rc.textLog = TextLog::CpuOnly;
		rc.textPath = s_launchConfig.traceCpuPath;
	}

	if (rc.mode == RecorderMode::Off && rc.textLog == TextLog::None) return;

	if (s_launchConfig.snapshotInterval > 0) rc.snapshotInterval = s_launchConfig.snapshotInterval;
	if (s_launchConfig.maxInstructions > 0) rc.maxInstructions = s_launchConfig.maxInstructions;

	rc.modelId = static_cast<uint32_t>(s_launchConfig.model);
	rc.speed = s_emulatorConfig.speed;
	rc.ramSize = s_machineConfig.ramSize();
	rc.screenWidth = s_machineConfig.screenWidth;
	rc.screenHeight = s_machineConfig.screenHeight;
	rc.screenDepth = s_machineConfig.screenDepth;

	// Hash ROM file
	std::string resolvedRom =
		ResolveRomPath(s_launchConfig.romPath, s_launchConfig.model, s_launchConfig.romDir);
	if (!resolvedRom.empty()) md5_file(resolvedRom.c_str(), rc.romHash);
	// Hash first disk
	if (!s_launchConfig.diskPaths.empty())
		md5_file(s_launchConfig.diskPaths[0].c_str(), rc.diskHash);

	if (!g_recorder.init(rc))
	{
		std::fprintf(stderr, "StateRecorder init failed, aborting.\n");
		std::exit(kExitCannotStart);
	}
}

/* Create the machine of s_launchConfig, however it was chosen: command line,
   .mac file or launcher */
static void CreateMachine()
{
	const bool verify = !s_launchConfig.verifyPath.empty();
	StateRecorder::HeaderInfo golden;
	if (verify)
	{
		if (!StateRecorder::readHeader(s_launchConfig.verifyPath, golden))
		{
			std::fprintf(stderr, "Cannot read golden file header, aborting.\n");
			std::exit(kExitCannotStart);
		}
		UseGoldenModel(golden);
		UseGoldenScreen(golden);
	}

	s_machineConfig = BuildMachineConfig(s_launchConfig);
	if (s_launchConfig.driveCount) g_driveCount = s_launchConfig.driveCount;
	if (verify) UseGoldenSettings(golden);
	if (const std::string problem =
			ScreenProblem(s_machineConfig.model, s_machineConfig.screenWidth, s_machineConfig.screenHeight,
						  s_launchConfig.videoMemoryKB);
		!problem.empty())
	{
		std::fprintf(stderr, "Error: %s\n", problem.c_str());
		std::exit(kExitBadOption);
	}
	StartRecorder();

	s_rig = std::make_unique<Rig>(s_machineConfig);
	s_rig->init();
}

void SetLaunchConfig(const LaunchConfig &lc)
{
	/* Merge the machine chosen in the launcher or a .mac file onto the command
	   line, which wins: it was typed for this run. */
	s_launchConfig.model = lc.model;
	s_launchConfig.modelExplicit = lc.modelExplicit;
	if (s_launchConfig.romPath.empty()) s_launchConfig.romPath = lc.romPath;
	if (s_launchConfig.memoryKB == 0) s_launchConfig.memoryKB = lc.memoryKB;
	if (s_launchConfig.driveCount == 0) s_launchConfig.driveCount = lc.driveCount;
	if (!s_launchConfig.speed) s_launchConfig.speed = lc.speed;
	/* Disks and shared folders given on the command line come after the machine's own */
	auto putFirst = [](std::vector<std::string> &all, const std::vector<std::string> &own)
	{ all.insert(all.begin(), own.begin(), own.end()); };
	putFirst(s_launchConfig.diskPaths, lc.diskPaths);
	s_launchConfig.boxPaths = lc.boxPaths;
	s_launchConfig.insertsAskedDisk = lc.insertsAskedDisk;
	putFirst(s_launchConfig.sharedDirs, lc.sharedDirs);
	putFirst(s_launchConfig.disksToDiscard, lc.disksToDiscard);
	for (size_t id = 0; id < lc.scsiDevices.size(); id++)
		if (s_launchConfig.scsiDevices[id].empty()) s_launchConfig.scsiDevices[id] = lc.scsiDevices[id];
	if (s_launchConfig.screenW == 0) /* --screen gives all three */
	{
		s_launchConfig.screenW = lc.screenW;
		s_launchConfig.screenH = lc.screenH;
		s_launchConfig.screenDepth = lc.screenDepth;
		s_launchConfig.isMonitorGray = lc.isMonitorGray;
	}
	s_launchConfig.multipleScan = lc.multipleScan;
	if (s_launchConfig.videoMemoryKB == 0) s_launchConfig.videoMemoryKB = lc.videoMemoryKB;
	if (s_launchConfig.serialA.empty()) s_launchConfig.serialA = lc.serialA;
	if (s_launchConfig.serialB.empty()) s_launchConfig.serialB = lc.serialB;
	if (lc.ethernet) s_launchConfig.ethernet = true;
	if (s_launchConfig.netRedirs.empty()) s_launchConfig.netRedirs = lc.netRedirs;
	if (!lc.macFilePath.empty()) s_launchConfig.macFilePath = lc.macFilePath;
	if (s_launchConfig.title.empty()) s_launchConfig.title = lc.title;
	if (!s_launchConfig.overlayKey) s_launchConfig.overlayKey = lc.overlayKey;
	rememberGuestSystem();

	s_emulatorConfig = BuildEmulatorConfig(s_launchConfig);
	CreateMachine();
}

void SetMachinePath(const std::string &macPath)
{
	s_launchConfig.macFilePath = macPath;
}

const EmulatorConfig &GetEmulatorConfig()
{
	return s_emulatorConfig;
}

EmulatorConfig &GetEmulatorConfigMut()
{
	return s_emulatorConfig;
}

static void ApplyDiagFlags(const std::string &flags)
{
	if (flags.empty()) return;
	if (flags == "all")
	{
		Diag().setAll(true);
		return;
	}
	std::string list = flags;
	size_t pos = 0;
	while (pos < list.size())
	{
		size_t comma = list.find(',', pos);
		if (comma == std::string::npos) comma = list.size();
		std::string name = list.substr(pos, comma - pos);
		DiagSubsystem s;
		if (DiagConfig::fromName(name.c_str(), s))
			Diag().set(s, true);
		else
		{
			fprintf(stderr, "Error: unknown diag subsystem '%s'\n", name.c_str());
			std::exit(kExitBadOption);
		}
		pos = comma + 1;
	}
}

/*
	Parse CLI args and set up non-model-dependent state.
	When a model is known (--model or --verify), also creates the Rig.
	When no model is specified, the Rig is created later by
	SetLaunchConfig() after the user picks one in the selector.
*/
void ProgramEarlyInit(int argc, char *argv[])
{
	/* Intercept "debug" subcommand before normal arg parsing */
	if (argc >= 2 && std::strcmp(argv[1], "debug") == 0)
		std::exit(DebugClientMain(argc - 1, argv + 1));

	s_launchConfig = ParseCommandLine(argc, argv);
	if (!s_launchConfig.dataDir.empty()) SetDataDirOverride(s_launchConfig.dataDir);
	if (!s_launchConfig.userDir.empty()) SetUserDataDirOverride(s_launchConfig.userDir);
	s_emulatorConfig = BuildEmulatorConfig(s_launchConfig);
	if (s_launchConfig.unthrottled) g_skipThrottle = true;
	if (s_launchConfig.timeLimit) StartTimeLimit(s_launchConfig.timeLimit);

	/* Apply --diag= early so device init can log */
	ApplyDiagFlags(s_launchConfig.diagSubsystems);

	if (s_launchConfig.modelExplicit && !s_launchConfig.macFilePath.empty())
	{
		fprintf(stderr, "Error: --model and a .mac file cannot be used together\n");
		std::exit(kExitBadOption);
	}

	if (s_launchConfig.showVersion)
	{
		std::printf("maxivmac %s\n", kMaxivmacVersion);
		std::exit(0);
	}

	if (s_launchConfig.help)
	{
		PrintUsage(argv[0]);
		// Help flag will be checked by caller to exit early
	}

	/* Set up instruction-logging window from CLI args */
	if (s_launchConfig.logCount > 0)
	{
		g_logStart = s_launchConfig.logStart;
		g_logEnd = s_launchConfig.logStart + s_launchConfig.logCount;
	}

	/* Initialize debugger if requested */
	if (s_launchConfig.debugger)
	{
		Debugger::create();
		g_debuggerActive = true;
	}
	else if (!s_launchConfig.debugServerPath.empty())
	{
#ifndef _WIN32
		auto path = s_launchConfig.debugServerPath;
		if (path == "auto") path = "/tmp/maxivmac-dbg-" + std::to_string(getpid()) + ".sock";
		int listenFd = CreateListenSocket(path);
		if (listenFd < 0) std::exit(kExitCannotStart);
		std::fprintf(stderr, "debugserver: listening on %s\n", path.c_str());
		Debugger::create(CreateSocketIO(listenFd).release());
		g_runInBackground = true; /* the client's window is in front, not ours */
		g_debuggerActive = true;
#else
		std::fprintf(stderr, "Debug server is not supported on Windows.\n");
		std::exit(kExitBadOption);
#endif
	}

	/* A .mac file or the launcher gives the machine later: see SetLaunchConfig().
	   Alone, --verify takes the model from the golden file. */
	const bool fromGolden =
		!s_launchConfig.verifyPath.empty() && s_launchConfig.macFilePath.empty();
	if (s_launchConfig.modelExplicit || fromGolden) CreateMachine();
}

void ProgramCleanup()
{
	s_rig.reset();
}

bool ProgramMain()
{
	if (!InitEmulation()) return false;

	if (s_launchConfig.traceTraps)
	{
		g_tracer.addAllTraps();
		g_tracer.enable(true);
	}

	/* Apply --diag= subsystem flags (may re-apply; idempotent) */
	ApplyDiagFlags(s_launchConfig.diagSubsystems);

	if (s_launchConfig.diskCost)
	{
		if (auto *d = g_rig->findDevice<SonyDevice>()) d->setDiskCost(*s_launchConfig.diskCost);
		SettingSetString("disk-cost", FormatDiskCost(*s_launchConfig.diskCost));
	}

	if (!s_launchConfig.audioOutPath.empty() && !SoundRecordTo(s_launchConfig.audioOutPath))
	{
		std::fprintf(stderr, "Error: cannot write to '%s'\n", s_launchConfig.audioOutPath.c_str());
		return false;
	}

	/* Execute startup debug scripts (after registries so trap names resolve) */
	if (auto *dbg = Debugger::instance())
	{
		/* Without a prompt to return to, the emulator ends with its scripts */
		if (!s_launchConfig.dbgScripts.empty() && !s_launchConfig.explicitDebugger &&
			s_launchConfig.debugServerPath.empty())
			dbg->setScriptMode(true);
		InstallScriptSignalHandlers(dbg->scriptMode());
		if (!s_launchConfig.dbgScripts.empty()) dbg->runScripts(s_launchConfig.dbgScripts);
	}

	return true;
}
