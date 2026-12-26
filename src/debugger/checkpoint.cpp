/*
	checkpoint.cpp — Checkpoints as processes.  See checkpoint.h.
*/
#include "debugger/checkpoint.h"

#ifdef _WIN32

#include <cstdlib>

CheckpointResult TakeCheckpoint(const std::string &, const std::function<void()> &, Handover &,
								std::string &error)
{
	error = "checkpoints are not available on Windows";
	return CheckpointResult::Failed;
}

const std::vector<std::string> &Checkpoints()
{
	static const std::vector<std::string> none;
	return none;
}

void RestoreCheckpoint(const std::string &, const Handover &)
{
	std::abort();
}

bool CheckpointKeeperGone()
{
	return false;
}

#else

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static std::vector<std::string> s_names; // of this process's keepers, outermost first
static int s_toKeeper = -1;
static pid_t s_keeper = 0;

/* ── Messages ─────────────────────────────────────────── */

/* The name and the state, each after its length; the file goes with the first byte.
   Returns once the file has arrived: macOS may shut down a socket that nobody has
   open while it is on its way, and the caller exits next. */
static void SendRestore(int to, const std::string &name, const Handover &h)
{
	std::string text;
	for (const auto *s : {&name, &h.state})
	{
		const auto size = static_cast<uint32_t>(s->size());
		text.append(reinterpret_cast<const char *>(&size), sizeof(size));
		text += *s;
	}

	struct iovec part = {text.data(), 1};
	struct msghdr msg = {};
	msg.msg_iov = &part;
	msg.msg_iovlen = 1;
	alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
	if (h.fd >= 0)
	{
		msg.msg_control = control;
		msg.msg_controllen = sizeof(control);
		struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		std::memcpy(CMSG_DATA(c), &h.fd, sizeof(int));
	}
	while (sendmsg(to, &msg, 0) < 0 && errno == EINTR)
		;
	for (size_t sent = 1; sent < text.size();)
	{
		const ssize_t n = send(to, text.data() + sent, text.size() - sent, 0);
		if (n > 0)
			sent += static_cast<size_t>(n);
		else if (errno != EINTR)
			break;
	}
	char arrived;
	while (h.fd >= 0 && read(to, &arrived, 1) < 0 && errno == EINTR)
		;
}

/* Wait until the child ends or wants to go back.  False if it just ended. */
static bool ReceiveRestore(int from, std::string &name, Handover &h)
{
	h = {};
	std::string text;
	for (;;)
	{
		char buf[4096];
		struct iovec part = {buf, sizeof(buf)};
		alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))];
		struct msghdr msg = {};
		msg.msg_iov = &part;
		msg.msg_iovlen = 1;
		msg.msg_control = control;
		msg.msg_controllen = sizeof(control);
		const ssize_t n = recvmsg(from, &msg, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		for (auto *c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c))
			if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
			{
				std::memcpy(&h.fd, CMSG_DATA(c), sizeof(int));
				(void)!write(from, "", 1); /* SendRestore waits for it */
			}
		text.append(buf, static_cast<size_t>(n));
	}

	size_t pos = 0;
	for (auto *s : {&name, &h.state})
	{
		uint32_t size = 0;
		if (text.size() - pos < sizeof(size)) return false;
		std::memcpy(&size, text.data() + pos, sizeof(size));
		pos += sizeof(size);
		if (text.size() - pos < size) return false;
		*s = text.substr(pos, size);
		pos += size;
	}
	return true;
}

/* ── Signals ──────────────────────────────────────────── */

static constexpr std::array kPassedOn = {SIGINT, SIGTERM, SIGHUP, SIGUSR1};
static volatile pid_t s_child = 0;

static void PassOn(int sig)
{
	const int saved = errno;
	if (s_child > 0) kill(s_child, sig);
	errno = saved;
}

/* Exit the way the child did */
[[noreturn]] static void ExitLike(int status)
{
	if (WIFEXITED(status)) _exit(WEXITSTATUS(status));
	const int sig = WTERMSIG(status);
	for (int passed : kPassedOn)
		if (sig == passed)
		{
			std::signal(sig, SIG_DFL);
			raise(sig);
		}
	_exit(128 + sig);
}

/* ── Checkpoints ──────────────────────────────────────── */

CheckpointResult TakeCheckpoint(const std::string &name, const std::function<void()> &inKeeper,
								Handover &handover, std::string &error)
{
	std::array<struct sigaction, kPassedOn.size()> own{};
	sigset_t passedOn, before;
	sigemptyset(&passedOn);
	for (int sig : kPassedOn)
		sigaddset(&passedOn, sig);

	for (bool first = true;; first = false)
	{
		int ends[2];
		if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0)
		{
			if (!first) _exit(1);
			error = std::string("cannot take a checkpoint: ") + std::strerror(errno);
			return CheckpointResult::Failed;
		}
		std::fflush(nullptr); /* or both would write what is waiting */
		sigprocmask(SIG_BLOCK, &passedOn, &before);
		const pid_t pid = fork();
		if (pid < 0)
		{
			sigprocmask(SIG_SETMASK, &before, nullptr);
			close(ends[0]);
			close(ends[1]);
			error = std::string("cannot take a checkpoint: ") + std::strerror(errno);
			if (first) return CheckpointResult::Failed;
			std::fprintf(stderr, "%s\n", error.c_str());
			_exit(1);
		}

		if (pid == 0)
		{
			close(ends[0]);
			if (s_toKeeper >= 0) close(s_toKeeper); /* that is the keeper's own way back */
			s_toKeeper = ends[1];
			s_keeper = getppid();
			s_names.push_back(name);
			if (!first)
				for (size_t i = 0; i < kPassedOn.size(); ++i)
					sigaction(kPassedOn[i], &own[i], nullptr);
			sigprocmask(SIG_SETMASK, &before, nullptr);
			return first ? CheckpointResult::Taken : CheckpointResult::Restored;
		}

		close(ends[1]);
		s_child = pid;
		if (first)
		{
			struct sigaction sa = {};
			sa.sa_handler = PassOn;
			sigemptyset(&sa.sa_mask);
			for (size_t i = 0; i < kPassedOn.size(); ++i)
				sigaction(kPassedOn[i], &sa, &own[i]);
			inKeeper();
		}
		else if (handover.fd >= 0)
			close(handover.fd);
		sigprocmask(SIG_SETMASK, &before, nullptr);

		std::string wanted;
		const bool goBack = ReceiveRestore(ends[0], wanted, handover);
		close(ends[0]);
		int status = 0;
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		s_child = 0;
		if (!goBack) ExitLike(status);
		if (wanted != name)
		{
			/* An earlier one: this checkpoint is gone */
			SendRestore(s_toKeeper, wanted, handover);
			_exit(0);
		}
	}
}

const std::vector<std::string> &Checkpoints()
{
	return s_names;
}

void RestoreCheckpoint(const std::string &name, const Handover &handover)
{
	std::fflush(nullptr);
	SendRestore(s_toKeeper, name, handover);
	_exit(0); /* without cleaning up: the emulator goes on */
}

bool CheckpointKeeperGone()
{
	return s_keeper != 0 && getppid() != s_keeper;
}

#endif
