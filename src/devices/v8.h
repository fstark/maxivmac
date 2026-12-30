/*
	V8 — the chip of the Macintosh LC that decodes the addresses, collects the interrupts,
	and draws the screen, with the palette chip (Ariel) next to it.  See docs/features/LC.md
*/
#pragma once

#include "devices/device.h"
#include <array>
#include <cstdint>
#include <vector>

class V8Device : public Device
{
public:
	// The two chips have their own addresses in the I/O space.  This bit selects the palette.
	static constexpr uint32_t kPaletteBit = 0x100;

	uint32_t access(uint32_t data, bool writeMem, uint32_t addr) override;
	void reset() override;
	const char *name() const override { return "V8"; }

	// Which memory the CPU sees at this address, or -1 for none: an offset in the RAM of the Mac,
	// where the memory modules come first, then the 2 MB that are soldered.
	int64_t ramOffset(uint32_t addr) const;

	// The sense lines of the monitor's cable
	uint8_t monitor() const;
	uint8_t videoSetup() const;

	// Vertical blanking: once per tick
	void update();

	// The sound chip asks for more samples, for as long as the line is up
	void setSoundInterrupt(bool on);

	// What the screen shows, without the unused end of each line
	uint8_t *frame();

private:
	uint32_t accessRegister(uint32_t data, bool writeMem, uint32_t reg);
	uint32_t accessPalette(uint32_t data, bool writeMem, uint32_t reg);
	void updateInterrupts();
	void updatePalette();

	uint8_t outputs_ = 0;
	uint8_t ramConfig_ = 0;
	uint8_t slots_ = 0; // active low
	uint8_t flags_ = 0;
	uint8_t videoConfig_ = 0;
	uint8_t slotEnable_ = 0;
	uint8_t enable_ = 0;

	std::array<std::array<uint8_t, 3>, 256> palette_{};
	uint8_t paletteAt_ = 0;
	uint8_t paletteColor_ = 0; // 0 red, 1 green, 2 blue
	uint8_t paletteControl_ = 0;
	uint8_t paletteKey_ = 0;
	bool isPaletteChanged_ = true;

	std::vector<uint8_t> frame_;
};
