/*
	state_file.h — what maxivmac itself notes about a machine

	The user's machines are folders, and have it in their state.json, so it follows them:
	{ "systemVersion": "7.1" }.  Templates have one too, that never changes.
*/

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// The System version that the guest reported last, in BCD (0x0608), or 0.  For a plain
// .mac file, and for a template that is tried, it is in LearnedSystemsPath().
uint16_t KnownSystemVersion(std::string_view macPath);
void NoteSystemVersion(std::string_view macPath, uint16_t bcd);

// "6.0.8", "7.1", or empty for 0
std::string SystemVersionText(uint16_t bcd);
uint16_t ParseSystemVersion(std::string_view text); // 0 if it isn't one
