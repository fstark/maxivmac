/*
	machine_textures.h — the pictures of the machines, for the GL context of a window
*/

#pragma once

#include "config/mac_file.h"

#include <imgui.h>

#include <map>
#include <string>

struct MachineTexture
{
	ImTextureID id = 0;
	// Where the Mac stands and starts in the square, from 0 to 1
	float top = 0, bottom = 1;
};

class MachineTextures
{
public:
	// `size` points square.  Made again when the machine changed.
	const MachineTexture &get(const MacFileEntry &entry, int size, float scale);
	void clear(); // before the context goes

private:
	struct Known
	{
		std::string state;
		MachineTexture texture;
	};
	std::map<std::string, Known> known_;
};
