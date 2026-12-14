#pragma once

// Dependency-free media format helpers shared by the kernel media subsystem
// and the host-side regression test.  Only types.h (no kernel services) is
// required, so these routines can be compiled and exercised on the build host.

#include "types.h"

enum MediaKind {
    MEDIA_UNKNOWN = 0,
    MEDIA_WAV,
    MEDIA_PCM,
    MEDIA_BMP,
    MEDIA_RGB,
};

struct MediaInfo {
    MediaKind kind;
    i32  width;
    i32  height;
    u16  channels;
    u16  bits;
    u32  sampleRate;
    u32  frames;
    u32  bytesPerFrame;
    u32  payloadOff;
    u32  payloadLen;
    bool floating;
};

static inline u16 media_le16(const u8* p)
{
    return (u16)((u16)p[0] | ((u16)p[1] << 8));
}

static inline u32 media_le32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static inline i32 media_le32s(const u8* p)
{
    return (i32)media_le32(p);
}

static inline void media_put16(u8* p, u16 v)
{
    p[0] = (u8)(v & 0xFF);
    p[1] = (u8)(v >> 8);
}

static inline void media_put32(u8* p, u32 v)
{
    p[0] = (u8)(v & 0xFF);
    p[1] = (u8)((v >> 8) & 0xFF);
    p[2] = (u8)((v >> 16) & 0xFF);
    p[3] = (u8)(v >> 24);
}

static inline void media_zero(MediaInfo& out)
{
    memset(&out, 0, sizeof(out));
    out.kind = MEDIA_UNKNOWN;
}

/// Identify WAV (PCM / IEEE float), raw s16le stereo PCM, BMP (24/32bpp
/// uncompressed) or raw RGB24.  `w`/`h` are only used for the raw RGB case.
static inline bool MediaProbe(const u8* p, u32 n, MediaInfo& out,
                              u32 rgbWidth = 0, u32 rgbHeight = 0)
{
    media_zero(out);
    if (!p || n < 12)
        return false;

    if (memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WAVE", 4) == 0) {
        out.kind = MEDIA_WAV;
        u32 off = 12;
        bool haveFmt = false;
        while (off + 8 <= n) {
            const u8* id = p + off;
            u32 len = media_le32(p + off + 4);
            u32 dataOff = off + 8;
            if (len > n || dataOff > n - len)
                break;
            if (memcmp(id, "fmt ", 4) == 0 && len >= 16) {
                out.floating      = media_le16(p + dataOff) == 3;
                out.channels      = media_le16(p + dataOff + 2);
                out.sampleRate    = media_le32(p + dataOff + 4);
                out.bits          = media_le16(p + dataOff + 14);
                out.bytesPerFrame = (u32)(out.channels * out.bits / 8);
                haveFmt = out.channels && out.bits && out.bytesPerFrame &&
                          (out.bits == 8 || out.bits == 16 || out.bits == 24 || out.bits == 32);
            } else if (memcmp(id, "data", 4) == 0) {
                out.payloadOff = dataOff;
                out.payloadLen = len;
            }
            off = dataOff + len + (len & 1u);
        }
        if (!haveFmt || !out.payloadLen || !out.bytesPerFrame || !out.sampleRate)
            return false;
        out.frames = out.payloadLen / out.bytesPerFrame;
        return true;
    }

    if (p[0] == 'B' && p[1] == 'M' && n >= 54) {
        u32 pixelOff = media_le32(p + 10);
        u32 dib = media_le32(p + 14);
        if (dib < 40 || pixelOff > n)
            return false;
        i32 w = media_le32s(p + 18);
        i32 h = media_le32s(p + 22);
        u16 bpp = media_le16(p + 28);
        u32 compression = media_le32(p + 30);
        if (w <= 0 || h == 0 || compression != 0 || (bpp != 24 && bpp != 32))
            return false;
        u32 absH = (u32)(h < 0 ? -h : h);
        u64 stride = (((u64)(u32)w * bpp + 31) / 32) * 4;
        if (stride > 0xFFFFFFFFull)
            return false;
        if ((u64)pixelOff + stride * absH > n)
            return false;
        out.kind = MEDIA_BMP;
        out.width = w;
        out.height = h;
        out.bits = bpp;
        out.bytesPerFrame = (u32)stride;
        out.payloadOff = pixelOff;
        out.payloadLen = (u32)(stride * absH);
        return true;
    }

    if (rgbWidth && rgbHeight) {
        u64 need = (u64)rgbWidth * rgbHeight * 3;
        if (need && need <= n) {
            out.kind = MEDIA_RGB;
            out.width = (i32)rgbWidth;
            out.height = (i32)rgbHeight;
            out.bits = 24;
            out.payloadLen = (u32)need;
            return true;
        }
    }

    // Raw PCM: 16-bit stereo little-endian at 44100 Hz.
    if (n >= 4 && (n & 3u) == 0) {
        out.kind = MEDIA_PCM;
        out.channels = 2;
        out.bits = 16;
        out.sampleRate = 44100;
        out.bytesPerFrame = 4;
        out.frames = n / 4;
        out.payloadOff = 0;
        out.payloadLen = n;
        return true;
    }
    return false;
}

static inline i16 media_sample(const u8* src, u16 bits, bool floating)
{
    switch (bits) {
    case 8:
        return (i16)(((i32)src[0] - 128) << 8);
    case 16: {
        i16 v = (i16)media_le16(src);
        return v;
    }
    case 24: {
        i32 v = (i32)((u32)src[0] | ((u32)src[1] << 8) | ((u32)src[2] << 16));
        if (v & 0x800000) v |= (i32)0xFF000000u;
        return (i16)(v >> 8);
    }
    case 32:
        if (floating) {
            u32 raw = media_le32(src);
            float f = 0.0f;
            memcpy(&f, &raw, 4);
            if (f > 1.0f) f = 1.0f;
            if (f < -1.0f) f = -1.0f;
            return (i16)(f * 32767.0f);
        } else {
            return (i16)(media_le32(src) >> 16);
        }
    default:
        return 0;
    }
}

/// Decode any supported audio format into stereo s16le frames at 44100 Hz.
/// Returns false when `maxFrames` is too small; `outFrames` receives the count.
static inline bool MediaDecodeAudio(const u8* p, u32 n, MediaInfo& info,
                                    i16* out, u32 maxFrames, u32* outFrames)
{
    if (!p || !out || !outFrames || !info.sampleRate || !info.bytesPerFrame)
        return false;
    u64 want = (u64)info.frames * 44100ull / info.sampleRate;
    if (want > maxFrames)
        return false;
    const u8* data = p + info.payloadOff;
    for (u32 o = 0; o < (u32)want; ++o) {
        u32 srcFrame = (u32)((u64)o * info.sampleRate / 44100ull);
        if (srcFrame >= info.frames)
            break;
        const u8* frame = data + (usize)srcFrame * info.bytesPerFrame;
        for (u32 ch = 0; ch < 2; ++ch) {
            u32 useCh = info.channels == 1 ? 0 : (ch < info.channels ? ch : 0);
            const u8* sample = frame + (usize)useCh * (info.bits / 8);
            out[o * 2 + ch] = media_sample(sample, info.bits, info.floating);
        }
    }
    *outFrames = (u32)want;
    return true;
}

/// Decode a 24/32bpp BMP into packed 0xAARRGGBB pixels (top-down rows).
static inline bool MediaDecodeBmp(const u8* p, u32 n, MediaInfo& info,
                                  u32* out, u32 maxPixels)
{
    if (!p || !out || info.kind != MEDIA_BMP || info.width <= 0 || info.height == 0)
        return false;
    u32 w = (u32)info.width;
    u32 ah = (u32)(info.height < 0 ? -info.height : info.height);
    if ((u64)w * ah > maxPixels)
        return false;
    bool topDown = info.height < 0;
    u32 stride = info.bytesPerFrame;
    for (u32 y = 0; y < ah; ++y) {
        u32 srcY = topDown ? y : (ah - 1 - y);
        const u8* row = p + info.payloadOff + (usize)srcY * stride;
        for (u32 x = 0; x < w; ++x) {
            const u8* px = row + (usize)x * (info.bits / 8);
            u32 b = px[0], g = px[1], r = px[2];
            out[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    return true;
}

/// Write a standard 44-byte WAV header followed by the given stereo s16 data.
/// `out` must have at least 44 + frames*4 bytes.
static inline u32 MediaEncodeWav(i16* frames, u32 frameCount, u8* out)
{
    u32 dataLen = frameCount * 4;
    memcpy(out, "RIFF", 4);
    media_put32(out + 4, 36 + dataLen);
    memcpy(out + 8, "WAVEfmt ", 8);
    media_put32(out + 16, 16);
    media_put16(out + 20, 1);             // PCM
    media_put16(out + 22, 2);             // stereo
    media_put32(out + 24, 44100);
    media_put32(out + 28, 44100 * 4);
    media_put16(out + 32, 4);
    media_put16(out + 34, 16);
    memcpy(out + 36, "data", 4);
    media_put32(out + 40, dataLen);
    if (dataLen)
        memcpy(out + 44, frames, dataLen);
    return 44 + dataLen;
}

/// Encode packed RGB24 pixels as a 24bpp uncompressed BMP (bottom-up rows).
static inline u32 MediaEncodeBmp(const u8* rgb, u32 w, u32 h, u8* out)
{
    u32 stride = ((w * 3 + 3) / 4) * 4;
    u32 dataLen = stride * h;
    memset(out, 0, 54);
    out[0] = 'B'; out[1] = 'M';
    media_put32(out + 2, 54 + dataLen);
    media_put32(out + 10, 54);
    media_put32(out + 14, 40);
    media_put32(out + 18, w);
    media_put32(out + 22, h);
    media_put16(out + 26, 1);
    media_put16(out + 28, 24);
    media_put32(out + 34, dataLen);
    for (u32 y = 0; y < h; ++y) {
        const u8* src = rgb + (usize)(h - 1 - y) * w * 3;
        u8* dst = out + 54 + (usize)y * stride;
        for (u32 x = 0; x < w; ++x) {
            dst[x * 3 + 0] = src[x * 3 + 2];   // B
            dst[x * 3 + 1] = src[x * 3 + 1];   // G
            dst[x * 3 + 2] = src[x * 3 + 0];   // R
        }
    }
    return 54 + dataLen;
}
