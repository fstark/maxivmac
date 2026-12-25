/*
	host_pasteboard.h — The host clipboard, as the guest sees it.

	Holds a copy of the host clipboard: text in MacRoman and an image as PNG.
	The guest reads and writes this copy only.  A SystemClipboard connects it
	to the real one; without it (headless runs, unit tests) this copy is the
	whole clipboard, and scripts stand in for the user (guest clipboard set).
*/

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/* The clipboard of the host system */
class SystemClipboard
{
public:
	virtual ~SystemClipboard() = default;
	virtual void read(std::string &utf8, std::vector<uint8_t> &png) = 0;
	/* Replaces everything on the clipboard; either part can be empty */
	virtual void write(const std::string &utf8, const std::vector<uint8_t> &png) = 0;
};

class HostPasteboard
{
public:
	/* Connect to the real clipboard */
	void attach(std::unique_ptr<SystemClipboard> system) { system_ = std::move(system); }

	/* ── Host side ─────────────────────────────────── */

	/* The system clipboard may have changed: read it again */
	void onClipboardUpdate();

	/* Put something on the clipboard, as a copy in a host application does */
	void copyFromHost(std::string_view utf8, std::vector<uint8_t> png);

	/* ── Contents ──────────────────────────────────── */

	bool hasText() const { return !text_.empty(); }
	const std::string &textMacRoman() const { return text_; }
	bool hasImage(int *width, int *height) const;
	const std::vector<uint8_t> &png() const { return png_; }
	std::vector<uint8_t> getImageRGBA(int *width, int *height) const;

	/* Goes up when the host changes the contents, not when the guest does */
	uint32_t seq() const { return seq_; }

	/* The contents were copied in the guest, which therefore has a better version */
	bool isFromGuest() const { return fromGuest_; }

	/* ── Guest copies ──────────────────────────────── */

	/*
		Between beginGuestCopy and commitGuestCopy, text and image are collected and
		then published together.  Outside, each one replaces the whole clipboard at
		once: INITs older than clipboard version 4 don't know begin and commit.
	*/
	void beginGuestCopy();
	void setGuestText(std::string_view macRoman);
	void setGuestImage(std::vector<uint8_t> png);
	void commitGuestCopy();

	/* Forget a copy that was begun and never committed (the guest restarted) */
	void abandonGuestCopy();

private:
	bool replace(std::string text, std::vector<uint8_t> png);
	void publishGuestCopy(std::string_view macRoman, std::vector<uint8_t> png);

	std::unique_ptr<SystemClipboard> system_;

	std::string text_;
	std::vector<uint8_t> png_;
	int imgW_ = 0;
	int imgH_ = 0;
	uint32_t seq_ = 0;
	bool fromGuest_ = false;

	bool collecting_ = false;
	std::string stagedText_;
	std::vector<uint8_t> stagedPng_;
};

HostPasteboard &GetHostPasteboard();
