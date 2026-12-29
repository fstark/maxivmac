/*
	entry_picture.h — the picture of one machine, as the launcher and the Dock show it
*/

#pragma once

#include "config/mac_file.h"
#include "launcher/machine_picture.h"
#include "launcher/picture_raster.h"

// What decides the shapes of its picture, but not what is on the screen
PictureInput ShapesOf(const MacFileEntry &entry);

// Its case and monitor, with the snapshot that the user chose or a desktop of its System.
Pixels PictureOf(const MacFileEntry &entry, int size, float scale = 1);
