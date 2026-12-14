#pragma once

#include "types.h"

bool AudioInit();
bool AudioReady();
void AudioBeep(u32 frequency, u32 durationMs);
void AudioChime();
const char* AudioDeviceName();

// PCM playback: `frames` are interleaved stereo signed 16-bit pairs.  Any
// sample rate is accepted; the AC'97 DAC is driven at 44100 Hz.  Playback is
// synchronous (the shell command blocks until the buffer finishes).
u32  AudioSampleRate();
bool AudioPlayPcm(const i16* frames, u32 frameCount, u32 sampleRate);
void AudioStop();
