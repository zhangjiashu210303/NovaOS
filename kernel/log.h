#pragma once

#include "types.h"

// Bounded kernel debug journal.  Old entries are dropped first so the most
// recent boot/user activity is always preserved.
void LogInit();
void LogAdd(const char* line);
void LogFmt(const char* fmt, ...);
const char* LogText();
usize LogLen();
