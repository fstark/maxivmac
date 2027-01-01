/*
	toast.h — a few words that slide from the top of the Mac's window, for a moment

	For what maxivmac does by itself.  One at a time: the last one takes the place of the other.
	Clicks go through it.
*/

#pragma once

#include "platform/desk_ui.h"

#include <cstdint>
#include <string>

class Toast
{
public:
	void show(std::string words);
	bool isVisible() const;
	// In a frame of the Mac.  The hint is quieter, after the words.
	void draw(desk::Ui &ui, const std::string &hint);

private:
	std::string words_;
	uint64_t from_ = 0, until_ = 0;
};
