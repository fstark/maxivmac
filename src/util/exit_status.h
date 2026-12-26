/*
	exit_status.h — how the program ended, for the shell or test that started it

	Documented in docs/features/SCRIPTING.md.  A script gives its own with "exit N".
*/
#pragma once

enum ExitStatus : int
{
	kExitOk = 0,
	kExitFailed = 1,	  // the script, --verify or the Mac's own test failed
	kExitBadOption = 2,	  // the command line is wrong
	kExitCannotStart = 3, // a ROM, a disk or another file can't be used
	kExitWaitExpired = 4, // a "wait" of the script timed out
	kExitTimeLimit = 124, // --time-limit, as the "timeout" command does
};
