/*
	cmd_guest.cpp — Guest sub-dispatcher: guest <subcommand> [args...]
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"

#include <cstdio>

/* ── Forward declarations for guest subcommands ──────── */

void CmdDrive(Debugger &dbg, const std::vector<Token> &args);
void CmdDisk(Debugger &dbg, const std::vector<Token> &args);
void CmdCd(Debugger &dbg, const std::vector<Token> &args);
void CmdShowtext(Debugger &dbg, const std::vector<Token> &args);
void CmdScreenshot(Debugger &dbg, const std::vector<Token> &args);
void CmdType(Debugger &dbg, const std::vector<Token> &args);
void CmdKey(Debugger &dbg, const std::vector<Token> &args);
void CmdKeyDown(Debugger &dbg, const std::vector<Token> &args);
void CmdKeyUp(Debugger &dbg, const std::vector<Token> &args);
void CmdClearKeys(Debugger &dbg, const std::vector<Token> &args);
void CmdLaunch(Debugger &dbg, const std::vector<Token> &args);
void CmdExitToShell(Debugger &dbg, const std::vector<Token> &args);
void CmdShutdown(Debugger &dbg, const std::vector<Token> &args);
void CmdReset(Debugger &dbg, const std::vector<Token> &args);
void CmdReboot(Debugger &dbg, const std::vector<Token> &args);
void CmdScreen(Debugger &dbg, const std::vector<Token> &args);
void CmdMenu(Debugger &dbg, const std::vector<Token> &args);
void CmdClick(Debugger &dbg, const std::vector<Token> &args);
void CmdDrag(Debugger &dbg, const std::vector<Token> &args);
void CmdMouseDown(Debugger &dbg, const std::vector<Token> &args);
void CmdMouseMove(Debugger &dbg, const std::vector<Token> &args);
void CmdMouseUp(Debugger &dbg, const std::vector<Token> &args);
void CmdDialog(Debugger &dbg, const std::vector<Token> &args);
void CmdClipboard(Debugger &dbg, const std::vector<Token> &args);

/* ── Guest sub-command table ─────────────────────────── */

static CmdEntry s_guestCmds[] = {
	{"drive", "", CmdDrive, "Mount/unmount shared drives",
	 "guest drive mount <path>\n  Mount a host directory as a new shared drive.\n"
	 "guest drive unmount <slot>\n  Unmount and release shared drive by slot number.\n"
	 "guest drive list\n  Show all mounted shared drives.\n",
	 "Guest"},
	{"disk", "", CmdDisk, "Insert a disk, keep or discard its changes",
	 "guest disk list\n  Show the disks in the drives, and if their changes are kept.\n"
	 "guest disk insert <path>\n  Put a disk image in the first free drive.\n"
	 "guest disk keep <drive> on|off\n"
	 "  Off: what the guest wrote to this disk since it was inserted, and writes from\n"
	 "  now on, is lost when the emulator ends.  On: it goes to the disk image.\n",
	 "Guest"},
	{"cd", "", CmdCd, "Insert, change or eject a CD-ROM",
	 "guest cd list\n  Show the CD-ROM drives (--scsi3=cd:), by SCSI ID, and their discs.\n"
	 "guest cd insert <id> <path>\n"
	 "  Put a disc image in the drive.  It takes the place of the one that is there.\n"
	 "guest cd eject <id>\n  Take the disc out.\n"
	 "As with a real drive, it is an error while the guest uses the disc: eject it in\n"
	 "the guest first.\n",
	 "Guest"},
	{"showtext", "", CmdShowtext, "Toggle text capture display",
	 "guest showtext [on|off]\n  Show/hide text captured from guest DrawString/ParamText calls.\n",
	 "Guest"},
	{"screenshot", "", CmdScreenshot, "Save framebuffer to PNG",
	 "guest screenshot <filename>\n  Save the current framebuffer to a PNG file.\n", "Guest"},
	{"type", "", CmdType, "Inject text as keystrokes",
	 "guest type \"text\" [hold <duration>] [gap <duration>]\n"
	 "  Convert text to Mac key events and inject into event queue.  Each key is\n"
	 "  held 100ms with 100ms between keys (guest time); hold/gap change that.\n",
	 "Guest"},
	{"key", "", CmdKey, "Inject a key press",
	 "guest key <keyspec> [hold <duration>]\n"
	 "  Inject a single key press (e.g. cmd-S, return, cmd-shift-N), held 100ms\n"
	 "  of guest time unless hold says otherwise (e.g. escape hold 500ms).\n",
	 "Guest"},
	{"keydown", "", CmdKeyDown, "Press a key and keep it down",
	 "guest keydown <keyspec>\n"
	 "  Press a key or modifier (e.g. shift, escape, cmd-Q) and keep it down until\n"
	 "  guest keyup.  The script waits until the guest has seen the press.\n",
	 "Guest"},
	{"keyup", "", CmdKeyUp, "Release a key",
	 "guest keyup <keyspec>\n"
	 "  Release a key pressed with guest keydown (same keyspec).  The script waits\n"
	 "  until the guest has seen the release.\n",
	 "Guest"},
	{"clearkeys", "", CmdClearKeys, "Clear pending key events",
	 "guest clearkeys\n  Remove all pending future key events from the queue.\n", "Guest"},
	{"launch", "", CmdLaunch, "Launch app via INIT",
	 "guest launch \"path\"\n  Queue a launch command for the SharedDrive INIT.\n", "Guest"},
	{"exittoshell", "", CmdExitToShell, "Quit current app via INIT",
	 "guest exittoshell\n  Queue an ExitToShell command for the SharedDrive INIT.\n", "Guest"},
	{"shutdown", "", CmdShutdown, "Shut down guest via INIT",
	 "guest shutdown\n  Queue a shutdown command for the SharedDrive INIT.\n", "Guest"},
	{"reset", "", CmdReset, "Restart the emulated Mac",
	 "guest reset\n  Restart at once, even a Mac that is frozen.  Disks stay in, but the guest\n"
	 "  can't save anything first: a power cut.  See 'guest reboot'.\n",
	 "Guest"},
	{"reboot", "", CmdReboot, "Restart the emulated Mac, as the user does",
	 "guest reboot\n  The guest flushes its disks, then restarts, like the overlay's Reboot.\n",
	 "Guest"},
	{"screen", "", CmdScreen, "List what is on the screen",
	 "guest screen\n  List the applications, menus, windows, buttons and text on the screen, with\n"
	 "  the position to click for each.\n",
	 "Guest"},
	{"menu", "", CmdMenu, "List menus, or choose an item",
	 "guest menu [\"title\"]\n  List the items of all menus, or of one.\n"
	 "guest menu \"title\" \"item\"\n  Choose an item, e.g. guest menu \"File\" \"Open\".\n",
	 "Guest"},
	{"click", "", CmdClick, "Click a position, a button or a text",
	 "guest click button \"title\" [double]\n"
	 "  Click a button, checkbox or radio button of the front window.\n"
	 "guest click icon \"name\" [double]\n"
	 "  Click a Finder icon, which is above its name.\n"
	 "guest click text \"text\" [double]\n  Click a text on the screen.\n"
	 "guest click <x> <y> [double]\n  Click at screen coordinates.\n",
	 "Guest"},
	{"drag", "", CmdDrag, "Press, move and release the mouse (menus, dragging)",
	 "guest drag <x1> <y1> <x2> <y2> [steps]\n"
	 "  Press at (x1,y1), move to (x2,y2) with the button held (default 8 steps),\n"
	 "  release there.  Press on a menu title and release on an item to choose it.\n"
	 "  The script waits until the release has reached the guest.\n",
	 "Guest"},
	{"mousedown", "", CmdMouseDown, "Press the mouse button",
	 "guest mousedown [<x> <y>]\n  Move to (x,y) if given, then press the button.\n", "Guest"},
	{"mousemove", "", CmdMouseMove, "Move the mouse",
	 "guest mousemove <x> <y>\n  Move the mouse (the button keeps its state).\n", "Guest"},
	{"mouseup", "", CmdMouseUp, "Release the mouse button",
	 "guest mouseup [<x> <y>]\n  Move to (x,y) if given, then release the button.\n", "Guest"},
	{"dialog", "", CmdDialog, "Dump front dialog structure",
	 "guest dialog\n  Show all items in the front dialog window.\n", "Guest"},
	{"clipboard", "", CmdClipboard, "Show or set the host clipboard",
	 "guest clipboard\n  Show the host clipboard, as the guest sees it.\n"
	 "guest clipboard set \"text\" [image.png]\n"
	 "  Copy text, an image or both, as a host application would (\"\" = no text).\n"
	 "  A headless run has a clipboard of its own and never touches the real one.\n"
	 "guest clipboard save image.png\n  Save the image to a file.\n",
	 "Guest"},
};

static constexpr int kNumGuestCmds = sizeof(s_guestCmds) / sizeof(s_guestCmds[0]);

/* ── Help for guest subcommands ───────────────────────── */

static void GuestHelp(Debugger &dbg, const std::vector<Token> &args)
{
	if (!args.empty() && args[0].isWord())
	{
		auto *entry = DispatchCommand(args[0].text, s_guestCmds, kNumGuestCmds, &dbg.io());
		if (entry)
		{
			dbg.io().write("%.*s", static_cast<int>(entry->helpFull.size()),
						   entry->helpFull.data());
		}
		else
			dbg.setFailed();
		return;
	}

	/* No argument: show full help for all subcommands */
	dbg.io().write("Guest subcommands:\n\n");
	for (int i = 0; i < kNumGuestCmds; ++i)
	{
		dbg.io().write("%.*s\n", static_cast<int>(s_guestCmds[i].helpFull.size()),
					   s_guestCmds[i].helpFull.data());
	}
}

/* ── Public sub-dispatcher ───────────────────────────── */

void CmdGuest(Debugger &dbg, const std::vector<Token> &args)
{
	if (args.empty() || args[0].isEnd())
	{
		GuestHelp(dbg, {});
		return;
	}

	/* 'guest help [subcmd]' */
	if (args[0].isWord() && args[0].text == "help")
	{
		std::vector<Token> helpArgs(args.begin() + 1, args.end());
		GuestHelp(dbg, helpArgs);
		return;
	}

	auto *entry = DispatchCommand(args[0].text, s_guestCmds, kNumGuestCmds, &dbg.io());
	if (entry)
	{
		std::vector<Token> subArgs(args.begin() + 1, args.end());
		entry->handler(dbg, subArgs);
	}
	else
		dbg.setFailed();
}
