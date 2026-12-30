/*
	machine_panel.cpp — the desk

	The popups are in machine_panel_popups.cpp.
*/

#include "platform/machine_panel.h"
#include "core/speed.h"
#include "launcher/entry_picture.h"
#include "launcher/machine_text.h"
#include "launcher/tips.h"
#include "platform/desk_icons.h"
#include "platform/desk_window.h"
#include "platform/host_shell.h"
#include "platform/ui_script.h"

#include <algorithm>
#include <cmath>

using namespace desk;

static constexpr float kBarHeight = 74;
static constexpr float kLeft = 28, kMacWidth = 430, kMacFloor = 382; // of the Mac on the desk
static constexpr float kScsiX = 512, kScsiY = 122, kScsiWidth = 360;
static constexpr float kDeviceHeight = 56, kEmptyHeight = 30, kScsiGap = 9;

/* ── The page ─────────────────────────────────────────── */

MachinePanel::Result MachinePanel::draw(Ui &ui, MachineTextures &textures, float scale, SDL_Window *window)
{
	Result result = Result::None;
	useAnswer(ui);
	drawCable(ui);
	drawMac(ui, textures, scale);
	drawTexts(ui);
	drawDrives(ui);
	drawScsi(ui);
	drawTips(ui);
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

	/* From the right.  A Mac that is on has nothing to start. */
	float x = kWidth - kLeft;
	const auto button = [&](const char *label, float width, bool isMain, bool isEnabled)
	{
		x -= width;
		const bool isClicked = ui.button(label, {x, 12, width, 34}, isMain, isEnabled);
		x -= 10;
		return isClicked;
	};
	const bool isNew = edit_.isNew();
	bool isToStart = false;
	if (isRunning_ && button("Show the Mac", 134, true, true))
		result = Result::ShowMac;
	else if (!isRunning_ && !isOn_)
		isToStart = button(isNew ? "Create and start" : "Save and start", 134, true, problem.empty() && !isStarting_);
	const bool isToSave = button(isNew ? "Create" : "Save", 74, isOn_, problem.empty());
	const bool hasNothingToLose = !isNew && !edit_.isChanged();
	if (button(hasNothingToLose ? "Close" : "Cancel", 74, false, true)) result = Result::Cancelled;

	const float textWidth = x - kLeft;
	const bool isBusy = isOn_ || isRunning_ || isStarting_;
	const float nameY = isNew && problem.empty() ? 18 : 10;
	if (!isBusy && !edit_.isPlainFile())
		ui.textField("Name", {kLeft, nameY, textWidth, 38}, edit_.name, Font::Heading, false);
	else
		ui.text(kLeft, nameY + 2, edit_.name, Font::Heading, kInk, textWidth);

	/* What can be done with the machine itself */
	static constexpr float kLinkY = 48;
	if (!problem.empty())
		ui.text(kLeft, kLinkY, problem, Font::Small, kProblem, textWidth);
	else if (!isNew)
	{
		const std::string &path = edit_.entry().filePath;
		const bool isScript = UiScript::get().isActive();
		float linkX = kLeft;
		const auto link = [&](const char *label)
		{
			const float from = linkX;
			linkX += ui.widthOf(label, Font::Body) + 18;
			return ui.link(label, from, kLinkY);
		};
		if (link(kRevealLabel) && !isScript) RevealFile(path);
		if (link("Edit the file") && !isScript) OpenInTextEditor(MachineJsonPath(path));
		if (!isBusy && link("Delete…")) result = Result::Delete;
	}
	const char *const state = isOn_			? "It is on. New floppies and the speed count at once, the rest when you start it again."
							  : isRunning_	? "It is on. What you save counts when you start it again."
							  : isStarting_ ? "It is starting…"
											: "";
	ui.text(kLeft, 52, state, Font::Small, kQuiet, kWidth - 2 * kLeft, Align::Right);

	if (!isToSave && !isToStart) return;
	const auto saved = edit_.save();
	if (!saved) return ShowBox(window, "maxivmac", saved.error().c_str());
	savedPath_ = *saved;
	result = isToStart ? Result::SavedToStart : Result::Saved;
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

/* The same picture as on the shelf, as large as it can be */
MachinePanel::Picture MachinePanel::pictureOf(const MacFileEntry &entry)
{
	static constexpr float kMostHeight = 292;
	const MachinePicture shapes = ComposeMachinePicture(ShapesOf(entry));
	const Area &mac = shapes.machine, &screen = shapes.screen;
	const float left = std::min(mac.x, screen.x), right = std::max(mac.x + mac.w, screen.x + screen.w);
	const float top = std::min(mac.y, screen.y), bottom = mac.y + mac.h;
	const float size = std::floor(std::min(kMacWidth / (right - left), kMostHeight / (bottom - top)));
	const Rect all{std::round(kLeft + kMacWidth / 2 - size / 2), std::round(kMacFloor - bottom * size), size, size};
	const auto place = [&](const Area &area)
	{ return Rect{all.x + area.x * size, all.y + area.y * size, area.w * size, area.h * size}; };
	return {all, place(mac), place(screen), shapes.monitor != MonitorId::None};
}

void MachinePanel::drawMac(Ui &ui, MachineTextures &textures, float scale)
{
	MacFileEntry entry = edit_.entry();
	const auto isThere = [this](const std::string &image) { return image.empty() || edit_.look(image).size > 0; };
	entry.allDisksAvailable = std::ranges::all_of(entry.drives, isThere, &MacDrive::image) &&
							  std::ranges::all_of(entry.scsi, [&](const auto &d) { return !d || isThere(d->image); });
	const Picture picture = pictureOf(entry);
	const Rect &all = picture.all;
	ui.draw()->AddImage(textures.get(entry, static_cast<int>(all.w), scale).id, {all.x, all.y}, {all.right(), all.bottom()});

	/* A built-in screen is on the Mac: what is over it is only over the screen */
	const bool isOverScreen = !picture.hasMonitor && !ui.isPopupOpen() && !UiScript::get().hasMouse() &&
							  picture.screen.contains(ImGui::GetMousePos());
	if (!isOverScreen) thing(ui, "Mac", picture.mac, 6, "mac");
	thing(ui, "Monitor", picture.screen, 8, "monitor");
}

static void InfoCircle(Ui &ui, float x, float y, ImU32 color, ImU32 letter)
{
	static constexpr float kRadius = 8;
	ui.draw()->AddCircleFilled({x, y}, kRadius, color);
	ui.text(x - kRadius, y - ui.lineHeight(Font::SmallBold) / 2, "i", Font::SmallBold, letter, 2 * kRadius, Align::Center);
}

void MachinePanel::drawTexts(Ui &ui)
{
	const MacFileEntry &entry = edit_.entry();
	const std::string mac = std::string(ModelTitle(entry.model)) + ", " + MemoryText(MemoryKB(entry));
	const std::string screen = ScreenText(entry, HostScreenSize());
	static constexpr float kGap = 26, kTextY = kMacFloor + 16, kInfo = 24;
	const float macWidth = ui.widthOf(mac, Font::LabelBold), screenWidth = ui.widthOf(screen, Font::Label);
	const float height = ui.lineHeight(Font::Label);
	const float infoWidth = entry.multipleScan ? kInfo : 0;
	float x = kLeft + (kMacWidth - macWidth - kGap - screenWidth - infoWidth) / 2;
	const auto link = [&](const std::string &text, Font font, float width, const char *name, const char *popup)
	{
		const Mouse mouse = ui.area(name, Rect{x, kTextY, width, height}.grown(4));
		ui.text(x, kTextY, text, font, mouse.isOver ? kRing : kInk);
		if (mouse.isClicked) open(ui, popup);
		x += width + kGap;
	};
	link(mac, Font::LabelBold, macWidth, "Mac", "mac");
	link(screen, Font::Label, screenWidth, "Monitor", "monitor");
	if (entry.multipleScan) sizesInfo(ui, "Largest sizes", x - kGap + kInfo - 6, kTextY + height / 2, kDesk);
}

/* An "i" that lists the sizes of a Multiple Scan monitor */
void MachinePanel::sizesInfo(Ui &ui, const char *name, float middleX, float middleY, ImU32 background)
{
	const Mouse mouse = ui.area(name, Rect{middleX, middleY, 0, 0}.grown(11));
	InfoCircle(ui, middleX, middleY, mouse.isOver ? kRing : kInk, background);
	if (mouse.isClicked) ui.openPopupOnTop("sizes");
}

/* ── Drives ───────────────────────────────────────────── */

std::string MachinePanel::diskDetail(const std::string &image) const
{
	const storage::ImageInfo info = edit_.look(image);
	return (info.size ? CapacityText(info.size) : "missing") + (edit_.isToCreate(image) ? ", new" : "");
}

/* A click changes it.  Returns true if the mouse is over it. */
bool MachinePanel::drawKeepBadge(Ui &ui, const std::string &file, float x, float y, bool keepsChanges,
								 const std::function<std::string(bool)> &change)
{
	const Mouse mouse = ui.area("Keep " + file, {x, y, kBadgeWidth, kBadgeHeight});
	DrawKeepBadge(ui, x, y, keepsChanges, mouse.isOver);
	if (mouse.isClicked) say(ui, change(!keepsChanges));
	return mouse.isOver;
}

Rect MachinePanel::driveRect(size_t index)
{
	static constexpr float kY = 450, kGap = 6, kWidthOfOne = (kMacWidth - 8) / 2, kHeightOfOne = 40;
	return {kLeft + static_cast<float>(index % 2) * (kWidthOfOne + 8),
			kY + static_cast<float>(index / 2) * (kHeightOfOne + kGap), kWidthOfOne, kHeightOfOne};
}

void MachinePanel::drawDrives(Ui &ui)
{
	const size_t count = edit_.entry().drives.size();
	/* This Mac was sold without one, or with one in its own box */
	const bool isExternal = edit_.entry().model == MacModel::PB100;
	ui.text(kLeft, 428, isExternal ? "External floppy drives" : "Floppy drives", Font::BodyBold, kInk);
	/* A file can have more than six */
	for (size_t i = 0; i < std::min(count, MachineEdit::kMostDrives); i++)
		drawDrive(ui, i, driveRect(i));
	if (count >= edit_.mostDrives()) return;
	const Rect add = driveRect(count);
	ui.dashes(add, 6, kDashes);
	ui.text(add.x, add.y + (add.h - ui.lineHeight(Font::Body)) / 2, "Add a floppy…", Font::Body, kInk, add.w, Align::Center);
	thing(ui, "Add a floppy…", add, 6, "add floppy");
}

void MachinePanel::drawDrive(Ui &ui, size_t index, const Rect &rect)
{
	static constexpr float kFat = 3; // on each side
	static constexpr float kIcon = 28, kTextX = 46;
	const MacDrive drive = edit_.entry().drives[index];
	const std::string file = ImageName(drive.image);
	const uint64_t size = edit_.look(drive.image).size;
	Box(ui.draw(), rect, kCase, kInk, 6);
	DrawFloppyIcon(ui.draw(), rect.x + 6 + kFat, rect.y + (rect.h - kIcon) / 2, IsFatFloppy(size));
	const float badgeX = rect.right() - kBadgeWidth - 8;
	ui.text(rect.x + kTextX, rect.y + 3, file, Font::BodyBold, kInk, rect.w - kTextX - 8);
	ui.text(rect.x + kTextX, rect.y + 21, diskDetail(drive.image), Font::Small, size ? kQuiet : kProblem, badgeX - rect.x - kTextX - 4);
	const bool isOverBadge = drawKeepBadge(ui, file, badgeX, rect.y + 20.5f, drive.keepChanges,
										   [&](bool keeps) { return edit_.setDriveKeepsChanges(index, keeps); });
	if (!isOverBadge) thing(ui, file.c_str(), rect, 6, "floppy", static_cast<int>(index));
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
	if (!edit_.hasScsi()) return;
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
			ui.text(rect.x + 40, rect.y + 6, "Add a device…", Font::Body, kInk);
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
							   : hasImage ? ImageName(device.image) + " · " + diskDetail(device.image)
										  : "No disc";
	ImDrawList *draw = ui.draw();
	Box(draw, rect, kCase, kInk, 6);
	const float middle = rect.y + rect.h / 2;
	if (device.type == Type::Disk)
		DrawHardDiskIcon(draw, rect.x + 40, middle - 14);
	else if (device.type == Type::Cdrom)
		DrawDiscIcon(draw, rect.x + 40, middle - 14);
	else
		DrawNetworkIcon(draw, rect.x + 36, middle - kIconSize / 2, true);
	const bool hasWarning = hasImage && (!edit_.scsiWarning().empty() || edit_.look(device.image).size == 0);
	draw->AddCircleFilled({rect.right() - 17, middle}, 3, hasWarning ? Rgb(0xd98a1f) : kLed);
	ui.text(rect.x + 13, rect.y + 18, std::to_string(id), Font::LabelBold, kInk);
	const bool isDisk = device.type == Type::Disk;
	const float textX = rect.x + 82, badgeX = rect.right() - 32 - kBadgeWidth;
	const float textWidth = (isDisk ? badgeX : rect.right() - 32) - textX - 8;
	ui.text(textX, rect.y + 9, DeviceTitle(device.type), Font::BodyBold, kInk, textWidth);
	ui.text(textX, rect.y + 28, detail, Font::Small, kQuiet, textWidth);
	const bool isOverBadge = isDisk && drawKeepBadge(ui, ImageName(device.image), badgeX, middle - kBadgeHeight / 2, device.keepChanges,
													 [&](bool keeps) { return edit_.setScsiKeepsChanges(id, keeps); });
	if (!isOverBadge) thing(ui, ("SCSI " + std::to_string(id)).c_str(), rect, 6, "device", id);
}

/* From the Mac to the first device, then from each one to the next, as SCSI is */
void MachinePanel::drawCable(Ui &ui)
{
	static constexpr float kIn = 18, kOut = 37, kUnder = 4, kLoop = 30;
	const ImU32 color = Rgb(0x4a4640);
	const float mac = pictureOf(edit_.entry()).mac.right();
	std::optional<float> from; // where the cable leaves the last device
	for (int id = 6; id >= 0; id--)
	{
		if (!edit_.entry().scsi[id]) continue;
		const float y = scsiRect(id).y + kIn, x = kScsiX + kUnder;
		if (from)
			ui.draw()->AddBezierCubic({x, *from}, {x - kLoop, *from}, {x - kLoop, y}, {x, y}, color, 5, 24);
		else
			ui.draw()->AddBezierCubic({mac - kUnder, kMacFloor - 36}, {470, kMacFloor - 36}, {440, y}, {x, y}, color, 5, 40);
		from = scsiRect(id).y + kOut;
	}
}

/* ── Need to know ─────────────────────────────────────── */

/* Only if there is something to say about this machine */
void MachinePanel::drawTips(Ui &ui)
{
	static constexpr float kY = 86, kTipHeight = 26;
	const size_t count = TipsFor(edit_.entry()).size();
	if (count == 0) return;
	const std::string text = count == 1 ? "Need to know…" : "Need to know (" + std::to_string(count) + ")…";
	const Rect rect{kScsiX, kY, ui.widthOf(text, Font::BodyBold) + 40, kTipHeight};
	Box(ui.draw(), rect, kNote, kInk, kTipHeight / 2);
	const float middle = rect.y + rect.h / 2;
	InfoCircle(ui, rect.x + 15, middle, kInk, kNote);
	ui.text(rect.x + 28, middle - ui.lineHeight(Font::BodyBold) / 2, text, Font::BodyBold, kInk);
	if (thing(ui, "Need to know…", rect, kTipHeight / 2, "tips").isClicked) openTip_ = 0;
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
	static constexpr float kPartWidth = (kWidth - 2 * kLeft) / 4;
	float x = kLeft;
	const auto part = [&](const char *title, const std::string &text, const char *popup)
	{
		const Rect rect{x, top + 14, kPartWidth - 14, 46};
		const float textX = rect.x + kIconSize + 12;
		ui.text(textX, rect.y + 4, title, Font::BodyBold, kInk);
		ui.text(textX, rect.y + 23, text, Font::Body, kInk, rect.right() - 12 - textX);
		thing(ui, title, {rect.x - 8, rect.y, rect.w, rect.h}, 6, popup);
		x += kPartWidth;
	};
	const float iconY = top + 19;
	DrawNetworkIcon(ui.draw(), x, iconY, edit_.network() != NetworkChoice::Off);
	part("Network", NetworkText(edit_), "network");
	DrawFolderIcon(ui.draw(), x, iconY, !folders.empty());
	part("Shared folders", shared, "folders");
	/* Each step doubles the speed, up to 32×, then the fastest */
	DrawSpeedIcon(ui.draw(), x, iconY, speed == kMaxSpeed ? 1 : std::log2(static_cast<float>(speed)) / 6);
	part("Speed", speedText, "speed");
	const bool hasSettings = edit_.pram() && !edit_.isBatteryReset();
	DrawBatteryIcon(ui.draw(), x, iconY, hasSettings);
	part("Battery", edit_.isPlainFile() ? "None" : hasSettings ? "Its own settings" : "As in a new Mac", "battery");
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
		ui.closeAllPopups();
		note_.clear();
	}
	if (info.type == SDL_PATHTYPE_DIRECTORY) return say(ui, edit_.addFolder(path));
	const bool isCd = edit_.look(path).kind == storage::ImageKind::Cdrom;
	for (int id = 0; edit_.hasScsi() && id <= 6; id++)
	{
		if (!scsiRect(id).contains({x, y})) continue;
		const auto &device = edit_.entry().scsi[id];
		if (device && device->type == MacScsiDevice::Type::Cdrom && isCd) return say(ui, edit_.setDisc(id, path));
		if (!device) return say(ui, edit_.addScsi(id, isCd ? MacScsiDevice::Type::Cdrom : MacScsiDevice::Type::Disk, path));
	}
	say(ui, edit_.addImage(path));
}
