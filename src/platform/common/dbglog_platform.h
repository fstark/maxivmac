#pragma once

#include <cstdint>

#include "platform/common/osglu_ui.h"


bool dbglog_open0(const char *path); // nullptr or "" = no log file
void dbglog_write0(char *s, uint32_t L);
void dbglog_close0();



