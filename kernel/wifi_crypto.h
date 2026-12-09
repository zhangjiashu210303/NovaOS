#pragma once

#include "types.h"

// WPA2-PSK key derivation: PSK = PBKDF2-HMAC-SHA1(passphrase, ssid, 4096, 32).
void WpaPsk(const char* ssid, const char* password, u8 out[32]);

// Generic HMAC-SHA1, exported for the WPA2 four-way handshake MIC.
void WpaHmacSha1(const u8* key, usize keyLen, const u8* msg, usize msgLen,
                 u8 out[20]);

// Human-readable hex dump for diagnostics (`wifi status`).
void HexKey(const u8* key, usize len, char* out, usize cap);
