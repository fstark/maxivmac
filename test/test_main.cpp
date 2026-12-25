/*
	test_main — doctest entry point for the unified test binary.
*/
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#ifndef _WIN32
#include <unistd.h>
#endif

int main(int argc, char **argv)
{
#ifndef _WIN32
	// Tests use fixed names in the temporary directory.  Give each run its own,
	// so that two of them at the same time don't disturb each other.
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / ("maxivmac-tests-" + std::to_string(getpid()));
	fs::create_directories(dir);
	setenv("TMPDIR", dir.c_str(), 1);
#endif
	const int result = doctest::Context(argc, argv).run();
#ifndef _WIN32
	std::error_code ec;
	fs::remove_all(dir, ec);
#endif
	return result;
}
