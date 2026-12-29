/*
	keep_template.cpp
*/

#include "launcher/keep_template.h"
#include "config/mac_file.h"
#include "core/config_loader.h"
#include "core/main.h"
#include "launcher/running_macs.h"
#include "launcher/state_file.h"
#include "platform/common/disk_image.h"

#include <filesystem>

bool IsTryingTemplate()
{
	const std::string &path = GetLaunchConfig().macFilePath;
	return !path.empty() && IsTemplate(path);
}

MachineResult KeepTemplate()
{
	const std::string from = GetLaunchConfig().macFilePath;
	const std::string name = "My " + std::filesystem::path(from).stem().string();
	const auto copy = CopyMachine(from, FreeMachineName(name));
	if (!copy) return copy;
	const auto moved = MoveDisksToCopy(from, *copy);
	if (!moved.problem.empty())
	{
		std::error_code ec;
		if (!moved.isAnyMoved) std::filesystem::remove_all(*copy, ec);
		return std::unexpected(moved.problem);
	}
	NoteSystemVersion(*copy, KnownSystemVersion(from));
	(void)ClaimMachine(*copy);
	SetMachinePath(*copy);
	return copy;
}
