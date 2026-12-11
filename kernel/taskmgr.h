#pragma once
#include "types.h"

// Task Manager: system overview + per-process table, CLI report and a GPU
// window snapshot.  Mirrors the essentials of a classic task manager.
void TaskMgrReport(char* out, usize cap);   // text report (serial/terminal)
void TaskMgrGui();                          // draw a window snapshot on screen
