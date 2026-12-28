/*
	keep_template.h — "Keep this Mac", while a template is tried
*/

#pragma once

#include "config/machine_folder.h"

bool IsTryingTemplate();

// Makes the template a machine of the user, with what the Mac did in it so far, and goes on
// with that machine.
MachineResult KeepTemplate();
