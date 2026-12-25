/*
	test_wav_writer — WAV files written by --audio-out
*/

#include <doctest/doctest.h>
#include "util/wav_writer.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

static std::vector<uint8_t> ReadAll(const std::filesystem::path &p)
{
	std::ifstream in(p, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), {}};
}

static uint32_t Get32(const std::vector<uint8_t> &b, size_t at)
{
	return b[at] | b[at + 1] << 8 | b[at + 2] << 16 | static_cast<uint32_t>(b[at + 3]) << 24;
}

TEST_CASE("WavWriter")
{
	const auto path = std::filesystem::temp_directory_path() / "maxivmac_test.wav";
	WavWriter w;
	REQUIRE(w.open(path.string(), 100));

	SUBCASE("unsigned samples become signed ones, and silence is 0")
	{
		w.write(std::vector<uint16_t>{0x8000, 0xFFFF, 0x0000, 0x8001});
		w.close();
		const auto b = ReadAll(path);
		REQUIRE(b.size() == 44 + 8);
		CHECK(Get32(b, 4) == 36 + 8);
		CHECK(Get32(b, 24) == 100);
		CHECK(Get32(b, 40) == 8);
		CHECK(std::vector<uint8_t>(b.begin() + 44, b.end()) ==
			  std::vector<uint8_t>{0, 0, 0xFF, 0x7F, 0x00, 0x80, 1, 0});
	}
	SUBCASE("the file is complete after each second, without being closed")
	{
		w.write(std::vector<uint16_t>(99, 0x8000));
		w.write(std::vector<uint16_t>(1, 0x8000));
		const auto b = ReadAll(path);
		REQUIRE(b.size() == 44 + 200);
		CHECK(Get32(b, 40) == 200);
	}
	w.close();
	std::filesystem::remove(path);
}

TEST_CASE("WavWriter: a file that can't be created")
{
	WavWriter w;
	CHECK_FALSE(w.open("/nonexistent/folder/a.wav", 100));
	CHECK_FALSE(w.isOpen());
	w.write(std::vector<uint16_t>{1, 2, 3}); // ignored
}
