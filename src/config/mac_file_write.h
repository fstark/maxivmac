/*
	mac_file_write.h — writes machine.json, or a plain .mac file

	People edit these files too: only what changed is written, and the fields that this
	maxivmac doesn't know stay.  A problem comes back as a sentence for the user.
*/

#pragma once

#include "config/mac_file.h"

#include <string>

// The text of the file with the settings of "entry".  "current" is the text it has now, or
// empty for a new one.  The name isn't written: it is that of the folder.
std::string MacFileText(const std::string &current, const MacFileEntry &entry);

// The same, but only what differs from "before": the rest may have been edited meanwhile
std::string MacFileText(const std::string &current, const MacFileEntry &before,
						const MacFileEntry &entry);

// Writes it to the folder of the machine, or to its plain file.  A file with a mistake isn't
// replaced.  Returns the problem, or an empty string.
std::string WriteMacFile(const MacFileEntry &before, const MacFileEntry &entry);

// A plain file, to put in the folder of a new machine: relative paths started from the
// current directory, so they become absolute.
std::string TextForFolder(const MacFileEntry &plain);
