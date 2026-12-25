/*
	wav_writer.h — writes sound to a WAV file as it is produced
*/
#pragma once

#include <cstdint>
#include <cstdio>
#include <span>
#include <string>

// 16-bit mono.  The file can be read at any time, even if the program is killed:
// it is completed about once per second of sound, and when closed.
class WavWriter
{
public:
	WavWriter() = default;
	~WavWriter() { close(); }
	WavWriter(const WavWriter &) = delete;
	WavWriter &operator=(const WavWriter &) = delete;

	bool open(const std::string &path, uint32_t sampleRate);
	bool isOpen() const { return file_ != nullptr; }
	void close();

	// Samples are unsigned, with silence at 0x8000, as the sound devices make them.
	// Stops with a message if the file can't be written.
	void write(std::span<const uint16_t> samples);

private:
	bool complete();

	std::FILE *file_ = nullptr;
	uint32_t sampleRate_ = 0;
	uint32_t dataBytes_ = 0;
	uint32_t pending_ = 0; // samples since the file was last completed
};
