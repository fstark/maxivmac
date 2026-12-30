/*
	machine_textures.cpp
*/

#include "platform/machine_textures.h"
#include "launcher/entry_picture.h"
#include "launcher/snapshots.h"
#include "launcher/state_file.h"

#include <filesystem>
#include <format>

#define GL_SILENCE_DEPRECATION
#ifdef __APPLE__
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif

/* Everything that the picture depends on */
static std::string StateOf(const MacFileEntry &entry)
{
	std::error_code ec;
	const auto icon = std::filesystem::last_write_time(IconPathFor(entry.filePath), ec);
	return std::format("{} {} {}x{}x{}{} {} {} {}", static_cast<int>(entry.model),
					   entry.caseId ? static_cast<int>(*entry.caseId) : -1, entry.screenW,
					   entry.screenH, entry.screenDepth.value_or(0xFF),
					   entry.isMonitorGray ? " gray" : "", entry.allDisksAvailable,
					   KnownSystemVersion(entry.filePath),
					   ec ? 0 : static_cast<long long>(icon.time_since_epoch().count()));
}

static MachineTexture Upload(const Pixels &pixels)
{
	MachineTexture texture;
	/* The shadow is translucent, and the Mac isn't */
	const auto isSolidRow = [&](int y)
	{
		for (int x = 0; x < pixels.width; x++)
			if (pixels.rgba[(static_cast<size_t>(y) * pixels.width + x) * 4 + 3] > 200) return true;
		return false;
	};
	int top = 0, bottom = pixels.height;
	while (top < bottom && !isSolidRow(top))
		top++;
	while (bottom > top && !isSolidRow(bottom - 1))
		bottom--;
	texture.top = static_cast<float>(top) / static_cast<float>(pixels.height);
	texture.bottom = static_cast<float>(bottom) / static_cast<float>(pixels.height);

	GLuint id = 0;
	glGenTextures(1, &id);
	glBindTexture(GL_TEXTURE_2D, id);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, pixels.width, pixels.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
				 pixels.rgba.data());
	texture.id = static_cast<ImTextureID>(id);
	return texture;
}

const MachineTexture &MachineTextures::get(const MacFileEntry &entry, int size, float scale)
{
	Known &known = known_[entry.filePath + "\n" + std::to_string(size)];
	std::string state = StateOf(entry) + std::format(" {}", scale);
	if (known.state == state) return known.texture;
	const auto old = static_cast<GLuint>(known.texture.id);
	if (old) glDeleteTextures(1, &old);
	known.texture = Upload(PictureOf(entry, static_cast<int>(static_cast<float>(size) * scale), scale));
	known.state = std::move(state);
	return known.texture;
}

void MachineTextures::clear()
{
	for (const auto &[path, known] : known_)
		if (const auto id = static_cast<GLuint>(known.texture.id); id) glDeleteTextures(1, &id);
	known_.clear();
}
