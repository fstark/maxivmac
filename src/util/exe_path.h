/*
	exe_path.h — Location of the running executable.
*/
#pragma once

#include <string>

// Absolute path of the running executable, with symlinks resolved.  Empty if
// it cannot be determined.
std::string ExecutableFile();

// Absolute path of the directory containing the running executable,
// with symlinks resolved.  Empty if it cannot be determined.
std::string ExecutableDir();
