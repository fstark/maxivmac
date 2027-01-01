/*
	mac_file_write.cpp
*/

#include "config/mac_file_write.h"
#include "core/memory_size.h"
#include "core/config_loader.h"
#include "core/model_defs.h"
#include "core/speed.h"
#include "storage/atomic_file.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json; // the fields stay where they are

/* ── Text ─────────────────────────────────────────────── */

/* A path that isn't UTF-8 can't be written as it is, but must not end the program */
static std::string Dump(const Json &json)
{
	return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

/* Small things on one line, as a person would write them */
static std::string OneLine(const Json &json)
{
	if (!json.is_structured()) return Dump(json);
	std::string text;
	for (const auto &item : json.items())
	{
		text += text.empty() ? "" : ", ";
		if (json.is_object()) text += Dump(item.key()) + ": ";
		text += OneLine(item.value());
	}
	if (json.is_array()) return "[" + text + "]";
	return text.empty() ? "{}" : "{ " + text + " }";
}

static std::string Format(const Json &json, size_t indent = 0)
{
	static constexpr size_t kLineLength = 100;
	const std::string line = OneLine(json);
	const bool hasObjects = std::ranges::any_of(json, [](const Json &j) { return j.is_object(); });
	if (!json.is_structured() || json.empty() ||
		(indent > 0 && !hasObjects && indent + line.size() < kLineLength))
		return line;

	const std::string margin(indent + 2, ' ');
	std::string text;
	for (const auto &item : json.items())
	{
		text += (text.empty() ? "\n" : ",\n") + margin;
		if (json.is_object()) text += Dump(item.key()) + ": ";
		text += Format(item.value(), indent + 2);
	}
	const char *const brackets = json.is_array() ? "[]" : "{}";
	return brackets[0] + text + "\n" + std::string(indent, ' ') + brackets[1];
}

/* ── Fields ───────────────────────────────────────────── */

/* An empty one isn't written: it is the default */
static void Set(Json &object, const char *key, const Json &value)
{
	const bool isEmpty = value.is_null() || (value.is_structured() && value.empty()) || value == "";
	if (isEmpty)
		object.erase(key);
	else
		object[key] = value;
}

/* The other Macs have their own screen */
static bool HasVideo(const MacFileEntry &entry)
{
	return !VideoMemorySizes(entry.model).empty();
}

static void SetKeepChanges(Json &device, bool keepChanges)
{
	/* true is the default, but stays if someone wrote it */
	if (!keepChanges || device.contains("keepChanges")) device["keepChanges"] = keepChanges;
}

static std::string TextIn(const Json &object, const char *key)
{
	const bool isText = object.is_object() && object.contains(key) && object[key].is_string();
	return isText ? object[key].get<std::string>() : "";
}

static Json DrivesOf(const std::vector<MacDrive> &list, const Json &current)
{
	Json drives = Json::array();
	for (const MacDrive &drive : list)
	{
		Json json = Json::object();
		if (current.is_array())
			for (const Json &old : current)
				if (TextIn(old, "image") == drive.image) json = old;
		json["image"] = drive.image;
		SetKeepChanges(json, drive.keepChanges);
		drives.push_back(json);
	}
	return drives;
}

static Json ScsiOf(const MacFileEntry &entry, const Json &current)
{
	Json scsi = Json::object();
	for (size_t i = 0; i < entry.scsi.size(); i++)
	{
		if (!entry.scsi[i]) continue;
		const MacScsiDevice &device = *entry.scsi[i];
		Json json = {{"type", ScsiTypeName(device.type)}};
		/* What we don't know about a device follows it to another ID */
		if (current.is_object())
			for (const Json &old : current)
				if (TextIn(old, "type") == ScsiTypeName(device.type) &&
					TextIn(old, "image") == device.image)
					json = old;
		/* It is the same drive with another disc */
		const std::string id = std::to_string(i);
		const bool isCd = device.type == MacScsiDevice::Type::Cdrom;
		if (isCd && json.size() == 1 && current.is_object() && current.contains(id) &&
			TextIn(current[id], "type") == ScsiTypeName(device.type))
			json = current[id];
		Set(json, "image", device.image);
		if (device.type == MacScsiDevice::Type::Disk) SetKeepChanges(json, device.keepChanges);
		scsi[id] = json;
	}
	return scsi;
}

static Json NetworkOf(const MacFileEntry &entry, const Json &current)
{
	Json network = current.is_object() ? current : Json::object();
	Set(network, "ethernet", entry.ethernet ? Json(true) : Json());
	Json ports = Json::array();
	for (const PortForward &forward : entry.forwardedPorts)
	{
		const bool isLocal = forward.hostAddr == PortForward{}.hostAddr;
		const Json host = isLocal ? Json(forward.hostPort)
								  : Json(forward.hostAddr + ":" + std::to_string(forward.hostPort));
		Json port = Json::object();
		if (current.is_object() && current.contains("forwardedPorts") && current["forwardedPorts"].is_array())
			for (const Json &old : current["forwardedPorts"])
				if (old.is_object() && old.contains("host") && old["host"] == host &&
					(TextIn(old, "protocol") == "udp") == forward.udp)
					port = old;
		port["host"] = host;
		port["guest"] = forward.guestAddr + ":" + std::to_string(forward.guestPort);
		if (forward.udp) port["protocol"] = "udp";
		ports.push_back(port);
	}
	Set(network, "forwardedPorts", ports);
	return network;
}

/* A monitor, or a screen that is built in */
static Json SizeOf(const MacFileEntry &entry, const Json &current)
{
	const bool hasSize = entry.screenW && entry.screenH;
	if (!hasSize && !entry.multipleScan) return {};
	Json screen = current.is_object() ? current : Json::object();
	for (const char *key : {"width", "height", "colors", "multipleScan"})
		screen.erase(key);
	if (hasSize)
	{
		screen["width"] = entry.screenW;
		screen["height"] = entry.screenH;
	}
	if (entry.multipleScan) screen["multipleScan"] = true;
	return screen;
}

/* "gray" is also written where a size alone would mean gray */
static Json MonitorOf(const MacFileEntry &entry, const Json &current)
{
	Json monitor = SizeOf(entry, current);
	if (monitor.is_null()) return monitor;
	const bool isPortrait = entry.screenW == 640 && entry.screenH == 870 && !entry.multipleScan;
	Set(monitor, "gray", entry.isMonitorGray || isPortrait ? Json(entry.isMonitorGray) : Json());
	return monitor;
}

static Json ColorsJson(const MacFileEntry &entry)
{
	return entry.screenDepth ? Json(ColorsOfDepth(*entry.screenDepth)) : Json();
}

static Json ScreenOf(const MacFileEntry &entry, const Json &current)
{
	if (HasVideo(entry)) return {};
	Json screen = SizeOf(entry, current);
	if (!screen.is_null()) Set(screen, "colors", ColorsJson(entry));
	return screen;
}

/* "screen" is where older files have the monitor */
static Json VideoOf(const MacFileEntry &entry, const Json &current, const Json &screen)
{
	if (!HasVideo(entry)) return {};
	Json video = current.is_array() && !current.empty() ? current[0] : Json::object();
	const Json monitor = video.contains("monitor") ? video["monitor"] : screen;
	Set(video, "memory", entry.videoMemoryKB ? Json(MemorySizeText(entry.videoMemoryKB)) : Json());
	Set(video, "colors", ColorsJson(entry));
	Set(video, "monitor", MonitorOf(entry, monitor));
	return video.empty() ? Json() : Json::array({video});
}

static void SetAll(Json &file, const MacFileEntry &entry)
{
	const auto part = [&file](const char *key) { return file.contains(key) ? file[key] : Json(); };
	Set(file, "description", entry.description);
	file["model"] = std::string(ModelDefFor(entry.model)->slug);
	Set(file, "memory", entry.memoryKB ? Json(MemorySizeText(entry.memoryKB)) : Json());
	const Json screen = part("screen");
	Set(file, "screen", ScreenOf(entry, screen));
	Set(file, "video", VideoOf(entry, part("video"), screen));
	Set(file, "drives", DrivesOf(entry.drives, part("drives")));
	Set(file, "box", DrivesOf(entry.box, part("box")));
	Set(file, "insertAskedDisk", entry.insertsAskedDisk ? Json() : Json(false));
	Set(file, "driveCount", entry.driveCount ? Json(entry.driveCount) : Json());
	Set(file, "scsi", ScsiOf(entry, part("scsi")));
	Set(file, "network", NetworkOf(entry, part("network")));
	Set(file, "sharedFolders", Json(entry.sharedDirs));
	Set(file, "modemPort", entry.serialA);
	Set(file, "case", entry.caseId ? Json(CaseName(*entry.caseId)) : Json());
	const bool isMax = entry.speed == kMaxSpeed;
	Set(file, "speed", entry.speed ? Json(isMax ? "max" : SpeedName(*entry.speed)) : Json());
	Set(file, "overlayKey", entry.overlayKey ? Json(OverlayKeyName(*entry.overlayKey)) : Json());
}

/* Without "before", everything is written */
static std::string TextWith(const std::string &current, const MacFileEntry *before,
							const MacFileEntry &entry)
{
	Json file = Json::parse(current, nullptr, false);
	if (!file.is_object()) file = {{"format", 1}};

	/* What means the same stays as it was written: "MacPlus" is also "Plus" */
	Json was = Json::object(), is = Json::object(), all = file;
	if (before) SetAll(was, *before);
	SetAll(is, entry);
	SetAll(all, entry);
	Json edited = file;
	const auto valueIn = [](const Json &json, const char *key) { return json.contains(key) ? json[key] : Json(); };
	const auto isChanged = [&](const char *key) { return valueIn(was, key) != valueIn(is, key); };
	/* The monitor is in one or the other */
	const bool isMonitorChanged = isChanged("screen") || isChanged("video");
	for (const char *key : {"description", "model", "memory", "screen", "video", "drives", "box", "insertAskedDisk", "driveCount", "scsi",
							"network", "sharedFolders", "modemPort", "case", "speed", "overlayKey"})
	{
		const bool isMonitor = key == std::string_view("screen") || key == std::string_view("video");
		if (isMonitor ? isMonitorChanged : isChanged(key)) Set(edited, key, valueIn(all, key));
	}
	return Format(edited) + "\n";
}

std::string MacFileText(const std::string &current, const MacFileEntry &entry)
{
	MacFileEntry before;
	std::string error;
	const bool isParsed = ParseMacFileFromString(current, entry.filePath, before, error);
	return TextWith(current, isParsed ? &before : nullptr, entry);
}

std::string MacFileText(const std::string &current, const MacFileEntry &before,
						const MacFileEntry &entry)
{
	return TextWith(current, &before, entry);
}

std::string WriteMacFile(const MacFileEntry &before, const MacFileEntry &entry)
{
	const std::string refusal = "\"" + entry.name + "\" can't be saved";
	const bool isFolder = !entry.folder.empty();
	const fs::path path = isFolder ? fs::path(entry.folder) / "machine.json" : fs::path(entry.filePath);
	std::error_code ec;
	if (!fs::exists(isFolder ? fs::path(entry.folder) : path, ec))
		return refusal + ": it was moved, renamed or deleted since you opened it.";

	std::ostringstream current;
	const bool isThere = fs::exists(path, ec);
	if (isThere)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in || !(current << in.rdbuf())) return refusal + ": its file can't be read.";
		MacFileEntry now;
		std::string mistake;
		if (!ParseMacFileFromString(current.str(), entry.filePath, now, mistake))
			return refusal + ", because its file was changed and now has a mistake. Correct it "
							 "there first.\n\n" +
				   mistake;
	}
	const auto error =
		storage::ReplaceFile(path, TextWith(current.str(), isThere ? &before : nullptr, entry));
	return error ? refusal + ": " + error.message() + "." : "";
}

std::string TextForFolder(const MacFileEntry &plain)
{
	const auto absolute = [](std::string &path)
	{
		std::error_code ec;
		if (path.empty() || path[0] == '@') return;
		const fs::path full = fs::absolute(path, ec);
		if (!ec) path = full.lexically_normal().string();
	};
	MacFileEntry entry = plain;
	for (MacDrive &drive : entry.drives)
		absolute(drive.image);
	for (MacDrive &disk : entry.box)
		absolute(disk.image);
	for (auto &device : entry.scsi)
		if (device) absolute(device->image);
	for (std::string &folder : entry.sharedDirs)
		absolute(folder);
	Json file = Json::parse(MacFileText(plain.rawContent, entry), nullptr, false);
	file.erase("name"); // it is that of the folder
	return Format(file) + "\n";
}
