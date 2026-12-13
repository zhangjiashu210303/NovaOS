#pragma once

#include "types.h"

bool AtaInit();
bool AtaReadSectors(u64 lba, u32 count, void* buffer);
const char* AtaDriveModel();
