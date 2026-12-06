#pragma once

#include "types.h"

void ShellInit();
void ShellRun();
void ShellPrint(const char* fmt, ...);
// Launch a NovaOS PE application, passing `arg` via nova_get_arg().  Used by
// the file manager to open a document in the matching application.
void ShellLaunchApp(const char* exe, const char* arg);
