#pragma once

#include "types.h"

void KeyboardInit();
void KeyboardIrq();
int  KeyboardGetChar();      // -1 when no character pending
bool KeyboardAvailable();
bool KeyboardCtrl();         // true while either Ctrl key is held
bool KeyboardAlt();          // true while either Alt key is held
u8  KeyboardDebugCode(int index);
// Semantic navigation keys, -1 when none pending:
// 1=Left 2=Right 3=Up 4=Down 5=Home 6=End 7=Delete 8=PgUp 9=PgDn
int KeyboardGetSpecial();
