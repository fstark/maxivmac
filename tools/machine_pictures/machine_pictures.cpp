/*
	machine_pictures.cpp

	Writes an SVG contact sheet of every launcher machine picture, in all
	looks, for reviewing the drawings.

	Usage: machine-pictures <out.svg> [size]
*/

#include "launcher/machine_picture.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <vector>

namespace
{

struct Sample
{
	const char *label;
	PictureInput in;
};

PictureInput withScreen(MacModel m, uint16_t w, uint16_t h, uint8_t depthLog2)
{
	PictureInput in;
	in.model = m;
	in.screenW = w;
	in.screenH = h;
	in.screenDepthLog2 = depthLog2;
	return in;
}

PictureInput withCase(MacModel m, CaseId c)
{
	PictureInput in;
	in.model = m;
	in.caseId = c;
	return in;
}

std::vector<Sample> samples()
{
	PictureInput missing;
	missing.model = MacModel::Plus;
	missing.bootDiskMissing = true;
	return {
		{"128K", withCase(MacModel::Mac128K, CaseId::Mac128K)},
		{"Plus", withCase(MacModel::Plus, CaseId::Plus)},
		{"Plus-platinum", withCase(MacModel::Plus, CaseId::PlusPlatinum)},
		{"SE", withCase(MacModel::SE, CaseId::SE)},
		{"SE-HD", withCase(MacModel::SE, CaseId::SEHD)},
		{"Classic", withCase(MacModel::Classic, CaseId::Classic)},
		{"PB100", withCase(MacModel::PB100, CaseId::PB100)},
		{"Plus, no disk", missing},
		{"II 640x480x1", withScreen(MacModel::II, 640, 480, 0)},
		{"II 512x384x8", withScreen(MacModel::II, 512, 384, 3)},
		{"II 640x480x8", withScreen(MacModel::II, 640, 480, 3)},
		{"II 640x870x1", withScreen(MacModel::II, 640, 870, 0)},
		{"II 832x624x8", withScreen(MacModel::II, 832, 624, 3)},
		{"II 1152x870x1", withScreen(MacModel::II, 1152, 870, 0)},
		{"II 1152x870x8", withScreen(MacModel::II, 1152, 870, 3)},
		{"II 1024x768x8", withScreen(MacModel::II, 1024, 768, 3)},
		{"Plus 728x474x1", withScreen(MacModel::Plus, 728, 474, 0)},
		{"SE 1024x768x1", withScreen(MacModel::SE, 1024, 768, 0)},
	};
}

constexpr Look kLooks[] = {Look::Outline, Look::Shaded, Look::ShadedOutline};

std::string cell(const Sample &s, int size, int x, int y)
{
	const MachinePicture pic = ComposeMachinePicture(s.in);
	std::string out;
	for (int i = 0; i < 3; i++)
		out += std::format(R"svg(<g transform="translate({},{})">{}</g>)svg", x + i * (size + 8), y,
						   MachinePictureToSvg(pic, kLooks[i], size));
	out += std::format(
		R"(<text x="{}" y="{}" font-family="Helvetica, Arial, sans-serif" font-size="13">{}</text>)", x,
		y + size + 16, s.label);
	return out;
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: %s <out.svg> [size]\n", argv[0]);
		return 1;
	}
	const int size = argc > 2 ? std::atoi(argv[2]) : 128;
	const auto all = samples();
	constexpr int kCols = 3;
	const int cellW = 3 * (size + 8) + 24, cellH = size + 32;
	const int rows = (static_cast<int>(all.size()) + kCols - 1) / kCols;
	// Square, so that Quick Look previews (qlmanage -t) show it whole.
	const int w = std::max(kCols * cellW + 24, rows * cellH + 24), h = w;

	std::string svg = std::format(
		R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}"><rect width="{0}" height="{1}" fill="#c7c7c7"/>)",
		w, h);
	for (size_t i = 0; i < all.size(); i++)
		svg += cell(all[i], size, 24 + static_cast<int>(i % kCols) * cellW,
					16 + static_cast<int>(i / kCols) * cellH);
	svg += "</svg>\n";

	std::ofstream(argv[1]) << svg;
	return 0;
}
