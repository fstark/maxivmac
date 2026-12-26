/*
	test_clipboard.cpp — The clipboard commands ($1xx) and the host pasteboard.

	The tests send the commands the INIT sends, with a fake system clipboard
	on the other side.
*/

#include "core/extn_clip.h"
#include "core/pict_convert.h"
#include "platform/host_pasteboard.h"

#include <doctest/doctest.h>

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

extern uint8_t g_ram[4096];

namespace
{

constexpr uint16_t kClipExport = 0x101, kClipImport = 0x102, kClipGetLen = 0x104,
				   kClipSeqNo = 0x105, kPictExport = 0x109, kPictHasImage = 0x10A,
				   kPictImport = 0x10B, kClipCommit = 0x10C, kClipBegin = 0x10D;

struct FakeSystem : SystemClipboard
{
	std::string utf8;
	std::vector<uint8_t> image;
	int writes = 0;

	void read(std::string &t, std::vector<uint8_t> &p) override
	{
		t = utf8;
		p = image;
	}
	void write(const std::string &t, const std::vector<uint8_t> &p) override
	{
		utf8 = t;
		image = p;
		writes++;
	}
};

struct Clipboard
{
	HostPasteboard &pb = GetHostPasteboard();
	FakeSystem *system = new FakeSystem;
	uint32_t p[7] = {};

	Clipboard()
	{
		pb = HostPasteboard();
		pb.attach(std::unique_ptr<SystemClipboard>(system));
		ExtnClipReset();
	}
	~Clipboard() { pb = HostPasteboard(); }

	uint16_t send(uint16_t cmd, uint32_t p0 = 0, uint32_t p1 = 0, uint32_t p2 = 0, uint32_t p3 = 0,
				  uint32_t p4 = 0)
	{
		uint16_t result = 0xFFFF;
		p[0] = p0, p[1] = p1, p[2] = p2, p[3] = p3, p[4] = p4;
		ExtnClipDispatch(cmd, p, result);
		return result;
	}
	uint32_t seq()
	{
		send(kClipSeqNo);
		return p[0];
	}
	bool fromGuest()
	{
		send(kClipSeqNo);
		return p[1] != 0;
	}

	void exportText(const std::string &macRoman)
	{
		std::memcpy(g_ram + 0x100, macRoman.data(), macRoman.size());
		CHECK(send(kClipExport, 0x100, static_cast<uint32_t>(macRoman.size())) == 0);
	}
	std::string importText()
	{
		send(kClipGetLen);
		const uint32_t len = p[0];
		CHECK(send(kClipImport, 0x100, len) == 0);
		CHECK(p[1] == len);
		return std::string(reinterpret_cast<char *>(g_ram + 0x100), len);
	}

	/* A 16 x 2 bitmap: `ink` drawn on white, then on black */
	void exportPict(uint16_t ink)
	{
		const uint8_t bitmap[14] = {0, 0, 0x03, 0x00, 0, 2, 0, 0, 0, 0, 0, 2, 0, 16};
		std::memcpy(g_ram + 0x200, bitmap, sizeof(bitmap));
		for (int pass = 0; pass < 2; pass++)
		{
			for (int row = 0; row < 2; row++)
			{
				const uint16_t bits = pass ? 0xFFFF : ink;
				g_ram[0x300 + row * 2] = static_cast<uint8_t>(bits >> 8);
				g_ram[0x301 + row * 2] = static_cast<uint8_t>(bits);
			}
			CHECK(send(kPictExport, 0x200, static_cast<uint32_t>(pass)) == 0);
		}
	}
};

std::vector<uint8_t> png(int w, int h, uint8_t grey)
{
	std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, grey);
	for (size_t i = 3; i < rgba.size(); i += 4)
		rgba[i] = 255;
	return EncodeRGBAPng(rgba.data(), w, h);
}

} // namespace

TEST_CASE("clipboard: text and image copied together reach the host together")
{
	Clipboard c;
	c.send(kClipBegin);
	c.exportText("caf\x8E\rtwo");
	c.exportPict(0xF0F0);
	CHECK(c.system->writes == 0); /* nothing half done */
	c.send(kClipCommit);

	CHECK(c.system->writes == 1);
	CHECK(c.system->utf8 == "café\ntwo");
	CHECK(!c.system->image.empty());
	int w = 0, h = 0;
	CHECK(c.pb.hasImage(&w, &h));
	CHECK(w == 16);
	CHECK(h == 2);
}

TEST_CASE("clipboard: a new copy replaces everything of the old one")
{
	Clipboard c;
	c.send(kClipBegin);
	c.exportPict(0xF0F0);
	c.send(kClipCommit);
	c.send(kClipBegin);
	c.exportText("only text");
	c.send(kClipCommit);
	CHECK(c.system->utf8 == "only text");
	CHECK(c.system->image.empty());
}

TEST_CASE("clipboard: a guest copy never looks like a host copy")
{
	Clipboard c;
	const uint32_t before = c.seq();
	/* A line feed changes on its way to the host and back */
	for (const char *text : {"plain", "line\nfeed", "return\r", "\x8E\xF0"})
	{
		c.send(kClipBegin);
		c.exportText(text);
		c.send(kClipCommit);
		c.pb.onClipboardUpdate(); /* the system reports our own change */
		CHECK(c.seq() == before);
		CHECK(c.fromGuest());
	}
	c.send(kClipBegin);
	c.exportPict(0x1234);
	c.send(kClipCommit);
	c.pb.onClipboardUpdate();
	CHECK(c.seq() == before);
}

TEST_CASE("clipboard: every host copy is noticed, whatever its size")
{
	Clipboard c;
	uint32_t seq = c.seq();
	auto hostCopies = [&](const std::string &text, std::vector<uint8_t> image)
	{
		c.system->utf8 = text;
		c.system->image = std::move(image);
		c.pb.onClipboardUpdate();
		const uint32_t now = c.seq();
		const bool changed = now != seq;
		seq = now;
		return changed;
	};
	CHECK(hostCopies("one", {}));
	CHECK_FALSE(c.fromGuest());
	CHECK(hostCopies("two", {}));
	CHECK_FALSE(hostCopies("two", {}));
	CHECK(hostCopies("", png(8, 8, 10)));
	CHECK(hostCopies("", png(8, 8, 200))); /* same size: used to be missed (CLP-3) */
	CHECK(hostCopies("two", png(8, 8, 200)));
	CHECK(c.importText() == "two");
}

TEST_CASE("clipboard: an application passing on the same contents changes nothing")
{
	Clipboard c;
	c.system->utf8 = "from the host";
	c.pb.onClipboardUpdate();
	const uint32_t seq = c.seq();
	c.send(kClipBegin);
	c.exportText("from the host");
	c.send(kClipCommit);
	CHECK(c.system->writes == 0);
	CHECK(c.seq() == seq);
	CHECK_FALSE(c.fromGuest());
}

TEST_CASE("clipboard: a copy the host can't use leaves the host clipboard alone")
{
	Clipboard c;
	c.system->utf8 = "keep me";
	c.pb.onClipboardUpdate();
	c.send(kClipBegin);
	c.send(kClipCommit);
	CHECK(c.system->utf8 == "keep me");
	CHECK(c.importText() == "keep me");
}

TEST_CASE("clipboard: a restart drops a copy that was never committed")
{
	Clipboard c;
	c.send(kClipBegin);
	c.exportText("lost");
	ExtnClipReset();
	/* An older INIT: no begin, no commit */
	c.exportText("old INIT");
	CHECK(c.system->utf8 == "old INIT");
	c.exportPict(0xFFFF);
	CHECK(c.system->utf8 == "");
	CHECK(!c.system->image.empty());
}

/* Any program in the Mac can send these, with any value */
TEST_CASE("clipboard: a picture whose sizes don't agree is refused")
{
	struct Shape
	{
		uint16_t rowBytes, top, left, bottom, right, depth;
	};
	constexpr uint16_t kPixMap = 0x8000;
	Clipboard c;
	auto send = [&](const Shape &s, uint32_t pass)
	{
		const std::pair<int, uint16_t> words[] = {{0, 0},		 {2, 0x300},   {4, s.rowBytes},
												  {6, s.top},	 {8, s.left},  {10, s.bottom},
												  {12, s.right}, {34, s.depth}};
		for (auto [at, v] : words)
		{
			g_ram[0x200 + at] = static_cast<uint8_t>(v >> 8);
			g_ram[0x201 + at] = static_cast<uint8_t>(v);
		}
		return c.send(kPictExport, 0x200, pass);
	};
	const Shape good{kPixMap | 64, 0, 0, 2, 16, 32};

	SUBCASE("on its own")
	{
		const Shape bad[] = {
			{kPixMap | 60, 0, 0, 2, 16, 32},			// rows shorter than 16 pixels
			{1, 0, 0, 2, 16, 0},						// the same, for a bitmap
			{kPixMap | 64, 0, 0, 2, 16, 8},				// a depth we don't read
			{kPixMap | 64, 2, 0, 0, 16, 32},			// height -2
			{kPixMap | 64, 0, 16, 2, 0, 32},			// width -16
			{kPixMap | 64, 0, 0, 0, 16, 32},			// nothing
			{0x3FFE, 0x8000, 0, 0x7FFF, 16, 0},			// 1 GB of rows
			{0x2000, 0x8000, 0x8000, 0x7FFF, 0x7FFF, 0} // 16 GB once in colour
		};
		for (const Shape &s : bad)
		{
			CAPTURE(s.rowBytes);
			CAPTURE(s.depth);
			CHECK(send(s, 0) != 0);
			CHECK(send(s, 1) != 0); // and the first pass wasn't kept
		}
	}
	SUBCASE("between the two passes")
	{
		const Shape other[] = {{kPixMap | 128, 0, 0, 2, 16, 32}, // longer rows
							   {2, 0, 0, 2, 16, 0},				 // black and white
							   {kPixMap | 64, 0, 0, 1, 16, 32}}; // less high
		for (const Shape &s : other)
		{
			CHECK(send(s, 0) == 0);
			CHECK(send(good, 1) != 0);
			CHECK(send(good, 1) != 0); // the first pass is gone
		}
	}
	SUBCASE("and the next good one still works")
	{
		CHECK(send({kPixMap | 60, 0, 0, 2, 16, 32}, 0) != 0);
		c.send(kClipBegin);
		CHECK(send(good, 0) == 0);
		CHECK(send(good, 1) == 0);
		c.send(kClipCommit);
		CHECK(!c.system->image.empty());
	}
}

TEST_CASE("clipboard: text longer than a Mac can hold is refused")
{
	Clipboard c;
	CHECK(c.send(kClipExport, 0x100, 0xFFFFFFFF) != 0);
	c.exportText("Hello");
	CHECK(c.system->utf8 == "Hello");
}

TEST_CASE("clipboard: image import writes black and white bits")
{
	Clipboard c;
	c.system->image = png(16, 2, 0);
	c.pb.onClipboardUpdate();
	c.send(kPictHasImage);
	CHECK(c.p[0] == 1);
	CHECK(c.p[1] == 16);
	CHECK(c.p[2] == 2);
	CHECK(c.send(kPictImport, 0x400, 2, 1, 16, 2) == 0);
	CHECK(g_ram[0x400] == 0xFF);
	CHECK(g_ram[0x403] == 0xFF);

	c.system->image = {'j', 'u', 'n', 'k'};
	c.pb.onClipboardUpdate();
	c.send(kPictHasImage);
	CHECK(c.p[0] == 0);
}
