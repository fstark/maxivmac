/*
	time_limit.cpp — stops the program after a limited time (--time-limit)
*/

#include "util/time_limit.h"
#include "util/exit_status.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#ifndef _WIN32
#include <csignal>
#endif

using namespace std::chrono_literals;

static std::atomic<unsigned> s_seconds = 0;
static std::chrono::steady_clock::time_point s_end;
static std::atomic<bool> s_watching = false;
static std::atomic<bool> s_reached = false;
static std::atomic<bool> s_reported = false;
static std::atomic<void (*)()> s_cleanup = nullptr;

// _Exit, as the main thread is still running: nothing else may be cleaned up under it
static void EndAfter(std::chrono::seconds delay)
{
	std::this_thread::sleep_for(delay);
	if (const auto cleanup = s_cleanup.load(); cleanup != nullptr) cleanup();
	std::_Exit(kExitTimeLimit);
}

static void Watch()
{
	std::this_thread::sleep_until(s_end);
	if (!s_watching) return;
	s_reached = true;
	std::this_thread::sleep_for(2s);
	// Even if the message can't be printed, because nobody reads our output
	std::thread(EndAfter, 1s).detach();
	ReportTimeLimit("");
	EndAfter(0s);
}

// Signals are for the main thread: they must interrupt what it waits for
static void StartWatching()
{
	s_watching = true;
#ifndef _WIN32
	sigset_t all, before;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &before);
#endif
	std::thread(Watch).detach();
#ifndef _WIN32
	pthread_sigmask(SIG_SETMASK, &before, nullptr);
#endif
}

void StartTimeLimit(unsigned seconds)
{
	s_seconds = seconds;
	s_end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
	StartWatching();
}

void PauseTimeLimit()
{
	s_watching = false;
}

void ResumeTimeLimit()
{
	if (s_seconds != 0) StartWatching();
}

void SetTimeLimitCleanup(void (*cleanup)())
{
	s_cleanup = cleanup;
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
