/*
	pram_file.h — the PRAM in the folder of a machine

	pram-II.bin for a Mac II: its 256 bytes, as they are.  Another model has another file, so it
	starts as new, and the first one gets its settings back if the user changes their mind.  A
	template and a plain .mac file have none: they start as new each time.
*/

#pragma once

#include "core/model_defs.h"
#include "core/pram.h"

#include <filesystem>
#include <optional>
#include <string>

// Empty if the PRAM of this machine isn't kept
std::filesystem::path PramPathFor(const std::string &macPath, MacModel model);
std::optional<Pram> ReadPram(const std::filesystem::path &path);
std::error_code WritePram(const std::filesystem::path &path, const Pram &pram);
