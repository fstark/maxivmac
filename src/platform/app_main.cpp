/*
	app_main.cpp — unified entry point

	Without a machine, the launcher, which starts each Mac in its own process.  With one, that
	Mac: in a window, or without one for --headless and --verify.
*/

#include "platform/imgui_backend.h"
#include "platform/headless_backend.h"
#include "platform/emulator_shell.h"
#include "platform/launcher_app.h"
#include "platform/ui_script.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "debugger/cmd_script.h"
#include "launcher/machine_text.h"
#include "launcher/running_macs.h"
#include "util/exit_status.h"
#include "util/stop_signal.h"

/* Why the Mac can't start: on the launcher's card, or in the terminal */
static bool Refuse(const std::string &problem)
{
	if (!ReportProblem(problem)) fprintf(stderr, "%s\n", problem.c_str());
	return false;
}

/* Take the machine from the .mac file of the command line */
static bool UseMacFile(const LaunchConfig &lc)
{
	MacFileEntry entry;
	std::string err;
	if (!ParseMacFile(lc.macFilePath, entry, err)) return Refuse(err);
	const std::string dataDir = DataDir();
	ValidateMacEntry(entry, dataDir);
	if (!entry.romAvailable && lc.romPath.empty()) /* --rom replaces the usual one */
		return Refuse(lc.macFilePath + ": " + entry.validationError);

	/* The drives go by the image: both would forget the changes */
	if (const std::string problem = TwiceProblem(entry, dataDir); !lc.discardDisks && !problem.empty())
		return Refuse(problem);

	/* Several can try a template at the same time */
	if (!lc.discardDisks && !IsTemplate(entry.filePath) && !ClaimMachine(entry.filePath))
	{
		if (!lc.headless) AskMac(RunningMac(entry.filePath).value_or(0), MacRequest::Show);
		return Refuse('"' + entry.name + "\" is already on.");
	}
	SetLaunchConfig(LaunchConfigFromMacEntry(entry, dataDir));
	return true;
}

static bool StartMac(EmulatorShell &shell, int argc, char **argv)
{
	const LaunchConfig &lc = GetLaunchConfig();
	if (!lc.macFilePath.empty() && !UseMacFile(lc)) return false;
	if (shell.init(argc, argv))
	{
		ReportStarted();
		if (!lc.headless && !lc.macFilePath.empty()) NoteUsed(lc.macFilePath);
		return true;
	}
	shell.shutdown(); // shows the reason
	(void)ReportProblem("It can't start, for a reason that only the terminal shows.");
	return false;
}

int main(int argc, char **argv)
{
	ProgramEarlyInit(argc, argv);
	const LaunchConfig &lc = GetLaunchConfig();
	if (lc.help) return 0;
	InstallStopSignals(); /* before SDL, which would only see some of them */

	if (!lc.uiScriptPath.empty())
		if (const std::string problem = UiScript::get().load(lc.uiScriptPath); !problem.empty())
		{
			fprintf(stderr, "Error: --ui-script: %s\n", problem.c_str());
			return kExitBadOption;
		}

	const bool hasMachine = lc.modelExplicit || !lc.macFilePath.empty();
	if (lc.headless && !hasMachine)
	{
		fprintf(stderr, "Error: --headless needs a machine: give --model=MODEL or a .mac file\n");
		return kExitBadOption;
	}
	if (!hasMachine)
	{
		const int status = RunLauncher({argv + 1, argv + argc});
		ProgramCleanup();
		return status;
	}

	/* Pick backend based on runtime flags */
	ImGuiBackend imguiBackend;
	HeadlessBackend headlessBackend;
	PlatformBackend &backend = lc.headless ? static_cast<PlatformBackend &>(headlessBackend)
										   : static_cast<PlatformBackend &>(imguiBackend);
	EmulatorShell shell(&backend);
	if (!StartMac(shell, argc, argv))
	{
		ProgramCleanup();
		return kExitCannotStart;
	}

	backend.runLoop();
	CheckScriptQuit();

	shell.shutdown();
	ProgramCleanup();
	return 0;
}
