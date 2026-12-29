/*
	entry_picture.cpp
*/

#include "launcher/entry_picture.h"
#include "launcher/machine_text.h"
#include "launcher/snapshots.h"
#include "launcher/state_file.h"

PictureInput ShapesOf(const MacFileEntry &entry)
{
	PictureInput in;
	in.model = entry.model;
	in.caseId = entry.caseId;
	const ScreenSize screen = ScreenOf(entry);
	in.screenW = screen.width;
	in.screenH = screen.height;
	in.screenDepthLog2 = screen.depth;
	return in;
}

Pixels PictureOf(const MacFileEntry &entry, int size, float scale)
{
	const ScreenSize screen = ScreenOf(entry);
	Pixels snapshot = LoadPng(IconPathFor(entry.filePath));
	/* One of another screen would be stretched */
	if (snapshot.width != screen.width || snapshot.height != screen.height) snapshot = {};

	PictureInput in = ShapesOf(entry);
	in.bootDiskMissing = !entry.allDisksAvailable;
	in.systemVersion = KnownSystemVersion(entry.filePath);
	in.hasSnapshot = !snapshot.isEmpty();
	return RasterizeMachinePicture(ComposeMachinePicture(in), size, scale, snapshot);
}
