#include "dbglog_platform.h"


#include <cstdio>
#include <cstring>

#ifdef HAVE_SDL
#include <SDL3/SDL.h>
#endif


#ifndef dbglog_ToStdErr
#define dbglog_ToStdErr 0
#endif
#ifndef dbglog_ToSDL_Log
#define dbglog_ToSDL_Log 0
#endif

#if !dbglog_ToStdErr
static FILE *s_dbglogFile = nullptr;
#endif

bool dbglog_open0(const char *path)
{
#if dbglog_ToStdErr || dbglog_ToSDL_Log
	(void)path;
	return true;
#else
	// Opt-in (--dbglog=PATH): no path, no file, and writes are dropped (#8)
	if (nullptr == path || '\0' == path[0]) return true;
	s_dbglogFile = fopen(path, "w");
	if (nullptr == s_dbglogFile) fprintf(stderr, "Warning: cannot open debug log '%s'\n", path);
	return (nullptr != s_dbglogFile);
#endif
}

void dbglog_write0(char *s, uint32_t L)
{
#if dbglog_ToStdErr
	(void)fwrite(s, 1, L, stderr);
#elif dbglog_ToSDL_Log
	char t[256 + 1];

	if (L > 256)
	{
		L = 256;
	}
	(void)memcpy(t, s, L);
	t[L] = 1;

	SDL_Log("%s", t);
#else
	if (s_dbglogFile != nullptr)
	{
		(void)fwrite(s, 1, L, s_dbglogFile);
	}
#endif
}

void dbglog_close0()
{
#if !dbglog_ToStdErr
	if (s_dbglogFile != nullptr)
	{
		fclose(s_dbglogFile);
		s_dbglogFile = nullptr;
	}
#endif
}
