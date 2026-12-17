#pragma once

// Pixel-perfect mode: paints the official Lume showcase frame directly.
bool LumePixelMode();
void LumePixelSet(bool on);
void LumePixelDraw(int w, int h);

// Masked overlay: blits only the reference pixels marked as UI, keeping the
// live glass underneath untouched.  Used by the default desktop when the
// 1:1 reference surface is overlaid for calibration.
void LumePixelOverlay(int w, int h, int maskX, int maskY);
