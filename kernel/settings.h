#pragma once

#include "types.h"

// Windows 11-style Settings application.  Rendered inside WM_SETTINGS and
// driven by the same mouse callback as the other built-in windows.
void SettingsInit();
void SettingsDraw(int x, int y, int w, int h, int mx, int my);
void SettingsClick(int mx, int my);
void SettingsKey(int key);

// Theme state shared with the taskbar / shell chrome.
//   0 = dark, 1 = light, 2 = custom (dark with accent)
int  SettingsTheme();
u32  SettingsAccent();
bool SettingsNightLight();
