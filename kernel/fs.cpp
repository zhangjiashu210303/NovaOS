#include "fs.h"
#include "ntfs.h"
#include "bootfs.h"

bool FsReady()
{
    return NtfsReady() || BootFsReady();
}

const char* FsSource()
{
    if (NtfsReady())
        return "NTFS read-only";
    if (BootFsReady())
        return "boot ESP preload";
    return "offline";
}

usize FsFileSize(const char* name)
{
    if (NtfsReady()) {
        usize n = NtfsFileSize(name);
        if (n)
            return n;
    }
    return BootFsFileSize(name);
}

usize FsReadFile(const char* name, void* out, usize cap)
{
    if (NtfsReady()) {
        usize n = NtfsReadFile(name, (char*)out, cap);
        if (n)
            return n;
    }
    return BootFsReadFile(name, out, cap);
}

void FsList(char* out, usize cap)
{
    if (!out || !cap)
        return;
    if (NtfsReady()) {
        NtfsList(out, cap);
        return;
    }
    BootFsList(out, cap);
}
