/*
	time_limit.cpp — stops the program after a limited time (--time-limit)
*/

#include "util/time_limit.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace std::chrono_literals;

static std::atomic<unsigned> s_seconds = 0;
static std::atomic<bool> s_reached = false;
static std::atomic<bool> s_reported = false;

// _Exit, as the main thread is still running: nothing may be cleaned up under it
static void EndAfter(std::chrono::seconds delay)
{
	std::this_thread::sleep_for(delay);
	std::_Exit(kTimeLimitStatus);
}

static void Watch(unsigned seconds)
{
	std::this_thread::sleep_for(std::chrono::seconds(seconds));
	s_reached = true;
	std::this_thread::sleep_for(2s);
	// Even if the message can't be printed, because nobody reads our output
	std::thread(EndAfter, 1s).detach();
	ReportTimeLimit("");
	EndAfter(0s);
}

void StartTimeLimit(unsigned seconds)
{
	s_seconds = seconds;
	std::thread(Watch, seconds).detach();
}

bool TimeLimitReached()
{
	return s_reached;
}

void ReportTimeLimit(const char *detail)
{
	if (s_reported.exchange(true)) return;
	std::fprintf(stderr, "TIME LIMIT (%u s)%s\n", s_seconds.load(), detail);
	std::fflush(stderr);
}
