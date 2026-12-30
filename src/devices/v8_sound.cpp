#include "devices/v8_sound.h"

#include "core/common.h"
#include "core/rig.h"
#include "devices/v8.h"

namespace
{
constexpr uint32_t kVersion = 0x800;
constexpr uint32_t kMode = 0x801;
constexpr uint32_t kControl = 0x802;
constexpr uint32_t kFifoMode = 0x803;
constexpr uint32_t kFifoStatus = 0x804;
constexpr uint32_t kVolume = 0x806;

constexpr uint8_t kVersionOfV8 = 0xE8;
constexpr uint8_t kLessThanHalf = 0x01;
constexpr uint8_t kFull = 0x02;
constexpr uint16_t kHalf = 0x200;
constexpr uint16_t kSize = 0x400;

constexpr uint16_t kSamplesPerTick = 370;
} // namespace

void V8SoundDevice::clear()
{
	in_ = out_ = 0;
	isPlaying_ = false;
}

void V8SoundDevice::reset()
{
	clear();
	volume_ = 0;
	last_ = kCenterSound;
}

void V8SoundDevice::updateInterrupt()
{
	if (auto *v8 = rig_->findDevice<V8Device>()) v8->setSoundInterrupt(held() < kHalf);
}

uint32_t V8SoundDevice::access(uint32_t data, bool writeMem, uint32_t addr)
{
	if (addr < 0x800)
	{
		if (!writeMem) return samples_[addr & (kSize - 1)];
		if (addr < kSize && held() < kSize)
		{
			samples_[in_++ & (kSize - 1)] = static_cast<uint8_t>(data);
			updateInterrupt();
		}
		return data;
	}
	if (writeMem)
	{
		if (addr == kFifoMode && (data & 0x80)) clear();
		if (addr == kVolume) volume_ = static_cast<uint8_t>(data);
		updateInterrupt();
		return data;
	}
	switch (addr)
	{
		case kVersion: return kVersionOfV8;
		case kMode:
		case kControl:
		case kFifoMode: return 1;
		case kFifoStatus: return (held() < kHalf ? kLessThanHalf : 0) | (held() >= kSize ? kFull : 0);
		case kVolume: return volume_;
		default: return 0;
	}
}

void V8SoundDevice::subTick(int subTick)
{
	const auto until = [](int n) { return n * kSamplesPerTick / kNumSubTicks; };
	auto n = static_cast<uint16_t>(until(subTick + 1) - until(subTick));
	if (held() >= kHalf) isPlaying_ = true;
	while (n > 0)
	{
		uint16_t got = 0;
		SoundSamplePtr p = SoundBeginWrite(n, &got);
		if (got == 0) break;
		for (uint16_t i = 0; i < got; i++)
		{
			if (held() == 0) isPlaying_ = false;
			if (isPlaying_)
			{
				const int sample = samples_[out_++ & (kSize - 1)] - 0x80;
				last_ = static_cast<uint16_t>(kCenterSound + sample * 256 * ((volume_ >> 5) + 1) / 8);
			}
			else
				last_ = static_cast<uint16_t>(kCenterSound + (last_ - kCenterSound) * 31 / 32);
			p[i] = last_;
		}
		SoundEndWrite(got);
		n -= got;
	}
	updateInterrupt();
}
