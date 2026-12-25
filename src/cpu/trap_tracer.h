/*
	trap_tracer.h -- Hierarchical A-line trap tracer

	Tracks trap entry/exit with nesting, decodes parameters
	using external definitions from TrapDefs.
*/
#pragma once

#include "cpu/trap_defs.h"
#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <unordered_map>

class DbgIO;

struct TrapFrame
{
	uint16_t trapWord;
	uint32_t callerPC;			  /* return address from stack */
	uint32_t entryCycle;		  /* g_instructionCount at entry */
	uint32_t sp;				  /* SP at entry (for toolbox param read) */
	uint16_t appId;				  /* CurApRefNum at entry time */
	int depth;					  /* nesting depth when pushed */
	int subtrapSelector = -1;	  /* routine of a dispatch trap */

	/* Saved StructPtr addresses for show-out (indexed by in-param order) */
	static constexpr int kMaxStructAddrs = 4;
	struct StructAddr
	{
		const char *paramName = nullptr;
		uint32_t addr = 0;
	};
	StructAddr structAddrs[kMaxStructAddrs]{};
	int nStructAddrs = 0;

	/* Addresses given for VAR parameters, in order */
	static constexpr int kMaxVars = 8;
	uint32_t varAddrs[kMaxVars]{};
	int nVars = 0;
};

class TrapTracer
{
public:
	explicit TrapTracer(TrapDefs &defs);

	void enter(uint16_t trapWord);
	void checkReturn(uint32_t pc);
	void captureTextParams(uint16_t trapWord);
	/* Selector of a dispatch trap that is being called; -1 for other traps */
	int selectorOf(uint16_t trapWord);
	bool active() const { return depth_ > 0; }

	void enable(bool on);
	bool enabled() const { return enabled_; }
	void setMaxDepth(int depth);
	void setIO(DbgIO *io);

	void addTrap(uint16_t trapWord);
	void removeTrap(uint16_t trapWord);
	void addAllTraps();
	void removeAllTraps();

	void addSubtrap(uint16_t parentTrapWord, uint16_t selector);
	void removeSubtrap(uint16_t parentTrapWord, uint16_t selector);
	bool hasSubtrapFilter() const;

public: /* public for testability */
	std::string formatParam(const ParamDef &p, uint32_t rawValue);
	std::string formatStructPtr(const ParamDef &p, uint32_t rawValue,
								const StructFieldFilter *filter);
	std::string formatStructDump(const ParamDef &p, uint32_t rawValue,
								 const StructFieldFilter *filter, std::string_view pad);
	std::string formatStructDumpFor(std::string_view structName, std::string_view paramName,
									uint32_t addr, const StructFieldFilter *filter,
									std::string_view pad);

private:
	void emitStr(std::string_view s);
	void flushStack(const char *reason);
	void emitEntry(const TrapFrame &frame, const TrapDef &def);
	void emitEntry(const TrapFrame &frame);
	void emitAutoPop(const TrapFrame &frame, const char *name);
	void emitExit(const TrapFrame &frame, const TrapDef &def);
	void emitExit(const TrapFrame &frame);
	uint32_t readParamRaw(const ParamDef &p, uint32_t sp, int &stackOffset);
	std::string formatVar(const ParamDef &p, uint32_t addr);
	uint16_t readAppId() const;
	std::string readAppName() const;

	TrapDefs &defs_;
	std::array<TrapFrame, 64> stack_;
	int depth_ = 0;
	bool enabled_ = false;
	int maxDepth_ = 64;
	uint16_t lastAppId_ = 0;
	bool overflowWarned_ = false;
	std::bitset<65536> allowed_;
	std::unordered_map<uint32_t, bool> subtrapAllowed_;
	DbgIO *io_ = nullptr;
};

extern TrapDefs g_trapDefs;
extern TrapTracer g_tracer;
