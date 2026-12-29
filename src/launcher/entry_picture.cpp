/*
	entry_picture.cpp
*/

#include "launcher/entry_picture.h"
#include "core/model_defs.h"
#include "launcher/snapshots.h"
#include "launcher/state_file.h"

PictureInput ShapesOf(const MacFileEntry &entry)
{
	PictureInput in;
	in.model = entry.model;
	in.caseId = entry.caseId;
	in.screenW = entry.screenW;
	in.screenH = entry.screenH;
	in.screenDepthLog2 = entry.screenDepth;
	return in;
}

Pixels PictureOf(const MacFileEntry &entry, int size, float scale)
{
	const ModelDef *def = ModelDefFor(entry.model);
	const bool isCustom = entry.screenW && entry.screenH;
	Pixels snapshot = LoadPng(IconPathFor(entry.filePath));
	/* One of another screen would be stretched */
	if (snapshot.width != (isCustom ? entry.screenW : def->screen.width) ||
		snapshot.height != (isCustom ? entry.screenH : def->screen.height))
		snapshot = {};

	PictureInput in = ShapesOf(entry);
	in.bootDiskMissing = !entry.allDisksAvailable;
	in.systemVersion = KnownSystemVersion(entry.filePath);
	in.hasSnapshot = !snapshot.isEmpty();
	return RasterizeMachinePicture(ComposeMachinePicture(in), size, scale, snapshot);
}
