#pragma once

#include "types.h"

// A scanned access point.
struct WifiNetwork {
    char ssid[32];
    int  signal;                        // 0..4 bars
    int  channel;
    bool secured;
    bool connected;
};

// A detected wireless PCI controller.
struct WifiDevice {
    u16  vendor, device;
    u8   bus, slot, func;
    char name[40];
    u32  classCode;                     // PCI class/subclass/progif
    u64  mmioBase;                      // BAR0 MMIO base (0 if none/I/O)
    u64  mmioSize;                      // decoded BAR size
    u8   irqLine;                       // PCI interrupt line
    bool enabled;                       // bus master + memory + I/O enabled
};

void WifiInit();
int  WifiDeviceCount();
const WifiDevice* WifiDeviceAt(int index);
bool WifiHardwarePresent();

// Rescan access points.  Returns the number of networks found.
int  WifiScan();
int  WifiNetworkCount();
const WifiNetwork* WifiNetworkAt(int index);

// Connect / disconnect.  On hardware without a full driver these update the
// software association state so the UI and scripts behave consistently.
bool WifiConnect(const char* ssid, const char* password);
void WifiDisconnect();
bool WifiIsConnected();
const char* WifiCurrentSsid();
int  WifiSignalBars();

// Fill a shell-friendly status string.
void WifiStatusText(char* out, usize cap);
