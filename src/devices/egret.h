/*
	Egret — the small processor of the Macintosh LC for the keyboard, the mouse, the clock and
	the PRAM.  This does what it does, without its program.  See docs/features/LC.md
*/
#pragma once

#include "devices/device.h"
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

class EgretDevice : public Device
{
public:
	uint32_t access(uint32_t data, bool, uint32_t) override { return data; } // behind the VIA
	void reset() override;
	const char *name() const override { return "Egret"; }

	// The Mac moved one of its two lines
	void lineChangeNtfy();
	void doTask();

	// Once per tick: look at the keyboard and the mouse
	void update();
	// Once per second
	void secondNtfy();

private:
	using Packet = std::vector<uint8_t>;

	void receive();
	void send();
	void startSending();
	void endSending();
	void giveWay();
	bool isMacSending() const;
	bool shiftIn(uint8_t value);
	void run(const Packet &command);
	void runADB(const Packet &command);
	void runPseudo(const Packet &command);
	void queue(Packet packet, int memoryAt = -1);
	uint8_t memory(uint16_t at) const;
	void setMemory(uint16_t at, uint8_t value);

	struct Reply
	{
		Packet packet;
		int memoryAt; // goes on with the memory from there, until the Mac stops it.  -1: no
	};

	Packet command_;
	std::deque<Reply> replies_;
	size_t sent_ = 0;
	bool isSending_ = false;
	bool isSessionSeen_ = false; // the Mac answered that it listens
	bool wasFull_ = false;
	bool wasSession_ = false;
	bool isByteDue_ = false;     // the Mac waits for the next byte
	bool isByteWaiting_ = false; // the Mac sent one
	bool isAutoPolling_ = false;
	uint8_t secondMode_ = 0;
	uint8_t pollRate_ = 11;
	uint16_t devices_ = 0;
};
