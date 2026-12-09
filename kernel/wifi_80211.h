#pragma once

#include "types.h"

// 802.11 management-frame codecs.  Every function works on real IEEE 802.11
// bytes: no simulated access points and no "association" that only sets a flag.
struct BeaconInfo {
    char ssid[33];
    int  channel;
    int  signal;                        // 0..4 bars, derived from RSSI dBm
    bool secured;
    bool wpa2;                          // RSN IE present
};

// Parse a Beacon / Probe Response body (starting at the 802.11 MAC header).
bool WifiParseBeacon(const u8* frame, usize len, int rssiDbm, BeaconInfo* out);

// Build real management frames.  localMac is our 6-byte station address.
usize WifiProbeRequest(const u8* localMac, const char* ssid, u8* out, usize cap);
usize WifiAuthFrame(const u8* localMac, const u8* bssid, u16 seq, u8* out, usize cap);
usize WifiAssocRequest(const u8* localMac, const u8* bssid,
                       const char* ssid, u8* out, usize cap);

// Association response: returns false for a short/malformed frame.
bool WifiParseAssocResp(const u8* frame, usize len, u16* status, u16* aid);

// WPA2-PSK: PSK = PBKDF2(passphrase, ssid), PTK = PRF-SHA1(PSK, ...).
void WifiDerivePtk(const char* ssid, const char* passphrase,
                   const u8* apMac, const u8* staMac,
                   const u8* apNonce, const u8* staNonce, u8 ptk[64]);

// Verify the 16-byte MIC of an EAPOL-Key frame with the derived KCK.
bool WifiVerifyMic(const u8* kck, u8* eapol, usize len);

// Self-check with a hand-built Beacon and a known PBKDF2 vector.
void Wifi80211Selftest(char* out, usize cap);
