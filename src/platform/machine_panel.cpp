/*
	machine_panel.cpp — the desk

	The popups are in machine_panel_popups.cpp.
*/

#include "platform/machine_panel.h"
#include "core/speed.h"
#include "launcher/machine_text.h"
#include "platform/host_shell.h"
#include "platform/ui_script.h"

#include <algorithm>
#include <cmath>

using namespace desk;

static constexpr float kBarHeight = 74;
static constexpr float kLeft = 28, kMacWidth = 430, kMacFloor = 392;
static constexpr float kScsiX = 512, kScsiY = 122, kScsiWidth = 360;
static constexpr float kDeviceHeight = 56, kEmptyHeight = 30, kScsiGap = 9;

/* ── The page ─────────────────────────────────────────── */

MachinePanel::Result MachinePanel::draw(Ui &ui, SDL_Window *window)
{
	Result result = Result::None;
	useAnswer(ui);
	drawCable(ui);
	drawMac(ui);
	drawTexts(ui);
	drawDrives(ui);
	drawScsi(ui);
	drawBottom(ui);
	drawTop(ui, window, result);
	drawPopups(ui, window);
	return result;
}

void MachinePanel::open(Ui &ui, const char *popup, int at)
{
	note_.clear();
	at_ = at;
	ui.openPopup(popup);
}

void MachinePanel::say(Ui &ui, const std::string &text)
{
	if (text.empty()) return;
	/* Several files can be dropped together */
	const bool isAdded = ui.isPopupOpen("message") && !note_.empty();
	if (!ui.isPopupOpen()) ui.openPopup("message");
	note_ = isAdded ? note_ + "\n\n" + text : text;
}

/* Something that a click changes */
Mouse MachinePanel::thing(Ui &ui, const char *name, const Rect &rect, float rounding, const char *popup, int at)
{
	const Mouse mouse = ui.area(name, rect);
	if (ui.isPopupOpen(popup) && at_ == at)
		ui.ring(rect, rounding);
	else if (mouse.isOver)
	{
		const Rect r = rect.grown(3);
		ui.draw()->AddRect({r.x, r.y}, {r.right(), r.bottom()}, Rgb(0x1f5fd0, 130), rounding + 3, 0, 2);
	}
	if (mouse.isClicked) open(ui, popup, at);
	return mouse;
}

void MachinePanel::drawTop(Ui &ui, SDL_Window *window, Result &result)
{
	ui.draw()->AddRectFilled({0, 0}, {kWidth, kBarHeight}, kCream);
	const std::string problem = edit_.nameProblem();
	const bool canRename = !isOn_ && !edit_.isPlainFile();
	const bool hasLine = isOn_ || !problem.empty();
	const float nameY = hasLine ? 10 : 18;
	if (canRename)
		ui.textField("Name", {kLeft, nameY, 470, 38}, edit_.name, Font::Heading, false);
	else
		ui.text(kLeft, nameY + 2, edit_.name, Font::Heading, kInk, 470);
	if (!problem.empty())
		ui.text(kLeft, 48, problem, Font::Small, kProblem, 470);
	else if (isOn_)
		ui.text(kLeft, 48, "It is on. New disks and the speed count at once, the rest when you start it again.", Font::Small, kQuiet, 470);

	if (ui.button("Show the file", {552, 20, 110, 34}, false, !edit_.isNew()) && !UiScript::get().isActive())
		OpenInTextEditor(MachineJsonPath(edit_.entry().filePath));
	if (ui.button("Cancel", {674, 20, 74, 34})) result = Result::Cancelled;
	if (!ui.button(edit_.isNew() ? "Create" : "Save", {760, 20, 112, 34}, true, problem.empty())) return;
	const auto saved = edit_.save();
	if (!saved) return ShowBox(window, "maxivmac", saved.error().c_str());
	savedPath_ = *saved;
	result = Result::Saved;
}

/* ── The Mac ──────────────────────────────────────────── */

static void Box(ImDrawList *draw, const Rect &r, ImU32 fill, ImU32 line, float rounding)
{
	draw->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, fill, rounding);
	draw->AddRect({r.x, r.y}, {r.right(), r.bottom()}, line, rounding, 0, 1.5f);
}

static void Fill(ImDrawList *draw, const Rect &r, ImU32 color, float rounding = 0)
{
	draw->AddRectFilled({r.x, r.y}, {r.right(), r.bottom()}, color, rounding);
}

/* A menu bar over a desktop, in a dark frame */
static void Screen(ImDrawList *draw, const Rect &r, float frame, ImU32 desktop, float rounding)
{
	Fill(draw, r, kDark, rounding);
	const Rect inner = r.grown(-frame);
	Fill(draw, inner, desktop);
	Fill(draw, {inner.x, inner.y, inner.w, 8}, kWhite);
}

void MachinePanel::drawMac(Ui &ui)
{
	HasMonitor(edit_.entry().model) ? drawModular(ui) : drawCompact(ui);
}

void MachinePanel::drawModular(Ui &ui)
{
	static constexpr float kBoxWidth = 292, kBoxHeight = 66, kFoot = 11;
	ImDrawList *draw = ui.draw();
	const float middle = kLeft + kMacWidth / 2;
	const Rect box{middle - kBoxWidth / 2, kMacFloor - kBoxHeight, kBoxWidth, kBoxHeight};
	const ScreenSize screen = ScreenOf(edit_.entry());
	const float w = screen.width, h = screen.height;
	const float scale = std::min({0.28f, 176 / h, 300 / w});
	const float height = std::round(h * scale) + 36, width = std::round(w * scale) + 28;
	const Rect monitor{std::round(middle - width / 2), box.y - kFoot - height, width, height};

	static constexpr ImU32 kDesktops[] = {Rgb(0xd9d9d9), Rgb(0xa9a9a9), Rgb(0x93a3b3), Rgb(0x8fa6c4)};
	Box(draw, monitor, kCase, kCaseLine, 10);
	Screen(draw, {monitor.x + 14, monitor.y + 14, width - 28, height - 36}, 5,
		   kDesktops[std::min<size_t>(screen.depth, 3)], 5);
	Fill(draw, {middle - 43, monitor.bottom(), 86, kFoot}, kCaseLow);

	Box(draw, box, kCase, kCaseLine, 6);
	Fill(draw, {box.x + 1, box.bottom() - 16, box.w - 2, 15}, kCaseLow, 5);
	Fill(draw, {box.right() - 108, box.y + 18, 86, 6}, kSlot);
	Fill(draw, {box.right() - 108, box.y + 34, 86, 6}, Rgb(0xb9b4a5));
	Fill(draw, {box.x + 16, box.y + 14, 13, 13}, kCaseLine, 2);
	thing(ui, "Monitor", monitor, 10, "monitor");
	thing(ui, "Mac", box, 6, "mac");
}

void MachinePanel::drawCompact(Ui &ui)
{
	ImDrawList *draw = ui.draw();
	const Rect box{kLeft + (kMacWidth - 206) / 2, kMacFloor - 262, 206, 262};
	const Rect screen{box.x + 26, box.y + 26, 154, 116};
	Box(draw, box, kCase, kCaseLine, 10);
	Fill(draw, {box.x + 1, box.bottom() - 32, box.w - 2, 31}, kCaseLow, 6);
	Fill(draw, {box.right() - 106, box.y + 178, 82, 6}, kSlot);
	Fill(draw, {box.x + 22, box.y + 176, 12, 12}, kCaseLine, 2);
	Screen(draw, screen, 9, Rgb(0xa3a3a3), 10);
	/* The screen is on the Mac: what is over it is only over the screen */
	const bool isOverScreen = !ui.isPopupOpen() && !UiScript::get().hasMouse() && screen.contains(ImGui::GetMousePos());
	if (!isOverScreen) thing(ui, "Mac", box, 10, "mac");
	thing(ui, "Monitor", screen, 10, "monitor");
}

void MachinePanel::drawTexts(Ui &ui)
{
	const MacFileEntry &entry = edit_.entry();
	const std::string mac = std::string(ModelTitle(entry.model)) + ", " + MemoryText(MemoryKB(entry));
	const ScreenSize size = ScreenOf(entry);
	const bool hasColors = HasMonitor(entry.model) || size.depth > 0;
	const std::string screen = hasColors ? ScreenText(size) : std::to_string(size.width) + " × " + std::to_string(size.height);
	static constexpr float kGap = 26;
	const float macWidth = ui.widthOf(mac, Font::LabelBold), screenWidth = ui.widthOf(screen, Font::Label);
	const float height = ui.lineHeight(Font::Label);
	float x = kLeft + (kMacWidth - macWidth - kGap - screenWidth) / 2;
	const auto link = [&](const std::string &text, Font font, float width, const char *name, const char *popup)
	{
		const Mouse mouse = ui.area(name, Rect{x, 412, width, height}.grown(4));
		ui.text(x, 412, text, font, mouse.isOver ? kRing : kInk);
		if (mouse.isClicked) open(ui, popup);
		x += width + kGap;
	};
	link(mac, Font::LabelBold, macWidth, "Mac", "mac");
	link(screen, Font::Label, screenWidth, "Monitor", "monitor");
}

/* ── Drives ───────────────────────────────────────────── */

std::string MachinePanel::diskDetail(const std::string &image, bool keepsChanges) const
{
	const storage::ImageInfo info = edit_.look(image);
	std::string detail = info.size ? CapacityText(info.size) : "missing";
	if (edit_.isToCreate(image)) detail += ", new";
	if (!keepsChanges) detail += ", forgets";
	return detail;
}

void MachinePanel::drawDrives(Ui &ui)
{
	static constexpr float kY = 450, kGap = 8, kHeightOfOne = 54;
	static constexpr float kWidthOfOne = (kMacWidth - 2 * kGap) / 3;
	const size_t count = edit_.entry().drives.size();
	const auto place = [](size_t index)
	{
		return Rect{std::round(kLeft + static_cast<float>(index % 3) * (kWidthOfOne + kGap)),
					kY + static_cast<float>(index / 3) * (kHeightOfOne + kGap), std::round(kWidthOfOne), kHeightOfOne};
	};
	/* A file can have more than six: the emulator says so when it starts */
	for (size_t i = 0; i < std::min(count, MachineEdit::kMostDrives); i++)
		drawDrive(ui, i, place(i));
	if (count >= MachineEdit::kMostDrives) return;
	const Rect add = place(count);
	ui.dashes(add, 6, kDashes);
	ui.text(add.x, add.y + (add.h - ui.lineHeight(Font::Body)) / 2, "Add a disk", Font::Body, kInk, add.w, Align::Center);
	thing(ui, "Add a disk", add, 6, "add disk");
}

void MachinePanel::drawDrive(Ui &ui, size_t index, const Rect &rect)
{
	const MacDrive &drive = edit_.entry().drives[index];
	const std::string file = ImageName(drive.image);
	Fill(ui.draw(), rect, kDisk, 6);
	ui.text(rect.x + 12, rect.y + 9, file, Font::BodyBold, kWhite, rect.w - 24);
	ui.text(rect.x + 12, rect.y + 28, diskDetail(drive.image, drive.keepChanges), Font::Small, kDiskQuiet, rect.w - 24);
	thing(ui, file.c_str(), rect, 6, "disk", static_cast<int>(index));
}

/* ── SCSI ─────────────────────────────────────────────── */

Rect MachinePanel::scsiRect(int id) const
{
	const auto heightOf = [this](int i) { return edit_.entry().scsi[i] ? kDeviceHeight : kEmptyHeight; };
	float y = kScsiY;
	for (int above = 6; above > id; above--)
		y += heightOf(above) + kScsiGap;
	return {kScsiX, y, kScsiWidth, heightOf(id)};
}

void MachinePanel::drawScsi(Ui &ui)
{
	if (!edit_.hasDevices())
	{
		if (!edit_.hasScsi()) return;
		const Rect add{kScsiX, kScsiY, kScsiWidth, kDeviceHeight};
		ui.dashes(add, 6, kDashes);
		ui.text(add.x, add.y + 19, "Add a SCSI device", Font::Body, kInk, add.w, Align::Center);
		thing(ui, "Add a SCSI device", add, 6, "add device", MachineEdit::kDiskId);
		return;
	}
	ui.text(kScsiX, 96, "SCSI", Font::BodyBold, kInk, kScsiWidth, Align::Right);
	for (int id = 6; id >= 0; id--)
	{
		const Rect rect = scsiRect(id);
		if (edit_.entry().scsi[id])
		{
			drawDevice(ui, id, rect);
			continue;
		}
		ui.dashes(rect, 6, Rgb(0x8a6a40));
		ui.text(rect.x + 13, rect.y + 6, std::to_string(id), Font::BodyBold, kInk);
		const std::string name = "SCSI " + std::to_string(id);
		if (thing(ui, name.c_str(), rect, 6, "add device", id).isOver)
			ui.text(rect.x + 40, rect.y + 6, "Add a device", Font::Body, kInk);
	}
}

static const char *DeviceTitle(MacScsiDevice::Type type)
{
	switch (type)
	{
		case MacScsiDevice::Type::Disk: return "Hard disk";
		case MacScsiDevice::Type::Cdrom: return "CD-ROM drive";
		case MacScsiDevice::Type::DaynaPort: return "Network card";
	}
	return "";
}

void MachinePanel::drawDevice(Ui &ui, int id, const Rect &rect)
{
	using Type = MacScsiDevice::Type;
	const MacScsiDevice &device = *edit_.entry().scsi[id];
	const bool hasImage = !device.image.empty();
	const std::string detail = device.type == Type::DaynaPort ? "DaynaPORT"
							   : hasImage ? ImageName(device.image) + " · " + diskDetail(device.image, device.keepChanges)
										  : "No disc";
	ImDrawList *draw = ui.draw();
	Fill(draw, {rect.x, rect.y + 4, rect.w, rect.h}, Rgb(0xb9b4a5), 6);
	Box(draw, rect, kCase, kCaseLine, 6);
	const float slot = device.type == Type::Disk ? 34 : device.type == Type::Cdrom ? 62 : 14;
	const float middle = rect.y + rect.h / 2;
	Fill(draw, {rect.right() - 32 - slot, middle - 3.5f, slot, 7}, kSlot, 1);
	const bool hasWarning = hasImage && (!edit_.scsiWarning().empty() || edit_.look(device.image).size == 0);
	draw->AddCircleFilled({rect.right() - 17, middle}, 3, hasWarning ? Rgb(0xd98a1f) : kLed);
	ui.text(rect.x + 13, rect.y + 18, std::to_string(id), Font::LabelBold, kInk);
	const float textWidth = rect.w - 40 - 44 - slot;
	ui.text(rect.x + 40, rect.y + 9, DeviceTitle(device.type), Font::BodyBold, kInk, textWidth);
	ui.text(rect.x + 40, rect.y + 28, detail, Font::Small, kQuiet, textWidth);
	thing(ui, ("SCSI " + std::to_string(id)).c_str(), rect, 6, "device", id);
}

void MachinePanel::drawCable(Ui &ui)
{
	if (!edit_.hasDevices()) return;
	int first = 6;
	while (!edit_.entry().scsi[first])
		first--;
	const float x = kLeft + kMacWidth / 2 + (HasMonitor(edit_.entry().model) ? 146 : 103);
	const float y = scsiRect(first).y + 30;
	ui.draw()->AddBezierCubic({x - 4, 356}, {470, 356}, {440, y}, {kScsiX + 4, y}, Rgb(0x4a4640), 7, 40);
}

/* ── Bottom ───────────────────────────────────────────── */

static std::string NetworkText(const MachineEdit &edit)
{
	std::string text;
	switch (edit.network())
	{
		case NetworkChoice::Off: return "Off";
		case NetworkChoice::Ethernet: text = "Ethernet"; break;
		case NetworkChoice::Card: text = "Ethernet card, SCSI ID " + std::to_string(edit.cardId()); break;
		case NetworkChoice::Slip: text = "SLIP"; break;
		case NetworkChoice::Several: text = "Several adapters"; break;
	}
	const size_t ports = edit.entry().forwardedPorts.size();
	if (ports > 0) text += ports == 1 ? ", 1 port" : ", " + std::to_string(ports) + " ports";
	return text;
}

std::string UserFolder()
{
	const char *const folder = SDL_GetUserFolder(SDL_FOLDER_HOME);
	return folder ? folder : "";
}

void MachinePanel::drawBottom(Ui &ui)
{
	const float top = kHeight - kBarHeight;
	Fill(ui.draw(), {0, top, kWidth, kBarHeight}, kCream);
	const std::vector<std::string> &folders = edit_.entry().sharedDirs;
	const std::string shared = folders.empty()		 ? "None"
							   : folders.size() == 1 ? ShortPath(edit_.fullPath(folders[0]), UserFolder())
													 : std::to_string(folders.size()) + " folders";
	const uint8_t speed = edit_.speed();
	const std::string speedText = speed == kMaxSpeed ? "As fast as possible"
								  : speed == 1		 ? "As a real Mac"
													 : std::to_string(speed) + "× a real Mac";
	float x = kLeft;
	const auto part = [&](const char *title, const std::string &text, const char *popup)
	{
		const Rect rect{x, top + 14, 262, 46};
		ui.text(rect.x, rect.y + 4, title, Font::BodyBold, kInk);
		ui.text(rect.x, rect.y + 23, text, Font::Body, kInk, rect.w);
		thing(ui, title, {rect.x - 8, rect.y, rect.w, rect.h}, 6, popup);
		x += rect.w + 29;
	};
	part("Network", NetworkText(edit_), "network");
	part("Shared folders", shared, "folders");
	part("Speed", speedText, "speed");
}

/* ── Files ────────────────────────────────────────────── */

void MachinePanel::ask(SDL_Window *window, Wanted wanted)
{
	wanted_ = wanted;
	wantedAt_ = at_;
	wanted == Wanted::Folder ? dialog_.openFolder(window) : dialog_.openImage(window);
}

void MachinePanel::useAnswer(Ui &ui)
{
	const auto path = dialog_.poll();
	if (!path) return;
	std::string problem;
	switch (wanted_)
	{
		case Wanted::Nothing: break;
		case Wanted::Drive: problem = edit_.addImage(*path); break;
		case Wanted::HardDisk: problem = edit_.addScsi(wantedAt_, MacScsiDevice::Type::Disk, *path); break;
		case Wanted::Disc: problem = edit_.setDisc(wantedAt_, *path); break;
		case Wanted::Folder: problem = edit_.addFolder(*path); break;
	}
	wanted_ = Wanted::Nothing;
	say(ui, problem);
}

void MachinePanel::drop(Ui &ui, const std::string &path, float x, float y)
{
	SDL_PathInfo info{};
	if (!SDL_GetPathInfo(path.c_str(), &info)) return;
	if (!ui.isPopupOpen("message"))
	{
		ui.closePopup();
		note_.clear();
	}
	if (info.type == SDL_PATHTYPE_DIRECTORY) return say(ui, edit_.addFolder(path));
	const bool isCd = edit_.look(path).kind == storage::ImageKind::Cdrom;
	for (int id = 0; edit_.hasDevices() && id <= 6; id++)
	{
		if (!scsiRect(id).contains({x, y})) continue;
		const auto &device = edit_.entry().scsi[id];
		if (device && device->type == MacScsiDevice::Type::Cdrom && isCd) return say(ui, edit_.setDisc(id, path));
		if (!device) return say(ui, edit_.addScsi(id, isCd ? MacScsiDevice::Type::Cdrom : MacScsiDevice::Type::Disk, path));
	}
	say(ui, edit_.addImage(path));
}
