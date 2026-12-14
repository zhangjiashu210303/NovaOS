#pragma once

// Minimal API exported to PE32+ programs running under NovaOS.
// The kernel resolves these by name against its built-in import table.

#ifdef __cplusplus
extern "C" {
#endif

__declspec(dllimport) void nova_print(const char* s);
__declspec(dllimport) void nova_print_int(long long v);
__declspec(dllimport) unsigned nova_ticks(void);
__declspec(dllimport) void* nova_alloc(unsigned long long size);
__declspec(dllimport) unsigned nova_width(void);
__declspec(dllimport) unsigned nova_height(void);
__declspec(dllimport) void nova_beep(unsigned hz);
// Interleaved stereo signed 16-bit PCM playback at any sample rate.
__declspec(dllimport) unsigned nova_audio_ready(void);
__declspec(dllimport) unsigned nova_audio_rate(void);
__declspec(dllimport) int  nova_audio_play(const short* frames, unsigned count,
                                            unsigned sampleRate);
__declspec(dllimport) void nova_audio_stop(void);
__declspec(dllimport) void nova_exit(int code);


// Native window/drawing API (application SDK).
unsigned nova_color(unsigned char r, unsigned char g, unsigned char b);
int  nova_window_create(const char* title, int x, int y, int w, int h);
void nova_window_close(int id);
void nova_window_present(int id);
unsigned nova_window_width(int id);
unsigned nova_window_height(int id);
void nova_window_fill(int id, int x, int y, int w, int h, unsigned color);
void nova_window_rect(int id, int x, int y, int w, int h, unsigned color, int thickness);
void nova_window_roundrect(int id, int x, int y, int w, int h, int radius, unsigned color);
void nova_window_line(int id, int x0, int y0, int x1, int y1, unsigned color);
void nova_window_text(int id, const char* text, int x, int y, unsigned color, int scale);

#ifdef __cplusplus
}
#endif
