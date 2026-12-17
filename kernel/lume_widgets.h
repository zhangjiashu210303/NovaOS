#pragma once

// Lume desktop widget column (left-hand glass cards), faithful to the
// official Lume Desktop showcase layout.  Uses real kernel data sources:
// wall-clock time, memory/heap usage, task count and timer ticks.
void LumeWidgetsDraw(int mx, int my);

// Dynamic Island at the top-centre of the screen (media / status / clock).
void LumeIslandDraw(int screenW);

// Pixel-exact mode that blits individual official UI material surfaces onto a
// live NovaOS desktop.  This is NOT the full-screen reference overlay: the
// wallpaper, windows, Start menu, Launchpad and cursor stay under OS control.
bool LumeMaterialsMode();
void LumeMaterialsSet(bool on);
void LumeMaterialsDraw();
