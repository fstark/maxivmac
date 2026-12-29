/*
	battery.h — what the PRAM of a Mac says, for the user

	Only what we saw a control panel write: see docs/features/PRAM.md.
*/

#pragma once

#include "core/model_defs.h"
#include "core/pram.h"

#include <string>
#include <vector>

struct BatterySetting
{
	std::string name, value;
};

std::vector<BatterySetting> BatterySettings(MacModel model, const Pram &pram);
