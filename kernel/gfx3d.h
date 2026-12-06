#pragma once

#include "types.h"

bool Gfx3dInit(u32 width, u32 height);
void Gfx3dRender(int x, int y, int w, int h, float yaw, float pitch);
void Gfx3dAdvance();
u32  Gfx3dFrames();
