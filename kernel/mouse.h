#pragma once

#include "types.h"

void MouseInit(u32 screenWidth, u32 screenHeight);
void MouseIrq();
bool MouseRead(int* x, int* y, u8* buttons);
