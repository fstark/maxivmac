/*
	dbg_io.h — Debugger I/O abstraction

	Polymorphic interface so the command loop and handlers
	work with both stdin/stdout (--debugger) and Unix-socket
	(--debugserver) transports.
*/
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>

class DbgIO
{
public:
	virtual ~DbgIO();

	/* Read one line of input (blocking), without its line end.
	   Returns false on EOF/error. */
	virtual bool readLine(std::string &line) = 0;

	/* Formatted write — printf semantics. */
	virtual void write(const char *fmt, ...) = 0;

	/* va_list variant of write(). */
	virtual void vwrite(const char *fmt, std::va_list ap) = 0;

	/* Mark end of one command's response, which may have failed.
	   StdioIO: no-op.  SocketIO: sends EOT, after NAK if it failed. */
	virtual void endResponse(bool ok = true) = 0;

	/* Flush the output stream. */
	virtual void flush() = 0;

	/* True for socket-based transports (affects disconnect handling). */
	virtual bool isSocket() const { return false; }

	/* Accept a client connection (blocking).  No-op for stdio.
	   Returns false if the listen socket was closed. */
	virtual bool acceptClient() { return true; }

	/* Close the current client connection.  No-op for stdio. */
	virtual void closeClient() {}

	/* Log-to-file support.  All write() output is mirrored to this file. */
	bool setLogFile(const char *path);
	void closeLogFile();
	bool hasLogFile() const { return logFile_ != nullptr; }
	const std::string &logFilePath() const { return logPath_; }

protected:
	void mirrorToLog(const char *fmt, std::va_list ap);

private:
	FILE *logFile_ = nullptr;
	std::string logPath_;
};

/* Create a StdioIO that wraps fgets(stdin) / vprintf(stdout). */
std::unique_ptr<DbgIO> CreateStdioIO();

/* Client entry point: maxivmac debug [...] */
int DebugClientMain(int argc, char *argv[]);

#ifndef _WIN32
/* Create a listening Unix domain socket at the given path.
   Returns the fd, or -1 on error (message printed to stderr). */
int CreateListenSocket(const std::string &path);

/* Create a SocketIO that accepts clients on listenFd. */
std::unique_ptr<DbgIO> CreateSocketIO(int listenFd);
#endif
