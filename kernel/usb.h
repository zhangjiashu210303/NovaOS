#pragma once

#include "types.h"

// Register the USB host-controller driver with the generic PCI driver model.
// Called once before PCI enumeration.
void UsbInitDriver();

// Number of xHCI controllers found during enumeration.
int UsbXhciCount();

// Human-readable summary for the system view.
void UsbInfo(char* out, usize cap);
