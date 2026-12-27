// ScriptedTarget: a ScsiTarget for unit tests.  Records every CDB it is
// given and plays canned steps.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <vector>

#include "devices/scsi_target.h"

class ScriptedTarget : public scsi::ScsiTarget
{
public:
	struct Plan
	{
		scsi::Step::Kind kind = scsi::Step::StatusPhase;
		std::vector<uint8_t> inData; // DataIn payload
		size_t outLen = 0;			 // DataOut record length
		scsi::Status status = scsi::Status::Good;
	};
	struct Call
	{
		uint8_t lun;
		std::vector<uint8_t> cdb;
	};

	static Plan dataIn(std::vector<uint8_t> d)
	{
		return Plan{scsi::Step::DataIn, std::move(d), 0, {}};
	}
	static Plan dataOut(size_t n) { return Plan{scsi::Step::DataOut, {}, n, {}}; }
	static Plan status(scsi::Status s = scsi::Status::Good)
	{
		return Plan{scsi::Step::StatusPhase, {}, 0, s};
	}

	// Plans consumed in order by command(), dataOutDone() and dataInDone().
	std::deque<Plan> plans;
	std::vector<Call> calls;
	std::vector<std::vector<uint8_t>> received; // completed DataOut records
	int busResets = 0, aborts = 0;
	std::map<uint8_t, size_t> cdbLens; // opcode -> CDB length override

	size_t cdbLength(uint8_t op) const override
	{
		auto it = cdbLens.find(op);
		return it == cdbLens.end() ? 0 : it->second;
	}

	scsi::Step command(uint8_t lun, std::span<const uint8_t> cdb) override
	{
		calls.push_back({lun, std::vector<uint8_t>(cdb.begin(), cdb.end())});
		return next();
	}
	scsi::Step dataOutDone() override
	{
		received.push_back(buf_);
		return next();
	}
	scsi::Step dataInDone() override { return next(); }
	std::span<uint8_t> buffer() override { return buf_; }
	void busReset() override { busResets++; }
	void abort() override { aborts++; }

private:
	scsi::Step next()
	{
		if (plans.empty()) return {};
		Plan plan = plans.front();
		plans.pop_front();
		if (plan.kind == scsi::Step::DataIn) buf_ = plan.inData;
		if (plan.kind == scsi::Step::DataOut) buf_.assign(plan.outLen, 0);
		const auto size = plan.kind == scsi::Step::StatusPhase ? 0 : buf_.size();
		return {plan.kind, static_cast<uint32_t>(size), plan.status};
	}
	std::vector<uint8_t> buf_;
};
