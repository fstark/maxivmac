/*
	bp_power.cpp — Power-off breakpoint handling
*/
#include "debugger/bp_power.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"

void CheckPowerOffBreakpoints()
{
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	for (auto &bp : dbg->breakpoints())
	{
		if (bp.kind != Debugger::Breakpoint::Kind::PowerOff || !Debugger::shouldFire(bp)) continue;
		dbg->io().write("Breakpoint %u: power-off detected\n", bp.id);
		dbg->fire(bp.id);
		return;
	}
}
