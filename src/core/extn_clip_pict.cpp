/*
	extn_clip_pict.cpp — PICT clipboard command handlers.

	Handles PictExport ($109), PictHasImage ($10A), PictImport ($10B).
	PictExport receives two-pass pixel data from the guest (white-bg
	and black-bg renders), composites to RGBA, encodes as PNG, and
	passes it to the host pasteboard.
*/

#include "core/extn_clip_pict.h"
#include "core/extn_clip.h"
#include "core/diag.h"
#include "core/pict_convert.h"
#include "platform/host_pasteboard.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

/* Guest RAM access */
extern uint8_t get_vm_byte(uint32_t addr);
extern void put_vm_byte(uint32_t addr, uint8_t b);
extern uint16_t get_vm_word(uint32_t addr);
extern uint32_t get_vm_long(uint32_t addr);

/* ── State for two-pass compositing ──────────────────── */

namespace
{
struct Picture
{
	int width = 0;
	int height = 0;
	int depth = 0; /* 1 or 32 */
	int rowBytes = 0;
	std::vector<uint8_t> pixels; /* height rows of rowBytes */

	bool sameShape(const Picture &o) const
	{
		return width == o.width && height == o.height && depth == o.depth && rowBytes == o.rowBytes;
	}
};
} // namespace

/* The white-background pass, held until the black-background pass arrives */
static std::optional<Picture> s_whitePass;

/* ── Read pixel data from guest RAM ──────────────────── */

/*
	Read a BitMap or PixMap struct from guest RAM and bulk-read
	the pixel data it points to.

	Mac struct layouts (big-endian in guest RAM):

	BitMap (14 bytes):
	  +0  long   baseAddr
	  +4  word   rowBytes      (high bit = 0)
	  +6  Rect   bounds (8 bytes: top, left, bottom, right)

	PixMap (extends BitMap, 50 bytes total):
	  +4  word   rowBytes      (high bit = 1, mask 0x3FFF)
	  +34 word   pixelSize     (bits per pixel)

	Discrimination: if rawRowBytes & 0x8000 → PixMap.

	Any program can send any values: the result is empty unless the rows hold
	the width and the whole is of a reasonable size.
*/
static std::optional<Picture> ReadPictureFromGuest(uint32_t structPtr)
{
	const uint16_t rawRB = get_vm_word(structPtr + 4);
	const bool isPixMap = (rawRB & 0x8000) != 0;
	const auto top = static_cast<int16_t>(get_vm_word(structPtr + 6));
	const auto left = static_cast<int16_t>(get_vm_word(structPtr + 8));
	const auto bottom = static_cast<int16_t>(get_vm_word(structPtr + 10));
	const auto right = static_cast<int16_t>(get_vm_word(structPtr + 12));

	Picture p;
	p.width = right - left;
	p.height = bottom - top;
	p.depth = isPixMap ? get_vm_word(structPtr + 34) : 1;
	p.rowBytes = rawRB & 0x3FFF;

	DIAG(CLIP, "PictExport: %dx%d depth=%d rb=%d struct=$%08X\n", p.width, p.height, p.depth,
		 p.rowBytes, structPtr);

	if (p.width <= 0 || p.height <= 0) return {};
	if (p.depth != 1 && p.depth != 32) return {};
	if (p.rowBytes < (p.depth == 1 ? (p.width + 7) / 8 : p.width * 4)) return {};

	const uint64_t size = uint64_t(p.rowBytes) * p.height;
	const uint64_t rgbaSize = uint64_t(p.width) * p.height * 4;
	if (std::max(size, rgbaSize) > kMaxClipBytes) return {};

	const uint32_t baseAddr = get_vm_long(structPtr);
	p.pixels.resize(size);
	for (size_t i = 0; i < size; ++i)
		p.pixels[i] = get_vm_byte(baseAddr + static_cast<uint32_t>(i));
	return p;
}

/* ── Command handlers ────────────────────────────────── */

void HandlePictExport(uint32_t regParam[], uint16_t &regResult)
{
	const uint32_t structPtr = regParam[0];
	const uint32_t pass = regParam[1]; /* 0 = white bg, 1 = black bg */

	const std::optional<Picture> white = std::exchange(s_whitePass, std::nullopt);
	std::optional<Picture> pict = ReadPictureFromGuest(structPtr);
	regResult = 1;
	if (!pict)
	{
		DIAG(CLIP, "PictExport: pass %u refused\n", pass);
		return;
	}

	if (pass == 0)
	{
		s_whitePass = std::move(pict);
		regResult = 0;
		return;
	}

	/* Black-background pass — composite and push to host clipboard */
	if (!white || !white->sameShape(*pict)) return;

	const auto composite = pict->depth == 1 ? Composite1Bit : Composite32Bit;
	const std::vector<uint8_t> rgba = composite(white->pixels.data(), pict->pixels.data(),
												pict->width, pict->height, pict->rowBytes);

	auto png = EncodeRGBAPng(rgba.data(), pict->width, pict->height);
	if (!png.empty())
	{
		DIAG(CLIP, "PictExport: composited %dx%d depth=%d -> %zu bytes PNG\n", pict->width,
			 pict->height, pict->depth, png.size());
		GetHostPasteboard().setGuestImage(std::move(png));
	}
	regResult = 0;
}

void HandlePictHasImage(uint32_t regParam[], uint16_t &regResult)
{
	int w = 0, h = 0;
	bool has = GetHostPasteboard().hasImage(&w, &h);

	DIAG(CLIP, "PictHasImage: has=%d %dx%d\n", has, w, h);

	regParam[0] = has ? 1 : 0;
	regParam[1] = static_cast<uint32_t>(w);
	regParam[2] = static_cast<uint32_t>(h);
	regResult = 0;
}

void HandlePictImport(uint32_t regParam[], uint16_t &regResult)
{
	uint32_t bufAddr = regParam[0];
	uint32_t rowBytes = regParam[1];
	uint32_t depth = regParam[2];
	uint32_t width = regParam[3];
	uint32_t height = regParam[4];

	DIAG(CLIP, "PictImport: buf=$%08X rb=%u depth=%u %ux%u\n", bufAddr, rowBytes, depth, width,
		 height);

	/* Decode PNG from host clipboard to RGBA */
	int imgW = 0, imgH = 0;
	auto rgba = GetHostPasteboard().getImageRGBA(&imgW, &imgH);
	if (rgba.empty())
	{
		DIAG(CLIP, "PictImport: failed to decode PNG from clipboard\n");
		regResult = 1;
		return;
	}

	/* Require exact dimension match (guest allocates from PictHasImage) */
	if (static_cast<uint32_t>(imgW) != width || static_cast<uint32_t>(imgH) != height)
	{
		DIAG(CLIP, "PictImport: dimension mismatch: host=%dx%d guest=%ux%u\n", imgW, imgH, width,
			 height);
		regResult = 2;
		return;
	}

	/* Convert RGBA to guest format and write into guest RAM */
	if (depth == 1)
	{
		int outRB = 0;
		auto bits = RGBATo1Bit(rgba.data(), imgW, imgH, outRB);

		for (int y = 0; y < imgH; ++y)
		{
			int copyBytes =
				(outRB < static_cast<int>(rowBytes)) ? outRB : static_cast<int>(rowBytes);
			for (int x = 0; x < copyBytes; ++x)
			{
				put_vm_byte(bufAddr + y * rowBytes + x, bits[y * outRB + x]);
			}
		}
	}
	else
	{
		int outRB = 0;
		auto xrgb = RGBATo32Bit(rgba.data(), imgW, imgH, outRB);

		for (int y = 0; y < imgH; ++y)
		{
			int copyBytes =
				(outRB < static_cast<int>(rowBytes)) ? outRB : static_cast<int>(rowBytes);
			for (int x = 0; x < copyBytes; ++x)
			{
				put_vm_byte(bufAddr + y * rowBytes + x, xrgb[y * outRB + x]);
			}
		}
	}

	DIAG(CLIP, "PictImport: wrote %ux%u depth=%u into guest RAM\n", width, height, depth);
	regResult = 0;
}

void ExtnPictReset()
{
	s_whitePass.reset();
}
