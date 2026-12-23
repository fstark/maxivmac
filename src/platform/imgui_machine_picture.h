/*
	imgui_machine_picture.h — Draw a machine picture with ImGui

	Draws the shapes of a MachinePicture (launcher/machine_picture.h) into
	an ImDrawList.  Needs a GL context: the desktop dither and title-bar
	stripes are tiny repeating textures created on first use.
*/

#pragma once

#include "launcher/machine_picture.h"
#include <imgui.h>

// Draws `pic` in the square at `pos` (top-left), `size` points wide.
// Multiplies every colour by the current ImGui style alpha.  `snapshot`, if
// set, is drawn in the picture's snapshot area.
void DrawMachinePicture(ImDrawList *dl, const MachinePicture &pic, Look look, ImVec2 pos, float size,
						ImTextureID snapshot = 0);

// Frees the pattern textures (call before destroying the GL context).
void ReleaseMachinePictureTextures();
