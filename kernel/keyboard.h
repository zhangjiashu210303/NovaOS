#pragma once

#include "types.h"

void KeyboardInit();
void KeyboardIrq();
int  KeyboardGetChar();      // -1 when no character pending
bool KeyboardAvailable();
u8  KeyboardDebugCode(int index);
