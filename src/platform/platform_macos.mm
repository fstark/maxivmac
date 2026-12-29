/*
	platform_macos.mm — macOS AppKit helpers called from imgui_backend.

	platformPasteboardChangeCount — returns the system pasteboard's
	changeCount (increments on every clipboard mutation; one integer
	read, no data copying).

	platformPasteboardWrite — replaces the system pasteboard's contents
	with text, a PNG image, or both.  platformPasteboardWriteTo does the
	same for any pasteboard, so that tests can leave the user's alone.

	MoveToTrash, LetComeToFront, RevealFile, OpenFolder, OpenInTextEditor — from host_shell.h.

	platformRemoveMenuKeyEquivalents — strips the Cmd+Q and Cmd+W key
	equivalents from the SDL-generated macOS menu bar so those combos
	flow through SDL as normal keyboard events and are forwarded to the
	guest instead of triggering OS-level quit / window-close actions.
*/

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "platform/host_shell.h"

extern "C" long platformPasteboardChangeCount()
{
	return [[NSPasteboard generalPasteboard] changeCount];
}

void platformPasteboardWriteTo(NSPasteboard *board, const char *utf8, const void *png,
							   size_t pngLen)
{
	@autoreleasepool {
		[board clearContents];
		NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
		NSString *text = utf8 ? [NSString stringWithUTF8String:utf8] : nil;
		if (text) [item setString:text forType:NSPasteboardTypeString];
		if (pngLen > 0)
			[item setData:[NSData dataWithBytes:png length:pngLen] forType:NSPasteboardTypePNG];
		if (item.types.count > 0) [board writeObjects:@[ item ]];
	}
}

extern "C" void platformPasteboardWrite(const char *utf8, const void *png, size_t pngLen)
{
	platformPasteboardWriteTo([NSPasteboard generalPasteboard], utf8, png, pngLen);
}

extern "C" void platformRemoveMenuKeyEquivalents()
{
	NSMenu *mainMenu = [NSApp mainMenu];
	if (!mainMenu) return;
	for (NSMenuItem *topItem in mainMenu.itemArray) {
		NSMenu *sub = topItem.submenu;
		if (!sub) continue;
		for (NSMenuItem *item in sub.itemArray) {
			NSString *key = item.keyEquivalent;
			if ([key isEqualToString:@"q"] || [key isEqualToString:@"w"])
				item.keyEquivalent = @"";
		}
	}
}

std::string MoveToTrash(const std::string &path)
{
	@autoreleasepool {
		NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
		NSError *error = nil;
		if ([[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:&error])
			return {};
		return error.localizedDescription.UTF8String;
	}
}

void LetComeToFront(int processID)
{
	@autoreleasepool {
		NSRunningApplication *app =
			[NSRunningApplication runningApplicationWithProcessIdentifier:processID];
		if (!app) return;
		if (@available(macOS 14.0, *)) [NSApp yieldActivationToApplication:app];
		[app activateWithOptions:NSApplicationActivateAllWindows];
	}
}

void RevealFile(const std::string &path)
{
	@autoreleasepool {
		NSURL *url = [NSURL fileURLWithPath:@(path.c_str())];
		[[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ url ]];
	}
}

void OpenFolder(const std::string &path)
{
	@autoreleasepool {
		[[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:@(path.c_str()) isDirectory:YES]];
	}
}

/* JSON often belongs to a browser or a development tool */
void OpenInTextEditor(const std::string &path)
{
	@autoreleasepool {
		NSURL *url = [NSURL fileURLWithPath:@(path.c_str())];
		NSWorkspace *workspace = [NSWorkspace sharedWorkspace];
		NSURL *editor = [workspace URLForApplicationToOpenContentType:UTTypePlainText];
		if (!editor)
		{
			[workspace openURL:url];
			return;
		}
		[workspace openURLs:@[ url ]
			withApplicationAtURL:editor
				   configuration:[NSWorkspaceOpenConfiguration configuration]
			   completionHandler:nil];
	}
}
