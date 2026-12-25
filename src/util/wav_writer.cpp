/*
	wav_writer.cpp — writes sound to a WAV file as it is produced
*/

#include "util/wav_writer.h"

#include <array>
#include <cstring>
#include <limits>
#include <vector>

static constexpr uint32_t kHeaderBytes = 44;
static constexpr uint32_t kMaxDataBytes = std::numeric_limits<uint32_t>::max() - kHeaderBytes;

// A WAV file is little-endian
static void Put16(uint8_t *p, uint32_t v)
{
	p[0] = static_cast<uint8_t>(v);
	p[1] = static_cast<uint8_t>(v >> 8);
}

static void Put32(uint8_t *p, uint32_t v)
{
	Put16(p, v);
	Put16(p + 2, v >> 16);
}

static std::array<uint8_t, kHeaderBytes> MakeHeader(uint32_t sampleRate, uint32_t dataBytes)
{
	std::array<uint8_t, kHeaderBytes> h{};
	std::memcpy(&h[0], "RIFF", 4);
	Put32(&h[4], kHeaderBytes - 8 + dataBytes);
	std::memcpy(&h[8], "WAVEfmt ", 8);
	Put32(&h[16], 16);			   // size of the format
	Put16(&h[20], 1);			   // PCM
	Put16(&h[22], 1);			   // mono
	Put32(&h[24], sampleRate);	   //
	Put32(&h[28], sampleRate * 2); // bytes per second
	Put16(&h[32], 2);			   // bytes per sample
	Put16(&h[34], 16);			   // bits per sample
	std::memcpy(&h[36], "data", 4);
	Put32(&h[40], dataBytes);
	return h;
}

bool WavWriter::open(const std::string &path, uint32_t sampleRate)
{
	close();
	file_ = std::fopen(path.c_str(), "wb");
	sampleRate_ = sampleRate;
	dataBytes_ = 0;
	return file_ && complete();
}

void WavWriter::close()
{
	if (!file_) return;
	complete();
	std::fclose(file_);
	file_ = nullptr;
}

// Write the header with the current sizes, then go back to the end
bool WavWriter::complete()
{
	pending_ = 0;
	const auto header = MakeHeader(sampleRate_, dataBytes_);
	return std::fseek(file_, 0, SEEK_SET) == 0 &&
		   std::fwrite(header.data(), header.size(), 1, file_) == 1 &&
		   std::fseek(file_, 0, SEEK_END) == 0 && std::fflush(file_) == 0;
}

void WavWriter::write(std::span<const uint16_t> samples)
{
	if (!file_ || samples.empty()) return;

	std::vector<uint8_t> bytes(samples.size() * 2);
	for (size_t i = 0; i < samples.size(); ++i)
		Put16(&bytes[i * 2], samples[i] - 0x8000u);

	bool ok = bytes.size() <= kMaxDataBytes - dataBytes_ &&
			  std::fwrite(bytes.data(), bytes.size(), 1, file_) == 1;
	if (ok)
	{
		dataBytes_ += static_cast<uint32_t>(bytes.size());
		pending_ += static_cast<uint32_t>(samples.size());
		if (pending_ >= sampleRate_) ok = complete();
	}
	if (!ok)
	{
		std::fprintf(stderr, "Error: cannot write more sound to the WAV file\n");
		close();
	}
}
