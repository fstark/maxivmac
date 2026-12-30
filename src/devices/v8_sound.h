/*
	The sound of the Macintosh LC: the part of the ASC that plays samples, inside the V8.
	One channel, and no waves of its own.
*/
#pragma once

#include "devices/asc.h"
#include <array>
#include <cstdint>

class V8SoundDevice : public ASCDevice
{
public:
	uint32_t access(uint32_t data, bool writeMem, uint32_t addr) override;
	void reset() override;
	const char *name() const override { return "V8 sound"; }
	void subTick(int subTick) override;
	bool playingStartupSound() const override { return false; }

private:
	uint16_t held() const { return static_cast<uint16_t>(in_ - out_); }
	void clear();
	void updateInterrupt();

	std::array<uint8_t, 0x400> samples_{};
	uint16_t in_ = 0;
	uint16_t out_ = 0;
	bool isPlaying_ = false;
	uint8_t volume_ = 0;
	uint16_t last_ = 0;
};
