// The word and long accesses of a Mac II (src/devices/scsi.*)
#include <doctest/doctest.h>

#include "devices/scsi.h"
#include "devices/scsi_addr.h"
#include "scsi_host.h"
#include "scsi_scripted_target.h"

#include <memory>
#include <vector>

namespace
{
constexpr uint32_t kFastByte = scsi_addr::kDackBit;
constexpr uint32_t kFastWord = scsi_addr::kDackBit | scsi_addr::kWordBit;

struct MacII
{
	SCSIDevice scsi;
	ScriptedTarget *target; // owned by scsi

	MacII()
	{
		auto t = std::make_unique<ScriptedTarget>();
		target = t.get();
		scsi.attachTarget(0, std::move(t));
	}
	uint8_t read(uint8_t reg) { return static_cast<uint8_t>(scsi.access(0, false, reg)); }
	void write(uint8_t reg, uint8_t v) { scsi.access(v, true, reg); }
	// As the CPU does it
	uint32_t readLong()
	{
		const uint32_t high = scsi.access(0, false, kFastWord);
		return high << 16 | scsi.access(0, false, kFastWord);
	}
	void writeLong(uint32_t v)
	{
		scsi.access(v >> 16, true, kFastWord);
		scsi.access(v & 0xFFFF, true, kFastWord);
	}
	// Select, send a command, then start the fast transfer
	void start(ScriptedTarget::Plan plan, uint8_t phase)
	{
		target->plans.push_back(std::move(plan));
		write(ODR, 0x01);
		write(ICR, I_DATA | I_SEL);
		write(ICR, 0);
		for (int i = 0; i < 6; i++)
		{
			write(ODR, 0);
			write(ICR, I_DATA | I_ACK);
			write(ICR, I_DATA);
		}
		write(ICR, 0);
		write(TCR, phase);
		write(MR, 0x02);
		write(phase == P_DATAIN ? IDMARX : DMATX, 0);
		CHECK((read(BSR) & 0x48) == 0x48); // DRQ, and the right phase
	}
	uint8_t phase() { return (read(CSR) >> 2) & 7; }
	// The status and the message still come, once each
	void finish()
	{
		CHECK(phase() == P_STATUS);
		write(MR, 0);
		for (const uint8_t expected : {P_STATUS, P_MSGIN})
		{
			CHECK(phase() == expected);
			CHECK((read(CSR) & C_REQ) != 0);
			CHECK(read(CDR) == 0);
			write(ICR, I_ACK);
			write(ICR, 0);
		}
		CHECK((read(CSR) & C_BSY) == 0);
	}
};
} // namespace

TEST_CASE("SCSI on a Mac II: longs, then bytes, high byte first")
{
	MacII mac;
	mac.start(ScriptedTarget::dataIn({1, 2, 3, 4, 5, 6, 7}), P_DATAIN);
	CHECK(mac.readLong() == 0x01020304);
	CHECK(mac.scsi.access(0, false, kFastWord) == 0x0506);
	CHECK(mac.phase() == P_DATAIN);
	CHECK(mac.scsi.access(0, false, kFastByte) == 7);
	mac.finish();

	mac.start(ScriptedTarget::dataOut(7), P_DATAOUT);
	mac.writeLong(0x01020304);
	mac.scsi.access(0x0506, true, kFastWord);
	CHECK(mac.phase() == P_DATAOUT);
	mac.scsi.access(7, true, kFastByte);
	mac.finish();
	REQUIRE(mac.target->received.size() == 1);
	CHECK(mac.target->received[0] == std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7});
}

TEST_CASE("SCSI on a Mac II: a transfer that ends in the middle of a long")
{
	for (uint32_t extra = 1; extra <= 3; extra++)
	{
		CAPTURE(extra);
		const uint32_t mask = 0xFFFFFFFF << (8 * (4 - extra));
		MacII mac;
		std::vector<uint8_t> bytes{1, 2, 3, 4, 5, 6, 7};
		bytes.resize(4 + extra);

		mac.start(ScriptedTarget::dataIn(bytes), P_DATAIN);
		CHECK(mac.readLong() == 0x01020304);
		CHECK(mac.readLong() == (0x05060708 & mask)); // 0 for the bytes that don't exist
		CHECK((mac.read(BSR) & 0x48) == 0);
		mac.finish();

		mac.start(ScriptedTarget::dataOut(bytes.size()), P_DATAOUT);
		mac.writeLong(0x01020304);
		mac.writeLong(0x05060708); // the bytes after the end go nowhere
		mac.finish();
		REQUIRE(mac.target->received.size() == 1);
		CHECK(mac.target->received[0] == bytes);
	}
}
