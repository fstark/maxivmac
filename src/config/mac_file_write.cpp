/*
	mac_file_write.cpp
*/

#include "config/mac_file_write.h"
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

/* Small things on one line, as a person would write them */
static std::string OneLine(const Json &json)
{
	if (!json.is_structured()) return json.dump();
	std::string text;
	for (const auto &item : json.items())
	{
		text += text.empty() ? "" : ", ";
		if (json.is_object()) text += Json(item.key()).dump() + ": ";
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
		if (json.is_object()) text += Json(item.key()).dump() + ": ";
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

static Json DrivesOf(const MacFileEntry &entry, const Json &current)
{
	Json drives = Json::array();
	for (const MacDrive &drive : entry.drives)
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
		Set(json, "image", device.image);
		if (device.type == MacScsiDevice::Type::Disk) SetKeepChanges(json, device.keepChanges);
		scsi[std::to_string(i)] = json;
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
		Json port = {{"host", host},
					 {"guest", forward.guestAddr + ":" + std::to_string(forward.guestPort)}};
		if (forward.udp) port["protocol"] = "udp";
		ports.push_back(port);
	}
	Set(network, "forwardedPorts", ports);
	return network;
}

static Json ScreenOf(const MacFileEntry &entry, const Json &current)
{
	if (!entry.screenW || !entry.screenH) return {};
	Json screen = current.is_object() ? current : Json::object();
	screen["width"] = entry.screenW;
	screen["height"] = entry.screenH;
	screen["colors"] = ColorsOfDepth(entry.screenDepth);
	return screen;
}

static void SetAll(Json &file, const MacFileEntry &entry)
{
	const auto part = [&file](const char *key) { return file.contains(key) ? file[key] : Json(); };
	Set(file, "description", entry.description);
	file["model"] = std::string(ModelDefFor(entry.model)->slug);
	Set(file, "memory", entry.ramOverrideMB ? Json(std::to_string(entry.ramOverrideMB) + "M") : Json());
	Set(file, "screen", ScreenOf(entry, part("screen")));
	Set(file, "drives", DrivesOf(entry, part("drives")));
	Set(file, "scsi", ScsiOf(entry, part("scsi")));
	Set(file, "network", NetworkOf(entry, part("network")));
	Set(file, "sharedFolders", Json(entry.sharedDirs));
	Set(file, "modemPort", entry.serialA);
	Set(file, "case", entry.caseId ? Json(CaseName(*entry.caseId)) : Json());
	const bool isMax = entry.speed == kMaxSpeed;
	Set(file, "speed", entry.speed ? Json(isMax ? "max" : SpeedName(*entry.speed)) : Json());
	Set(file, "overlayKey", entry.overlayKey ? Json(OverlayKeyName(*entry.overlayKey)) : Json());
}

std::string MacFileText(const std::string &current, const MacFileEntry &entry)
{
	Json file = Json::parse(current, nullptr, false);
	if (!file.is_object()) file = {{"format", 1}};

	/* What means the same stays as it was written: "MacPlus" is also "Plus" */
	MacFileEntry before;
	std::string error;
	Json was = Json::object(), is = Json::object(), all = file;
	if (ParseMacFileFromString(current, entry.filePath, before, error)) SetAll(was, before);
	SetAll(is, entry);
	SetAll(all, entry);
	Json edited = file;
	for (const char *key : {"description", "model", "memory", "screen", "drives", "scsi", "network",
							"sharedFolders", "modemPort", "case", "speed", "overlayKey"})
	{
		const auto valueIn = [key](const Json &json) { return json.contains(key) ? json[key] : Json(); };
		if (valueIn(was) != valueIn(is)) Set(edited, key, valueIn(all));
	}
	return Format(edited) + "\n";
}

std::string WriteMacFile(const MacFileEntry &entry)
{
	const std::string path = MachineJsonPath(entry.filePath);
	std::ifstream in(path, std::ios::binary);
	std::ostringstream current;
	if (in) current << in.rdbuf();
	const auto error = storage::ReplaceFile(path, MacFileText(current.str(), entry));
	return error ? "\"" + entry.name + "\" can't be saved: " + error.message() + "." : "";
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
	for (auto &device : entry.scsi)
		if (device) absolute(device->image);
	for (std::string &folder : entry.sharedDirs)
		absolute(folder);
	Json file = Json::parse(MacFileText(plain.rawContent, entry), nullptr, false);
	file.erase("name"); // it is that of the folder
	return Format(file) + "\n";
}
