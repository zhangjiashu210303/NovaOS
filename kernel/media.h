#pragma once

#include "types.h"

// Built-in media subsystem: ffmpeg-style shell commands and the Media Player
// window.  See docs/nvp.md and README.md for the user-facing command list.
void MediaShell(const char* cmd, const char* args);
void MediaDraw(int x, int y, int w, int h, int mx, int my);
void MediaClick(int mx, int my);
void MediaKey(int c);
