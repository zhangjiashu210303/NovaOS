#pragma once

#include "types.h"

void PowerShutdown();
void PowerReboot();

// Provide the RSDP found through the UEFI configuration table (some firmware
// does not leave it in the legacy EBDA/ROM search area).
void PowerSetRsdp(u64 rsdp);
