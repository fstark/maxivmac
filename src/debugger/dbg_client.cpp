/*
	dbg_client.cpp — Debug client entry point (maxivmac debug)

	Thin client that connects to a running --debugserver via Unix
	domain socket.  Supports one-shot commands and interactive mode.
*/

#include "debugger/dbg_io.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <glob.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

/* ── Socket auto-discovery ──────────────────────────── */

#ifdef _WIN32

int DebugClientMain(int, char *[])
{
	std::fprintf(stderr, "Debug client is not supported on Windows.\n");
	return 1;
}

#else /* POSIX */

static std::string FindSocket()
{
	glob_t g;
	if (glob("/tmp/maxivmac-dbg-*.sock", 0, nullptr, &g) != 0)
	{
		std::fprintf(stderr, "No debug server found.\n");
		return {};
	}
	/* An emulator that was killed leaves its socket behind */
	std::vector<std::string> alive;
	for (size_t i = 0; i < g.gl_pathc; ++i)
	{
		int pid = 0;
		if (std::sscanf(g.gl_pathv[i], "/tmp/maxivmac-dbg-%d.sock", &pid) == 1 &&
			kill(pid, 0) != 0 && errno == ESRCH)
			unlink(g.gl_pathv[i]);
		else
			alive.push_back(g.gl_pathv[i]);
	}
	globfree(&g);
	if (alive.size() == 1) return alive[0];
	if (alive.empty())
	{
		std::fprintf(stderr, "No debug server found.\n");
		return {};
	}
	std::fprintf(stderr, "Multiple debug servers found:\n");
	for (auto &path : alive)
		std::fprintf(stderr, "  %s\n", path.c_str());
	std::fprintf(stderr, "Use --socket=PATH to select one.\n");
	return {};
}

/* ── Connect to socket ──────────────────────────────── */

static int ConnectToSocket(const std::string &path)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
	{
		std::perror("socket");
		return -1;
	}

	struct sockaddr_un addr{};
	addr.sun_family = AF_UNIX;
	std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

	if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0)
	{
		std::perror("connect");
		close(fd);
		return -1;
	}
	return fd;
}

/* ── Receive response until EOT ─────────────────────── */

enum class Response
{
	Ok,
	Failed, // the command reported an error
	Closed, // the emulator has gone
};

static volatile std::sig_atomic_t s_ctrlC = 0;

static void OnCtrlC(int)
{
	s_ctrlC = 1;
}

/* Ctrl-C while waiting for an answer stops the guest; a second one, the client */
static Response RecvResponse(int fd)
{
	struct sigaction sa = {}, saved = {};
	sa.sa_handler = OnCtrlC;
	sa.sa_flags = static_cast<int>(SA_RESETHAND); /* and no SA_RESTART: recv returns */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, &saved);
	struct Restore
	{
		struct sigaction &old;
		~Restore() { sigaction(SIGINT, &old, nullptr); }
	} restore{saved};

	char buf[4096];
	bool failed = false;
	for (;;)
	{
		const ssize_t n = recv(fd, buf, sizeof(buf), 0);
		if (s_ctrlC)
		{
			s_ctrlC = 0;
			static constexpr char kInterrupt[] = "interrupt\n";
			(void)send(fd, kInterrupt, sizeof(kInterrupt) - 1, 0);
		}
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return Response::Closed;
		for (ssize_t i = 0; i < n; ++i)
		{
			if (buf[i] == '\x04') return failed ? Response::Failed : Response::Ok;
			if (buf[i] == '\x15')
				failed = true;
			else
				std::putchar(buf[i]);
		}
	}
}

/* Send a command line and show the answer.  Closed: it was to quit, and did. */
static Response RunCommand(int fd, std::string line)
{
	const size_t start = line.find_first_not_of(" \t\r");
	if (start == std::string::npos || line[start] == '#') return Response::Ok;

	line += '\n';
	const bool sent = send(fd, line.data(), line.size(), 0) >= 0;
	const Response r = sent ? RecvResponse(fd) : Response::Closed;
	std::fflush(stdout);
	if (r != Response::Closed) return r;

	/* Quitting is what these are for */
	const std::string word = line.substr(start, line.find_first_of(" \t\r\n", start) - start);
	if (word == "quit" || word == "q" || word == "exit") return Response::Closed;
	std::fprintf(stderr, "The emulator closed the connection.\n");
	return Response::Failed;
}

/* Split "cmd1; cmd2", but not inside quotes */
static std::vector<std::string> SplitCommands(const std::string &text)
{
	std::vector<std::string> out(1);
	bool quoted = false;
	for (char c : text)
	{
		if (c == '"') quoted = !quoted;
		if (c == ';' && !quoted)
			out.emplace_back();
		else
			out.back() += c;
	}
	return out;
}

/* ── Entry point ────────────────────────────────────── */

int DebugClientMain(int argc, char *argv[])
{
	std::string socketPath;
	const char *command = nullptr;
	const char *scriptPath = nullptr;

	/* Parse args: [--socket=PATH] [--script=FILE] [command] */
	for (int i = 1; i < argc; ++i)
	{
		if (std::strncmp(argv[i], "--socket=", 9) == 0)
		{
			socketPath = argv[i] + 9;
		}
		else if (std::strncmp(argv[i], "--script=", 9) == 0)
		{
			scriptPath = argv[i] + 9;
		}
		else if (std::strcmp(argv[i], "-h") == 0 || std::strcmp(argv[i], "--help") == 0)
		{
			std::printf(
				"Usage: maxivmac debug [--socket=PATH] [--script=FILE] [\"cmd1; cmd2; ...\"]\n"
				"  No command: interactive mode\n"
				"  With command: one-shot mode (semicolons separate commands)\n"
				"  --script=FILE: read commands from file\n"
				"Stops at the first command that fails, with exit status 1.\n");
			return 0;
		}
		else
		{
			command = argv[i];
		}
	}

	std::signal(SIGPIPE, SIG_IGN); /* a closed connection is reported by send */

	if (socketPath.empty()) socketPath = FindSocket();
	if (socketPath.empty()) return 1;

	int fd = ConnectToSocket(socketPath);
	if (fd < 0) return 1;

	/* A script or one-shot commands: stop at the first that fails */
	if (scriptPath || command)
	{
		std::vector<std::string> lines;
		if (scriptPath)
		{
			std::ifstream in(scriptPath);
			if (!in)
			{
				std::perror(scriptPath);
				close(fd);
				return 1;
			}
			for (std::string line; std::getline(in, line);)
				lines.push_back(line);
		}
		else
			lines = SplitCommands(command);

		Response r = RecvResponse(fd); /* the prompt, or a refusal */
		if (r == Response::Closed) r = Response::Failed;
		for (size_t i = 0; r == Response::Ok && i < lines.size(); ++i)
			r = RunCommand(fd, lines[i]);
		std::fflush(stdout);
		close(fd);
		return r == Response::Failed ? 1 : 0;
	}

	/* Interactive mode */
	char line[1024];
	for (;;)
	{
		/* Read prompt from server (part of EOT-terminated response from prev cmd) */
		if (RecvResponse(fd) == Response::Closed) break;
		std::fflush(stdout);

		if (!std::fgets(line, sizeof(line), stdin)) break;

		size_t len = std::strlen(line);
		if (len == 0) continue;
		send(fd, line, len, 0);
	}
	close(fd);
	return 0;
}

#endif /* !_WIN32 */
