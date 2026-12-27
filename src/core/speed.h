/*
	speed.h — how fast the emulated Mac runs

	A speed is a multiplier: at 6, the Mac gets 6 times the CPU time of a real one in each tick.
*/
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

inline constexpr uint8_t kMaxSpeed = 0; // no multiplier: as fast as the host can
inline constexpr uint8_t kHighestSpeed = 32;

// What the overlay and the keyboard offer, from the slowest
inline constexpr std::array<uint8_t, 7> kSpeedPresets = {1, 2, 4, 8, 16, 32, kMaxSpeed};

std::string SpeedName(uint8_t speed); // "16x", or "Max"

// The next preset in this direction, or the last one
uint8_t FasterSpeed(uint8_t speed);
uint8_t SlowerSpeed(uint8_t speed);

// Reads "1x" to "32x", or "max".  0 to 5, powers of two, are the old way: they still work, with
// a warning that says where they are.
std::optional<uint8_t> ParseSpeed(std::string_view text, std::string_view where);

// Why ParseSpeed() refused it, and what to write instead
std::string SpeedProblem(std::string_view text);
