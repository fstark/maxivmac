/*
	test_picture_raster.cpp — machine pictures as pixels
*/

#include "core/gray.h"
#include "doctest/doctest.h"
#include "launcher/picture_raster.h"

#include <array>

using Pixel = std::array<uint8_t, 4>;

static Pixel PixelAt(const Pixels &pixels, float x, float y)
{
	const auto column = static_cast<size_t>(x * static_cast<float>(pixels.width));
	const auto row = static_cast<size_t>(y * static_cast<float>(pixels.height));
	const uint8_t *p = &pixels.rgba[(row * pixels.width + column) * 4];
	return {p[0], p[1], p[2], p[3]};
}

TEST_CASE("A color on a gray monitor: Apple's 30% red, 59% green, 11% blue")
{
	CHECK(GrayOf(0, 0, 0) == 0);
	CHECK(GrayOf(255, 255, 255) == 255);
	CHECK(GrayOf(255, 0, 0) == 77);
	CHECK(GrayOf(0, 255, 0) == 150);
	CHECK(GrayOf(0, 0, 255) == 28);
}

TEST_CASE("Machine picture as pixels")
{
	PictureInput in;
	in.model = MacModel::Plus;
	in.hasSnapshot = true;
	const MachinePicture picture = ComposeMachinePicture(in);
	const Prim *screen = nullptr;
	for (const Prim &p : picture.prims)
		if (p.role == Role::Snapshot) screen = &p;
	REQUIRE(screen);

	const Pixels red{2, 1, {255, 0, 0, 255, 0, 0, 255, 255}}; // and blue
	const Pixels pixels = RasterizeMachinePicture(picture, 128, 1, red);
	REQUIRE(pixels.rgba.size() == 128 * 128 * 4);
	CHECK(PixelAt(pixels, 0, 0)[3] == 0); // nothing around it
	const float middle = screen->y + screen->h / 2;
	CHECK(PixelAt(pixels, screen->x + screen->w * 0.25f, middle) == Pixel{255, 0, 0, 255});
	CHECK(PixelAt(pixels, screen->x + screen->w * 0.75f, middle) == Pixel{0, 0, 255, 255});
}

TEST_CASE("picture: enlarged with hard edges")
{
	const Pixels two{2, 1, {1, 2, 3, 4, 5, 6, 7, 8}};
	const Pixels large = Enlarged(two, 2);
	CHECK(large.width == 4);
	CHECK(large.height == 2);
	const std::vector<uint8_t> row{1, 2, 3, 4, 1, 2, 3, 4, 5, 6, 7, 8, 5, 6, 7, 8};
	std::vector<uint8_t> expected = row;
	expected.insert(expected.end(), row.begin(), row.end());
	CHECK(large.rgba == expected);
	CHECK(Enlarged(Pixels{}, 8).isEmpty());
	CHECK(LoadPng("data/defaults/maxivmac-color.png").width == 32); // the icon of the windows
}
