/*
	picture_raster.h — a machine picture as pixels, for the Dock and the launcher
*/

#pragma once

#include "launcher/machine_picture.h"

#include <cstdint>
#include <string>
#include <vector>

struct Pixels
{
	int width = 0, height = 0;
	std::vector<uint8_t> rgba; // not premultiplied
	bool isEmpty() const { return rgba.empty(); }
};

// `size` pixels square, on a transparent background.  Lines get the thickness they have at
// size/scale, times the scale: 2 is for a Retina display.  The snapshot, if there is one,
// fills the picture's snapshot area.
Pixels RasterizeMachinePicture(const MachinePicture &picture, int size, float scale = 1,
							   const Pixels &snapshot = {});

// Empty if it can't be read
Pixels LoadPng(const std::string &path);

// Each pixel becomes a square of `times` pixels
Pixels Enlarged(const Pixels &pixels, int times);
