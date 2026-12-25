/*
	checkpoint.h — Going back to an earlier state of the whole emulator.

	A checkpoint is a process.  Taking one forks: the parent keeps the state as it
	was, and the child runs on.  To go back, the child ends and the parent forks
	another one.  So nothing has to know how to save itself, but there must be no
	other threads: headless only.  The one of --time-limit is started again.

	The parent (the keeper) has the process id that was started.  It passes signals
	on to its child, and exits as the child does.  A checkpoint taken by the child
	makes it the keeper of another one.
*/
#pragma once

#include <functional>
#include <string>
#include <vector>

/* What the process that goes back tells the one that takes over */
struct Handover
{
	std::string state;
	int fd = -1; // an open file for it, or -1
};

enum class CheckpointResult
{
	Failed,	 // error is set
	Taken,	 // running on
	Restored // back here: handover is set
};

/// Returns once for every time the state is needed.
/// inKeeper: runs in the parent after the first fork, to let go of what the child has.
CheckpointResult TakeCheckpoint(const std::string &name, const std::function<void()> &inKeeper,
								Handover &handover, std::string &error);

/// Names of the checkpoints that can be restored, the latest last.
const std::vector<std::string> &Checkpoints();

/// Go back to the latest checkpoint of that name, which must exist.
[[noreturn]] void RestoreCheckpoint(const std::string &name, const Handover &handover);

/// True if the keeper was killed: there is nobody to answer to any more.
bool CheckpointKeeperGone();
