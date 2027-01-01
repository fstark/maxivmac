/*
	test_machine_picture.cpp

	Tests for the launcher machine pictures: case names, default cases,
	monitor matching and composition.
*/

#include "doctest/doctest.h"
#include "config/mac_file.h"
#include "launcher/machine_picture.h"
#include <algorithm>

static PictureInput input(MacModel m, uint16_t w = 0, uint16_t h = 0, uint8_t depthLog2 = 0)
{
	PictureInput in;
	in.model = m;
	in.screenW = w;
	in.screenH = h;
	in.screenDepthLog2 = depthLog2;
	return in;
}

static int countRole(const MachinePicture &pic, Role role)
{
	return static_cast<int>(
		std::ranges::count_if(pic.prims, [role](const Prim &p) { return p.role == role; }));
}

TEST_CASE("Case names round-trip and ignore case")
{
	for (CaseId id : {CaseId::Mac128K, CaseId::Mac512K, CaseId::Plus, CaseId::PlusPlatinum, CaseId::SE,
					  CaseId::SEHD, CaseId::SEFDHD, CaseId::Classic, CaseId::PB100, CaseId::MacII, CaseId::IIcx,
					  CaseId::LC})
		CHECK(ParseCaseName(CaseName(id)) == id);
	CHECK(ParseCaseName("plus-PLATINUM") == CaseId::PlusPlatinum);
	CHECK_FALSE(ParseCaseName("SE/30"));
	CHECK_FALSE(ParseCaseName(""));
}

TEST_CASE("Default case per model")
{
	CHECK(DefaultCaseFor(MacModel::Mac128K) == CaseId::Mac128K);
	CHECK(DefaultCaseFor(MacModel::Mac512K) == CaseId::Mac512K);
	CHECK(DefaultCaseFor(MacModel::Mac512Ke) == CaseId::Mac512K);
	CHECK(DefaultCaseFor(MacModel::Plus) == CaseId::Plus);
	CHECK(DefaultCaseFor(MacModel::SEFDHD) == CaseId::SEFDHD);
	CHECK(DefaultCaseFor(MacModel::PB100) == CaseId::PB100);
	CHECK(DefaultCaseFor(MacModel::II) == CaseId::MacII);
	CHECK(DefaultCaseFor(MacModel::IIFDHD) == CaseId::MacII);
	CHECK(DefaultCaseFor(MacModel::IIx) == CaseId::MacII);
	CHECK(DefaultCaseFor(MacModel::IIcx) == CaseId::IIcx);
	CHECK(DefaultCaseFor(MacModel::SE30) == CaseId::SEFDHD);
	CHECK(DefaultCaseFor(MacModel::LC) == CaseId::LC);
}

TEST_CASE("Monitor matching follows MONITORS.md")
{
	CHECK(MonitorForScreen(640, 480, 0) == MonitorId::HiResMono);
	CHECK(MonitorForScreen(640, 480, 3) == MonitorId::Rgb13);
	CHECK(MonitorForScreen(512, 384, 3) == MonitorId::Rgb12);
	CHECK(MonitorForScreen(640, 870, 0) == MonitorId::Portrait);
	CHECK(MonitorForScreen(832, 624, 3) == MonitorId::Color16);
	CHECK(MonitorForScreen(1152, 870, 0) == MonitorId::TwoPage);
	CHECK(MonitorForScreen(1152, 870, 3) == MonitorId::Color21);
	CHECK(MonitorForScreen(1024, 768, 3) == MonitorId::Generic);
}

TEST_CASE("Compact Mac at its native screen has no monitor")
{
	MachinePicture pic = ComposeMachinePicture(input(MacModel::Plus));
	CHECK(pic.caseId == CaseId::Plus);
	CHECK(pic.monitor == MonitorId::None);
	CHECK(countRole(pic, Role::Dither) == 1); // mono desktop
}

TEST_CASE("LC is under its 12-inch monitor, and smaller than a Mac II")
{
	const MachinePicture pic = ComposeMachinePicture(input(MacModel::LC));
	CHECK(pic.monitor == MonitorId::Rgb12);
	CHECK(pic.machine.h < pic.screen.h / 3);
}

TEST_CASE("IIcx is as high as a Mac II, and not as wide as its monitor")
{
	const MachinePicture pic = ComposeMachinePicture(input(MacModel::IIcx));
	CHECK(pic.monitor == MonitorId::Rgb13);
	CHECK(pic.machine.w < pic.screen.w);
	CHECK(ComposeMachinePicture(input(MacModel::SE30)).monitor == MonitorId::None);
}

TEST_CASE("Mac II uses the model's default screen")
{
	MachinePicture pic = ComposeMachinePicture(input(MacModel::II));
	CHECK(pic.monitor == MonitorId::Rgb13); // 640x480x8
	CHECK(countRole(pic, Role::DesktopColor) == 1);
}

TEST_CASE("A gray monitor has a gray desktop")
{
	CHECK(MonitorForScreen(640, 480, 3, true) == MonitorId::HiResMono);
	CHECK(MonitorForScreen(1152, 870, 3, true) == MonitorId::TwoPage);
	PictureInput in = input(MacModel::II, 640, 870, 3);
	in.isMonitorGray = true;
	const MachinePicture pic = ComposeMachinePicture(in);
	CHECK(pic.monitor == MonitorId::Portrait);
	CHECK(countRole(pic, Role::DesktopGray) == 1);
	CHECK(countRole(pic, Role::DesktopColor) == 0);
	CHECK(countRole(pic, Role::TitleColor) == 0);
}

TEST_CASE("Compact Mac with a non-native screen gets an external monitor")
{
	MachinePicture pic = ComposeMachinePicture(input(MacModel::Plus, 728, 474, 0));
	CHECK(pic.monitor == MonitorId::Generic);
	CHECK(countRole(pic, Role::Glass) == 2); // the external CRT and the dark built-in one
	CHECK(countRole(pic, Role::Dither) == 1);
}

TEST_CASE("Where the Mac and its screen are")
{
	const auto isIn = [](const Area &in, const Area &out)
	{ return in.x > out.x && in.y > out.y && in.x + in.w < out.x + out.w && in.y + in.h < out.y + out.h; };
	const MachinePicture builtIn = ComposeMachinePicture(input(MacModel::Plus));
	CHECK(isIn(builtIn.screen, builtIn.machine));

	const MachinePicture beside = ComposeMachinePicture(input(MacModel::Plus, 736, 474, 0));
	CHECK(beside.screen.x + beside.screen.w < beside.machine.x);
	CHECK(beside.machine.y + beside.machine.h == doctest::Approx(0.94f));

	const MachinePicture onTop = ComposeMachinePicture(input(MacModel::II));
	CHECK(onTop.screen.y + onTop.screen.h == doctest::Approx(onTop.machine.y));
	CHECK(onTop.machine.x + onTop.machine.w == doctest::Approx(0.94f));
}

TEST_CASE("Case override and missing boot disk")
{
	PictureInput in = input(MacModel::Plus);
	in.caseId = CaseId::PlusPlatinum;
	in.bootDiskMissing = true;
	MachinePicture pic = ComposeMachinePicture(in);
	CHECK(pic.caseId == CaseId::PlusPlatinum);
	CHECK(std::ranges::any_of(pic.prims, [](const Prim &p) { return p.glyph == '?'; }));
}

TEST_CASE("Pictures fit in the unit square")
{
	for (auto in : {input(MacModel::Plus), input(MacModel::PB100), input(MacModel::II, 1152, 870, 0),
					input(MacModel::SE, 1024, 768, 0), input(MacModel::II, 1024, 768, 3)})
	{
		for (const Prim &p : ComposeMachinePicture(in).prims)
		{
			CHECK(p.x >= -0.001f);
			CHECK(p.y >= -0.001f);
			CHECK(p.x + p.w <= 1.001f);
			CHECK(p.y + p.h <= 1.001f);
		}
	}
}

TEST_CASE("ParseMacFile: case key")
{
	MacFileEntry e;
	std::string err;
	REQUIRE(ParseMacFileFromString(R"({ "model": "SE", "case": "SE-HD" })", "t.mac", e, err));
	CHECK(e.caseId == CaseId::SEHD);
	CHECK_FALSE(ParseMacFileFromString(R"({ "model": "SE", "case": "SE/30" })", "t.mac", e, err));
	CHECK(err.find("unknown case") != std::string::npos);
}
