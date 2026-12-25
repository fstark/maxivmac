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

bool TimeLimitReached();

// Print "TIME LIMIT (30 s)<detail>".  Only the first call prints.
void ReportTimeLimit(const char *detail);
