/*
	machine_panel_popups.cpp — the settings of each thing on the desk
*/

#include "core/memory_size.h"
#include "core/speed.h"
#include "launcher/battery.h"
#include "launcher/machine_text.h"
#include "launcher/tips.h"
#include "platform/desk_window.h"
#include "platform/host_shell.h"
#include "platform/machine_panel.h"
#include "platform/ui_script.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <functional>

using namespace desk;

std::string UserFolder(); // machine_panel.cpp

static constexpr float kRow = 34, kChoice = 32, kGap = 12;

/* ── Pieces ───────────────────────────────────────────── */

float MachinePanel::drawNote(Ui &ui, float x, float y, float width, const std::string &note) const
{
	if (note.empty()) return 0;
	ui.draw()->ChannelsSplit(2); // the box goes behind, once its height is known
	ui.draw()->ChannelsSetCurrent(1);
	const float height = ui.paragraph(x + 10, y + 8, width - 20, note, Font::Body, kInk) + 16;
	ui.draw()->ChannelsSetCurrent(0);
	ui.draw()->AddRectFilled({x, y}, {x + width, y + height}, kNote, 6);
	ui.draw()->ChannelsMerge();
	return height + kGap;
}

static float Title(Ui &ui, float x, float y, float width, const std::string &title)
{
	ui.text(x, y, title, Font::LabelBold, kInk, width);
	return ui.lineHeight(Font::LabelBold) + 9;
}

static float Label(Ui &ui, float x, float y, const char *label)
{
	ui.text(x, y, label, Font::SmallBold, kQuiet);
	return ui.lineHeight(Font::SmallBold) + 5;
}

/* Short choices side by side.  Calls draw(index, rect), and returns the height. */
static float Grid(float x, float y, float width, size_t count, size_t columns,
				  const std::function<void(size_t, const Rect &)> &draw)
{
	static constexpr float kSpace = 6, kHeightOfOne = 30;
	const float w = (width - static_cast<float>(columns - 1) * kSpace) / static_cast<float>(columns);
	for (size_t i = 0; i < count; i++)
		draw(i, {x + static_cast<float>(i % columns) * (w + kSpace),
				 y + static_cast<float>(i / columns) * (kHeightOfOne + kSpace), w, kHeightOfOne});
	const size_t rows = (count + columns - 1) / columns;
	return static_cast<float>(rows) * (kHeightOfOne + kSpace) - kSpace;
}

/* Links, on as many lines as needed */
struct Links
{
	Ui &ui;
	float left, x, y, right;

	bool link(const char *label)
	{
		const float width = ui.widthOf(label, Font::Body);
		if (x > left && x + width > right)
		{
			x = left;
			y += 30;
		}
		const bool isClicked = ui.link(label, x, y);
		x += width + 18;
		return isClicked;
	}
	float bottom() const { return y + ui.lineHeight(Font::Body) + 2; }
};

/* ── Which one is open ────────────────────────────────── */

void MachinePanel::drawPopups(Ui &ui, SDL_Window *window)
{
	const auto popup = [&](const char *name, float x, float y, float width, const Ui::Content &content)
	{ ui.popup(name, x, y, width, content); };
	const auto above = [&](const char *name, float x, float y, float width, const Ui::Content &content)
	{ ui.popup(name, x, y, width, content, Ui::Grows::Up); };
	const Rect disk = driveRect(static_cast<size_t>(std::max(at_, 0))), next = driveRect(edit_.entry().drives.size());
	static constexpr float kBottom = 586;
	const float deviceY = at_ >= 0 && at_ <= 6 ? scsiRect(at_).y - 10 : 122;
	popup("monitor", 440, 92, 360, [&](float x, float y, float w) { return monitorPopup(ui, x, y, w); });
	popup("sizes", 440, 330, 330, [&](float x, float y, float w) { return sizesPopup(ui, x, y, w); });
	popup("size", 440, 92, 330, [&](float x, float y, float w) { return sizePopup(ui, x, y, w); });
	popup("mac", 440, 92, 330, [&](float x, float y, float w) { return macPopup(ui, x, y, w); });
	above("floppy", disk.x, disk.y - 10, 320,
		  [&](float x, float y, float w) { return drivePopup(ui, x, y, w); });
	above("add floppy", next.x, next.y - 10, 300, [&](float x, float y, float w) { return addDrivePopup(ui, window, x, y, w); });
	popup("device", 178, deviceY, 320, [&](float x, float y, float w) { return devicePopup(ui, window, x, y, w); });
	popup("add device", 178, deviceY, 320,
		  [&](float x, float y, float w) { return addDevicePopup(ui, window, x, y, w); });
	popup("new disk", 178, deviceY, 320, [&](float x, float y, float w) { return newDiskPopup(ui, x, y, w); });
	above("network", 20, kBottom, 360, [&](float x, float y, float w) { return networkPopup(ui, x, y, w); });
	above("port", 20, kBottom, 360, [&](float x, float y, float w) { return portPopup(ui, x, y, w); });
	above("folders", 231, kBottom, 480, [&](float x, float y, float w) { return foldersPopup(ui, window, x, y, w); });
	above("speed", 442, kBottom, 330, [&](float x, float y, float w) { return speedPopup(ui, x, y, w); });
	above("battery", 500, kBottom, 380, [&](float x, float y, float w) { return batteryPopup(ui, x, y, w); });
	popup("tips", 432, 122, 440, [&](float x, float y, float w) { return tipsPopup(ui, x, y, w); });
	popup("message", 270, 250, 360,
		  [&](float x, float y, float w)
		  {
			  const float height = ui.paragraph(x, y, w, note_, Font::Body, kInk) + kGap;
			  if (ui.button("OK", {x + w - 80, y + height, 80, 32}, true)) ui.closePopup();
			  return height + 32;
		  });
}

/* ── Need to know ─────────────────────────────────────── */

/* The title of each one, and the text of one of them */
float MachinePanel::tipsPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	const std::vector<const Tip *> tips = TipsFor(edit_.entry());
	for (size_t i = 0; i < tips.size(); i++)
	{
		if (i > 0) y += kGap;
		if (i != openTip_)
		{
			if (ui.link(tips[i]->title, x, y, width)) openTip_ = i;
			y += ui.lineHeight(Font::Body);
			continue;
		}
		y += Title(ui, x, y, width, tips[i]->title);
		y += ui.paragraph(x, y, width, tips[i]->text, Font::Body, kInk);
	}
	return y - top;
}

/* ── The monitor and the Mac ──────────────────────────── */

float MachinePanel::monitorPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	const MacModel model = edit_.entry().model;
	const ScreenSize screen = ScreenOf(edit_.entry());
	y += Title(ui, x, y, width, HasMonitor(model) ? "Which monitor?" : "How large is its screen?");
	y += drawNote(ui, x, y, width, note_);
	const bool isListed = std::ranges::any_of(Monitors(model), [&](const Monitor &m) { return edit_.isMonitor(m); });
	y += monitorChoices(ui, x, y, width);
	if (CanHaveAnySize(model) || !isListed)
	{
		const std::string size = isListed ? "" : SizeText(screen.width, screen.height);
		if (ui.choice("Another size…", size, {x, y, width, kChoice}, !isListed, CanHaveAnySize(model)))
		{
			width_ = std::to_string(screen.width);
			height_ = std::to_string(screen.height);
			open(ui, "size");
		}
		y += kRow;
	}
	if (!HasMonitor(model)) return y - 2 - top;
	y += kGap - 2;
	if (edit_.entry().multipleScan)
		y += ui.paragraph(x, y, width, "With System 7.5, you choose the size in the Mac, in its Monitors control panel. An earlier "
									   "System stays at " + SizeText(screen.width, screen.height) + ".", Font::Label, kQuiet) + 6;
	y += videoMemoryChoices(ui, x, y, width) + 8;
	const std::string limit = HasDirectColors(edit_.entry()) ? " System 6 stops at 256, unless it has 32-Bit QuickDraw." : "";
	y += ui.paragraph(x, y, width, std::string("You choose the ") + (screen.isGray ? "grays" : "colors") + " in the Mac, in Monitors." + limit, Font::Label, kQuiet);
	return y - top;
}

/* With gray ones, the list is long: the others are on two columns */
float MachinePanel::monitorChoices(Ui &ui, float x, float y, float width)
{
	const float top = y;
	const std::span<const Monitor> monitors = Monitors(edit_.entry().model);
	const auto firstGray = static_cast<size_t>(std::ranges::find_if(monitors, &Monitor::isGray) - monitors.begin());
	const auto list = [&](std::span<const Monitor> part, size_t columns)
	{
		const auto draw = [&](size_t i, const Rect &rect)
		{
			const Monitor &monitor = part[i];
			const std::string size = monitor.isMultipleScan ? "Every size" : SizeText(monitor.width, monitor.height);
			if (ui.choice(monitor.name, size, rect, edit_.isMonitor(monitor))) edit_.setMonitor(monitor);
		};
		y += Grid(x, y, width, part.size(), columns, draw);
	};
	const bool hasGray = firstGray < monitors.size();
	if (hasGray) y += Label(ui, x, y, "Color");
	list(monitors.first(firstGray), hasGray ? 2 : 1);
	if (hasGray)
	{
		y += 6 + Label(ui, x, y + 6, "Gray");
		list(monitors.subspan(firstGray), 1);
	}
	return y + kRow - kChoice - top;
}

/* Each one with what it gives on this monitor */
float MachinePanel::videoMemoryChoices(Ui &ui, float x, float y, float width)
{
	const MacFileEntry &entry = edit_.entry();
	const ScreenSize screen = ScreenOf(entry);
	const std::string label = entry.multipleScan ? "Video memory, and the largest size with 256 colors or more"
												 : std::string("Video memory, and the most ") + (screen.isGray ? "grays" : "colors") + " at " +
													   SizeText(screen.width, screen.height);
	const float height = Label(ui, x, y, label.c_str());
	const std::span<const uint32_t> sizes = VideoMemorySizes(entry.model);
	const auto draw = [&](size_t i, const Rect &rect)
	{
		const ScreenSize best = BestScreen(entry, sizes[i], HostScreenSize());
		const std::string note = entry.multipleScan ? ScreenText(best) : ShortColorsText(best.depth);
		if (ui.choice(MemoryText(sizes[i]), note, rect, sizes[i] == VideoMemoryKB(entry))) edit_.setVideoMemory(sizes[i]);
	};
	return height + Grid(x, y + height, width, sizes.size(), entry.multipleScan ? 1 : 2, draw);
}

/* What a Multiple Scan monitor can do: a larger size has fewer colors */
float MachinePanel::sizesPopup(Ui &ui, float x, float y, float width) const
{
	const float top = y, line = ui.lineHeight(Font::Label) + 6;
	y += Title(ui, x, y, width, "Its largest sizes, with " + MemoryText(VideoMemoryKB(edit_.entry())) + " of video memory");
	for (const ScreenSize &screen : LargestScreens(edit_.entry(), HostScreenSize()))
	{
		ui.text(x, y, SizeText(screen.width, screen.height), Font::LabelBold, kInk);
		ui.text(x, y, ColorsText(screen.depth), Font::Label, kInk, width, Align::Right);
		y += line;
	}
	y += 4;
	y += ui.paragraph(x, y, width, "Fewer colors don't give a larger size.", Font::Label, kQuiet);
	return y - top;
}

static uint16_t NumberIn(const std::string &text)
{
	uint16_t number = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
	return error == std::errc{} && end == text.data() + text.size() ? number : 0;
}

float MachinePanel::sizePopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	y += Title(ui, x, y, width, "Another size");
	y += drawNote(ui, x, y, width, note_);
	ui.textField("Width", {x, y, 90, 32}, width_, Font::Body);
	ui.text(x + 90, y + 7, "×", Font::Body, kInk, 24, Align::Center);
	ui.textField("Height", {x + 114, y, 90, 32}, height_, Font::Body);
	ui.text(x + 212, y + 7, "pixels", Font::Body, kQuiet);
	y += 32 + kGap;
	const std::string help = "A real one has 512 × 342. The width is a multiple of 16.";
	y += ui.paragraph(x, y, width, help, Font::Small, kQuiet) + kGap;
	if (ui.button("Use this size", {x + width - 120, y, 120, 32}, true))
	{
		note_ = edit_.setScreenSize(NumberIn(width_), NumberIn(height_));
		if (note_.empty()) ui.closePopup();
	}
	return y + 32 - top;
}

float MachinePanel::macPopup(Ui &ui, float x, float y, float width)
{
	static constexpr float kLow = 29; // there are many
	const float top = y;
	const MacModel model = edit_.entry().model;
	y += Title(ui, x, y, width, "Which Mac?");
	y += drawNote(ui, x, y, width, note_);
	std::vector<MacModel> models(OfferedModels().begin(), OfferedModels().end());
	if (!std::ranges::contains(models, model)) models.push_back(model);
	for (const MacModel offered : models)
	{
		const bool hasRom = HasRom(offered);
		if (ui.choice(ModelTitle(offered), hasRom ? "" : "ROM missing", {x, y, width, kLow - 2}, offered == model, hasRom))
			note_ = edit_.setModel(offered);
		y += kLow;
	}
	y += kGap - 2;
	y += Label(ui, x, y, "Memory");
	std::vector<uint32_t> sizes = MemoryChoices(edit_.entry().model);
	const uint32_t current = MemoryKB(edit_.entry());
	if (!std::ranges::contains(sizes, current)) sizes.push_back(current); // written by hand
	y += Grid(x, y, width, sizes.size(), 4,
			  [&](size_t i, const Rect &rect)
			  {
				  if (ui.choice(MemoryText(sizes[i]), "", rect, sizes[i] == current, true, Align::Center))
				  {
					  edit_.setMemory(sizes[i]);
					  note_.clear();
				  }
			  });
	return y - top;
}

/* ── Drives ───────────────────────────────────────────── */

static constexpr const char *kKeep = "Keep what the Mac writes";

float MachinePanel::drivePopup(Ui &ui, float x, float y, float width)
{
	if (at_ < 0 || at_ >= static_cast<int>(edit_.entry().drives.size())) return 0;
	const float top = y;
	const auto index = static_cast<size_t>(at_);
	const MacDrive drive = edit_.entry().drives[index];
	const std::string path = edit_.fullPath(drive.image);
	const bool isInside = std::filesystem::path(drive.image).is_relative() && drive.image[0] != '@';
	const std::string folder = std::filesystem::path(path).parent_path().string();
	y += Title(ui, x, y, width, ImageName(drive.image));
	y += drawNote(ui, x, y, width, note_);
	const std::string place = isInside ? "In this machine" : ShortPath(folder, UserFolder());
	y += ui.paragraph(x, y, width, place + ", " + diskDetail(drive.image), Font::Body, kInk) + kGap;
	if (IsFatFloppy(edit_.look(drive.image).size))
		y += ui.paragraph(x, y, width, "A fat floppy: no real one is that large. It has no partitions, so it can't go on SCSI.", Font::Small,
						  kQuiet) + kGap;
	if (ui.checkbox(kKeep, x, y, drive.keepChanges)) note_ = edit_.setDriveKeepsChanges(index, !drive.keepChanges);
	y += ui.lineHeight(Font::Body) + kGap;

	Links links{ui, x, x, y, x + width};
	if (index > 0 && links.link("Put it first"))
	{
		edit_.putFirst(index);
		at_ = 0;
	}
	if (!edit_.isToCreate(drive.image) && links.link(kRevealLabel) && !UiScript::get().isActive()) RevealFile(path);
	if (links.link("Remove"))
	{
		edit_.removeDrive(index);
		ui.closePopup();
	}
	return links.bottom() - top;
}

float MachinePanel::addDrivePopup(Ui &ui, SDL_Window *window, float x, float y, float width)
{
	const float top = y;
	y += Title(ui, x, y, width, "Add a floppy");
	y += drawNote(ui, x, y, width, note_);
	if (ui.choice("Floppy image…", "", {x, y, width, kChoice}, false))
	{
		ui.closePopup();
		ask(window, Wanted::Drive);
	}
	y += kRow;
	/* A plain file has no folder to put one in */
	if (edit_.isPlainFile()) return y - 2 - top;
	static constexpr struct
	{
		const char *name;
		uint64_t kilobytes;
	} kFloppies[] = {{"800 KB", 800}, {"1.4 MB", 1440}};
	for (const auto &floppy : kFloppies)
	{
		if (ui.choice("New empty floppy", floppy.name, {x, y, width, kChoice}, false))
		{
			ui.closePopup();
			say(ui, edit_.addNewFloppy(floppy.kilobytes * 1024));
		}
		y += kRow;
	}
	return y - 2 - top;
}

/* ── SCSI ─────────────────────────────────────────────── */

float MachinePanel::devicePopup(Ui &ui, SDL_Window *window, float x, float y, float width)
{
	using Type = MacScsiDevice::Type;
	if (at_ < 0 || !edit_.entry().scsi[at_]) return 0;
	const float top = y;
	const MacScsiDevice device = *edit_.entry().scsi[at_];
	const bool isDisk = device.type == Type::Disk, isCd = device.type == Type::Cdrom;
	y += Title(ui, x, y, width, isDisk ? "Hard disk" : isCd ? "CD-ROM drive" : "Network card");
	y += drawNote(ui, x, y, width, note_);
	const std::string detail = !isDisk && !isCd		  ? "DaynaPORT. The Mac needs Dayna's driver."
							   : device.image.empty() ? "No disc"
													  : ShortPath(edit_.fullPath(device.image), UserFolder()) + ", " + diskDetail(device.image);
	y += ui.paragraph(x, y, width, detail, Font::Body, kInk) + kGap;
	if (!device.image.empty()) y += drawNote(ui, x, y, width, edit_.scsiWarning());
	y += Label(ui, x, y, "SCSI ID");
	y += Grid(x, y, width, 7, 7,
			  [&](size_t i, const Rect &rect)
			  {
				  const int id = static_cast<int>(i);
				  const bool isMine = id == at_;
				  if (!ui.choice(std::to_string(id), "", rect, isMine, isMine || !edit_.entry().scsi[i], Align::Center)) return;
				  edit_.moveScsi(at_, id);
				  at_ = id;
			  }) + kGap;
	if (isDisk)
	{
		if (ui.checkbox(kKeep, x, y, device.keepChanges)) note_ = edit_.setScsiKeepsChanges(at_, !device.keepChanges);
		y += ui.lineHeight(Font::Body) + kGap;
	}

	Links links{ui, x, x, y, x + width};
	if (isCd && links.link("Choose a disc…")) ask(window, Wanted::Disc);
	if (isCd && !device.image.empty() && links.link("Eject")) note_ = edit_.setDisc(at_, "");
	if (isDisk && !edit_.isToCreate(device.image) && links.link(kRevealLabel) && !UiScript::get().isActive())
		RevealFile(edit_.fullPath(device.image));
	if (!isDisk && !isCd && links.link("Network settings…")) open(ui, "network");
	if (ui.isPopupOpen("device") && links.link("Remove"))
	{
		edit_.removeScsi(at_);
		ui.closePopup();
	}
	return links.bottom() - top;
}

float MachinePanel::addDevicePopup(Ui &ui, SDL_Window *window, float x, float y, float width)
{
	const float top = y;
	const int id = at_;
	const auto item = [&](const char *label)
	{
		const bool isClicked = ui.choice(label, "", {x, y, width, kChoice}, false);
		y += kRow;
		return isClicked;
	};
	y += Title(ui, x, y, width, "Add at ID " + std::to_string(id));
	y += drawNote(ui, x, y, width, note_);
	if (item("Hard disk image…"))
	{
		ui.closePopup();
		ask(window, Wanted::HardDisk);
	}
	if (!edit_.isPlainFile() && item("New empty hard disk…")) open(ui, "new disk", id);
	if (item("CD-ROM drive"))
	{
		(void)edit_.addScsi(id, MacScsiDevice::Type::Cdrom);
		open(ui, "device", id);
	}
	/* One adapter at a time: this one takes the place of the other */
	if (edit_.cardId() < 0 && item("Network card"))
	{
		const std::string note = edit_.addCard(id);
		open(ui, "device", id);
		note_ = note;
	}
	return y - 2 - top;
}

float MachinePanel::newDiskPopup(Ui &ui, float x, float y, float width)
{
	static constexpr int kSizes[] = {20, 40, 80, 160, 500, 1000}; // MB
	const float top = y;
	const int id = at_;
	const auto add = [&](int megabytes)
	{
		note_ = edit_.addNewHardDisk(id, megabytes);
		if (note_.empty()) open(ui, "device", id);
	};
	y += Title(ui, x, y, width, "How large?");
	y += drawNote(ui, x, y, width, note_);
	const std::string help = "The Mac has to format it, with Apple HD SC Setup. It only takes room on this computer once "
							 "it is used.";
	y += ui.paragraph(x, y, width, help, Font::Body, kInk) + kGap;
	y += Grid(x, y, width, std::size(kSizes), 3,
			  [&](size_t i, const Rect &rect)
			  {
				  if (ui.choice(std::to_string(kSizes[i]) + " MB", "", rect, false, true, Align::Center)) add(kSizes[i]);
			  }) + kGap;
	const float textY = y + 7;
	ui.text(x, textY, "Another size", Font::Body, kInk);
	ui.textField("Disk size", {x + 92, y, 72, 32}, diskSize_, Font::Body);
	ui.text(x + 172, textY, "MB", Font::Body, kInk);
	if (ui.button("Add it", {x + width - 80, y, 80, 32}, true, !diskSize_.empty())) add(NumberIn(diskSize_));
	y += 32 + 8;
	y += ui.paragraph(x, y, width, "Over 1000 MB, format it with the tool of System 7.5.", Font::Small, kQuiet);
	return y - top;
}

/* ── Network ──────────────────────────────────────────── */

float MachinePanel::networkPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	const NetworkChoice current = edit_.network();
	y += Title(ui, x, y, width, "Network");
	y += drawNote(ui, x, y, width, note_);
	const auto item = [&](const char *label, const char *detail, NetworkChoice choice, bool isEnabled = true)
	{
		if (ui.choice(label, detail, {x, y, width, kChoice}, current == choice, isEnabled)) note_ = edit_.setNetwork(choice);
		y += kRow;
	};
	item("Off", "", NetworkChoice::Off);
	item("Ethernet", "maxivmac", NetworkChoice::Ethernet);
	item("Ethernet card", edit_.hasScsi() ? "SCSI" : "needs SCSI", NetworkChoice::Card, edit_.hasScsi());
	item("SLIP", "modem port", NetworkChoice::Slip);
	y += kGap - 2;

	static constexpr const char *kAddress = " In MacTCP, its address is 10.0.2.15.";
	const std::string help = current == NetworkChoice::Ethernet ? "The Mac needs the maxivmac extension."
							 : current == NetworkChoice::Card	? "The Mac needs Dayna's driver."
							 : current == NetworkChoice::Slip	? "The Mac needs InterSLIP."
							 : current == NetworkChoice::Several
								 ? "The file of this Mac has several adapters. Choosing one here removes the others."
								 : "";
	if (help.empty()) return y - kGap - top;
	y += ui.paragraph(x, y, width, current == NetworkChoice::Several ? help : help + kAddress, Font::Body, kInk) + kGap;

	const auto &ports = edit_.entry().forwardedPorts;
	if (!ports.empty()) y += Label(ui, x, y, "Forwarded ports");
	for (size_t i = 0; i < ports.size(); i++)
	{
		const PortForward &port = ports[i];
		const bool isOpen = port.hostAddr != PortForward{}.hostAddr;
		const std::string line = std::to_string(port.hostPort) + (port.udp ? " (UDP)" : "") + " → " +
								 std::to_string(port.guestPort) + " of the Mac" + (isOpen ? ", open to the network" : "");
		ui.text(x, y, line, Font::Body, kInk, width - 60);
		if (ui.link("Remove", x + width - ui.widthOf("Remove", Font::Body), y))
		{
			edit_.removePort(i);
			break;
		}
		y += 26;
	}
	if (ui.link("Forward a port…", x, y))
	{
		hostPort_ = guestPort_ = "";
		isPortOpen_ = false;
		open(ui, "port");
	}
	return y + ui.lineHeight(Font::Body) + 2 - top;
}

float MachinePanel::portPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	y += Title(ui, x, y, width, "Forward a port");
	y += drawNote(ui, x, y, width, note_);
	const auto field = [&](const char *label, std::string &text)
	{
		ui.text(x, y + 7, label, Font::Body, kInk);
		ui.textField(label, {x + width - 90, y, 90, 32}, text, Font::Body);
		y += 40;
	};
	field("Port of this computer", hostPort_);
	field("leads to port of the Mac", guestPort_);
	if (ui.checkbox("Open it to the whole network", x, y, isPortOpen_)) isPortOpen_ = !isPortOpen_;
	y += ui.lineHeight(Font::Body) + kGap;
	if (ui.button("Forward it", {x + width - 100, y, 100, 32}, true))
	{
		const std::string problem = edit_.addPort(hostPort_, guestPort_, isPortOpen_);
		if (problem.empty())
			open(ui, "network");
		else
			note_ = problem;
	}
	return y + 32 - top;
}

/* ── Folders and speed ────────────────────────────────── */

/* The end of a path says more than its beginning */
static std::string EndOfPath(const Ui &ui, const std::string &path, float width)
{
	if (ui.widthOf(path, Font::Body) <= width) return path;
	for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
		if (const std::string end = "…" + path.substr(slash); ui.widthOf(end, Font::Body) <= width) return end;
	return "…" + path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/'));
}

float MachinePanel::foldersPopup(Ui &ui, SDL_Window *window, float x, float y, float width)
{
	const float top = y;
	const auto &folders = edit_.entry().sharedDirs;
	y += Title(ui, x, y, width, "Shared folders");
	y += drawNote(ui, x, y, width, note_);
	const std::string help = "Each one is a disk on the desktop of the Mac.";
	y += ui.paragraph(x, y, width, help, Font::Body, kInk) + kGap;
	for (size_t i = 0; i < folders.size(); i++)
	{
		const std::string path = edit_.fullPath(folders[i]);
		const float removeX = x + width - ui.widthOf("Remove", Font::Body);
		const float openX = removeX - 18 - ui.widthOf(kOpenFolderLabel, Font::Body);
		ui.text(x, y, EndOfPath(ui, ShortPath(path, UserFolder()), openX - 14 - x), Font::Body, kInk);
		std::error_code ec;
		if (!std::filesystem::is_directory(path, ec))
			ui.text(openX, y, "Missing", Font::Body, kProblem);
		else if (ui.link(kOpenFolderLabel, openX, y) && !UiScript::get().isActive())
			OpenFolder(path);
		if (ui.link("Remove", removeX, y))
		{
			edit_.removeFolder(i);
			break;
		}
		y += 26;
	}
	if (ui.link("Add a folder…", x, y)) ask(window, Wanted::Folder);
	return y + ui.lineHeight(Font::Body) + 2 - top;
}

float MachinePanel::speedPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	y += Title(ui, x, y, width, "How fast, compared with a real Mac?");
	y += Grid(x, y, width, kSpeedPresets.size(), 4,
			  [&](size_t i, const Rect &rect)
			  {
				  const uint8_t speed = kSpeedPresets[i];
				  const std::string name = speed == kMaxSpeed ? "Max" : std::to_string(speed) + "×";
				  if (ui.choice(name, "", rect, edit_.speed() == speed, true, Align::Center)) edit_.setSpeed(speed);
			  });
	return y - top;
}

float MachinePanel::batteryPopup(Ui &ui, float x, float y, float width)
{
	const float top = y;
	const auto say = [&](const char *text) { y += ui.paragraph(x, y, width, text, Font::Body, kInk) + kGap; };
	y += Title(ui, x, y, width, "Settings kept by the battery");
	y += drawNote(ui, x, y, width, note_);
	if (edit_.isPlainFile())
	{
		say("A plain .mac file has no place for them: this Mac starts as a new one each time.");
		return y - kGap - top;
	}
	const std::optional<Pram> pram = edit_.pram();
	if (edit_.isBatteryReset())
	{
		say("Once you save, this Mac will have the settings of a new one.");
		if (ui.link("Keep its settings", x, y)) edit_.resetBattery(false);
		return y + ui.lineHeight(Font::Body) + 2 - top;
	}
	if (!pram)
	{
		say("They are those of a new Mac. What you change in its control panels, such as the startup disk, is kept "
			"here, even when the Mac is off. Apple calls it the PRAM.");
		return y - kGap - top;
	}
	say("The Mac keeps them when it is off, in its PRAM. You change them in its control panels. These are some of them:");
	for (const BatterySetting &setting : BatterySettings(edit_.entry().model, *pram))
	{
		ui.text(x, y, setting.name, Font::Body, kQuiet);
		ui.text(x + 190, y, setting.value, Font::BodyBold, kInk, width - 190);
		y += 23;
	}
	y += 8;
	if (isOn_ || isRunning_ || isStarting_)
	{
		say("To reset them, shut the Mac down first.");
		return y - kGap - top;
	}
	if (ui.link("Reset to a new Mac's settings", x, y)) edit_.resetBattery(true);
	return y + ui.lineHeight(Font::Body) + 2 - top;
}
