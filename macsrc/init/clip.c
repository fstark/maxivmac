/*
	maxivmac INIT — clip.c
	Clipboard synchronisation between host and Mac desk scrap.
*/

#include "defs.h"

/* ---- export and import ---- */

static void ExportTextToHost(char *regBase)
{
	Handle h;
	long offset;
	long length;

	h = NewHandle(0);
	if (h == NULL)
	{
		clip_log(regBase, "clip: export failed (NewHandle)");
		return;
	}

	length = GetScrap(h, 'TEXT', &offset);
	if (length > 0)
	{
		HLock(h);
		reg_set(regBase, 0, (unsigned long)*h);
		reg_set(regBase, 1, (unsigned long)length);
		reg_command(regBase, kClipExport);
		HUnlock(h);
	}
	DisposHandle(h);
}

/* Send everything the host can use, as one copy */
static void ExportScrap(char *regBase)
{
	reg_command(regBase, kClipBegin);
	ExportTextToHost(regBase);
	ExportPictToHost(regBase);
	reg_command(regBase, kClipCommit);
}

static void ImportTextFromHost(char *regBase, long len)
{
	Ptr buf;
	long err;

	buf = NewPtr(len);
	if (buf == NULL)
	{
		clip_log1(regBase, "clip: import failed (no memory for %ld bytes)", len);
		return;
	}
	reg_set(regBase, 0, (unsigned long)buf);
	reg_set(regBase, 1, (unsigned long)len);
	reg_command(regBase, kClipImport);
	len = (long)reg_get(regBase, 1);

	err = PutScrap(len, 'TEXT', buf);
	if (err != 0) clip_log1(regBase, "clip: PutScrap=%ld", err);
	DisposPtr(buf);
}

/* Replace the scrap with the host's text and image */
static void ImportScrap(char *regBase)
{
	long len;
	Boolean hasImage;

	reg_command(regBase, kClipGetLen);
	len = (long)reg_get(regBase, 0);
	reg_command(regBase, kPictHasImage);
	hasImage = reg_get(regBase, 0) != 0;

	/* Files, for example: nothing for us, so keep what we have */
	if (len <= 0 && !hasImage) return;

	if (ZeroScrap() != 0)
	{
		clip_log(regBase, "clip: import failed (ZeroScrap)");
		return;
	}
	if (len > 0) ImportTextFromHost(regBase, len);
	if (hasImage) ImportPictFromHost(regBase);
}

/* ---- which application ---- */

/*
	Under MultiFinder every application has its own scrap and its own ScrapCount
	(Technical Note #180).  When the user copies, MultiFinder adds one to the
	others' ScrapCount, but gives them the new scrap only when they come to the
	front.  So a background application must not export: it could send its old
	scrap over the new copy.

	Nothing in System 6 tells a filter who is in front.  But user input only goes
	to the front application, so it is the last one to have had some.  If that one
	stops asking for events, another one has taken over.
*/
static Boolean InFront(Globals *g, EventRecord *event, Boolean gotEvent, long now)
{
	short app = *(short *)kCurApRefNum;

	if (gotEvent && app != g->frontApp)
	{
		switch (event->what)
		{
			case mouseDown:
			case keyDown:
			case autoKey:
				g->frontApp = app;
				break;
			case activateEvt:
				if (event->modifiers & activeFlag) g->frontApp = app;
				break;
		}
	}
	if (app != g->frontApp && now - g->frontTicks > 60) g->frontApp = app;
	if (app != g->frontApp) return false;

	g->frontTicks = now;
	return true;
}

/* ---- sync logic ---- */

/*
	SyncClipboard — called from the unified jGNEFilter, in the context of the
	application that is asking for an event.

	What an application has seen is kept on the host, by CurApRefNum: the number of
	the last host copy, and its ScrapCount.  Without MultiFinder all applications
	have the same CurApRefNum, but then they also share one scrap.

	The host number doesn't change when the guest copies.  MultiFinder passes on
	guest copies, complete with styles and private types, so applications must not
	import those from the host.
*/
void SyncClipboard(Globals *g, EventRecord *event, Boolean gotEvent)
{
	long now = TickCount();
	unsigned long key, hostSeq, scrapCnt;
	Boolean fromHost, seenBefore;

	if (!InFront(g, event, gotEvent, now)) return;

	/*
		Every 30 ticks (~0.5s) is enough, except that an application may go to sleep
		until the next event.  So a new scrap must be seen in the first call after
		the Copy, and a host copy before the application gets the event, which may be
		a Paste.
	*/
	if (!gotEvent && g->lastScrapCnt == *(short *)kScrapCount && now - g->lastClipTicks < 30)
		return;
	g->lastClipTicks = now;

	key = (unsigned long)*(unsigned short *)kCurApRefNum * 2;
	reg_command(g->regBase, kClipSeqNo);
	hostSeq = reg_get(g->regBase, 0);
	fromHost = reg_get(g->regBase, 1) == 0;
	/* Never 0, which is what the host returns for an application it doesn't know */
	scrapCnt = 0x10000L | *(unsigned short *)kScrapCount;
	seenBefore = kv_get(g->regBase, key + 1) != 0;

	if (fromHost && (!seenBefore || kv_get(g->regBase, key) != hostSeq))
	{
		/*
			Before looking at ScrapCount: it may have changed for an older copy
			in another application.
		*/
		clip_log2(g->regBase, "Sync: import host copy %ld into app %ld", hostSeq,
				  *(short *)kCurApRefNum);
		ImportScrap(g->regBase);
		scrapCnt = 0x10000L | *(unsigned short *)kScrapCount;
	}
	else if (seenBefore && kv_get(g->regBase, key + 1) != scrapCnt)
	{
		clip_log2(g->regBase, "Sync: export from app %ld, count %ld", *(short *)kCurApRefNum,
				  *(short *)kScrapCount);
		ExportScrap(g->regBase);
	}
	kv_set(g->regBase, key, hostSeq);
	kv_set(g->regBase, key + 1, scrapCnt);
	g->lastScrapCnt = (short)scrapCnt;
}
