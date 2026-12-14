// Built-in media subsystem: ffmpeg-style commands plus the Media Player view.
//
// Supported formats (all decoded in-kernel, no external libraries):
//   WAV   RIFF PCM / IEEE-float, 8/16/24/32-bit, any channel count
//   PCM   raw signed 16-bit stereo, 44100 Hz
//   BMP   uncompressed 24/32bpp, top-down or bottom-up
//   RGB   raw RGB24 (with -s WxH)
//
// Commands:
//   ffmpeg -i IN [-f wav|pcm|bmp|rgb24] [-s WxH] [-y] OUT
//   ffmpeg -version|-formats|-codecs|-h
//   ffprobe [-i] FILE
//   ffplay|media [-nodisp] FILE

#include "media.h"
#include "media_format.h"
#include "shell.h"
#include "gpu.h"
#include "heap.h"
#include "fs.h"
#include "ramfs.h"
#include "wm.h"
#include "audio.h"
#include "format.h"
#include "idt.h"

static const u32 MEDIA_MAX_FILE = 8u * 1024u * 1024u;

static char   g_track[128] = "no media loaded";
static MediaInfo g_info;
static i16*   g_audio = nullptr;
static u32    g_audioFrames = 0;
static u32*   g_image = nullptr;
static u32    g_imgW = 0, g_imgH = 0;
static bool   g_playing = false;
static u32    g_progress = 0;

static void media_usage()
{
    ShellPrint("ffmpeg  -i IN [-f wav|pcm|bmp|rgb24] [-s WxH] [-y] OUT\n"
               "ffprobe [-i] FILE     print container / stream information\n"
               "ffplay  [-nodisp] FILE  play audio or show an image\n"
               "media   FILE          open the built-in Media Player\n");
}

static const char* base_name(const char* path)
{
    const char* base = path;
    if ((base[0] == 'N' || base[0] == 'n') && base[1] == ':')
        base += 2;
    for (const char* p = base; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    return base;
}

// Input comes from the writable RAM drive (N:) or the read-only boot volume.
static u8* media_load(const char* path, u32* size)
{
    if (!path || !size)
        return nullptr;
    *size = 0;
    const char* p = path;
    if ((p[0] == 'N' || p[0] == 'n') && p[1] == ':') {
        p += 2;
        if (*p == '\\' || *p == '/')
            ++p;
        u32 len = RamFsFileSize(p);
        if (len && len <= MEDIA_MAX_FILE) {
            u8* buf = (u8*)kmalloc(len, 16);
            if (buf && RamFsRead(p, buf, len) == len) {
                *size = len;
                return buf;
            }
        }
    }
    usize len = FsFileSize(path);
    if (!len || len > MEDIA_MAX_FILE)
        return nullptr;
    u8* buf = (u8*)kmalloc((usize)len, 16);
    if (!buf)
        return nullptr;
    usize got = FsReadFile(path, buf, len);
    if (got != len) {
        *size = 0;
        return nullptr;
    }
    *size = (u32)len;
    return buf;
}

// All generated files land on the RAM drive: the boot volumes are read-only.
static bool media_save(const char* path, const u8* data, u32 len)
{
    if (!data || !len || len > RAMFS_FILE_MAX)
        return false;
    const char* name = base_name(path);
    return RamFsWrite(name, data, len, false);
}

static u32 media_atoi(const char* s)
{
    u32 v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (u32)(*s - '0');
        ++s;
    }
    return v;
}

static bool ends_with_ci(const char* s, const char* suffix)
{
    usize n = strlen(s), m = strlen(suffix);
    if (n < m)
        return false;
    for (usize i = 0; i < m; ++i) {
        char a = s[n - m + i], b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b)
            return false;
    }
    return true;
}

static int tokenize(char* line, char** out, int max)
{
    int n = 0;
    char* p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p)
            break;
        if (n >= max)
            break;
        out[n++] = p;
        while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p)
            *p++ = 0;
    }
    return n;
}

static void media_print_info(const char* path, const MediaInfo& info, u32 bytes)
{
    const char* container = info.kind == MEDIA_WAV ? "WAV" :
                            info.kind == MEDIA_BMP ? "BMP" :
                            info.kind == MEDIA_PCM ? "raw PCM" : "raw RGB24";
    ShellPrint("%s: %s, %u bytes\n", path, container, bytes);
    if (info.kind == MEDIA_WAV || info.kind == MEDIA_PCM) {
        u32 cs = info.sampleRate ? (info.frames * 100 / info.sampleRate) : 0;
        ShellPrint("  stream #0: audio %s %u-bit, %u Hz, %u ch, %u frames, %u.%02u s\n",
                   info.floating ? "IEEE-float" : "PCM", info.bits,
                   info.sampleRate, info.channels, info.frames,
                   cs / 100, cs % 100);
    } else {
        ShellPrint("  stream #0: video %ux%u, %u bpp, uncompressed\n",
                   (u32)info.width, (u32)info.height, info.bits);
    }
}

static bool media_probe_file(const char* path, u32 rgbW = 0, u32 rgbH = 0)
{
    u32 size = 0;
    u8* data = media_load(path, &size);
    if (!data) {
        ShellPrint("media: cannot read '%s'\n", path);
        return false;
    }
    MediaInfo info;
    bool ok = MediaProbe(data, size, info, rgbW, rgbH);
    if (ok)
        media_print_info(path, info, size);
    else
        ShellPrint("media: unsupported or corrupt file '%s'\n", path);
    return ok;
}

static bool media_is_audio(const MediaInfo& info)
{
    return info.kind == MEDIA_WAV || info.kind == MEDIA_PCM;
}

// Convert to the requested output format.  Returns the number of bytes written.
static u32 media_convert(const char* in, const char* out, const char* fmt,
                         u32 reqW, u32 reqH)
{
    u32 size = 0;
    u8* data = media_load(in, &size);
    if (!data) {
        ShellPrint("media: cannot read '%s'\n", in);
        return 0;
    }
    MediaInfo info;
    if (!MediaProbe(data, size, info, reqW, reqH)) {
        ShellPrint("media: unsupported input '%s'\n", in);
        return 0;
    }

    if (!fmt || !*fmt) {
        fmt = ends_with_ci(out, ".wav") ? "wav" :
              ends_with_ci(out, ".bmp") ? "bmp" :
              ends_with_ci(out, ".rgb") ? "rgb24" : "pcm";
    }
    bool wantWav = strcmp(fmt, "wav") == 0;
    bool wantPcm = strcmp(fmt, "pcm") == 0 || strcmp(fmt, "s16le") == 0;
    bool wantBmp = strcmp(fmt, "bmp") == 0;
    bool wantRgb = strcmp(fmt, "rgb24") == 0 || strcmp(fmt, "rawvideo") == 0;
    u32 written = 0;

    if (wantWav || wantPcm) {
        if (!media_is_audio(info)) {
            ShellPrint("media: '%s' has no audio stream\n", in);
        } else if ((wantWav && info.kind == MEDIA_WAV) ||
                   (wantPcm && info.kind == MEDIA_PCM)) {
            written = size;   // container copy, no re-encode
        } else {
            u32 maxFrames = RAMFS_FILE_MAX / 4;
            i16* frames = (i16*)kmalloc((usize)maxFrames * 4, 16);
            if (!frames) {
                ShellPrint("media: out of memory\n");
            } else {
                u32 count = 0;
                if (!MediaDecodeAudio(data, size, info, frames, maxFrames, &count)) {
                    ShellPrint("media: audio is too long for the RAM drive\n");
                } else if (wantPcm) {
                    written = count * 4;
                    if (!media_save(out, (const u8*)frames, written)) written = 0;
                } else {
                    u8* wav = (u8*)kmalloc(44 + (usize)count * 4, 16);
                    if (wav) {
                        written = MediaEncodeWav(frames, count, wav);
                        if (!media_save(out, wav, written)) written = 0;
                    }
                }
            }
        }
    } else if (wantBmp || wantRgb) {
        if (info.kind == MEDIA_BMP && wantBmp) {
            written = size;
        } else if (info.kind == MEDIA_RGB && wantRgb) {
            written = size;
        } else if (info.kind == MEDIA_BMP && wantRgb) {
            u32 pixels = (u32)info.width * (u32)info.height;
            u32* rgba = (u32*)kmalloc((usize)pixels * 4, 16);
            u8* rgb = (u8*)kmalloc((usize)pixels * 3, 16);
            if (rgba && rgb && MediaDecodeBmp(data, size, info, rgba, pixels)) {
                for (u32 i = 0; i < pixels; ++i) {
                    u32 c = rgba[i];
                    rgb[i * 3 + 0] = (u8)(c & 0xFF);
                    rgb[i * 3 + 1] = (u8)((c >> 8) & 0xFF);
                    rgb[i * 3 + 2] = (u8)((c >> 16) & 0xFF);
                }
                written = pixels * 3;
                if (!media_save(out, rgb, written)) written = 0;
            }
        } else if (info.kind == MEDIA_RGB && wantBmp) {
            u32 pixels = (u32)info.width * (u32)info.height;
            u8* bmp = (u8*)kmalloc(54 + (usize)pixels * 4, 16);
            if (bmp) {
                written = MediaEncodeBmp(data, (u32)info.width, (u32)info.height, bmp);
                if (!media_save(out, bmp, written)) written = 0;
            }
        } else {
            ShellPrint("media: cannot convert this stream to %s\n", fmt);
        }
    } else {
        ShellPrint("media: unknown output format '%s'\n", fmt);
    }

    if (written) {
        char line[160];
        format(line, sizeof(line), "  -> N:%s (%u bytes)\n", base_name(out), written);
        ShellPrint("%s", line);
    } else {
        ShellPrint("media: conversion failed (target is the writable N: drive)\n");
    }
    return written;
}

static void media_set_track(const char* path)
{
    const char* base = base_name(path);
    usize n = 0;
    while (n < sizeof(g_track) - 1 && base[n]) {
        g_track[n] = base[n];
        ++n;
    }
    g_track[n] = 0;
}

static void media_open_window()
{
    WmOpen(WM_MEDIA);
    int idx = WmIndexByKind(WM_MEDIA);
    if (idx >= 0) {
        WmWindow* win = WmAt(idx);
        format(win->title, sizeof(win->title), "%s - Media Player", g_track);
    }
}

static bool media_play_file(const char* path, bool nodisp, u32 rgbW, u32 rgbH)
{
    u32 size = 0;
    u8* data = media_load(path, &size);
    if (!data) {
        ShellPrint("media: cannot read '%s'\n", path);
        return false;
    }
    MediaInfo info;
    if (!MediaProbe(data, size, info, rgbW, rgbH)) {
        ShellPrint("media: unsupported file '%s'\n", path);
        return false;
    }
    media_set_track(path);
    g_info = info;
    g_audioFrames = 0;
    g_imgW = g_imgH = 0;
    g_progress = 0;
    g_playing = false;

    if (media_is_audio(info)) {
        u32 maxFrames = RAMFS_FILE_MAX / 4;
        i16* frames = (i16*)kmalloc((usize)maxFrames * 4, 16);
        if (!frames) {
            ShellPrint("media: out of memory\n");
            return false;
        }
        u32 count = 0;
        if (!MediaDecodeAudio(data, size, info, frames, maxFrames, &count)) {
            ShellPrint("media: track too long (limit %u s)\n", maxFrames / 44100);
            return false;
        }
        g_audio = frames;
        g_audioFrames = count;
        media_print_info(path, info, size);
        if (!nodisp)
            media_open_window();
        if (AudioReady()) {
            g_playing = true;
            bool ok = AudioPlayPcm(frames, count, 44100);
            g_playing = false;
            g_progress = 100;
            ShellPrint(ok ? "media: playback finished\n"
                          : "media: audio playback failed\n");
        } else {
            ShellPrint("media: no audio device; visualiser only\n");
        }
        return true;
    }

    if (info.kind == MEDIA_BMP || info.kind == MEDIA_RGB) {
        u32 pixels = (u32)info.width * (u32)info.height;
        u32* rgba = (u32*)kmalloc((usize)pixels * 4, 16);
        if (!rgba)
            return false;
        if (info.kind == MEDIA_BMP) {
            if (!MediaDecodeBmp(data, size, info, rgba, pixels))
                return false;
        } else {
            for (u32 i = 0; i < pixels; ++i) {
                const u8* p = data + info.payloadOff + (usize)i * 3;
                rgba[i] = 0xFF000000u | ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2];
            }
        }
        g_image = rgba;
        g_imgW = (u32)info.width;
        g_imgH = (u32)info.height;
        g_progress = 100;
        media_print_info(path, info, size);
        media_open_window();
        return true;
    }
    return false;
}

void MediaShell(const char* cmd, const char* args)
{
    char buf[512];
    if (args) {
        usize n = 0;
        while (n < sizeof(buf) - 1 && args[n]) {
            buf[n] = args[n];
            ++n;
        }
        buf[n] = 0;
    } else {
        buf[0] = 0;
    }
    char* tok[24];
    int n = tokenize(buf, tok, 24);

    if (strcmp(cmd, "ffmpeg") == 0) {
        if (n == 1 && (strcmp(tok[0], "-version") == 0 ||
                       strcmp(tok[0], "-h") == 0 ||
                       strcmp(tok[0], "--help") == 0)) {
            ShellPrint("NovaOS ffmpeg 1.0 (built-in, no external libraries)\n"
                       "formats: wav pcm bmp rgb24 | codecs: pcm_s8/16/24/32, pcm_f32, rawvideo\n");
            return;
        }
        const char* input = nullptr;
        const char* output = nullptr;
        const char* fmt = nullptr;
        u32 w = 0, h = 0;
        for (int i = 0; i < n; ++i) {
            if (strcmp(tok[i], "-i") == 0 && i + 1 < n) {
                input = tok[++i];
            } else if (strcmp(tok[i], "-f") == 0 && i + 1 < n) {
                fmt = tok[++i];
            } else if (strcmp(tok[i], "-s") == 0 && i + 1 < n) {
                char* size = tok[++i];
                char* x = size;
                while (*x && *x != 'x' && *x != 'X') ++x;
                if (*x) {
                    *x = 0;
                    w = media_atoi(size);
                    h = media_atoi(x + 1);
                }
            } else if (tok[i][0] != '-') {
                if (!input && strcmp(tok[i], "ffmpeg") != 0)
                    input = tok[i];
                else
                    output = tok[i];
            }
        }
        if (!input || !output) {
            media_usage();
            return;
        }
        media_convert(input, output, fmt, w, h);
        return;
    }

    if (strcmp(cmd, "ffprobe") == 0) {
        const char* input = n > 0 ? tok[n - 1] : nullptr;
        if (!input || input[0] == '-') {
            media_usage();
            return;
        }
        media_probe_file(input);
        return;
    }

    bool nodisp = false;
    const char* input = nullptr;
    for (int i = 0; i < n; ++i) {
        if (strcmp(tok[i], "-nodisp") == 0)
            nodisp = true;
        else if (tok[i][0] != '-')
            input = tok[i];
    }
    if (!input) {
        if (strcmp(cmd, "media") == 0 || strcmp(cmd, "ffplay") == 0) {
            media_open_window();
            return;
        }
        media_usage();
        return;
    }
    media_play_file(input, nodisp, 0, 0);
}

// ---------------------------------------------------------------------------
// Media Player window
// ---------------------------------------------------------------------------
struct MediaButton { int x, y, w, h; };

static void media_buttons(int x, int y, int w, int h, MediaButton* b)
{
    int bw = w < 420 ? 76 : 96;
    int bh = h < 260 ? 28 : 34;
    int gap = 8;
    int total = bw * 3 + gap * 2;
    int bx = x + (w - total) / 2;
    int by = y + h - bh - 14;
    for (int i = 0; i < 3; ++i)
        b[i] = { bx + i * (bw + gap), by, bw, bh };
}

void MediaDraw(int x, int y, int w, int h, int mx, int my)
{
    const u32 bg = GpuColor(12, 20, 32);
    const u32 fg = GpuColor(224, 238, 250);
    const u32 dim = GpuColor(120, 155, 185);
    const u32 accent = GpuColor(90, 200, 255);
    const u32 green = GpuColor(100, 235, 180);
    GpuFillRect(x, y, w, h, bg);

    GpuDrawText("MEDIA PLAYER", x + 16, y + 12, accent, 1);
    char line[192];
    format(line, sizeof(line), "%s", g_track);
    GpuDrawText(line, x + 16, y + 36, fg, 1);
    if (g_info.kind == MEDIA_WAV || g_info.kind == MEDIA_PCM)
        format(line, sizeof(line), "%u Hz / %u ch / %u.%02u s",
               g_info.sampleRate, g_info.channels,
               g_audioFrames / 44100, (g_audioFrames * 100 / 44100) % 100);
    else if (g_info.kind == MEDIA_BMP || g_info.kind == MEDIA_RGB)
        format(line, sizeof(line), "%ux%u image", g_imgW, g_imgH);
    else
        line[0] = 0;
    GpuDrawText(line, x + 16, y + 56, dim, 1);

    // Waveform / thumbnail area.
    int artY = y + 80;
    int artH = h > 300 ? h - 210 : 70;
    if (artH < 40) artH = 40;
    GpuFillRect(x + 16, artY, w - 32, artH, GpuColor(8, 14, 24));
    if (g_audio && g_audioFrames && w > 40) {
        int bars = (w - 40) / 6;
        if (bars > 160) bars = 160;
        for (int i = 0; i < bars; ++i) {
            u32 at = (u32)((u64)i * g_audioFrames / (u32)(bars > 1 ? bars - 1 : 1));
            i16 v = g_audio[(at < g_audioFrames ? at : g_audioFrames - 1) * 2];
            int mag = (int)(v / 4096);
            if (mag < 2) mag = 2;
            if (mag > artH - 12) mag = artH - 12;
            GpuFillRect(x + 20 + i * 6, artY + (artH - mag) / 2, 3, mag, accent);
        }
    } else if (g_image && g_imgW && g_imgH) {
        int scale = 1;
        while ((int)g_imgW * (scale + 1) <= w - 48 &&
               (int)g_imgH * (scale + 1) <= artH - 12)
            ++scale;
        int dw = (int)g_imgW * scale, dh = (int)g_imgH * scale;
        int dx = x + (w - dw) / 2, dy = artY + (artH - dh) / 2;
        for (int py = 0; py < dh && py < artH; ++py) {
            int sy = py / scale;
            for (int px = 0; px < dw && px < w - 32; ++px) {
                int sx = px / scale;
                u32 c = g_image[(usize)sy * g_imgW + sx];
                GpuFillRect(dx + px, dy + py, 1, 1, c);
            }
        }
    } else {
        GpuDrawText("Open a WAV or BMP with ffplay / media", x + 24,
                    artY + artH / 2 - 8, dim, 1);
    }

    if (g_playing)
        GpuDrawText("PLAYING", x + w - 80, y + 36, green, 1);

    // Progress bar.
    int py = artY + artH + 10;
    GpuFillRect(x + 16, py, w - 32, 6, GpuColor(30, 46, 62));
    GpuFillRect(x + 16, py, (int)((w - 32) * g_progress / 100), 6, green);

    MediaButton b[3];
    media_buttons(x, y, w, h, b);
    const char* labels[3] = { "PLAY", "STOP", "CLOSE" };
    for (int i = 0; i < 3; ++i) {
        bool hover = mx >= b[i].x && mx < b[i].x + b[i].w &&
                     my >= b[i].y && my < b[i].y + b[i].h;
        u32 col = hover ? GpuColor(40, 110, 150) : GpuColor(24, 56, 76);
        GpuFillRect(b[i].x, b[i].y, b[i].w, b[i].h, col);
        int tw = (int)strlen(labels[i]) * 9;
        GpuDrawText(labels[i], b[i].x + (b[i].w - tw) / 2, b[i].y + 7, fg, 1);
    }
}

void MediaClick(int mx, int my)
{
    int x = 0, y = 0, w = 0, h = 0;
    if (!WmClientRect(WM_MEDIA, &x, &y, &w, &h))
        return;
    MediaButton b[3];
    media_buttons(x, y, w, h, b);
    for (int i = 0; i < 3; ++i) {
        if (mx < b[i].x || mx >= b[i].x + b[i].w ||
            my < b[i].y || my >= b[i].y + b[i].h)
            continue;
        if (i == 0 && g_audio && g_audioFrames) {
            g_progress = 0;
            g_playing = true;
            AudioPlayPcm(g_audio, g_audioFrames, 44100);
            g_playing = false;
            g_progress = 100;
        } else if (i == 1) {
            AudioStop();
            g_playing = false;
            g_progress = 0;
        } else {
            WmClose(WM_MEDIA);
        }
        return;
    }
}

void MediaKey(int c)
{
    if (c == 27) {
        WmClose(WM_MEDIA);
        return;
    }
    if ((c == ' ' || c == 'p' || c == 'P') && g_audio && g_audioFrames) {
        g_progress = 0;
        g_playing = true;
        AudioPlayPcm(g_audio, g_audioFrames, 44100);
        g_playing = false;
        g_progress = 100;
    }
}
