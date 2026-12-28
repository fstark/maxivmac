/*
	running_macs.h — several Macs at once

	Each Mac is a process of its own.  The launcher only asks three things here: start this
	machine, show it, and is it on?  They talk through small files in <UserDataDir>/running.
	See docs/specs/machines/DESIGN.md.
*/

#pragma once

#include "launcher/machine_lock.h"

#include <chrono>
#include <string>
#include <string_view>
#include <vector>

/* ── For the process of a Mac ─────────────────────────── */

enum class MacRequest
{
	None,
	Show, // bring the window to the front
	Edit  // and open the edit panel
};
// What the launcher asked since the last call
MacRequest TakeMacRequest();

// For the launcher that started this process with --report-to=FILE.  Only the first report
// counts.  False if there is no launcher to tell.
bool ReportStarted();
bool ReportProblem(const std::string &problem);

/* ── For the launcher ─────────────────────────────────── */

// Asks it, and lets it come to the front
void AskMac(int processID, MacRequest request);

// A machine that was started, until it runs or fails
class StartingMac
{
public:
	// In a process that goes on without us.  "options" come before the machine.
	static StartingMac start(const std::string &macPath, const std::vector<std::string> &options);

	enum class State
	{
		Starting,
		Runs,
		Failed
	};
	State poll();
	const std::string &macPath() const { return macPath_; }
	int processID() const { return processID_; } // once it runs
	// Why it failed.  Empty if the user chose not to go on.
	const std::string &problem() const { return problem_; }

private:
	std::string macPath_, report_, problem_;
	State state_ = State::Starting;
	int processID_ = 0;
	std::chrono::steady_clock::time_point started_;
};
