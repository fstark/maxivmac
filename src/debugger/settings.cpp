/*
	settings.cpp — Debugger settings registry
*/

#include "debugger/settings.h"

#include <algorithm>
#include <cinttypes>
#include <unordered_map>
#include <variant>

/* ── Setting definitions ────────────────────────────── */

static const std::vector<SettingDef> s_defs = {
	{"default-timeout", SettingType::UInt64, "Default timeout for 'wait' commands: 5s, 500ms, or scaled cycles (0 = infinite)"},
	{"confirm", SettingType::Bool, "Require y/n confirmation for destructive commands"},
	{"disk-cost", SettingType::String, "Time of each disk read or write: 5ms,250 (5 ms, then 250 KB/s) or off"},
	{"stop-on-address-error", SettingType::Bool, "Stop, or fail the script, when the Mac makes an address error"},
	{"unthrottled", SettingType::Bool, "Don't wait for real time (headless only)"},
};

/* ── Setting storage ────────────────────────────────── */

using SettingValue = std::variant<bool, uint64_t, std::string>;

static std::unordered_map<std::string, SettingValue> s_values;

void SettingsInit()
{
	s_values["default-timeout"] = uint64_t{0};
	s_values["confirm"] = false;
	s_values["disk-cost"] = std::string("off");
	s_values["stop-on-address-error"] = true;
	s_values["unthrottled"] = false;
}

/* ── Getters / setters ──────────────────────────────── */

static const SettingDef *FindDef(std::string_view name)
{
	for (auto &d : s_defs)
		if (d.name == name) return &d;
	return nullptr;
}

bool SettingGetBool(std::string_view name, bool &out)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::Bool) return false;
	auto it = s_values.find(std::string(name));
	if (it == s_values.end()) return false;
	out = std::get<bool>(it->second);
	return true;
}

bool SettingSetBool(std::string_view name, bool value)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::Bool) return false;
	s_values[std::string(name)] = value;
	return true;
}

bool SettingGetUInt64(std::string_view name, uint64_t &out)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::UInt64) return false;
	auto it = s_values.find(std::string(name));
	if (it == s_values.end()) return false;
	out = std::get<uint64_t>(it->second);
	return true;
}

bool SettingSetUInt64(std::string_view name, uint64_t value)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::UInt64) return false;
	s_values[std::string(name)] = value;
	return true;
}

bool SettingGetString(std::string_view name, std::string &out)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::String) return false;
	auto it = s_values.find(std::string(name));
	if (it == s_values.end()) return false;
	out = std::get<std::string>(it->second);
	return true;
}

bool SettingSetString(std::string_view name, std::string value)
{
	auto *def = FindDef(name);
	if (!def || def->type != SettingType::String) return false;
	s_values[std::string(name)] = std::move(value);
	return true;
}

bool SettingFormat(std::string_view name, std::string &out)
{
	auto *def = FindDef(name);
	if (!def) return false;
	auto it = s_values.find(std::string(name));
	if (it == s_values.end()) return false;

	switch (def->type)
	{
	case SettingType::Bool:
		out = std::get<bool>(it->second) ? "on" : "off";
		return true;
	case SettingType::UInt64:
	{
		char buf[64];
		std::snprintf(buf, sizeof(buf), "%" PRIu64, std::get<uint64_t>(it->second));
		out = buf;
		return true;
	}
	case SettingType::String:
		out = std::get<std::string>(it->second);
		return true;
	}
	return false;
}

const std::vector<SettingDef> &SettingsList()
{
	return s_defs;
}
