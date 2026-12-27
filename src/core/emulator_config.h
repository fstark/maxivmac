/*
	emulator_config.h

	Emulator presentation configuration — how the emulation is
	displayed and controlled. Separate from MachineConfig (which
	describes the emulated hardware).

	EmulatorConfig is mutable at runtime: fullscreen, speed, sound,
	and window scale can be toggled via hotkeys or a future UI.
*/

#pragma once
#include <cstdint>

// The key that opens the overlay.  It never reaches the guest.
enum class OverlayKey : uint8_t
{
	Ctrl, // either Control key
	RightCtrl,
	RightOption,
	RightCommand
};

struct EmulatorConfig
{
	// Display
	bool fullscreen = false; // start fullscreen
	bool magnify = true;	 // enable pixel scaling
	uint8_t windowScale = 1; // 1x, 2x, 3x, ...

	// Audio
	bool soundEnabled = true; // audio output

	// Input
	OverlayKey overlayKey = OverlayKey::Ctrl;

	// Speed
	uint8_t speed = 16; // see core/speed.h
};
