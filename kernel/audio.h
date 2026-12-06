#pragma once

#include "types.h"

bool AudioInit();
bool AudioReady();
void AudioBeep(u32 frequency, u32 durationMs);
void AudioChime();
const char* AudioDeviceName();
