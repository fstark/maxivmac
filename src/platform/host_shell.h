/*
	host_shell.h — what the Finder does, or the same on another system
*/
#pragma once

#include <string>

// Returns why it can't be done, or an empty string
std::string MoveToTrash(const std::string &path);
