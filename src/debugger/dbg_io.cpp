/*
	dbg_io.cpp — StdioIO and SocketIO implementations
*/

#include "debugger/dbg_io.h"

#include <algorithm>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

/* ── DbgIO base ─────────────────────────────────────── */

DbgIO::~DbgIO()
{
	closeLogFile();
}

bool DbgIO::setLogFile(const char *path)
{
	closeLogFile();
	logFile_ = std::fopen(path, "a");
	if (!logFile_) return false;
	logPath_ = path;
	return true;
}

void DbgIO::closeLogFile()
{
	if (logFile_)
	{
		std::fclose(logFile_);
		logFile_ = nullptr;
	}
	logPath_.clear();
}

void DbgIO::mirrorToLog(const char *fmt, std::va_list ap)
{
	if (!logFile_) return;
	std::va_list ap2;
	va_copy(ap2, ap);
	std::vfprintf(logFile_, fmt, ap2);
	va_end(ap2);
	std::fflush(logFile_);
}

#ifndef _WIN32
/* Wait until fd can be read, calling idle() now and then: a signal handler only
   sets a flag, and somebody has to look at it. */
static void WaitReadable(int fd, const std::function<void()> &idle)
{
	static constexpr int kIdleMs = 200;
	struct pollfd p = {fd, POLLIN, 0};
	for (;;)
	{
		if (idle) idle();
		if (poll(&p, 1, kIdleMs) > 0) return;
	}
}
#endif

/* ── StdioIO ────────────────────────────────────────── */

class StdioIO final : public DbgIO
{
public:
	bool readLine(std::string &line) override
	{
		line.clear();
#ifdef _WIN32
		int c;
		while ((c = std::getc(stdin)) != EOF && c != '\n')
			line += static_cast<char>(c);
		return c != EOF || !line.empty();
#else
		/* Not through stdin, whose buffer would hide input from poll */
		for (;;)
		{
			if (const size_t end = unread_.find('\n'); end != std::string::npos)
			{
				line = unread_.substr(0, end);
				unread_.erase(0, end + 1);
				return true;
			}
			WaitReadable(STDIN_FILENO, idle);
			char buf[4096];
			const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
			if (n <= 0)
			{
				line = std::exchange(unread_, {});
				return !line.empty();
			}
			unread_.append(buf, static_cast<size_t>(n));
		}
#endif
	}

	void write(const char *fmt, ...) override
	{
		std::va_list ap;
		va_start(ap, fmt);
		vwrite(fmt, ap);
		va_end(ap);
	}

	void vwrite(const char *fmt, std::va_list ap) override
	{
		if (hasLogFile())
			mirrorToLog(fmt, ap);
		else
		{
			std::vprintf(fmt, ap);
			// stdout is block-buffered when redirected to a file or pipe:
			// flush so logs can be followed live and survive a kill (#6).
			std::fflush(stdout);
		}
	}

	void endResponse(bool) override {}

	void flush() override { std::fflush(stdout); }

	int releaseClient(std::string &unread) override
	{
		unread = std::exchange(unread_, {});
		return -1;
	}
	void adoptClient(int, std::string unread) override { unread_ = std::move(unread); }

private:
	std::string unread_;
};

std::unique_ptr<DbgIO> CreateStdioIO()
{
	return std::make_unique<StdioIO>();
}

/* ── SocketIO ───────────────────────────────────────── */

#ifndef _WIN32

class SocketIO final : public DbgIO
{
public:
	explicit SocketIO(int listenFd) : listenFd_(listenFd) {}

	~SocketIO() override
	{
		if (clientFd_ >= 0) close(clientFd_);
		if (listenFd_ >= 0) close(listenFd_);
	}

	bool readLine(std::string &line) override
	{
		for (;;)
		{
			const Poll got = takeLine(line);
			if (got != Poll::Nothing) return got == Poll::Ready;
			waitForInput(clientFd_);
			receive();
		}
	}

	Poll pollLine(std::string &line) override
	{
		/* In this order: a client that comes when the last one has just left waits for
		   its turn */
		const bool another = readable(listenFd_);
		while (readable(clientFd_) && receive())
			;
		if (another && !closed_) refuseClient();
		return takeLine(line);
	}

	void write(const char *fmt, ...) override
	{
		std::va_list ap;
		va_start(ap, fmt);
		vwrite(fmt, ap);
		va_end(ap);
	}

	void vwrite(const char *fmt, std::va_list ap) override
	{
		if (hasLogFile())
		{
			mirrorToLog(fmt, ap);
			return;
		}

		char stackBuf[4096];
		std::va_list ap2;
		va_copy(ap2, ap);
		int n = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, ap2);
		va_end(ap2);

		if (n < 0) return;
		if (static_cast<size_t>(n) < sizeof(stackBuf))
		{
			sendOrKeep({stackBuf, static_cast<size_t>(n)});
		}
		else
		{
			/* Allocate for large output */
			std::vector<char> heapBuf(static_cast<size_t>(n) + 1);
			va_copy(ap2, ap);
			std::vsnprintf(heapBuf.data(), heapBuf.size(), fmt, ap2);
			va_end(ap2);
			sendOrKeep({heapBuf.data(), static_cast<size_t>(n)});
		}
	}

	void endResponse(bool ok) override
	{
		if (clientFd_ < 0) return;
		if (!ok) send(clientFd_, "\x15", 1, 0);
		send(clientFd_, "\x04\n", 2, 0);
	}

	void flush() override {} /* send is unbuffered */

	bool isSocket() const override { return true; }

	bool acceptClient() override
	{
		if (listenFd_ < 0) return false;
		waitForInput(listenFd_);
		return acceptNow();
	}

	Poll pollClient() override
	{
		if (!readable(listenFd_)) return Poll::Nothing;
		return acceptNow() ? Poll::Ready : Poll::Nothing;
	}

	void closeClient() override
	{
		if (clientFd_ >= 0)
		{
			close(clientFd_);
			clientFd_ = -1;
		}
		received_.clear();
		closed_ = false;
	}

	int releaseClient(std::string &unread) override
	{
		unread = std::exchange(received_, {});
		return std::exchange(clientFd_, -1);
	}

	void adoptClient(int fd, std::string unread) override
	{
		closeClient();
		clientFd_ = fd;
		received_ = std::move(unread);
	}

private:
	static bool readable(int fd)
	{
		struct pollfd p = {fd, POLLIN, 0};
		return fd >= 0 && poll(&p, 1, 0) > 0;
	}

	/* Wait for fd, turning other clients away meanwhile */
	void waitForInput(int fd)
	{
		static constexpr int kIdleMs = 200;
		for (;;)
		{
			if (idle) idle();
			/* Once each: macOS reports a descriptor listed twice only once */
			struct pollfd p[2] = {{fd, POLLIN, 0}, {listenFd_, POLLIN, 0}};
			if (poll(p, fd == listenFd_ ? 1 : 2, kIdleMs) <= 0) continue;
			if (p[0].revents != 0) return;
			if (p[1].revents != 0) refuseClient();
		}
	}

	bool acceptNow()
	{
		clientFd_ = accept(listenFd_, nullptr, nullptr);
		if (clientFd_ < 0)
		{
			std::perror("accept");
			return false;
		}
		received_.clear();
		closed_ = false;
		send(clientFd_, backlog_.data(), backlog_.size(), 0);
		backlog_.clear();
		return true;
	}

	void refuseClient()
	{
		const int fd = accept(listenFd_, nullptr, nullptr);
		if (fd < 0) return;
		static constexpr char kBusy[] = "Error: another client is connected\n\x15\x04\n";
		send(fd, kBusy, sizeof(kBusy) - 1, 0);
		close(fd);
	}

	/* Read what has arrived.  False if the client has gone. */
	bool receive()
	{
		char buf[4096];
		const ssize_t n = recv(clientFd_, buf, sizeof(buf), 0);
		if (n > 0)
			received_.append(buf, static_cast<size_t>(n));
		else
			closed_ = true;
		return n > 0;
	}

	Poll takeLine(std::string &line)
	{
		const size_t end = received_.find('\n');
		if (end != std::string::npos)
		{
			line = received_.substr(0, end);
			received_.erase(0, end + 1);
			return Poll::Ready;
		}
		return closed_ || clientFd_ < 0 ? Poll::Closed : Poll::Nothing;
	}

	/* Without a client, keep the latest output for the next one: it says why the
	   guest stopped.  A guest string may contain the bytes that end an answer: they
	   become dots. */
	void sendOrKeep(std::string_view answer)
	{
		std::string text(answer);
		std::ranges::replace_if(text, [](char c) { return c == '\x04' || c == '\x15'; }, '.');
		static constexpr size_t kMaxBacklog = 16384;
		if (clientFd_ >= 0)
		{
			send(clientFd_, text.data(), text.size(), 0);
			return;
		}
		backlog_ += text;
		if (backlog_.size() <= kMaxBacklog) return;
		const size_t cut = backlog_.find('\n', backlog_.size() - kMaxBacklog);
		backlog_.erase(0, cut == std::string::npos ? backlog_.size() - kMaxBacklog : cut + 1);
	}

	int listenFd_ = -1;
	int clientFd_ = -1;
	std::string received_; /* not yet read as lines */
	bool closed_ = false;
	std::string backlog_;
};

std::unique_ptr<DbgIO> CreateSocketIO(int listenFd)
{
	std::signal(SIGPIPE, SIG_IGN); /* a client may leave before its answer is ready */
	return std::make_unique<SocketIO>(listenFd);
}

/* ── Listen socket creation ─────────────────────────── */

static std::string s_socketCleanupPath;

static void CleanupSocket()
{
	if (!s_socketCleanupPath.empty()) unlink(s_socketCleanupPath.c_str());
}

int CreateListenSocket(const std::string &path)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
	{
		std::perror("socket");
		return -1;
	}

	/* Remove stale socket file (ignore errors) */
	unlink(path.c_str());

	struct sockaddr_un addr{};
	addr.sun_family = AF_UNIX;
	if (path.size() >= sizeof(addr.sun_path))
	{
		std::fprintf(stderr, "Socket path too long: %s\n", path.c_str());
		close(fd);
		return -1;
	}
	std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);

	if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0)
	{
		std::perror("bind");
		close(fd);
		return -1;
	}

	if (listen(fd, 1) < 0)
	{
		std::perror("listen");
		close(fd);
		return -1;
	}

	/* Register cleanup on exit */
	s_socketCleanupPath = path;
	std::atexit(CleanupSocket);

	return fd;
}

#endif /* !_WIN32 */
