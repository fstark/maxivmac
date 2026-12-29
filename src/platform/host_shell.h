/*
	host_shell.h — what the Finder does, or the same on another system
*/
#pragma once

#include <string>

// Returns why it can't be done, or an empty string
std::string MoveToTrash(const std::string &path);

// In the Finder, or what the system has instead
void RevealFile(const std::string &path);
void OpenFolder(const std::string &path); // its contents
void OpenInTextEditor(const std::string &path);
#ifdef __APPLE__
inline constexpr const char *kRevealLabel = "Show in Finder", *kOpenFolderLabel = kRevealLabel;
#else
inline constexpr const char *kRevealLabel = "Show the file", *kOpenFolderLabel = "Open";
#endif

// The program in front must agree before another one takes its place
void LetComeToFront(int processID);
