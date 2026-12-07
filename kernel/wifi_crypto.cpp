#include "wifi_crypto.h"
#include "format.h"

// SHA-1 implementation for WPA2 PSK derivation.  Kept dependency-free so the
// kernel does not need a userspace crypto library.
struct Sha1 {
    u32 h[5];
    u8  block[64];
    u32 used;
    u64 total;

    void init() {
        h[0] = 0x67452301; h[1] = 0xEFCDAB89; h[2] = 0x98BADCFE;
        h[3] = 0x10325476; h[4] = 0xC3D2E1F0;
        used = 0; total = 0;
    }

    static u32 rol(u32 v, int n) { return (v << n) | (v >> (32 - n)); }

    void transform(const u8* p) {
        u32 w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) |
                   ((u32)p[i * 4 + 2] << 8) | p[i * 4 + 3];
        for (int i = 16; i < 80; ++i)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            u32 f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d);       k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d;                  k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else             { f = b ^ c ^ d;                  k = 0xCA62C1D6; }
            u32 t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void update(const u8* data, usize len) {
        total += len;
        while (len) {
            u32 take = 64 - used;
            if (take > len) take = (u32)len;
            memcpy(block + used, data, take);
            used += take; data += take; len -= take;
            if (used == 64) { transform(block); used = 0; }
        }
    }

    void finish(u8 out[20]) {
        u64 bits = total * 8;
        u8 pad = 0x80;
        update(&pad, 1);
        pad = 0;
        while (used != 56) update(&pad, 1);
        u8 tail[8];
        for (int i = 0; i < 8; ++i) tail[i] = (u8)(bits >> (56 - i * 8));
        update(tail, 8);
        for (int i = 0; i < 5; ++i) {
            out[i * 4]     = (u8)(h[i] >> 24);
            out[i * 4 + 1] = (u8)(h[i] >> 16);
            out[i * 4 + 2] = (u8)(h[i] >> 8);
            out[i * 4 + 3] = (u8)h[i];
        }
    }
};

static void hmac_sha1(const u8* keyIn, usize keyLen, const u8* msg, usize msgLen,
                      u8 out[20])
{
    u8 key[64];
    memset(key, 0, sizeof(key));
    if (keyLen > 64) {
        Sha1 s; s.init(); s.update(keyIn, keyLen); s.finish(key);
    } else {
        memcpy(key, keyIn, keyLen);
    }
    u8 ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = key[i] ^ 0x36;
        opad[i] = key[i] ^ 0x5C;
    }
    Sha1 inner; inner.init(); inner.update(ipad, 64); inner.update(msg, msgLen);
    u8 ih[20]; inner.finish(ih);
    Sha1 outer; outer.init(); outer.update(opad, 64); outer.update(ih, 20);
    outer.finish(out);
}

void WpaPsk(const char* ssid, const char* password, u8 out[32])
{
    usize ssidLen = 0, passLen = 0;
    while (ssid && ssid[ssidLen] && ssidLen < 32) ++ssidLen;
    while (password && password[passLen]) ++passLen;
    u8 u[20], t[20], block[64];
    memset(block, 0, sizeof(block));
    memcpy(block, ssid, ssidLen);
    for (u32 blockIndex = 1; blockIndex <= 2; ++blockIndex) {
        block[ssidLen]     = 0;
        block[ssidLen + 1] = 0;
        block[ssidLen + 2] = 0;
        block[ssidLen + 3] = (u8)blockIndex;
        hmac_sha1((const u8*)password, passLen, block, ssidLen + 4, u);
        memcpy(t, u, 20);
        for (u32 i = 1; i < 4096; ++i) {
            hmac_sha1((const u8*)password, passLen, u, 20, u);
            for (int j = 0; j < 20; ++j) t[j] ^= u[j];
        }
        if (blockIndex == 1) memcpy(out, t, 20);
        else memcpy(out + 20, t, 12);
    }
}

void HexKey(const u8* key, usize len, char* out, usize cap)
{
    static const char* hex = "0123456789ABCDEF";
    usize o = 0;
    for (usize i = 0; i < len && o + 2 < cap; ++i) {
        out[o++] = hex[key[i] >> 4];
        out[o++] = hex[key[i] & 15];
    }
    out[o] = 0;
}
