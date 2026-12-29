/*
	launcher_view.cpp
*/

#include "platform/launcher_view.h"
#include "launcher/machine_text.h"
#include "platform/desk_icons.h"
#include "platform/host_shell.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>

using namespace desk;

static constexpr float kCardWidth = 334, kCardPadding = 26;
static constexpr float kShelvesWidth = kWidth - kCardWidth;
static constexpr float kLeft = 28, kColumn = 128, kItemWidth = 122;
static constexpr int kColumns = 4;

struct LauncherView::Frame
{
	Ui &ui;
	MachineTextures &textures;
	float scale;
	const std::vector<ShelfMachine> &machines;
	LauncherRequest request;

	void ask(LauncherRequest::Kind kind, const std::string &path = {}) { request = {kind, path}; }
	const ShelfMachine *find(const std::string &path) const
	{
		const auto it = std::ranges::find(machines, path, [](const ShelfMachine &m) { return m.entry.filePath; });
		return it == machines.end() ? nullptr : &*it;
	}
	void picture(const MacFileEntry &entry, float x, float floor, float size) const
	{
		const MachineTexture &t = textures.get(entry, static_cast<int>(size), scale);
		const float y = std::round(floor - t.bottom * size);
		ui.draw()->AddImage(t.id, {x, y}, {x + size, y + size});
	}
};

using Kind = LauncherRequest::Kind;

LauncherRequest LauncherView::draw(Ui &ui, MachineTextures &textures, float scale,
								   const std::vector<ShelfMachine> &machines)
{
	Frame frame{ui, textures, scale, machines, {}};
	if (!frame.find(selected_)) select(machines.empty() ? "" : machines.front().entry.filePath);
	drawShelves(frame);
	ui.draw()->AddRectFilled({kShelvesWidth, 0}, {kWidth, kHeight}, kCream);
	if (const ShelfMachine *machine = frame.find(selected_)) drawCard(frame, *machine);
	drawPopups(frame);
	handleKeys(frame);
	return frame.request;
}

/* ── Shelves ──────────────────────────────────────────── */

void LauncherView::drawShelves(Frame &frame)
{
	const float most = std::max(0.0f, contentHeight_ - kHeight);
	const ImGuiIO &io = ImGui::GetIO();
	if (!frame.ui.isPopupOpen() && io.MousePos.x < kShelvesWidth) scroll_ -= io.MouseWheel * 30;
	scroll_ = std::clamp(scroll_, 0.0f, most);

	frame.ui.draw()->PushClipRect({0, 0}, {kShelvesWidth, kHeight});
	float y = 28 - scroll_;
	drawShelf(frame, y, "My Macs", false);
	drawShelf(frame, y, "Templates", true);
	contentHeight_ = y + scroll_;
	if (most > 0)
	{
		const float height = kHeight * kHeight / contentHeight_;
		const float top = (kHeight - height) * scroll_ / most;
		frame.ui.draw()->AddRectFilled({kShelvesWidth - 8, top + 3}, {kShelvesWidth - 4, top + height - 3},
									   Rgb(0x6b4e2a, 120), 2);
	}
	frame.ui.draw()->PopClipRect();
}

void LauncherView::drawShelf(Frame &frame, float &y, const char *title, bool isTemplates)
{
	std::vector<const ShelfMachine *> macs;
	for (const ShelfMachine &machine : frame.machines)
		if (machine.isTemplate == isTemplates) macs.push_back(&machine);
	const int places = static_cast<int>(macs.size()) + (isTemplates ? 0 : 1); // and New Mac
	if (places == 0) return;
	const float pictureHeight = !isTemplates && places <= kColumns ? 150 : 122;
	const float pictureSize = !isTemplates && places <= kColumns ? 122 : 106;

	frame.ui.text(kLeft, y, title, Font::BodyBold, kInk);
	y += 20;
	for (int from = 0; from < places; from += kColumns)
	{
		const float floor = y + pictureHeight;
		frame.ui.draw()->AddRectFilled({0, floor}, {kShelvesWidth, floor + 10}, kShelf);
		for (int i = from; i < std::min(places, from + kColumns); i++)
		{
			const float x = kLeft - 6 + static_cast<float>(i - from) * kColumn;
			if (i == static_cast<int>(macs.size()))
				drawNewMac(frame, x, floor);
			else
			{
				if (mustReveal_ && macs[i]->entry.filePath == selected_)
				{
					if (floor + 60 > kHeight) scroll_ += floor + 60 - kHeight;
					if (y < 0) scroll_ += y - 20;
					mustReveal_ = contentHeight_ == 0; // not known yet
				}
				drawMachine(frame, *macs[i], x, floor, pictureSize);
			}
		}
		y = floor + 10 + 52;
	}
	y += 14;
}

void LauncherView::drawMachine(Frame &frame, const ShelfMachine &machine, float x, float floor, float pictureSize)
{
	Ui &ui = frame.ui;
	const MacFileEntry &entry = machine.entry;
	const Rect place{x, floor - pictureSize, kItemWidth, pictureSize + 58};
	const Mouse mouse = place.right() <= kShelvesWidth ? ui.area(entry.name, place) : Mouse{};
	const bool isSelected = entry.filePath == selected_;
	const float top = floor + 15;
	/* In the cream of the card, which is about this Mac */
	if (isSelected || mouse.isOver)
		ui.draw()->AddRectFilled({x, place.y - 6}, {x + kItemWidth, top + 44}, Rgb(0xf3ead8, isSelected ? 190 : 70), 8);

	frame.picture(entry, x + (kItemWidth - pictureSize) / 2, floor, pictureSize);
	ui.text(x + 5, top + 3, entry.name, Font::BodyBold, kInk, kItemWidth - 10, Align::Center);
	const char *const status = machine.isOn ? "On" : machine.isStarting ? "Starting…" : nullptr;
	const std::string_view line = status ? status : machine.isReadable() ? ModelTitle(entry.model) : "Can't be read";
	const float width = ui.text(x + 5, top + 21, line, Font::Small, kInk, kItemWidth - 10, Align::Center);
	if (machine.isOn)
		ui.draw()->AddCircleFilled({x + (kItemWidth - width) / 2 - 8, top + 30}, 4, kLed);

	if (mouse.isClicked) selected_ = entry.filePath;
	if (mouse.isDoubleClicked) frame.ask(Kind::Start, entry.filePath);
}

void LauncherView::drawNewMac(Frame &frame, float x, float floor)
{
	Ui &ui = frame.ui;
	const Rect box{x + 18, floor - 104, 86, 104};
	const Mouse mouse = ui.area("New Mac", {x, box.y, kItemWidth, box.h + 58});
	if (mouse.isOver)
		ui.draw()->AddRectFilled({box.x, box.y}, {box.right(), box.bottom()}, Rgb(0x7a5c36, 40), 8);
	ui.dashes(box, 8, kDashes);
	ui.plus(box.x + box.w / 2, box.y + box.h / 2, 18);
	ui.text(x, floor + 18, "New Mac", Font::BodyBold, kInk, kItemWidth, Align::Center);
	if (mouse.isClicked) ui.openPopup("new");
}

/* ── Card ─────────────────────────────────────────────── */

void LauncherView::drawCard(Frame &frame, const ShelfMachine &machine)
{
	Ui &ui = frame.ui;
	const MacFileEntry &entry = machine.entry;
	const float x = kShelvesWidth + kCardPadding, width = kCardWidth - 2 * kCardPadding;
	frame.picture(entry, x + (width - 176) / 2, 200, 176);
	ui.text(x, 210, entry.name, Font::Heading, kInk, width, Align::Center);
	if (machine.isReadable())
		ui.text(x, 245, std::string(ModelTitle(entry.model)) + ", " + MemoryText(MemoryKB(entry)), Font::Body,
				kInk, width, Align::Center);
	drawButtons(frame, machine, 276);

	float y = 376;
	if (!machine.problem.empty())
	{
		const float textWidth = width - 20;
		ui.draw()->ChannelsSplit(2); // the box goes behind, once its height is known
		ui.draw()->ChannelsSetCurrent(1);
		const float height = ui.paragraph(x + 10, y + 8, textWidth, machine.problem, Font::Body, kInk);
		ui.draw()->ChannelsSetCurrent(0);
		ui.draw()->AddRectFilled({x, y}, {x + width, y + height + 16}, kNote, 6);
		ui.draw()->ChannelsMerge();
		y += height + 28;
	}
	if (machine.isReadable()) y = drawRows(frame, machine, y);

	const char *const about = "What you do in it is forgotten when you close it. “Make it mine” gives you a copy "
							  "that keeps everything.";
	if (machine.isTemplate)
		ui.paragraph(x, kHeight - 24 - 3 * ui.lineHeight(Font::Small), width, about, Font::Small, kQuiet);
	else
		ui.text(x, kHeight - 24 - ui.lineHeight(Font::Small), machine.lastUsed, Font::Small, kQuiet, width);
}

void LauncherView::drawButtons(Frame &frame, const ShelfMachine &machine, float y)
{
	Ui &ui = frame.ui;
	const std::string &path = machine.entry.filePath;
	const float x = kShelvesWidth + kCardPadding, width = kCardWidth - 2 * kCardPadding;
	const char *const main = machine.isStarting	  ? "Starting…"
							 : machine.isOn		  ? "Show"
							 : machine.isTemplate ? "Try it"
												  : "Start";
	const bool canStart = !machine.isStarting && (machine.isOn || machine.entry.validationError.empty());
	if (ui.button(main, {x, y, width, 44}, true, canStart)) frame.ask(Kind::Start, path);

	y += 52;
	if (machine.isTemplate)
	{
		if (ui.button("Make it mine", {x, y, width, 34}, false, machine.isReadable())) frame.ask(Kind::Copy, path);
		return;
	}
	if (!machine.isReadable())
	{
		const float half = (width - 8) / 2;
		if (ui.button("Show the file", {x, y, half, 34})) frame.ask(Kind::ShowFile, path);
		if (ui.button("More", {x + half + 8, y, half, 34})) ui.openPopup("more");
		return;
	}
	const float third = (width - 16) / 3;
	if (ui.button("Edit", {x, y, third, 34})) frame.ask(Kind::Edit, path);
	if (ui.button("Duplicate", {x + third + 8, y, third, 34}, false, !machine.isOn))
		frame.ask(Kind::Copy, path);
	if (ui.button("More", {x + 2 * (third + 8), y, third, 34})) ui.openPopup("more");
}

float LauncherView::drawRows(Frame &frame, const ShelfMachine &machine, float y)
{
	Ui &ui = frame.ui;
	const MacFileEntry &entry = machine.entry;
	const float x = kShelvesWidth + kCardPadding, right = kWidth - kCardPadding;
	static constexpr float kValue = 74;
	const float lowest = kHeight - (machine.isTemplate ? 90 : 50);
	const float line = ui.lineHeight(Font::Body) + 1;
	bool isCut = false;
	const auto row = [&](std::string_view title, const std::string &value, const std::string &capacity, bool forgets = false)
	{
		/* What doesn't fit is in the panel */
		if (isCut) return;
		isCut = y + 2 * line > lowest;
		ui.text(x, y, title, Font::Body, kQuiet);
		const float textWidth = capacity.empty() || isCut ? 0 : ui.widthOf(capacity, Font::Body) + 8;
		const bool hasBadge = forgets && !isCut;
		if (hasBadge) DrawKeepBadge(ui, right - textWidth - kBadgeWidth, y - 1, false);
		const float capacityWidth = textWidth + (hasBadge ? kBadgeWidth + 8 : 0);
		ui.text(x + kValue, y, isCut ? "…" : value, Font::Body, kInk, right - x - kValue - capacityWidth);
		if (textWidth > 0) ui.text(x, y, capacity, Font::Body, kQuiet, right - x, Align::Right);
		y += line;
	};
	const auto gap = [&] { y += 8; };

	row("Screen", ScreenText(ScreenOf(entry)), "");
	gap();
	for (const MacDrive &drive : entry.drives)
		row(&drive == &entry.drives.front() ? "Floppies" : "", ImageName(drive.image), CapacityOf(entry, drive.image),
			!drive.keepChanges && !machine.isTemplate); // a template says it once, below
	if (entry.drives.empty()) row("Floppies", "None", "");
	gap();
	bool isFirst = true;
	for (int id = 6; id >= 0; id--)
	{
		if (!entry.scsi[id]) continue;
		const MacScsiDevice &device = *entry.scsi[id];
		const bool isCard = device.type == MacScsiDevice::Type::DaynaPort;
		const std::string what = isCard ? "Network card" : device.image.empty() ? "CD-ROM drive" : ImageName(device.image);
		row(isFirst ? "SCSI" : "", std::to_string(id) + "   " + what,
			device.image.empty() ? "" : CapacityOf(entry, device.image),
			device.type == MacScsiDevice::Type::Disk && !device.keepChanges && !machine.isTemplate);
		isFirst = false;
	}
	if (!isFirst) gap();
	if (entry.ethernet || entry.serialA == "slip") row("Network", entry.ethernet ? "Ethernet" : "SLIP", "");
	for (const std::string &folder : entry.sharedDirs)
	{
		const float rowY = y;
		row(&folder == &entry.sharedDirs.front() ? "Shared" : "", "", "");
		if (isCut) break;
		const std::string name = ImageName(folder.ends_with('/') ? folder.substr(0, folder.size() - 1) : folder);
		const std::string path = ResolveMacPath(DataDir(), folder, entry.folder);
		std::error_code ec;
		if (!std::filesystem::is_directory(path, ec))
			ui.text(x + kValue, rowY, name + ", missing", Font::Body, kProblem, right - x - kValue);
		else if (ui.link(name, x + kValue, rowY, right - x - kValue))
			frame.ask(Kind::OpenFolder, path);
		y += 3; // room for the line under it
	}
	if (entry.folder.empty()) row("File", ImageName(entry.filePath), "");
	return y;
}

/* ── Popups and keys ──────────────────────────────────── */

void LauncherView::drawPopups(Frame &frame)
{
	Ui &ui = frame.ui;
	static constexpr float kRow = 34;
	ui.popup("more", kWidth - 26 - 180, 366, 180,
			 [&](float x, float y, float width)
			 {
				 const auto item = [&](const char *label, Kind kind, bool isEnabled)
				 {
					 if (ui.choice(label, "", {x, y, width, 32}, false, isEnabled))
					 {
						 frame.ask(kind, selected_);
						 ui.closePopup();
					 }
					 y += kRow;
				 };
				 const ShelfMachine *machine = frame.find(selected_);
				 item(kRevealLabel, Kind::Reveal, true);
				 item("Delete", Kind::Delete, machine && !machine->isOn);
				 return 2 * kRow - 2;
			 });
	ui.popup("new", 150, 120, 320,
			 [&](float x, float y, float width)
			 {
				 const float top = y;
				 ui.text(x, y, "Start from", Font::LabelBold, kInk);
				 y += 30;
				 for (const ShelfMachine &machine : frame.machines)
				 {
					 if (!machine.isTemplate || !machine.isReadable()) continue;
					 /* Two things have this name: the template on its shelf is under the popup */
					 if (ui.choice(machine.entry.name, ModelTitle(machine.entry.model), {x, y, width, 32}, false))
					 {
						 frame.ask(Kind::NewFrom, machine.entry.filePath);
						 ui.closePopup();
					 }
					 y += kRow;
				 }
				 if (ui.choice("An empty Mac", "without a disk", {x, y, width, 32}, false))
				 {
					 frame.ask(Kind::NewEmpty);
					 ui.closePopup();
				 }
				 return y + 32 - top;
			 });
}

void LauncherView::handleKeys(Frame &frame)
{
	Ui &ui = frame.ui;
	if (ui.isPopupOpen() || frame.machines.empty()) return;
	const ShelfMachine *machine = frame.find(selected_);
	if (!machine) return;
	const bool isReturn = ui.isKeyPressed(ImGuiKey_Enter) || ui.isKeyPressed(ImGuiKey_KeypadEnter);
	if (isReturn && !machine->isStarting) frame.ask(Kind::Start, selected_);

	int step = 0;
	if (ui.isKeyPressed(ImGuiKey_LeftArrow)) step = -1;
	if (ui.isKeyPressed(ImGuiKey_RightArrow)) step = 1;
	if (ui.isKeyPressed(ImGuiKey_UpArrow)) step = -kColumns;
	if (ui.isKeyPressed(ImGuiKey_DownArrow)) step = kColumns;
	if (step == 0) return;
	const auto last = static_cast<int>(frame.machines.size()) - 1;
	const auto index = static_cast<int>(machine - frame.machines.data());
	select(frame.machines[std::clamp(index + step, 0, last)].entry.filePath);
}
