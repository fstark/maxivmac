/*
	launcher_app.h — maxivmac without a machine: the window with the user's Macs

	Each Mac it starts is another process (launcher/running_macs.h).
*/

#pragma once

#include <string>
#include <vector>

// Until the window is closed.  "options" are for the Macs it starts.  Returns the exit status.
int RunLauncher(const std::vector<std::string> &options);
