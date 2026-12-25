/*
	system_clipboard.h — The real clipboard of the host, through SDL and AppKit.
*/

#pragma once

#include "platform/host_pasteboard.h"

#include <memory>

std::unique_ptr<SystemClipboard> MakeSystemClipboard();
