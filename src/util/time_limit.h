/*
	time_limit.h — stops the program after a limited time (--time-limit)
*/
#pragma once

// Exit status, as the "timeout" command does
static constexpr int kTimeLimitStatus = 124;

// After this many seconds of real time, TimeLimitReached() becomes true, for the main
// thread to stop the program cleanly.  If it hasn't done so 2 seconds later, it is
// blocked, for instance at a prompt: the program then ends at once.
void StartTimeLimit(unsigned seconds);

// Around a fork, which copies only the calling thread: the process that waits stops
// watching, and the one that runs on goes on with the time that is left.
// Nothing happens without a time limit.
void PauseTimeLimit();
void ResumeTimeLimit();

bool TimeLimitReached();

// Print "TIME LIMIT (30 s)<detail>".  Only the first call prints.
void ReportTimeLimit(const char *detail);
