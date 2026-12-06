#pragma once

#include "types.h"

// Windows 11-style Start menu.  It is an overlay anchored above the taskbar,
// painted by the shell after the windows but before the cursor.
void StartMenuInit();
void StartMenuToggle();
void StartMenuClose();
bool StartMenuIsOpen();

// mx/my are screen coordinates; barH is the taskbar height.
void StartMenuDraw(int mx, int my, int barH);
// Returns true if the click was consumed (menu open and clicked inside).
bool StartMenuClick(int mx, int my, int barH);
// Keyboard input routed here while the menu is open.
void StartMenuKey(int key);
