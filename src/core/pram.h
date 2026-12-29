/*
	pram.h — the settings that the battery of a Mac keeps
*/

#pragma once

#include <array>
#include <cstdint>

using Pram = std::array<uint8_t, 256>;
