/*
	dbg_io.cpp — StdioIO and SocketIO implementations
*/

#include "debugger/dbg_io.h"

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifndef _WIN32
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

/* ── StdioIO ────────────────────────────────────────── */

class StdioIO final : public DbgIO
{
public:
	bool readLine(std::string &line) override
	{
		line.clear();
		int c;
		while ((c = std::getc(stdin)) != EOF && c != '\n')
			line += static_cast<char>(c);
		return c != EOF || !line.empty();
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
		line.clear();
		if (clientFd_ < 0) return false;
		for (;;)
		{
			while (recvPos_ < recvLen_)
			{
				const char c = recvBuf_[recvPos_++];
				if (c == '\n') return true;
				line += c;
			}
			const ssize_t n = recv(clientFd_, recvBuf_, sizeof(recvBuf_), 0);
			if (n <= 0) return false; /* client disconnected or error */
			recvPos_ = 0;
			recvLen_ = static_cast<size_t>(n);
		}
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

		if (clientFd_ < 0) return;

		char stackBuf[4096];
		std::va_list ap2;
		va_copy(ap2, ap);
		int n = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, ap2);
		va_end(ap2);

		if (n < 0) return;
		if (static_cast<size_t>(n) < sizeof(stackBuf))
		{
			send(clientFd_, stackBuf, static_cast<size_t>(n), 0);
		}
		else
		{
			/* Allocate for large output */
			std::vector<char> heapBuf(static_cast<size_t>(n) + 1);
			va_copy(ap2, ap);
			std::vsnprintf(heapBuf.data(), heapBuf.size(), fmt, ap2);
			va_end(ap2);
			send(clientFd_, heapBuf.data(), static_cast<size_t>(n), 0);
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
		clientFd_ = accept(listenFd_, nullptr, nullptr);
		if (clientFd_ < 0)
		{
			std::perror("accept");
			return false;
		}
		recvPos_ = 0;
		recvLen_ = 0;
		return true;
	}

	void closeClient() override
	{
		if (clientFd_ >= 0)
		{
			close(clientFd_);
			clientFd_ = -1;
		}
		recvPos_ = 0;
		recvLen_ = 0;
	}

private:
	int listenFd_ = -1;
	int clientFd_ = -1;
	char recvBuf_[4096]{};
	size_t recvPos_ = 0;
	size_t recvLen_ = 0;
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
