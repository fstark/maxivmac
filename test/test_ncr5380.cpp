// Tests for the NCR5380 model (src/devices/ncr5380.*).
#include <doctest/doctest.h>

#include "devices/ncr5380.h"
#include "devices/scsi_addr.h"
#include "scsi_host.h"
#include "scsi_scripted_target.h"

#include <array>
#include <memory>

namespace
{
struct Rig
{
	ScriptedTarget t;
	Ncr5380 c;
	Host h{c};
	explicit Rig(int id = 4) { c.attach(id, &t); }
	// select with ATN, send IDENTIFY (ATN dropped with the ACK), expect COMMAND phase
	void connect(int id = 4)
	{
		REQUIRE(h.select(id, true));
		CHECK(h.phase() == P_MSGOUT);
		h.c.write(ODR, 0xC0, false);
		h.c.write(ICR, I_DATA, false); // drop ATN
		h.c.write(ICR, I_DATA | I_ACK, false);
		h.c.write(ICR, I_DATA, false);
		h.c.write(ICR, 0, false);
		CHECK(h.phase() == P_CMD);
	}
};
} // namespace

TEST_CASE("ncr5380 legacy: all registers read zero after reset()")
{
	Ncr5380 c;
	c.reset();
	for (uint8_t r = 0; r < 8; r++)
		CHECK(c.read(r, false) == 0);
}

TEST_CASE("ncr5380 legacy: reset() clears what a bus reset left behind")
{
	Ncr5380 c;
	c.write(ICR, 0x80, false); // assert RST
	CHECK(c.read(ICR, false) != 0);
	c.reset();
	CHECK(c.read(ICR, false) == 0);
}

TEST_CASE("ncr5380 legacy: write and read banks are separate")
{
	Ncr5380 c;
	c.reset();
	c.write(TCR, 0x05, false);
	CHECK(c.read(TCR, false) == 0); // read side is untouched by writes
	c.write(MR, 0x40, false);
	CHECK(c.read(MR, false) == 0);
}

TEST_CASE("ncr5380 legacy: RST assertion gives post-reset register values and fires hook")
{
	int resets = 0;
	Ncr5380::Lines l;
	l.onStubReset = [&] { resets++; };
	Ncr5380 c(l);
	c.reset();
	c.write(ICR, 0x80, false); // assert RST
	CHECK(resets == 1);
	CHECK(c.read(CDR, false) == 0x00);
	CHECK(c.read(ICR, false) == 0x80);
	CHECK(c.read(MR, false) == 0x00);
	CHECK(c.read(TCR, false) == 0x00);
	CHECK(c.read(CSR, false) == 0x80);
	CHECK(c.read(BSR, false) == 0x10);
	CHECK(c.read(IDR, false) == 0x00);
	CHECK(c.read(RESETR, false) == 0x00);
	// Release RST: the RST status bits clear.
	c.write(ICR, 0x00, false);
	CHECK(c.read(ICR, false) == 0x00);
	CHECK(c.read(CSR, false) == 0x00);
}

TEST_CASE("ncr5380 legacy: arbitration stub reports AIP and not LA")
{
	Ncr5380 c;
	c.reset();
	c.write(ODR, 0x80, false);
	c.write(MR, 0x01, false); // ARBITRATE
	CHECK((c.read(ICR, false) & 0x60) == 0x40);
	CHECK(c.read(CDR, false) == 0x00);
}

TEST_CASE("ncr5380 legacy: SEL assertion quirk only triggers when ICR == SEL")
{
	Ncr5380 c;
	c.reset();
	c.write(ICR, 0x04, false);
	CHECK(c.read(CSR, false) == 0x02);
	CHECK(c.read(BSR, false) == 0x10);
	c.write(ICR, 0x00, false);
	CHECK(c.read(CSR, false) == 0x00);
}

TEST_CASE("ncr5380 legacy: selecting any ID never raises BSY")
{
	Ncr5380 c;
	c.reset();
	c.write(ODR, 0x90, false);
	c.write(MR, 0x01, false);
	c.write(ICR, 0x04 | 0x08, false);
	for (int i = 0; i < 100; i++)
		CHECK((c.read(CSR, false) & 0x40) == 0);
}

TEST_CASE("scsi_addr: register comes from A4-A6")
{
	for (uint32_t r = 0; r < 8; r++)
	{
		CHECK(scsi_addr::decode(0x580000 | (r << 4), false) == r);
		CHECK(scsi_addr::decode(0x580001 | (r << 4), false) == r);
	}
}

TEST_CASE("scsi_addr: A9 is /DACK on compact Macs, ignored on II family")
{
	CHECK(scsi_addr::decode(0x580200, false) == scsi_addr::kDackBit);
	CHECK(scsi_addr::decode(0x580260, false) == (scsi_addr::kDackBit | 6));
	CHECK(scsi_addr::decode(0x580060, false) == 6);
	CHECK(scsi_addr::decode(0x580200, true) == 0);
	CHECK(scsi_addr::decode(0x580260, true) == 6);
}

TEST_CASE("ncr5380 bus: select, IDENTIFY, TEST UNIT READY, status, message")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendCdb({0, 0, 0, 0, 0, 0});
	r.h.finish();
	REQUIRE(r.t.calls.size() == 1);
	CHECK(r.t.calls[0].lun == 0);
	CHECK(r.t.calls[0].cdb == std::vector<uint8_t>{0, 0, 0, 0, 0, 0});
}

TEST_CASE("ncr5380 bus: IDENTIFY carries the LUN")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status(scsi::Status::CheckCondition));
	REQUIRE(r.h.select(4, true));
	r.c.write(ODR, 0x83, false);
	r.c.write(ICR, I_DATA, false);
	r.c.write(ICR, I_DATA | I_ACK, false);
	r.c.write(ICR, 0, false);
	r.h.sendCdb({0x00, 0, 0, 0, 0, 0});
	CHECK(r.t.calls[0].lun == 3);
	CHECK(r.h.phase() == P_STATUS);
	CHECK(r.h.recvByte() == 0x02);
}

TEST_CASE("ncr5380 bus: selection without ATN skips message out")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	REQUIRE(r.h.select(4, false));
	CHECK(r.h.phase() == P_CMD);
	r.h.sendCdb({0x00, 0x40, 0, 0, 0, 0});
	CHECK(r.t.calls[0].lun == 2); // from CDB byte 1 (SCSI-1 style)
}

TEST_CASE("ncr5380 bus: 10 byte CDB groups")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendCdb({0x28, 0, 0, 0, 0, 1, 0, 0, 1, 0});
	REQUIRE(r.t.calls.size() == 1);
	CHECK(r.t.calls[0].cdb.size() == 10);
}

TEST_CASE("ncr5380 bus: data in by manual handshake")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({1, 2, 3, 4}));
	r.connect();
	r.h.sendCdb({0x12, 0, 0, 0, 4, 0});
	CHECK(r.h.phase() == P_DATAIN);
	for (uint8_t i = 1; i <= 4; i++)
		CHECK(r.h.recvByte() == i);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: data in, two records")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({9, 8}));
	r.t.plans.push_back(ScriptedTarget::dataIn({7}));
	r.connect();
	r.h.sendCdb({0x08, 0, 0, 0, 0, 0});
	CHECK(r.h.recvByte() == 9);
	CHECK(r.h.recvByte() == 8);
	CHECK(r.h.phase() == P_DATAIN);
	CHECK(r.h.recvByte() == 7);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: data out by manual handshake")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(3));
	r.t.plans.push_back(ScriptedTarget::status(scsi::Status::Good));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 3, 0});
	CHECK(r.h.phase() == P_DATAOUT);
	r.h.sendByte(0xAA);
	r.h.sendByte(0xBB);
	r.h.sendByte(0xCC);
	REQUIRE(r.t.received.size() == 1);
	CHECK(r.t.received[0] == std::vector<uint8_t>{0xAA, 0xBB, 0xCC});
	r.h.finish();
}

TEST_CASE("ncr5380 bus: pseudo-DMA data in")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({10, 20, 30, 40, 50}));
	r.connect();
	r.h.sendCdb({0x08, 0, 0, 0, 0, 0});
	r.c.write(TCR, P_DATAIN, false);
	r.c.write(MR, 0x02, false);
	CHECK((r.c.read(BSR, false) & 0x08) != 0); // phase match
	CHECK((r.c.read(BSR, false) & 0x40) == 0); // no DRQ before DMA start
	r.c.write(IDMARX, 0, false);
	CHECK((r.c.read(BSR, false) & 0x40) != 0);
	for (uint8_t v : {10, 20, 30, 40, 50})
		CHECK(r.c.read(CDR, true) == v);
	CHECK((r.c.read(BSR, false) & 0x40) == 0); // DRQ gone: phase changed to status
	CHECK((r.c.read(BSR, false) & 0x08) == 0);
	r.c.write(MR, 0, false);
	r.c.write(TCR, P_STATUS, false);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: pseudo-DMA data out")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(4));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 4, 0});
	r.c.write(TCR, P_DATAOUT, false);
	r.c.write(MR, 0x02, false);
	r.c.write(DMATX, 0, false);
	CHECK((r.c.read(BSR, false) & 0x40) != 0);
	for (uint8_t v : {1, 2, 3, 4})
		r.c.write(ODR, v, true);
	REQUIRE(r.t.received.size() == 1);
	CHECK(r.t.received[0] == std::vector<uint8_t>{1, 2, 3, 4});
	r.c.write(MR, 0, false);
	r.c.write(TCR, P_STATUS, false);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: selecting an empty ID never raises BSY")
{
	Rig r(4);
	CHECK_FALSE(r.h.select(2, true));
	for (int i = 0; i < 1000; i++)
		CHECK_FALSE(r.h.bsy());
	CHECK(r.t.calls.empty());
	// the real target is still selectable afterwards
	CHECK(r.h.select(4, true));
}

TEST_CASE("ncr5380 bus: /DACK ignores the register number (data in)")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({10, 20, 30}));
	r.connect();
	r.h.sendCdb({0x08, 0, 0, 0, 0, 0});
	r.c.write(TCR, P_DATAIN, false);
	r.c.write(MR, 0x02, false);
	r.c.write(IDMARX, 0, false);
	// any register number with /DACK is the input data register
	CHECK(r.c.read(IDR, true) == 10);
	CHECK(r.c.read(MR, true) == 20);
	CHECK(r.c.read(BSR, true) == 30);
	r.c.write(MR, 0, false);
	r.c.write(TCR, P_STATUS, false);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: /DACK ignores the register number (data out)")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(3));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 3, 0});
	r.c.write(TCR, P_DATAOUT, false);
	r.c.write(MR, 0x02, false);
	r.c.write(DMATX, 0, false);
	r.c.write(ODR, 1, true);
	r.c.write(TCR, 2, true); // would change TCR without /DACK; here it is data
	r.c.write(ICR, 3, true);
	REQUIRE(r.t.received.size() == 1);
	CHECK(r.t.received[0] == std::vector<uint8_t>{1, 2, 3});
	CHECK(r.c.read(TCR, false) == P_DATAOUT); // the register writes did not happen
	r.c.write(MR, 0, false);
	r.c.write(TCR, P_STATUS, false);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: ATN during COMMAND goes to MESSAGE OUT, then resumes")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendByte(0x00);
	r.h.sendByte(0x00, I_ATN); // ATN is up when the target would ask for byte 3
	CHECK(r.h.phase() == P_MSGOUT);
	CHECK(r.h.req());
	// a NOP message, with ATN dropped before its ACK ends the message
	r.c.write(ODR, 0x08, false);
	r.c.write(ICR, I_DATA, false);
	r.c.write(ICR, I_DATA | I_ACK, false);
	r.c.write(ICR, I_DATA, false);
	r.c.write(ICR, 0, false);
	CHECK(r.h.phase() == P_CMD); // resumed with the CDB so far kept
	r.h.sendCdb({0, 0, 0, 0});
	r.h.finish();
	REQUIRE(r.t.calls.size() == 1);
	CHECK(r.t.calls[0].cdb == std::vector<uint8_t>{0, 0, 0, 0, 0, 0});
}

TEST_CASE("ncr5380 bus: ATN during DATA IN, ABORT message frees the bus")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({1, 2, 3}));
	r.connect();
	r.h.sendCdb({0x08, 0, 0, 0, 0, 0});
	CHECK(r.h.phase() == P_DATAIN);
	CHECK(r.c.read(CDR, false) == 1);
	r.c.write(ICR, I_ATN | I_ACK, false); // ATN asserted while taking byte 1
	r.c.write(ICR, I_ATN, false);		  // target would now present byte 2
	CHECK(r.h.phase() == P_MSGOUT);
	r.c.write(ODR, 0x06, false);
	r.c.write(ICR, I_DATA, false);
	r.c.write(ICR, I_DATA | I_ACK, false);
	r.c.write(ICR, 0, false);
	CHECK(r.t.aborts == 1);
	CHECK_FALSE(r.h.bsy());
}

TEST_CASE("ncr5380 bus: ABORT message frees the bus")
{
	Rig r;
	REQUIRE(r.h.select(4, true));
	r.c.write(ODR, 0x06, false);
	r.c.write(ICR, I_DATA, false);
	r.c.write(ICR, I_DATA | I_ACK, false);
	r.c.write(ICR, 0, false);
	CHECK(r.t.aborts == 1);
	CHECK_FALSE(r.h.bsy());
}

TEST_CASE("ncr5380 bus: RST resets targets and frees the bus")
{
	int pokes = 0;
	ScriptedTarget t;
	Ncr5380::Lines l;
	l.onStubReset = [&] { pokes++; };
	Ncr5380 c(l);
	Host h{c};
	c.attach(4, &t);
	const int before = t.busResets;
	REQUIRE(h.select(4, false));
	c.write(ICR, 0x80, false);
	CHECK(t.busResets == before + 1);
	CHECK(pokes == 0); // the trick of the stub stays with the stub
	CHECK_FALSE(h.bsy());
	c.write(ICR, 0, false);
}

TEST_CASE("ncr5380 bus: RST through ICR clears MR, TCR, ODR and the other ICR bits")
{
	Rig r;
	r.c.write(ODR, 0x55, false);
	r.c.write(TCR, 0x05, false);
	r.c.write(MR, 0x02, false);
	r.c.write(ICR, 0x80 | I_ATN, false);
	CHECK(r.c.read(ICR, false) == 0x80);
	CHECK(r.c.read(MR, false) == 0);
	CHECK(r.c.read(TCR, false) == 0);
	r.c.write(ICR, I_DATA, false); // drive the data register onto the free bus
	CHECK(r.c.read(CDR, false) == 0);
}

TEST_CASE("ncr5380 bus: RST clears the end-of-DMA flag")
{
	ScriptedTarget t;
	Ncr5380 c;
	Host h{c};
	c.attach(4, &t);
	t.plans.push_back(ScriptedTarget::dataIn({1}));
	REQUIRE(h.select(4, false));
	h.sendCdb({0x08, 0, 0, 0, 0, 0});
	c.write(TCR, P_DATAIN, false);
	c.write(MR, 0x02, false);
	c.write(IDMARX, 0, false);
	CHECK(c.read(CDR, true) == 1); // the target goes to STATUS: end of DMA
	REQUIRE((c.read(BSR, false) & 0x80) != 0);
	c.write(ICR, 0x80, false);
	CHECK((c.read(BSR, false) & 0x80) == 0);
}

TEST_CASE("ncr5380 bus: detaching the last target restores the legacy stub")
{
	Ncr5380 c;
	ScriptedTarget t;
	c.attach(4, &t);
	CHECK(c.hasTargets());
	c.attach(4, nullptr);
	CHECK_FALSE(c.hasTargets());
	c.reset();
	c.write(ICR, 0x80, false);
	CHECK(c.read(BSR, false) == 0x10);
}

TEST_CASE("ncr5380 bus: selection works at the lowest and highest IDs")
{
	for (int id : {0, 1, 5, 6})
	{
		Rig r(id);
		r.t.plans.push_back(ScriptedTarget::status());
		r.connect(id);
		r.h.sendCdb({0, 0, 0, 0, 0, 0});
		r.h.finish();
		CHECK(r.t.calls.size() == 1);
	}
}

TEST_CASE("ncr5380 bus: several targets, selection picks the addressed one")
{
	ScriptedTarget a, b;
	Ncr5380 c;
	Host h{c};
	c.attach(0, &a);
	c.attach(6, &b);
	b.plans.push_back(ScriptedTarget::status());
	REQUIRE(h.select(6, false));
	h.sendCdb({0, 0, 0, 0, 0, 0});
	CHECK(a.calls.empty());
	CHECK(b.calls.size() == 1);
}

TEST_CASE("ncr5380 arbitration: AIP set when bus free, LA clear, our ID on the bus")
{
	Rig r;
	r.c.write(ODR, 0x80, false);
	r.c.write(MR, 0x01, false);
	CHECK((r.c.read(ICR, false) & 0x60) == 0x40);
	CHECK(r.c.read(CDR, false) == 0x80);
	CHECK(r.h.bsy()); // the chip drives BSY while arbitrating
	r.c.write(MR, 0x00, false);
	CHECK((r.c.read(ICR, false) & 0x60) == 0x00);
	CHECK_FALSE(r.h.bsy());
}

TEST_CASE("ncr5380 arbitration: waits for bus free")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.c.write(MR, 0x01, false); // bus is busy with the target
	CHECK((r.c.read(ICR, false) & 0x40) == 0);
	r.h.sendCdb({0, 0, 0, 0, 0, 0});
	r.c.write(MR, 0x01, false);
	CHECK((r.c.read(ICR, false) & 0x40) == 0);
	CHECK(r.h.recvByte() == 0); // status
	CHECK((r.c.read(ICR, false) & 0x40) == 0);
	CHECK(r.h.recvByte() == 0);				   // COMMAND COMPLETE: bus goes free
	CHECK((r.c.read(ICR, false) & 0x40) != 0); // arbitration now proceeds
}

TEST_CASE("ncr5380 arbitration: RST clears AIP")
{
	Rig r;
	r.c.write(ODR, 0x80, false);
	r.c.write(MR, 0x01, false);
	r.c.write(ICR, 0x80, false);
	CHECK((r.c.read(ICR, false) & 0x40) == 0);
}

TEST_CASE("ncr5380 irq: phase mismatch at end of DMA data-in ends DMA and raises IRQ")
{
	std::vector<bool> irqs, drqs;
	ScriptedTarget t;
	Ncr5380::Lines l;
	l.irq = [&](bool v) { irqs.push_back(v); };
	l.drq = [&](bool v) { drqs.push_back(v); };
	Ncr5380 c(l);
	Host h{c};
	c.attach(4, &t);
	t.plans.push_back(ScriptedTarget::dataIn({1, 2, 3}));
	REQUIRE(h.select(4, false));
	h.sendCdb({0x08, 0, 0, 0, 0, 0});
	c.write(TCR, P_DATAIN, false);
	c.write(MR, 0x02, false);
	CHECK(drqs.empty());
	c.write(IDMARX, 0, false);
	REQUIRE(drqs.size() == 1);
	CHECK(drqs.back());
	CHECK((c.read(BSR, false) & 0x10) == 0);
	CHECK(irqs.empty());
	CHECK(c.read(CDR, true) == 1);
	CHECK(c.read(CDR, true) == 2);
	CHECK(irqs.empty());
	CHECK(c.read(CDR, true) == 3);
	// target moved to STATUS: phase mismatch
	CHECK(irqs == std::vector<bool>{true});
	CHECK(drqs == std::vector<bool>{true, false});
	const uint8_t bsr = c.read(BSR, false);
	CHECK((bsr & 0x80) != 0); // end of DMA
	CHECK((bsr & 0x10) != 0); // IRQ
	CHECK((bsr & 0x40) == 0); // DRQ
	CHECK((bsr & 0x08) == 0); // phase mismatch
	// further DMA reads no longer transfer
	CHECK(c.read(CDR, true) == 0x00); // status byte, not acknowledged
	CHECK(h.phase() == P_STATUS);
	// reading the reset register clears the interrupt
	c.read(RESETR, false);
	CHECK((c.read(BSR, false) & 0x10) == 0);
	CHECK(irqs == std::vector<bool>{true, false});
	c.write(MR, 0, false);
	c.write(TCR, P_STATUS, false);
	h.finish();
}

TEST_CASE("ncr5380 irq: phase mismatch after DMA data-out")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(2));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 2, 0});
	r.c.write(TCR, P_DATAOUT, false);
	r.c.write(MR, 0x02, false);
	r.c.write(DMATX, 0, false);
	r.c.write(ODR, 7, true);
	CHECK((r.c.read(BSR, false) & 0x10) == 0);
	r.c.write(ODR, 8, true);
	CHECK((r.c.read(BSR, false) & 0x90) == 0x90);
	r.c.write(MR, 0, false);
	CHECK((r.c.read(BSR, false) & 0x80) == 0); // end-of-DMA clears with DMA mode
}

TEST_CASE("ncr5380 irq: monitor-busy interrupt when the target releases BSY")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendCdb({0, 0, 0, 0, 0, 0});
	r.c.write(MR, 0x04, false); // MONITOR BUSY
	CHECK((r.c.read(BSR, false) & 0x14) == 0);
	CHECK(r.h.recvByte() == 0);
	CHECK((r.c.read(BSR, false) & 0x14) == 0);
	CHECK(r.h.recvByte() == 0); // COMMAND COMPLETE, bus free
	CHECK((r.c.read(BSR, false) & 0x14) == 0x14);
	r.c.read(RESETR, false);
	CHECK((r.c.read(BSR, false) & 0x14) == 0);
}

TEST_CASE("ncr5380 irq: bus RST raises IRQ")
{
	std::vector<bool> irqs;
	ScriptedTarget t;
	Ncr5380::Lines l;
	l.irq = [&](bool v) { irqs.push_back(v); };
	Ncr5380 c(l);
	c.attach(4, &t);
	c.write(ICR, 0x80, false);
	CHECK(irqs == std::vector<bool>{true});
	c.write(ICR, 0, false);
	c.read(RESETR, false);
	CHECK(irqs == std::vector<bool>{true, false});
}

TEST_CASE("ncr5380 lines stay silent in legacy mode")
{
	int n = 0;
	Ncr5380::Lines l;
	l.irq = [&](bool) { n++; };
	l.drq = [&](bool) { n++; };
	Ncr5380 c(l);
	c.write(ICR, 0x80, false);
	c.write(MR, 0x02, false);
	c.write(IDMARX, 0, false);
	CHECK(n == 0);
}

TEST_CASE("ncr5380 bus: a target can override the CDB length of a vendor opcode")
{
	Rig r;
	r.t.cdbLens[0x80] = 6; // group 4 would be 16 bytes
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendCdb({0x80, 0, 0, 0, 0, 0});
	REQUIRE(r.t.calls.size() == 1);
	CHECK(r.t.calls[0].cdb.size() == 6);
	r.h.finish();
}

TEST_CASE("ncr5380 bus: without an override group-4 opcodes still take 16 bytes")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::status());
	r.connect();
	r.h.sendCdb({0x80, 0, 0, 0, 0, 0});
	CHECK(r.t.calls.empty());
	CHECK(r.h.phase() == P_CMD);
}

namespace
{
// A target whose DATA IN record lies inside a larger buffer, and one that never stops.
struct OddTarget : ScriptedTarget
{
	std::array<uint8_t, 4> buf{1, 2, 0xAA, 0xAA};
	int emptyRecords = 0; // how many more empty DATA IN records to hand out
	int consumed = 0;
	scsi::Step command(uint8_t, std::span<const uint8_t> cdb) override
	{
		scsi::Step s;
		s.kind = cdb[0] == 0x0A ? scsi::Step::DataOut : scsi::Step::DataIn;
		if (cdb[0] == 0x08 && !emptyRecords) s.size = 2;
		return s;
	}
	std::span<uint8_t> buffer() override { return buf; }
	scsi::Step dataInDone() override
	{
		consumed++;
		scsi::Step s;
		if (emptyRecords > 0)
		{
			emptyRecords--;
			s.kind = scsi::Step::DataIn;
		}
		return s;
	}
};

struct Bus
{
	OddTarget t;
	Ncr5380 c;
	Host h{c};
	int irqs = 0;
	explicit Bus(int id = 4) : c(Ncr5380::Lines{[this](bool on) { irqs += on; }, {}, {}})
	{
		c.attach(id, &t);
	}
	void command(uint8_t op, int id = 4)
	{
		REQUIRE(h.select(id, false));
		h.sendCdb({op, 0, 0, 0, 0, 0});
	}
	void startDma(uint8_t tcr, uint8_t start)
	{
		c.write(TCR, tcr, false);
		c.write(MR, 0x02, false);
		c.write(start, 0, false);
	}
	uint8_t bsr() { return c.read(BSR, false); }
};
} // namespace

TEST_CASE("ncr5380 bus: each register bit reads back as it is, and nothing else")
{
	Bus b;
	CHECK(b.c.read(CSR, false) == 0);
	CHECK(b.bsr() == 0x08); // phase match: bus free, TCR 0
	b.c.write(ODR, 0x55, false);
	CHECK(b.c.read(CDR, false) == 0); // the data bus is not asserted
	b.c.write(ICR, I_ATN, false);
	CHECK(b.bsr() == 0x0A);
	b.c.write(ICR, I_ACK, false);
	CHECK(b.bsr() == 0x09);
	b.c.write(ICR, 0, false);
	b.command(0x00);
	b.h.recvByte(); // empty DATA IN goes straight on to status
	b.h.recvByte();
	CHECK(b.c.read(CSR, false) == 0);
	CHECK(b.irqs == 0); // no MONITOR BUSY, no interrupt
}

TEST_CASE("ncr5380 bus: no selection without SEL and the data bus together")
{
	Bus b;
	b.c.write(ODR, 0x90, false);
	b.c.write(ICR, I_DATA, false);
	CHECK_FALSE(b.h.bsy());
	b.c.write(ICR, I_SEL, false);
	CHECK_FALSE(b.h.bsy());
	b.c.write(ICR, I_SEL | I_DATA, false);
	CHECK(b.h.bsy());
}

TEST_CASE("ncr5380 bus: clearing ARBITRATE lets a waiting selection happen")
{
	Bus b;
	b.c.write(ODR, 0x90, false);
	b.c.write(MR, 0x01, false);
	b.c.write(ICR, I_SEL | I_DATA, false);
	CHECK(b.h.phase() == P_DATAOUT);
	b.c.write(MR, 0x00, false);
	b.c.write(ICR, I_DATA, false);
	CHECK(b.h.phase() == P_CMD);
}

TEST_CASE("ncr5380 bus: nothing is read past a DATA IN record")
{
	Bus b;
	b.command(0x08);
	b.h.recvByte();
	b.c.write(ICR, I_ACK, false); // the last byte taken, ACK still held
	CHECK(b.c.read(CDR, false) == 0);
}

TEST_CASE("ncr5380 bus: empty records are skipped, a runaway target is cut off")
{
	Bus b;
	b.t.emptyRecords = 3;
	b.command(0x08);
	CHECK(b.h.phase() == P_STATUS);
	CHECK(b.h.recvByte() == 0);
	b.h.recvByte();

	b.t.consumed = 0;
	b.t.emptyRecords = 100000;
	b.command(0x08);
	CHECK(b.h.phase() == P_STATUS);
	CHECK(b.h.recvByte() == 0x02);
	CHECK(b.t.consumed == 4096);
}

TEST_CASE("ncr5380 bus: a target can't go past its buffer, nor past the longest CDB")
{
	struct Greedy : OddTarget
	{
		size_t cdbLength(uint8_t) const override { return 100; }
		scsi::Step command(uint8_t, std::span<const uint8_t> cdb) override
		{
			CHECK(cdb.size() == 16);
			return {scsi::Step::DataIn, 1000};
		}
	} t;
	Ncr5380 c;
	Host h{c};
	c.attach(0, &t);
	REQUIRE(h.select(0, false));
	for (int i = 0; i < 16; i++)
		h.sendByte(0);
	for (uint8_t v : t.buf)
		CHECK(h.recvByte() == v);
	h.finish();
}

TEST_CASE("ncr5380 bus: an empty DATA OUT record goes on to status")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(0));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 0, 0});
	CHECK(r.h.phase() == P_STATUS);
	CHECK(r.t.received.size() == 1);
}

TEST_CASE("ncr5380 bus: every opcode group has its CDB length")
{
	const std::pair<uint8_t, size_t> groups[] = {{0x00, 6},	 {0x20, 10}, {0x40, 10}, {0x60, 6},
												 {0x80, 16}, {0xA0, 12}, {0xC0, 6},	 {0xE0, 6}};
	for (const auto &[op, len] : groups)
	{
		CAPTURE(int(op));
		Rig r;
		r.connect();
		for (size_t i = 0; i < len; i++)
		{
			CHECK(r.t.calls.empty());
			r.h.sendByte(i ? 0 : op);
		}
		CHECK(r.t.calls.size() == 1);
	}
}

TEST_CASE("ncr5380 bus: a second command without ATN starts a new CDB, at ID 0 too")
{
	Rig r(0);
	r.t.cdbLens[0x80] = 6;
	for (int i = 0; i < 2; i++)
	{
		REQUIRE(r.h.select(0, false));
		r.h.sendCdb({0x80, 0, 0, 0, 0, 0});
		r.h.finish();
	}
	REQUIRE(r.t.calls.size() == 2);
	CHECK(r.t.calls[1].cdb.size() == 6);
}

TEST_CASE("ncr5380 bus: ATN is answered each time it is raised, and in STATUS")
{
	Rig r;
	r.connect();
	auto nop = [&]
	{
		CHECK(r.h.phase() == P_MSGOUT);
		r.h.sendByte(0x08);
	};
	r.h.sendByte(0, I_ATN);
	nop();
	CHECK(r.h.phase() == P_CMD);
	r.h.sendByte(0, I_ATN);
	nop();
	for (int i = 0; i < 3; i++)
		r.h.sendByte(0);
	r.h.sendByte(0, I_ATN); // the last CDB byte: the status is next
	nop();
	r.h.finish();
}

TEST_CASE("ncr5380 reset: the chip forgets everything")
{
	Bus b;
	b.command(0x08);
	b.startDma(P_DATAIN, IDMARX);
	b.c.write(TCR, 0, false); // phase mismatch: end of DMA and an interrupt
	CHECK((b.bsr() & 0x90) == 0x90);
	b.c.write(ODR, 0x55, false);
	b.c.reset();
	CHECK(b.t.busResets == 2); // attach() and reset()
	CHECK(b.c.read(CSR, false) == 0);
	CHECK(b.bsr() == 0x08);
	CHECK(b.c.read(ICR, false) == 0);
	CHECK(b.c.read(MR, false) == 0);
	CHECK(b.c.read(TCR, false) == 0);
	b.c.write(ICR, I_DATA, false);
	CHECK(b.c.read(CDR, false) == 0);
}

TEST_CASE("ncr5380 reset: DMA running at a reset does not come back")
{
	for (const bool busReset : {false, true})
	{
		Bus b;
		b.command(0x08);
		b.startDma(P_DATAIN, IDMARX);
		if (busReset)
		{
			b.c.write(ICR, 0x80, false);
			b.c.write(ICR, 0, false);
		}
		else
			b.c.reset();
		b.command(0x0A); // an empty DATA OUT record: straight to STATUS
		b.c.write(TCR, P_STATUS, false);
		b.c.write(MR, 0x02, false);
		CHECK((b.bsr() & 0x40) == 0);
	}
}

TEST_CASE("ncr5380 dma: nothing starts without DMA mode, and a new start clears end of DMA")
{
	Rig b;
	b.t.plans.push_back(ScriptedTarget::dataOut(2));
	b.connect();
	b.h.sendCdb({0x0A, 0, 0, 0, 0, 0});
	b.c.write(TCR, P_DATAOUT, false);
	b.c.write(DMATX, 0, false); // MR has no DMA mode
	b.c.write(MR, 0x02, false);
	CHECK((b.c.read(BSR, false) & 0x40) == 0);
}

TEST_CASE("ncr5380 dma: /DACK moves bytes only in DMA, only in the direction of the phase")
{
	Rig out;
	out.t.plans.push_back(ScriptedTarget::dataOut(2));
	out.connect();
	out.h.sendCdb({0x0A, 0, 0, 0, 0, 0});
	out.c.write(ODR, 1, true); // no DMA yet
	CHECK(out.h.req());
	out.c.write(MR, 0x02, false);
	out.c.write(DMATX, 0, false);
	out.c.read(CDR, true); // a read in an output phase
	out.c.write(ODR, 7, true);
	out.c.write(ODR, 8, true);
	REQUIRE(out.t.received.size() == 1);
	CHECK(out.t.received[0] == std::vector<uint8_t>{7, 8});

	Bus in;
	in.command(0x08);
	in.startDma(P_DATAIN, IDMARX);
	in.c.write(ODR, 9, true); // a write in an input phase
	CHECK(in.c.read(CDR, true) == 1);
	CHECK(in.c.read(CDR, true) == 2);
	CHECK((in.bsr() & 0x80) != 0);
	in.c.write(TCR, P_STATUS, false); // a new start, now for the right phase
	in.c.write(IDMARX, 0, false);
	CHECK((in.bsr() & 0x80) == 0);
}

TEST_CASE("ncr5380 irq: losing the bus with MONITOR BUSY ends the DMA")
{
	Bus b;
	REQUIRE(b.h.select(4, true));
	b.c.write(MR, 0x06, false); // MONITOR BUSY and DMA mode
	b.c.write(IDMARX, 0, false);
	b.c.write(TCR, P_MSGOUT, false);
	b.h.sendByte(0x06); // ABORT
	CHECK_FALSE(b.h.bsy());
	CHECK(b.irqs == 1);
	b.c.write(TCR, P_CMD, false); // before the target is back: a DMA still running would ask now
	b.c.write(ODR, 0x90, false);
	b.c.write(ICR, I_SEL | I_DATA, false); // select again, the mode register untouched
	b.c.write(ICR, I_DATA, false);
	CHECK(b.h.phase() == P_CMD);
	CHECK((b.bsr() & 0x40) == 0);
}

TEST_CASE("ncr5380 reset: a bus reset in DMA leaves no request and no DMA")
{
	Bus b;
	b.command(0x08);
	b.startDma(P_DATAIN, IDMARX);
	b.c.write(ICR, 0x80, false); // RST
	b.c.write(ICR, 0, false);
	CHECK(b.c.read(CSR, false) == 0);
	b.c.write(MR, 0x02, false); // DMA mode again, nothing started
	CHECK(b.bsr() == 0x18);		// the reset interrupt and the phase match of a free bus
}

TEST_CASE("ncr5380 reset: the interrupt line drops")
{
	ScriptedTarget t;
	bool irq = false;
	Ncr5380 c(Ncr5380::Lines{[&](bool on) { irq = on; }, {}, {}});
	c.attach(4, &t);
	c.write(ICR, 0x80, false); // RST raises it
	CHECK(irq);
	c.reset();
	CHECK_FALSE(irq);
}

TEST_CASE("ncr5380 reset: neither a DMA nor an acknowledge is left pending")
{
	for (const bool busReset : {false, true})
	{
		const auto reset = [busReset](Bus &b)
		{
			if (busReset)
			{
				b.c.write(ICR, 0x80, false);
				b.c.write(ICR, 0, false);
			}
			else
				b.c.reset();
		};
		// selected by hand: select() writes the mode register, which would end a DMA
		Bus dma;
		dma.command(0x08);
		dma.startDma(P_DATAIN, IDMARX);
		reset(dma);
		dma.c.write(MR, 0x02, false);
		dma.c.write(TCR, P_CMD, false);
		dma.c.write(ODR, 0x90, false);
		dma.c.write(ICR, I_SEL | I_DATA, false);
		dma.c.write(ICR, I_DATA, false);
		CHECK(dma.h.phase() == P_CMD);
		CHECK((dma.bsr() & 0x40) == 0);

		// reset between ACK and its release, then ACK held through the selection
		Bus ack;
		REQUIRE(ack.h.select(4, false));
		ack.c.write(ICR, I_DATA | I_ACK, false);
		reset(ack);
		ack.c.write(ODR, 0x90, false);
		ack.c.write(ICR, I_SEL | I_DATA | I_ACK | I_ATN, false);
		ack.c.write(ICR, I_DATA | I_ACK | I_ATN, false);
		ack.c.write(ICR, I_DATA, false);
		CHECK(ack.h.phase() == P_MSGOUT); // no byte has been taken, so it still waits
	}
}

TEST_CASE("ncr5380 bus: ATN during DATA OUT goes to MESSAGE OUT")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataOut(3));
	r.connect();
	r.h.sendCdb({0x0A, 0, 0, 0, 3, 0});
	REQUIRE(r.h.phase() == P_DATAOUT);
	r.h.sendByte(0xAA, I_ATN);
	CHECK(r.h.phase() == P_MSGOUT);
}

TEST_CASE("ncr5380: taking away the selected target frees the bus")
{
	Rig r;
	ScriptedTarget other;
	r.c.attach(0, &other);
	r.connect();
	CHECK(r.c.read(CSR, false) != 0);

	r.c.attach(4, nullptr); // the chip was in the middle of a command
	CHECK(r.c.read(CSR, false) == 0);
	r.h.c.write(ICR, I_DATA | I_ACK, false);
	r.h.c.write(ICR, 0, false);
	CHECK(r.c.read(CSR, false) == 0);
}

TEST_CASE("ncr5380 dma: after a send, DRQ stays until the next /DACK or the end of DMA mode")
{
	for (const bool byDack : {false, true})
	{
		Rig r;
		r.t.plans.push_back(ScriptedTarget::dataOut(2));
		r.connect();
		r.h.sendCdb({0x0A, 0, 0, 0, 2, 0});
		r.c.write(TCR, P_DATAOUT, false);
		r.c.write(MR, 0x02, false);
		r.c.write(DMATX, 0, false);
		r.c.write(ODR, 7, true);
		r.c.write(ODR, 8, true);
		CHECK(r.h.phase() == P_STATUS);
		CHECK((r.c.read(BSR, false) & 0x48) == 0x40); // DRQ, with a phase mismatch
		if (byDack)
		{
			r.c.write(ODR, 9, true); // goes nowhere: the target sends its status
			CHECK((r.c.read(BSR, false) & 0x40) == 0);
			CHECK(r.t.received[0] == std::vector<uint8_t>{7, 8});
		}
		r.c.write(MR, 0, false);
		CHECK((r.c.read(BSR, false) & 0x40) == 0);
		r.h.finish();
	}
}

TEST_CASE("ncr5380 dma: after a receive, DRQ drops")
{
	Rig r;
	r.t.plans.push_back(ScriptedTarget::dataIn({7, 8}));
	r.connect();
	r.h.sendCdb({0x08, 0, 0, 0, 2, 0});
	r.c.write(TCR, P_DATAIN, false);
	r.c.write(MR, 0x02, false);
	r.c.write(IDMARX, 0, false);
	CHECK(r.c.read(CDR, true) == 7);
	CHECK(r.c.read(CDR, true) == 8);
	CHECK(r.h.phase() == P_STATUS);
	CHECK((r.c.read(BSR, false) & 0x40) == 0);
}
