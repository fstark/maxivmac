/*
	bp_text.cpp — Text breakpoint matching implementation

	Fires when trap parameters contain target text.
*/
#include "debugger/bp_text.h"
#include "debugger/debugger.h"
#include "debugger/dbg_io.h"

static bool s_showText = false;

void ScriptShowTextSet(bool on)
{
	s_showText = on;
}
bool ScriptShowTextGet()
{
	return s_showText;
}

void ScriptCaptureText(std::string_view utf8Text, std::string_view trapName)
{
	auto *dbg = Debugger::instance();
	if (!dbg) return;

	// Show captured text if enabled
	if (s_showText)
		dbg->io().write("[text] %.*s: \"%.*s\"\n", static_cast<int>(trapName.size()),
						trapName.data(), static_cast<int>(utf8Text.size()), utf8Text.data());

	for (auto &bp : dbg->breakpoints())
	{
		if (bp.kind != Debugger::Breakpoint::Kind::Text) continue;
		if (utf8Text.find(bp.textPattern) == std::string_view::npos) continue;
		if (!Debugger::shouldFire(bp)) continue;

		dbg->io().write("Breakpoint %u: text match \"%s\" in %.*s\n", bp.id, bp.textPattern.c_str(),
						static_cast<int>(trapName.size()), trapName.data());
		dbg->fire(bp.id);
		return; // only fire one text BP per capture
	}
}
