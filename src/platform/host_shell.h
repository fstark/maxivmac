/*
	host_shell.h — what the Finder does, or the same on another system
*/
#pragma once

#include <string>

// Returns why it can't be done, or an empty string
std::string MoveToTrash(const std::string &path);

// The program in front must agree before another one takes its place
void LetComeToFront(int processID);
