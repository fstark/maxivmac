/*
	stop_signal.cpp — signals that ask the program to end
*/

#include "util/stop_signal.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

static std::atomic<int> s_signal = 0;
static_assert(std::atomic<int>::is_always_lock_free, "used in signal handlers");

static void OnStopSignal(int sig)
{
	if (s_signal.exchange(sig) == 0)
	{
#ifdef _WIN32
		std::signal(sig, OnStopSignal); // it went back to the default
#endif
		return;
	}
	std::signal(sig, SIG_DFL);
	std::raise(sig);
}

#ifdef _WIN32

/* Closing the console, or the session.  Windows ends the program when this returns, or
   after a few seconds: it runs in a thread of its own, so let the main one finish. */
static BOOL WINAPI OnConsoleEvent(DWORD event)
{
	if (event != CTRL_CLOSE_EVENT && event != CTRL_LOGOFF_EVENT && event != CTRL_SHUTDOWN_EVENT)
		return FALSE;
	s_signal = SIGTERM;
	Sleep(INFINITE);
	return TRUE;
}

static void InstallHandler(int sig)
{
	const auto before = std::signal(sig, OnStopSignal);
	if (before != SIG_DFL && before != SIG_ERR) std::signal(sig, before);
}

void InstallStopSignals()
{
	InstallHandler(SIGINT);
	InstallHandler(SIGTERM);
	SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
}

#else

static void InstallHandler(int sig)
{
	struct sigaction sa = {};
	if (sigaction(sig, nullptr, &sa) != 0 || sa.sa_handler != SIG_DFL) return;
	sa = {};
	sa.sa_handler = OnStopSignal;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;
	sigaction(sig, &sa, nullptr);
}

void InstallStopSignals()
{
	for (const int sig : {SIGINT, SIGTERM, SIGHUP})
		InstallHandler(sig);
}

#endif

void ExitIfStopped()
{
	const int sig = s_signal;
	if (sig == 0) return;
	std::fprintf(stderr, "Stopped by signal %d\n", sig);
	std::exit(128 + sig);
}
