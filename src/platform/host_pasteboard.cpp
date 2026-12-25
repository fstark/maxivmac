/*
	host_pasteboard.cpp — The host clipboard, as the guest sees it.
*/

#include "platform/host_pasteboard.h"
#include "core/diag.h"
#include "util/macroman.h"

#include "stb_image.h"

#include <span>
#include <utility>

HostPasteboard &GetHostPasteboard()
{
	static HostPasteboard s_pasteboard;
	return s_pasteboard;
}

/* Take new contents.  Returns false if they are what we already have. */
bool HostPasteboard::replace(std::string text, std::vector<uint8_t> png)
{
	if (text == text_ && png == png_) return false;

	int w = 0, h = 0, comp = 0;
	if (!png.empty() &&
		!stbi_info_from_memory(png.data(), static_cast<int>(png.size()), &w, &h, &comp))
	{
		w = h = 0;
	}
	text_ = std::move(text);
	png_ = std::move(png);
	imgW_ = w;
	imgH_ = h;
	return true;
}

/* ── Host side ───────────────────────────────────────── */

void HostPasteboard::onClipboardUpdate()
{
	if (!system_) return;

	std::string utf8;
	std::vector<uint8_t> png;
	system_->read(utf8, png);

	/* Our own copies come back here too: same contents, so nothing changes */
	if (!replace(MacRomanFromUTF8(utf8), std::move(png)))
	{
		DIAG(CLIP, "host clipboard: same contents, skipped\n");
		return;
	}
	seq_++;
	fromGuest_ = false;
	DIAG(CLIP, "host clipboard: text=%zuB png=%zuB, seq %u\n", text_.size(), png_.size(), seq_);
}

void HostPasteboard::copyFromHost(std::string_view utf8, std::vector<uint8_t> png)
{
	if (system_) system_->write(std::string(utf8), png);
	replace(MacRomanFromUTF8(utf8), std::move(png));
	seq_++;
	fromGuest_ = false;
	DIAG(CLIP, "host copy: text=%zuB png=%zuB, seq %u\n", text_.size(), png_.size(), seq_);
}

/* ── Contents ────────────────────────────────────────── */

bool HostPasteboard::hasImage(int *width, int *height) const
{
	if (imgW_ == 0 || imgH_ == 0) return false;
	if (width) *width = imgW_;
	if (height) *height = imgH_;
	return true;
}

std::vector<uint8_t> HostPasteboard::getImageRGBA(int *width, int *height) const
{
	if (png_.empty()) return {};

	int w, h, comp;
	uint8_t *pixels =
		stbi_load_from_memory(png_.data(), static_cast<int>(png_.size()), &w, &h, &comp, 4);
	if (!pixels) return {};

	if (width) *width = w;
	if (height) *height = h;
	std::vector<uint8_t> result(pixels, pixels + static_cast<size_t>(w) * h * 4);
	stbi_image_free(pixels);
	return result;
}

/* ── Guest copies ────────────────────────────────────── */

void HostPasteboard::publishGuestCopy(std::string_view macRoman, std::vector<uint8_t> png)
{
	std::string utf8 =
		UTF8FromMacRoman({reinterpret_cast<const uint8_t *>(macRoman.data()), macRoman.size()});

	/*
		Keep the text as it will be read back from the system, not as the guest sent
		it: a line feed, for one, comes back as a return.  Otherwise our own copy would
		look like a new one made on the host.
	*/
	if (!replace(MacRomanFromUTF8(utf8), std::move(png)))
	{
		/* An application that only passes on what it got from another one */
		DIAG(CLIP, "guest copy: same contents, skipped\n");
		return;
	}
	fromGuest_ = true;
	DIAG(CLIP, "guest copy: text=%zuB png=%zuB, seq stays %u\n", text_.size(), png_.size(), seq_);
	if (system_) system_->write(utf8, png_);
}

void HostPasteboard::beginGuestCopy()
{
	abandonGuestCopy();
	collecting_ = true;
}

void HostPasteboard::setGuestText(std::string_view macRoman)
{
	if (collecting_)
		stagedText_ = macRoman;
	else
		publishGuestCopy(macRoman, {});
}

void HostPasteboard::setGuestImage(std::vector<uint8_t> png)
{
	if (collecting_)
		stagedPng_ = std::move(png);
	else
		publishGuestCopy({}, std::move(png));
}

void HostPasteboard::commitGuestCopy()
{
	if (stagedText_.empty() && stagedPng_.empty())
		DIAG(CLIP, "guest copy: nothing the host can use\n");
	else
		publishGuestCopy(stagedText_, std::move(stagedPng_));
	abandonGuestCopy();
}

void HostPasteboard::abandonGuestCopy()
{
	collecting_ = false;
	stagedText_.clear();
	stagedPng_.clear();
}
