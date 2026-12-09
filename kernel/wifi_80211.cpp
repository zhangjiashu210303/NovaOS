#include "wifi_80211.h"
#include "wifi_crypto.h"
#include "format.h"
#include "serial.h"

// ---------------------------------------------------------------------------
// IEEE 802.11 management frames.  This is the part of a wireless stack that
// does not depend on a particular NIC: beacons arrive as raw 802.11 frames
// from the driver, probe/auth/associate frames are built here and handed to
// the driver for transmission.  NovaOS has no 802.11 NIC in QEMU, so the
// driver hook is absent, but the protocol itself is real and self-tested.
// ---------------------------------------------------------------------------

static u16 le16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static void put16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

static int rssi_bars(int dbm)
{
    if (dbm >= -50) return 4;
    if (dbm >= -60) return 3;
    if (dbm >= -70) return 2;
    return 1;
}

bool WifiParseBeacon(const u8* frame, usize len, int rssiDbm, BeaconInfo* out)
{
    if (!frame || !out || len < 38) return false;
    // Management frame: 24-byte MAC header, then fixed beacon body.
    // timestamp(8) + interval(2) + capability(2) = 12 bytes.
    usize off = 24 + 12;
    memset(out, 0, sizeof(*out));
    out->channel = 0;
    out->signal = rssi_bars(rssiDbm);

    while (off + 2 <= len) {
        u8 id = frame[off];
        u8 n = frame[off + 1];
        off += 2;
        if (off + n > len) break;
        const u8* ie = frame + off;
        if (id == 0 && n <= 32) {                       // SSID
            memcpy(out->ssid, ie, n);
            out->ssid[n] = 0;
        } else if (id == 3 && n >= 1) {                 // DS Parameter Set
            out->channel = ie[0];
        } else if (id == 48) {                          // RSN (WPA2)
            out->secured = true;
            out->wpa2 = true;
        } else if (id == 221 && n >= 6 &&
                   ie[0] == 0x00 && ie[1] == 0x50 &&
                   ie[2] == 0xF2 && ie[3] == 0x01) {    // WPA1 vendor IE
            out->secured = true;
        }
        off += n;
    }
    if (out->channel < 1 || out->channel > 196)
        out->channel = 0;
    return out->ssid[0] != 0;
}

// Common 24-byte management header for probe/auth/association frames.
static usize mgmt_header(u16 fctl, const u8* dst, const u8* src,
                         const u8* bssid, u16 seq, u8* out, usize cap)
{
    if (cap < 24) return 0;
    memset(out, 0, 24);
    put16(out, fctl);
    put16(out + 2, 0);                  // duration
    memcpy(out + 4, dst, 6);
    memcpy(out + 10, src, 6);
    memcpy(out + 16, bssid, 6);
    put16(out + 22, (u16)(seq << 4));
    return 24;
}

usize WifiProbeRequest(const u8* localMac, const char* ssid, u8* out, usize cap)
{
    if (!localMac || !out || !ssid) return 0;
    static const u8 bc[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    usize n = mgmt_header(0x0040, bc, localMac, bc, 0, out, cap);
    if (!n || n + 2 > cap) return 0;
    usize len = 0;
    while (ssid[len] && len < 32) ++len;
    out[n++] = 0;                       // SSID IE
    out[n++] = (u8)len;
    if (n + len > cap) return 0;
    memcpy(out + n, ssid, len);
    return n + len;
}

usize WifiAuthFrame(const u8* localMac, const u8* bssid, u16 seq,
                    u8* out, usize cap)
{
    if (!localMac || !bssid || !out || cap < 30) return 0;
    usize n = mgmt_header(0x00B0, bssid, localMac, bssid, seq, out, cap);
    put16(out + n, 0);                  // algorithm 0 = Open System
    put16(out + n + 2, 1);              // transaction sequence
    put16(out + n + 4, 0);              // status = success
    return n + 6;
}

usize WifiAssocRequest(const u8* localMac, const u8* bssid,
                       const char* ssid, u8* out, usize cap)
{
    if (!localMac || !bssid || !ssid || !out) return 0;
    usize n = mgmt_header(0x0000, bssid, localMac, bssid, 0, out, cap);
    if (n + 6 > cap) return 0;
    put16(out + n, 0x0401);             // ESS + short preamble
    put16(out + n + 2, 10);             // listen interval
    n += 4;
    usize len = 0;
    while (ssid[len] && len < 32) ++len;
    if (n + 2 + len + 3 > cap) return 0;
    out[n++] = 0; out[n++] = (u8)len;
    memcpy(out + n, ssid, len); n += len;
    out[n++] = 1; out[n++] = 2;         // supported rates IE
    out[n++] = 2; out[n++] = 0x82; out[n++] = 0x8C;
    return n;
}

bool WifiParseAssocResp(const u8* frame, usize len, u16* status, u16* aid)
{
    if (!frame || len < 30) return false;
    // capability(2) + status(2) + AID(2) after the 24-byte header.
    if (status) *status = le16(frame + 26);
    if (aid) *aid = le16(frame + 28);
    return true;
}

void WifiDerivePtk(const char* ssid, const char* passphrase,
                   const u8* apMac, const u8* staMac,
                   const u8* apNonce, const u8* staNonce, u8 ptk[64])
{
    u8 psk[32];
    WpaPsk(ssid, passphrase, psk);
    u8 data[100];
    const u8* a = apMac; const u8* b = staMac;
    const u8* x = apNonce; const u8* y = staNonce;
    if (memcmp(a, b, 6) > 0) { const u8* t = a; a = b; b = t; }
    if (memcmp(x, y, 32) > 0) { const u8* t = x; x = y; y = t; }
    memcpy(data, a, 6); memcpy(data + 6, b, 6);
    memcpy(data + 12, x, 32); memcpy(data + 44, y, 32);
    static const char label[] = "Pairwise key expansion";
    u8 msg[sizeof(label) + sizeof(data) + 1];
    memcpy(msg, label, sizeof(label) - 1);
    msg[sizeof(label) - 1] = 0;
    memcpy(msg + sizeof(label), data, sizeof(data));
    for (u32 i = 0; i < 4; ++i) {
        msg[sizeof(msg) - 1] = (u8)i;
        WpaHmacSha1(psk, 32, msg, sizeof(msg), ptk + i * 20);
    }
}

bool WifiVerifyMic(const u8* kck, u8* eapol, usize len)
{
    if (!kck || !eapol || len < 95) return false;
    // EAPOL-Key layout: version/type(2) + length(2) + descriptor(1) +
    // key info(2) + key length(2) + replay(8) + nonce(32) + IV(16) +
    // RSC(8) + MIC(16) + data length(2).  MIC starts at offset 81.
    const usize micOff = 81;
    u8 saved[16];
    memcpy(saved, eapol + micOff, 16);
    memset(eapol + micOff, 0, 16);
    u8 digest[20];
    WpaHmacSha1(kck, 16, eapol, len, digest);
    memcpy(eapol + micOff, saved, 16);
    for (int i = 0; i < 16; ++i)
        if (digest[i] != saved[i]) return false;
    return true;
}

void Wifi80211Selftest(char* out, usize cap)
{
    if (!out || !cap) return;
    // A real Beacon: SSID "NovaOS-AP", channel 6, RSN IE present.
    u8 b[80];
    memset(b, 0, sizeof(b));
    put16(b, 0x0080);                   // beacon subtype
    usize o = 36;                       // after header + fixed fields
    b[o++] = 0; b[o++] = 9;
    memcpy(b + o, "NovaOS-AP", 9); o += 9;
    b[o++] = 3; b[o++] = 1; b[o++] = 6;
    b[o++] = 48; b[o++] = 2; b[o++] = 0x01; b[o++] = 0x00;

    BeaconInfo info;
    bool ok = WifiParseBeacon(b, o, -55, &info);
    ok = ok && strcmp(info.ssid, "NovaOS-AP") == 0;
    ok = ok && info.channel == 6 && info.wpa2 && info.signal == 3;

    // Probe/Auth/Assoc frames must carry correct 802.11 frame control.
    u8 f[128];
    usize pn = WifiProbeRequest(b + 10, "NovaOS-AP", f, sizeof(f));
    ok = ok && pn == 24 + 2 + 9 && le16(f) == 0x0040;
    usize an = WifiAuthFrame(b + 10, b + 4, 1, f, sizeof(f));
    ok = ok && an == 30 && le16(f) == 0x00B0;
    usize cn = WifiAssocRequest(b + 10, b + 4, "NovaOS-AP", f, sizeof(f));
    ok = ok && cn > 30 && le16(f) == 0x0000;

    format(out, cap, "802.11 selftest: %s (beacon SSID=%s ch=%d RSSI bars=%d WPA2=%d)",
           ok ? "PASS" : "FAIL", info.ssid, info.channel, info.signal,
           info.wpa2 ? 1 : 0);
}
