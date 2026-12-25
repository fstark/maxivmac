/*
	cmd_clipboard.cpp — Debugger command: look at and set the host clipboard.

	Without a window there is no system clipboard, so a script's `set` stands
	in for a copy made in a host application.
*/

#include "debugger/debugger.h"
#include "debugger/dbg_io.h"
#include "debugger/cmd_parser.h"
#include "platform/host_pasteboard.h"
#include "util/macroman.h"

#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

static void ShowClipboard(DbgIO &io)
{
	const HostPasteboard &pb = GetHostPasteboard();

	io.write("clipboard: seq %u, copied in the %s\n", pb.seq(),
			 pb.isFromGuest() ? "guest" : "host");
	if (pb.hasText())
	{
		const std::string &mr = pb.textMacRoman();
		std::string utf8 =
			UTF8FromMacRoman(std::span(reinterpret_cast<const uint8_t *>(mr.data()), mr.size()));
		io.write("  text, %zu characters: \"%s\"\n", mr.size(), utf8.c_str());
	}
	int w = 0, h = 0;
	if (pb.hasImage(&w, &h)) io.write("  image, %dx%d\n", w, h);
	if (!pb.hasText() && !pb.hasImage(&w, &h)) io.write("  empty\n");
}

static bool LoadPng(Debugger &dbg, const std::string &name, std::vector<uint8_t> &png)
{
	std::ifstream in(dbg.scriptRelative(name), std::ios::binary);
	png.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	if (!png.empty()) return true;
	dbg.io().write("clipboard: can't read %s\n", name.c_str());
	return false;
}

void CmdClipboard(Debugger &dbg, const std::vector<Token> &args)
{
	auto &io = dbg.io();
	const std::string sub = args.empty() ? "" : args[0].text;

	if (sub.empty())
	{
		ShowClipboard(io);
	}
	else if (sub == "set" && args.size() >= 2)
	{
		std::vector<uint8_t> png;
		if (args.size() >= 3 && !args[2].text.empty() && !LoadPng(dbg, args[2].text, png)) return;
		GetHostPasteboard().copyFromHost(args[1].text, std::move(png));
		ShowClipboard(io);
	}
	else if (sub == "save" && args.size() >= 2)
	{
		const auto &png = GetHostPasteboard().png();
		if (png.empty())
		{
			io.write("clipboard: no image\n");
			return;
		}
		std::ofstream out(dbg.scriptRelative(args[1].text), std::ios::binary);
		out.write(reinterpret_cast<const char *>(png.data()),
				  static_cast<std::streamsize>(png.size()));
		io.write(out ? "clipboard: image saved\n" : "clipboard: can't write the image\n");
	}
	else
	{
		io.write("usage: guest clipboard [set \"text\" [image.png] | save image.png]\n");
	}
}
