#pragma once

#include "types.h"

void KeyboardInit();
void KeyboardIrq();
int  KeyboardGetChar();      // -1 when no character pending
bool KeyboardAvailable();
bool KeyboardCtrl();         // true while either Ctrl key is held
bool KeyboardAlt();          // true while either Alt key is held
u8  KeyboardDebugCode(int index);
