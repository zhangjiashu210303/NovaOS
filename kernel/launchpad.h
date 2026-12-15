#pragma once

// macOS/Lume-style Launchpad overlay: a full-screen frosted panel with a grid
// of coloured app tiles.  Painted by the shell above windows, below the cursor.
void LaunchpadInit();
void LaunchpadToggle();
void LaunchpadClose();
bool LaunchpadIsOpen();
void LaunchpadDraw(int mx, int my, int w, int h);
// Returns true when the click was consumed by the overlay.
bool LaunchpadClick(int mx, int my, int w, int h);
void LaunchpadKey(int key);
