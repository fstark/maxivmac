/*
	entry_picture.cpp
*/

#include "launcher/entry_picture.h"
#include "core/gray.h"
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
	in.isMonitorGray = screen.isGray;
	return in;
}

/* It may be from before the Mac had a gray monitor */
static void TurnGray(Pixels &pixels)
{
	for (size_t i = 0; i + 3 < pixels.rgba.size(); i += 4)
	{
		uint8_t *pixel = &pixels.rgba[i];
		pixel[0] = pixel[1] = pixel[2] = GrayOf(pixel[0], pixel[1], pixel[2]);
	}
}

Pixels PictureOf(const MacFileEntry &entry, int size, float scale)
{
	const ScreenSize screen = ScreenOf(entry);
	Pixels snapshot = LoadPng(IconPathFor(entry.filePath));
	/* One of another screen would be stretched */
	if (snapshot.width != screen.width || snapshot.height != screen.height) snapshot = {};
	if (screen.isGray) TurnGray(snapshot);

	PictureInput in = ShapesOf(entry);
	in.bootDiskMissing = !entry.allDisksAvailable;
	in.systemVersion = KnownSystemVersion(entry.filePath);
	in.hasSnapshot = !snapshot.isEmpty();
	return RasterizeMachinePicture(ComposeMachinePicture(in), size, scale, snapshot);
}
