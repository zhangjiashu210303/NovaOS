#include "shell.h"
#include "gpu.h"
#include "gpu_drv.h"
#include "fs.h"
#include "volume.h"
#include "fat32.h"
#include "keyboard.h"
#include "mouse.h"
#include "tasking.h"
#include "taskmgr.h"
#include "heap.h"
#include "ntfs.h"
#include "pe.h"
#include "win32.h"
#include "audio.h"
#include "ata.h"
#include "idt.h"
#include "power.h"
#include "gfx3d.h"
#include "format.h"
#include "serial.h"
#include "sysmem.h"
#include "wm.h"
#include "wifi.h"
#include "wifi_80211.h"
#include "files.h"
#include "settings.h"
#include "startmenu.h"
#include "icons.h"
#include "drv.h"
#include "ramfs.h"
#include "virtio.h"
#include "d2d1.h"
#include "cpu.h"
#include "smp.h"
#include "glass.h"
#include "ring.h"
#include "nvp.h"
#include "ui.h"
#include "design.h"
#include "argus.h"
#include "html.h"
#include "browser_page.h"
#include "web.h"
#include "net.h"

static const int MAX_LINES = 64;
static const int LINE_CHARS = 128;
static char g_lines[MAX_LINES][LINE_CHARS];
static int g_lineCount = 0;
static char g_input[128];
static int g_inputLen = 0;
static u64 g_lastDraw = 0;
static u64 g_lastMinute = ~0ULL;    // tray clock resolution: one repaint/minute
static u64 g_commandCount = 0;
static int g_browserScroll = 0;
static HtmlBlock g_htmlBlocks[64];
static int g_htmlCount = 0;
static void content_click(int kind, int mx, int my);
static u8 g_prevButtons = 0;
static int g_mx = 960, g_my = 540;

static void append_line(const char* s)
{
    if (g_lineCount < MAX_LINES) {
        strcpy(g_lines[g_lineCount++], s);
        return;
    }
    for (int i = 1; i < MAX_LINES; ++i)
        for (int c = 0; c < LINE_CHARS; ++c)
            g_lines[i - 1][c] = g_lines[i][c];
    strcpy(g_lines[MAX_LINES - 1], s);
}

static void emit(const char* s)
{
    if (!s)
        return;
    const char* start = s;
    while (*s) {
        if (*s == '\n') {
            usize n = (usize)(s - start);
            if (n >= LINE_CHARS)
                n = LINE_CHARS - 1;
            char line[LINE_CHARS];
            memcpy(line, start, n);
            line[n] = 0;
            append_line(line);
            start = s + 1;
        }
        ++s;
    }
    if (*start)
        append_line(start);
}

void ShellPrint(const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    format_va(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    emit(buf);
    serial_puts(buf);
}

static void cpu_brand(char* out)
{
    CpuIdResult r;
    cpuid_ex(0x80000000, 0, &r);
    if (r.eax < 0x80000004u) {
        cpuid_ex(0, 0, &r);
        format(out, 48, "CPUID vendor %c%c%c%c", (char)(r.ebx & 0xFF),
               (char)((r.ebx >> 8) & 0xFF), (char)((r.ebx >> 16) & 0xFF),
               (char)((r.ebx >> 24) & 0xFF));
        return;
    }
    char* p = out;
    for (u32 leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
        cpuid_ex(leaf, 0, &r);
        u32 words[4] = { r.eax, r.ebx, r.ecx, r.edx };
        for (int w = 0; w < 4; ++w)
            for (int b = 0; b < 4; ++b) {
                char c = (char)((words[w] >> (8 * b)) & 0xFF);
                if (c)
                    *p++ = c;
            }
    }
    *p = 0;
}

static void cmd_help()
{
    emit("Commands:\n"
         "  help          this list\n"
         "  ls            list files (NTFS or boot ESP)\n"
         "  cat <file>    print a file (cat C:\\FILE.TXT reads a drive)\n"
         "  dir <drv>:    list a drive's root (e.g. dir C:)\n"
         "  disks         list all drives (FAT32/NTFS/ReFS/exFAT/CD/floppy)\n"
         "  wtest <path>  write+readback test on a drive (e.g. D:\\test.txt)\n"
         "  ntfswtest <drive>:\\<file>  in-place overwrite test (NTFS cluster write)\n"
         "  format <drv>  format a drive as FAT32 (destructive, e.g. format D:)\n"
         "  ntfsinfo      file system information\n"
         "  sysinfo       CPU / memory / GPU / audio\n"
         "  taskmgr       task manager (process table); /g GUI; /k <pid> end task\n"
         "  cpu           CPUID topology and L1/L2/L3 cache hierarchy\n"
         "  smp           multi-core status / parallel benchmark\n"
         "  crashtest     run five faulty NVP programs, prove isolation\n"
         "  drivers       PCI devices and registered drivers\n"
         "  net           network interface status\n"
         "  net arp <ip>  send an ARP request\n"
         "  net udp <ip> <port> <text>  send a UDP datagram\n"
         "  tcp <connect|send|recv|close>  real TCP socket\n"
         "  gpu           GPU driver and mode details\n"
         "  modes         list firmware GOP modes\n"
         "  tasks         task monitor\n"
         "  ring          IA-32e privilege ring probe (CPL0/1/2)\n"
         "  nvp           NovaOS Native Program (.NVP) format info\n"
         "  beep [hz]     play a tone on AC97\n"
         "  run <file>    run .NVP native, .EXE (PE64) or .CMD script\n"
         "  cmd <file>    run a .CMD/.BAT batch script\n"
         "  3d            open the 3D viewport\n"
         "  gui           open the terminal view\n"
         "  sys           open the system view\n"
         "  web           open the browser view\n"
         "  files         open the file manager\n"
         "  settings      open the Settings app\n"
         "  start         toggle the Start menu\n"
         "  desktop       show the desktop (minimise all)\n"
         "  virtio        list detected VirtIO devices\n"
         "  office        open Notepad Office (word processor)\n"
         "  paint         open Paint Studio (image editor)\n"
         "  notepad       open a plain-text editor\n"
         "  python [script.py]  run Python (RustPython)\n"
         "  pyedit        open the Python editor\n"
         "  ramfs         list writable RAM drive files\n"
         "  wifi          show Wi-Fi status\n"
         "  wifi scan     rescan access points\n"
         "  wifi list     list available networks\n"
         "  wifi info     show PCI adapter details\n"
         "  wifi selftest verify 802.11 frame codecs\n"
         "  wifi connect <ssid>   associate with an AP\n"
         "  wifi disconnect       leave the current AP\n"
         "  poweroff      ACPI shutdown\n"
         "  reboot        reset the machine\n"
         "  clear         clear terminal\n");
}

static void cmd_gpu()
{
    ShellPrint("Driver    : %s\n", GpuDriverName());
    ShellPrint("Mode      : native %ux%u, UI %ux%u, pitch %u B/row\n",
               GpuNativeWidth(), GpuNativeHeight(), GpuWidth(), GpuHeight(),
               GpuPitch());
    ShellPrint("Framebuffer: %p\n", (void*)(usize)GpuFbPhys());
    ShellPrint("Backends  : firmware GOP/LFB (universal 2D), Bochs stdvga, virtio-gpu 2D\n");
    ShellPrint("VirtIO    : %s\n", VirtioGpuReady() ? "active" : "idle");
    ShellPrint("Config    : GPU.CFG on NTFS or boot ESP; driver=auto|gop|stdvga|virtio|lfb\n");
    ShellPrint("Limit     : no 3D acceleration, no per-vendor kernel mode-setting\n");
}

static void cmd_sysinfo()
{
    char cpu[96];
    cpu_brand(cpu);
    ShellPrint("CPU       : %s\n", cpu);
    ShellPrint("Memory    : %u MB total, %u / %u KB heap used\n",
               SystemMemoryMb(), (u32)(HeapUsed() / 1024),
               (u32)(HeapCapacity() / 1024));
    ShellPrint("GPU       : %s, native %ux%u, UI %ux%u\n",
               GpuDriverName(), GpuNativeWidth(), GpuNativeHeight(),
               GpuWidth(), GpuHeight());
    ShellPrint("Sound     : %s\n", AudioReady() ? AudioDeviceName() : "none");
    ShellPrint("Storage   : %s\n", AtaDriveModel());
    ShellPrint("File system: %s\n", FsSource());
    ShellPrint("Scheduler : %d tasks, %llu ticks\n", TaskCount(),
               (unsigned long long)TimerTicks());
}

static void cmd_ring()
{
    ShellPrint("Current privilege level: CPL%u\n", RingCurrentCpl());
    ShellPrint("IA-32e: 0xFF ring0 code/data, 0xFA/DPL3, 0xDA/DPL2, 0xBA/DPL1\n");
    ShellPrint("Switch: IRETQ to outer DPL, INT 0x80 (DPL3) trap gate back to R0\n\n");

    for (int ring = 1; ring <= 2; ++ring) {
        RingProbeResult benign;
        RingProbe(ring, false, &benign);
        ShellPrint("CPL%u benign  : entered=%s observed=CPL%u syscall=CPL%u  %s\n",
                   ring, benign.entered ? "yes" : "NO ",
                   benign.observedCpl, benign.syscallCpl,
                   (benign.entered && benign.syscallOk) ? "PASS" : "FAIL");

        RingProbeResult fault;
        RingProbe(ring, true, &fault);
        ShellPrint("CPL%u CLI test : fault vector=%u at CPL%u  %s\n",
                   ring, fault.faultVector, fault.faultCpl,
                   fault.isolationOk ? "PASS (#GP, CPL>0 cannot cli)"
                                     : "FAIL");
    }
    ShellPrint("\nA CPL0-only CLI is rejected with #GP inside ring1/2,\n"
               "proving these are real hardware privilege levels.\n");
}

static void cmd_cpu()
{
    CpuProbe();
    char buf[320];
    emit("CPU topology (CPUID)\n");
    format(buf, sizeof(buf), "  brand      %s\n", CpuBrand());
    emit(buf);
    format(buf, sizeof(buf), "  vendor     %s\n", CpuVendor());
    emit(buf);
    format(buf, sizeof(buf), "  family %d model %d stepping %d\n",
           CpuFamily(), CpuModel(), CpuStepping());
    emit(buf);
    format(buf, sizeof(buf), "  %d physical core(s), %d logical processor(s)\n",
           CpuPhysicalCount(), CpuLogicalCount());
    emit(buf);
    format(buf, sizeof(buf), "  line size  %u B\n", CpuCacheLineSize());
    emit(buf);
    emit("Cache hierarchy (leaf 4 / 0x8000001D)\n");
    for (int i = 0; i < CpuCacheCount(); ++i) {
        const CpuCache* c = CpuCacheAt(i);
        if (!c)
            break;
        const char* kind = c->kind == 1 ? "data" : c->kind == 2 ? "instr" : "unified";
        char assoc[16];
        if (c->ways)
            format(assoc, sizeof(assoc), "%u-way", (u32)c->ways);
        else
            format(assoc, sizeof(assoc), "full");
        format(buf, sizeof(buf),
               "  L%u %-7s %6u KiB  %6s  %3u B line  shared by %u\n",
               (u32)c->level, kind, c->sizeKB, assoc,
               (u32)c->lineSize, (u32)c->sharedBy);
        emit(buf);
    }
    CpuSummary(buf, sizeof(buf));
    format(buf + 200, 100, "  summary    %s\n", buf);
    emit(buf + 200);
}

static void cmd_smp(const char* arg)
{
    char buf[256];
    SmpInfo(buf, sizeof(buf));
    emit(buf);

    bool bench = arg && strcmp(arg, "bench") == 0;
    if (!bench) {
        emit("  run 'smp bench' for the parallel and cache measurements\n");
        return;
    }
    emit("Running benchmark...\n");
    SmpBenchResult r;
    if (!SmpBenchmark(&r)) {
        emit("smp: out of memory\n");
        return;
    }
    format(buf, sizeof(buf), "  buffer      %u KiB in %u KiB chunks\n",
           r.bytes / 1024, r.blockBytes / 1024);
    emit(buf);
    format(buf, sizeof(buf), "  serial      1 core    %llu cycles\n", r.serialCycles);
    emit(buf);
    format(buf, sizeof(buf), "  parallel    %d core(s) %llu cycles\n",
           r.coresUsed, r.parallelCycles);
    emit(buf);
    if (r.parallelCycles) {
        u32 x100 = (u32)((r.serialCycles * 100) / r.parallelCycles);
        format(buf, sizeof(buf), "  speedup     %u.%02ux\n", x100 / 100, x100 % 100);
        emit(buf);
    }
    format(buf, sizeof(buf), "  ap wakes    %u (inter-processor interrupts)\n",
           SmpApWakeCount());
    emit(buf);
    format(buf, sizeof(buf), "  checksum    %llx\n", r.checksum);
    emit(buf);
    emit("Cache behaviour (same buffer, same number of loads)\n");
    format(buf, sizeof(buf), "  streaming   %llu cycles\n", r.streamCycles);
    emit(buf);
    format(buf, sizeof(buf), "  blocked     %llu cycles (tile sized to L1/L2)\n",
           r.blockedCycles);
    emit(buf);
    format(buf, sizeof(buf), "  strided     %llu cycles (one qword per 4 KiB)\n",
           r.stridedCycles);
    emit(buf);
}

static void cmd_crashtest()
{
    static const char* kCases[][2] = {
        { "\\NOVAOS\\CNULL.NVP", "null pointer write" },
        { "\\NOVAOS\\CDIV0.NVP", "integer divide by zero" },
        { "\\NOVAOS\\CUD2.NVP",  "invalid opcode" },
        { "\\NOVAOS\\CSTK.NVP",  "unbounded recursion" },
        { "\\NOVAOS\\CGDT.NVP",  "system descriptor load" },
    };
    int runs = 0;
    for (int i = 0; i < 5; ++i) {
        ShellPrint("crashtest %d/5: %s\n", i + 1, kCases[i][1]);
        int rc = NvpRunFile(kCases[i][0]);
        ShellPrint("crashtest: loader returned %d, kernel alive\n", rc);
        ++runs;
    }
    ShellPrint("crashtest: %d faulty programs contained, shell still running\n",
               runs);
    ShellPrint("crashtest: heap %u/%u KiB, %d tasks\n",
               (u32)(HeapUsed() / 1024), (u32)(HeapCapacity() / 1024),
               TaskCount());
}

static void cmd_nvp()
{
    ShellPrint("NVP - NovaOS Native Program\n");
    ShellPrint("  format: custom 8-byte magic (NVOSPRG), %u-byte header\n",
               (u32)NVP_HEADER_SIZE);
    ShellPrint("  image : flat, position-independent; entry receives NvpApi*\n");
    ShellPrint("  links : no MZ/PE header, no imports, no DLL, no CRT, no Win32\n");
    ShellPrint("  build : assemble raw x86-64, wrap with tools/mknvp.py, then\n");
    ShellPrint("          run HELLO.NVP\n");
}

static void run_command(const char* line);
static void run_exec(const char* spec);

static void run_command(const char* line)
{
    ++g_commandCount;
    char cmd[32] = { 0 };
    int i = 0;
    while (line[i] && line[i] != ' ' && i < 31) {
        cmd[i] = line[i];
        ++i;
    }
    while (line[i] == ' ')
        ++i;
    const char* arg = line + i;

    if (!cmd[0])
        return;
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0)
        cmd_help();
    else if (strcmp(cmd, "ls") == 0) {
        char out[2048];
        FsList(out, sizeof(out));
        emit(out);
    } else if (strcmp(cmd, "cat") == 0) {
        char out[4096];
        usize n = 0;
        if (arg && arg[0] && arg[1] == ':' && VolByLetter(arg[0]))
            n = VolRead(arg[0], arg, out, sizeof(out));
        else
            n = FsReadFile(arg, out, sizeof(out));
        if (n)
            emit(out);
        else
            ShellPrint("cat: cannot read '%s'\n", arg);
    } else if (strcmp(cmd, "dir") == 0) {
        // List a drive's root via the volume manager: "dir C:" or "dir C:\".
        if (!arg || !arg[0] || arg[1] != ':') {
            ShellPrint("usage: dir <letter>:   e.g. dir C:\n");
        } else {
            const Volume* v = VolByLetter(arg[0]);
            if (!v) ShellPrint("dir: no such drive %c:\n", arg[0]);
            else {
                char names[64][64]; u64 sizes[64]; u8 dirs[64];
                int n = VolList(arg[0], names, sizes, dirs, 64);
                ShellPrint("Volume %c: (%s), %d entries\n", arg[0],
                           v->fsType == FS_FAT32 ? "FAT32" :
                           v->fsType == FS_FLOPPY ? "FAT12" :
                           v->fsType == FS_NTFS ? "NTFS" :
                           v->fsType == FS_ISO9660 ? "ISO9660" :
                           v->fsType == FS_REFS ? "ReFS" :
                           v->fsType == FS_EXFAT ? "exFAT" :
                           v->fsType == FS_RAM ? "RAM" :
                           v->fsType == FS_BOOTFS ? "ESP" : "FS", n);
                for (int i = 0; i < n; ++i)
                    ShellPrint("  %s%s  %u\n", dirs[i] ? "  <DIR> " : "        ",
                               names[i], (u32)sizes[i]);
            }
        }
    } else if (strcmp(cmd, "disks") == 0) {
        char letters[32]; u8 types[32]; char models[32][48];
        int n = FsListDrives(letters, types, models, 32);
        ShellPrint("Drives detected: %d\n", n);
        ShellPrint("  Drv  Filesystem   Writable  Device\n");
        const char* fsn[] = {"?", "FAT32", "NTFS", "ReFS", "exFAT", "ISO9660", "FAT12", "ESP", "RAM"};
        for (int i = 0; i < n; ++i) {
            const Volume* v = VolInfo(i);
            const char* fs = (types[i] < 9) ? fsn[types[i]] : "?";
            ShellPrint("  %c:   %-10s  %-8s  %s\n", letters[i], fs,
                       v->writable ? "yes" : "no", models[i]);
        }
        if (!n) ShellPrint("  (no storage devices detected)\n");
    } else if (strcmp(cmd, "wtest") == 0) {
        if (!arg || !*arg) {
            ShellPrint("usage: wtest <path>   e.g. wtest N:\\hello.txt\n");
        } else {
            const char* payload = "NovaOS real disk write/readback OK\n";
            u32 len = (u32)strlen(payload);
            bool ok = FsWriteFile(arg, payload, len);
            ShellPrint("wtest: write '%s' -> %s\n", arg, ok ? "OK" : "FAILED");
            if (ok) {
                char buf[256];
                memset(buf, 0, sizeof(buf));
                usize got = FsFileSizeV(arg);
                usize rd = VolRead(arg[0], arg, buf, sizeof(buf) - 1);
                buf[rd < sizeof(buf) ? rd : sizeof(buf) - 1] = 0;
                ShellPrint("wtest: size=%u readback=%u bytes: %s\n",
                           (u32)got, (u32)rd, rd ? buf : "(empty)");
                ShellPrint("wtest: %s\n", (rd == len && memcmp(buf, payload, len) == 0)
                           ? "PASS (readback matches)" : "FAIL (mismatch)");
            }
        }
    } else if (strcmp(cmd, "ntfswtest") == 0) {
        // In-place overwrite of an existing (non-resident) file on any volume,
        // used to prove real NTFS cluster writes.  Usage: ntfswtest E:\WRITETEST.TXT
        if (!arg || !arg[0] || arg[1] != ':') {
            ShellPrint("usage: ntfswtest <letter>:\\<existing-file>\n");
        } else {
            const char* payload =
                "NovaOS REAL NTFS CLUSTER WRITE - this content was written "
                "in-place into already-allocated MFT data runs by NovaOS and "
                "can be verified from Linux ntfs-3g. 0123456789 END\n";
            u32 len = (u32)strlen(payload);
            bool ok = VolWrite(arg[0], arg, payload, len);
            ShellPrint("ntfswtest: overwrite '%s' -> %s (%u bytes)\n",
                       arg, ok ? "OK" : "FAILED", len);
            if (ok) {
                char buf[512];
                memset(buf, 0, sizeof(buf));
                usize rd = VolRead(arg[0], arg, buf, sizeof(buf) - 1);
                buf[rd < sizeof(buf) ? rd : sizeof(buf) - 1] = 0;
                // In-place overwrite keeps the MFT valid-size (original file
                // was larger), so compare only the bytes we wrote.
                bool match = (rd >= len && memcmp(buf, payload, len) == 0);
                ShellPrint("ntfswtest: readback=%u bytes (wrote %u) %s\n", (u32)rd, len,
                           match ? "PASS (NTFS write verified)" : "FAIL (mismatch)");
            }
        }
    } else if (strcmp(cmd, "refsinfo") == 0) {
        if (!arg || !arg[0] || arg[1] != ':') {
            ShellPrint("usage: refsinfo <letter>:   e.g. refsinfo R:\n");
        } else {
            const Volume* v = VolByLetter(arg[0]);
            if (!v || v->fsType != FS_REFS)
                ShellPrint("refsinfo: %c: is not a ReFS volume\n", arg[0]);
            else {
                char info[1024];
                RefsInfo(&v->refs, info, sizeof(info));
                emit(info);
            }
        }
    } else if (strcmp(cmd, "format") == 0) {
        if (!arg || !*arg || arg[1] != ':') {
            ShellPrint("usage: format <letter>:   e.g. format D:\n");
        } else {
            const Volume* v = VolByLetter(arg[0]);
            if (!v) ShellPrint("format: no such drive %c:\n", arg[0]);
            else if (v->bd < 0) ShellPrint("format: %c: is a virtual drive\n", arg[0]);
            else {
                ShellPrint("format: formatting %c: as FAT32 (destructive)...\n", arg[0]);
                bool ok = Fat32Format(v->bd);
                ShellPrint("format: %s\n", ok ? "done" : "FAILED");
            }
        }
    } else if (strcmp(cmd, "ntfsinfo") == 0) {
        char out[1024];
        if (NtfsReady())
            NtfsInfo(out, sizeof(out));
        else
            FsList(out, sizeof(out));
        emit(out);
    }     else if (strcmp(cmd, "sysinfo") == 0)
        cmd_sysinfo();
    else if (strcmp(cmd, "cpu") == 0)
        cmd_cpu();
    else if (strcmp(cmd, "smp") == 0)
        cmd_smp(arg);
    else if (strcmp(cmd, "crashtest") == 0)
        cmd_crashtest();
    else if (strcmp(cmd, "ring") == 0)
        cmd_ring();
    else if (strcmp(cmd, "drivers") == 0) {
        char buf[2048];
        DrvInfo(buf, sizeof(buf));
        emit(buf);
    }
    else if (strcmp(cmd, "http") == 0) {
        if (!arg[0]) {
            ShellPrint("usage: http <host> [path]\r\n");
            return;
        }
        char host[96] = { 0 }, path[128] = { 0 };
        usize h = 0, p = 0;
        while (arg[h] && arg[h] != ' ' && h + 1 < sizeof(host)) {
            host[h] = arg[h];
            ++h;
        }
        while (arg[h] == ' ') ++h;
        while (arg[h] && p + 1 < sizeof(path)) path[p++] = arg[h++];
        char* body = (char*)kmalloc(8192, 16);
        if (!body) { ShellPrint("http: out of memory\r\n"); return; }
        if (NetHttpGet(host, path, body, 8192))
            emit(body);
        else
            ShellPrint("http: request failed\r\n");
        kfree(body);
    }
    else if (strcmp(cmd, "dns") == 0) {
        if (!arg[0]) {
            ShellPrint("usage: dns <hostname>\r\n");
            return;
        }
        u8 ip[4];
        if (NetDnsResolve(arg, ip))
            ShellPrint("%s -> %u.%u.%u.%u\r\n", arg, ip[0], ip[1], ip[2], ip[3]);
        else
            ShellPrint("dns: resolution failed\r\n");
    }
    else if (strcmp(cmd, "tcp") == 0) {
        static TcpConn sock;
        static bool used = false;
        const char* q = arg;
        char verb[24] = { 0 };
        usize vi = 0;
        while (*q && *q != ' ' && vi + 1 < sizeof(verb)) verb[vi++] = *q++;
        while (*q == ' ') ++q;
        if (strcmp(verb, "connect") == 0) {
            char target[64] = { 0 };
            usize ti = 0;
            while (*q && *q != ' ' && ti + 1 < sizeof(target)) target[ti++] = *q++;
            while (*q == ' ') ++q;
            u16 port = 0;
            while (*q >= '0' && *q <= '9') port = (u16)(port * 10 + (u16)(*q++ - '0'));
            u8 ip[4] = { 10, 0, 2, 2 };
            int parts = 0; u32 val = 0;
            for (const char* p = target; *p && parts < 4; ++p) {
                if (*p >= '0' && *p <= '9') val = val * 10 + (u32)(*p - '0');
                else { ip[parts++] = (u8)val; val = 0; }
            }
            if (parts < 4) ip[parts] = (u8)val;
            if (!port) port = 80;
            used = NetTcpConnect(ip, port, &sock);
            ShellPrint("tcp: connect %u.%u.%u.%u:%u %s (state %s)\\r\\n",
                       ip[0], ip[1], ip[2], ip[3], (u32)port,
                       used ? "ok" : "failed", NetTcpState(&sock));
        } else if (strcmp(verb, "send") == 0) {
            if (!used || sock.state != TCP_ESTABLISHED) {
                ShellPrint("tcp: no established connection\\r\\n");
            } else {
                usize n = strlen(q);
                usize sent = NetTcpSend(&sock, (const u8*)q, n);
                ShellPrint("tcp: sent %u/%u bytes\\r\\n", (u32)sent, (u32)n);
            }
        } else if (strcmp(verb, "recv") == 0) {
            if (!used) { ShellPrint("tcp: no connection\\r\\n"); }
            else {
                char buf[1024];
                usize n = NetTcpRecv(&sock, (u8*)buf, sizeof(buf) - 1, 30);
                buf[n] = 0;
                ShellPrint("tcp: recv %u bytes: %s\\r\\n", (u32)n, buf);
            }
        } else if (strcmp(verb, "close") == 0) {
            if (used) NetTcpClose(&sock);
            used = false;
            ShellPrint("tcp: closed\\r\\n");
        } else {
            ShellPrint("tcp: state %s\\r\\n", used ? NetTcpState(&sock) : "closed");
        }
    }
    else if (strcmp(cmd, "net") == 0) {
        if (strcmp(arg, "arp") == 0 || strcmp(arg, "udp") == 0) {
            char target[32] = { 0 };
            usize ti = 0;
            const char* q = arg;
            while (*q && *q != ' ') ++q;
            while (*q == ' ') ++q;
            while (*q && *q != ' ' && ti + 1 < sizeof(target)) target[ti++] = *q++;
            u8 ip[4] = { 10, 0, 2, 2 };
            int parts = 0;
            const char* p = target;
            u32 val = 0;
            while (*p && parts < 4) {
                if (*p >= '0' && *p <= '9') val = val * 10 + (u32)(*p++ - '0');
                else { ip[parts++] = (u8)val; val = 0; ++p; }
            }
            if (parts < 4) ip[parts] = (u8)val;
            while (*q == ' ') ++q;
            if (strcmp(arg, "arp") == 0) {
                ShellPrint("ARP request to %u.%u.%u.%u: %s\n", ip[0], ip[1], ip[2], ip[3],
                           NetArpRequest(ip) ? "sent" : "failed");
            } else {
                u32 port = 0;
                while (*q >= '0' && *q <= '9') port = port * 10 + (u32)(*q++ - '0');
                while (*q == ' ') ++q;
                usize n = strlen(q);
                if (n > 1000) n = 1000;
                ShellPrint("UDP to %u.%u.%u.%u:%u: %s\n", ip[0], ip[1], ip[2], ip[3],
                           (unsigned)port,
                           NetUdpSend(ip, 40000, (u16)port, (const u8*)q, n) ? "sent" : "failed");
            }
        } else {
            char buf[1024];
            NetStatus(buf, sizeof(buf));
            emit(buf);
        }
    }
    else if (strcmp(cmd, "gpu") == 0)
        cmd_gpu();
    else if (strcmp(cmd, "modes") == 0) {
        ShellPrint("GOP modes (chosen = %d):\n", GopModeChosen());
        for (int i = 0; i < GopModeCount(); ++i) {
            u32 mw = 0, mh = 0, mf = 0;
            GopModeAt(i, &mw, &mh, &mf);
            ShellPrint("  %s%2d: %ux%u fmt=%u\n",
                       i == GopModeChosen() ? "*" : " ", i, mw, mh, mf);
        }
        if (GopModeCount() == 0)
            ShellPrint("  (no firmware mode list; native driver)\n");
    }
    else if (strcmp(cmd, "tasks") == 0) {
        char out[1024];
        SchedulerDump(out, sizeof(out));
        emit(out);
    } else if (strcmp(cmd, "taskmgr") == 0) {
        if (arg && strcmp(arg, "/g") == 0) {
            // The shell repaints the desktop every frame, so a one-shot GPU
            // window would be overwritten.  Render the manager panel into the
            // terminal instead (visible and stable); TaskMgrGui remains for
            // future window-manager integration.
            char out[2048];
            TaskMgrReport(out, sizeof(out));
            emit(out);
        } else if (arg && strncmp(arg, "/k", 2) == 0) {
            const char* p = arg + 2;
            while (*p == ' ') ++p;
            u64 id = 0;
            while (*p >= '0' && *p <= '9') { id = id * 10 + (u64)(*p - '0'); ++p; }
            if (!id) ShellPrint("taskmgr: usage: taskmgr /k <pid>\n");
            else ShellPrint("taskmgr: terminate pid=%llu -> %s\n",
                            (unsigned long long)id,
                            TaskTerminate(id) ? "OK" : "FAILED");
        } else {
            char out[2048];
            TaskMgrReport(out, sizeof(out));
            emit(out);
        }
    } else if (strcmp(cmd, "beep") == 0) {
        u32 hz = 440;
        if (arg[0]) {
            u32 v = 0;
            while (*arg >= '0' && *arg <= '9')
                v = v * 10 + (u32)(*arg++ - '0');
            if (v)
                hz = v;
        }
        AudioBeep(hz, 300);
        ShellPrint("AC97 tone: %u Hz\n", hz);
    }     else if (strcmp(cmd, "3d") == 0)
        WmOpen(WM_3D);
    else if (strcmp(cmd, "gui") == 0 || strcmp(cmd, "term") == 0)
        WmOpen(WM_TERMINAL);
    else if (strcmp(cmd, "sys") == 0)
        WmOpen(WM_SYSTEM);
    else if (strcmp(cmd, "argus") == 0) {
        ArgusReset();
        WmOpen(WM_ARGUS);
    }
    else if (strcmp(cmd, "web") == 0 || strcmp(cmd, "browser") == 0) {
        WebLoad(arg && *arg ? arg : "");
        WmOpen(WM_BROWSER);
    }
    else if (strcmp(cmd, "files") == 0 || strcmp(cmd, "explorer") == 0)
        WmOpen(WM_FILES);
    else if (strcmp(cmd, "settings") == 0 || strcmp(cmd, "setting") == 0)
        WmOpen(WM_SETTINGS);
    else if (strcmp(cmd, "start") == 0)
        StartMenuToggle();
    else if (strcmp(cmd, "desktop") == 0)
        WmShowDesktop();
    else if (strcmp(cmd, "virtio") == 0) {
        if (VirtioCount() == 0)
            emit("VirtIO: none detected");
        for (int i = 0; i < VirtioCount(); ++i) {
            char b[160];
            format(b, sizeof(b), "  %s", VirtioLine(i));
            emit(b);
        }
        char g[160];
        format(g, sizeof(g), "  virtio-gpu: %s%s", VirtioGpuStatus(),
               VirtioGpuReady() ? " (scanout active)" : "");
        emit(g);
    }
    else if (strcmp(cmd, "office") == 0 || strcmp(cmd, "word") == 0)
        run_exec("OFFICE.EXE");
    else if (strcmp(cmd, "paint") == 0 || strcmp(cmd, "ps") == 0)
        run_exec("PAINT.EXE");
    else if (strcmp(cmd, "notepad") == 0)
        run_exec("NOTEPAD.EXE");
    else if (strcmp(cmd, "python") == 0 || strcmp(cmd, "py") == 0) {
        if (arg[0]) ShellLaunchApp("PYTHON.EXE", arg);
        else run_exec("PYTHON.EXE");
    }
    else if (strcmp(cmd, "pyedit") == 0 || strcmp(cmd, "pyeditor") == 0)
        run_exec("PYEDIT.EXE");
    else if (strcmp(cmd, "pylib") == 0)
        Win32PylibInfo();
    else if (strcmp(cmd, "fstrace") == 0) {
        // Trace the next N filesystem answers the Win32 shim gives, so a
        // failing import can be diagnosed without a serial port.
        int n = 64;
        if (arg[0]) {
            int v = 0;
            for (int i = 0; arg[i] >= '0' && arg[i] <= '9'; ++i)
                v = v * 10 + (arg[i] - '0');
            if (v > 0)
                n = v;
        }
        Win32FsTraceEnable(n);
        ShellPrint("fstrace: logging %d calls\n", n);
    }
    else if (strcmp(cmd, "ramfs") == 0) {
        int n = RamFsCount();
        ShellPrint("RAM drive: %d file(s)\n", n);
        for (int i = 0; i < n && i < 64; ++i)
            ShellPrint("  %-28s %8u bytes\n", RamFsName(i), RamFsSize(i));
    }
    else if (strcmp(cmd, "wifi") == 0 && strcmp(arg, "selftest") == 0) {
        char buf[256];
        Wifi80211Selftest(buf, sizeof(buf));
        ShellPrint("%s\r\n", buf);
    }
    else if (strcmp(cmd, "wifi") == 0) {
        if (strcmp(arg, "scan") == 0) {
            int n = WifiScan();
            ShellPrint("Wi-Fi: %d networks found\n", n);
        } else if (strcmp(arg, "info") == 0) {
            int nd = WifiDeviceCount();
            ShellPrint("Wi-Fi adapters: %d\n", nd);
            for (int i = 0; i < nd; ++i) {
                const WifiDevice* d = WifiDeviceAt(i);
                ShellPrint("  %s [%04x:%04x] %02x:%02x.%d class=%06x\n",
                           d->name, (u32)d->vendor, (u32)d->device,
                           (u32)d->bus, (u32)d->slot, (u32)d->func,
                           (u32)d->classCode);
                ShellPrint("    MMIO=%p IRQ=%u %s\n",
                           (void*)(usize)d->mmioBase, (u32)d->irqLine,
                           d->enabled ? "On" : "Off");
            }
            if (!nd)
                ShellPrint("  none (no wireless PCI card)\n");
        } else if (strcmp(arg, "list") == 0) {
            int n = WifiNetworkCount();
            ShellPrint("Wi-Fi: %d networks\n", n);
            for (int i = 0; i < n; ++i) {
                const WifiNetwork* net = WifiNetworkAt(i);
                ShellPrint("  %c %-20s ch%-3d %s %d/4\n",
                           net->connected ? '*' : ' ', net->ssid,
                           net->channel, net->secured ? "WPA" : "OPEN",
                           net->signal);
            }
        } else if (strncmp(arg, "connect", 7) == 0 &&
                   (arg[7] == 0 || arg[7] == ' ')) {
            const char* ssid = arg + 7;
            while (*ssid == ' ') ++ssid;
            if (!*ssid)
                ShellPrint("usage: wifi connect <ssid>\n");
            else if (WifiConnect(ssid, nullptr))
                ShellPrint("Wi-Fi: connected to '%s'\n", ssid);
            else
                ShellPrint("Wi-Fi: network '%s' not found\n", ssid);
        } else if (strcmp(arg, "disconnect") == 0) {
            WifiDisconnect();
            ShellPrint("Wi-Fi: disconnected\n");
        } else {
            char status[256];
            WifiStatusText(status, sizeof(status));
            ShellPrint("Wi-Fi: %s\n", status);
            if (WifiIsConnected())
                ShellPrint("  SSID %s, signal %d/4\n", WifiCurrentSsid(),
                           WifiSignalBars());
            else
                ShellPrint("  Use 'wifi scan' and 'wifi list' to find networks.\n");
        }
    }
    else if (strcmp(cmd, "poweroff") == 0 || strcmp(cmd, "shutdown") == 0)
        PowerShutdown();
    else if (strcmp(cmd, "reboot") == 0)
        PowerReboot();
    else if (strcmp(cmd, "clear") == 0)
        g_lineCount = 0;
    else if (strcmp(cmd, "echo") == 0)
        emit(arg);
    else if (strcmp(cmd, "time") == 0)
        ShellPrint("uptime: %llu ticks (%u.%u s)\n",
                   (unsigned long long)TimerTicks(), (u32)(TimerTicks() / 100), (u32)(TimerTicks() % 100));
    else if (strcmp(cmd, "run") == 0 || strcmp(cmd, "exec") == 0)
        run_exec(arg);
    else if (strcmp(cmd, "nvp") == 0)
        cmd_nvp();
    else if (strcmp(cmd, "cmd") == 0 || strcmp(cmd, "batch") == 0) {
        if (arg[0])
            run_exec(arg);
        else
            emit("usage: cmd <file.cmd> [args]   run <file.exe|file.cmd>\n");
    }
    else
        ShellPrint("%s: command not found. Type 'help'.\n", cmd);
}

// ---------------------------------------------------------------------------
// Batch (.CMD) interpreter and PE program launcher
// ---------------------------------------------------------------------------
static char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool ends_with_ci(const char* s, const char* suffix)
{
    usize n = strlen(s), m = strlen(suffix);
    if (m > n)
        return false;
    for (usize i = 0; i < m; ++i)
        if (lower_ascii(s[n - m + i]) != lower_ascii(suffix[i]))
            return false;
    return true;
}

static bool starts_with_ci(const char* s, const char* pre)
{
    while (*pre) {
        if (lower_ascii(*s) != lower_ascii(*pre))
            return false;
        ++s;
        ++pre;
    }
    return true;
}

static bool word_is(const char* s, const char* w)
{
    if (!starts_with_ci(s, w))
        return false;
    char c = s[strlen(w)];
    return c == 0 || c == ' ' || c == '\t';
}

static void batch_expand(const char* src, char* dst, usize cap, char** argv, int argc)
{
    usize o = 0;
    while (*src && o + 1 < cap) {
        if (*src == '%') {
            char c = src[1];
            if (c == '*') {
                for (int a = 1; a < argc && o + 1 < cap; ++a) {
                    if (a > 1 && o + 1 < cap)
                        dst[o++] = ' ';
                    const char* s = argv[a];
                    while (*s && o + 1 < cap)
                        dst[o++] = *s++;
                }
                src += 2;
                continue;
            }
            if (c >= '0' && c <= '9') {
                int idx = c - '0';
                if (idx < argc) {
                    const char* s = argv[idx];
                    while (*s && o + 1 < cap)
                        dst[o++] = *s++;
                }
                src += 2;
                continue;
            }
            if (c == '%') {
                dst[o++] = '%';
                src += 2;
                continue;
            }
        }
        dst[o++] = *src++;
    }
    dst[o] = 0;
}

static int g_batchDepth = 0;
static char g_batchBuf[2][16384];

static void run_batch_file(const char* path, const char* argstr);

static void run_exec(const char* spec)
{
    if (!spec || !spec[0]) {
        emit("usage: run <file.exe|file.cmd> [args]\n");
        return;
    }
    char path[64];
    int i = 0;
    while (spec[i] && spec[i] != ' ' && i < 63) {
        path[i] = spec[i];
        ++i;
    }
    path[i] = 0;
    while (spec[i] == ' ')
        ++i;
    const char* args = spec + i;

    // NovaOS native programs are identified by extension and by their own
    // magic; they never enter the PE/Win32 code path.
    if (ends_with_ci(path, ".NVP")) {
        NvpRunFile(path);
        return;
    }
    if (ends_with_ci(path, ".EXE")) {
        PeRunFile(path);
        return;
    }
    if (ends_with_ci(path, ".CMD") || ends_with_ci(path, ".BAT")) {
        run_batch_file(path, args);
        return;
    }

    // Unknown extension: sniff the on-disk signature.  NVP is tested first so
    // a native image can never be misrouted into PeRunFile.
    if (FsFileSize(path) >= 8) {
        u8 sig[8];
        usize n = FsReadFile(path, (char*)sig, sizeof(sig));
        if (n >= 8 && NvpIsImage(sig, n)) {
            NvpRunFile(path);
            return;
        }
        if (n >= 2 && sig[0] == 'M' && sig[1] == 'Z') {
            PeRunFile(path);
            return;
        }
    }
    run_batch_file(path, args);
}

static void run_batch_file(const char* path, const char* argstr)
{
    if (g_batchDepth >= 2) {
        emit("cmd: nesting too deep\n");
        return;
    }
    usize size = FsFileSize(path);
    if (!size) {
        ShellPrint("cmd: '%s' not found or empty\n", path);
        return;
    }
    if (size >= sizeof(g_batchBuf[0])) {
        ShellPrint("cmd: '%s' is too large\n", path);
        return;
    }
    char* buf = g_batchBuf[g_batchDepth];
    usize got = FsReadFile(path, buf, sizeof(g_batchBuf[0]));
    if (!got) {
        ShellPrint("cmd: cannot read '%s'\n", path);
        return;
    }
    buf[got] = 0;

    // argv[0] = script path, then split the argument string.
    char* argv[16];
    int argc = 0;
    argv[argc++] = (char*)path;
    char argcopy[160];
    strncpy(argcopy, argstr ? argstr : "", sizeof(argcopy) - 1);
    argcopy[sizeof(argcopy) - 1] = 0;
    char* q = argcopy;
    while (*q && argc < 16) {
        while (*q == ' ')
            ++q;
        if (!*q)
            break;
        argv[argc++] = q;
        while (*q && *q != ' ')
            ++q;
        if (*q)
            *q++ = 0;
    }

    // Split the script into lines in place.
    char* lines[256];
    int lineCount = 0;
    for (char* p = buf; *p && lineCount < 256;) {
        lines[lineCount++] = p;
        while (*p && *p != '\n')
            ++p;
        if (*p == '\n') {
            *p = 0;
            ++p;
        }
    }

    ++g_batchDepth;
    ShellPrint("cmd: running '%s'\n", path);
    bool echo = true;
    int pc = 0;
    while (pc < lineCount) {
        char* raw = lines[pc];
        usize len = strlen(raw);
        while (len && (raw[len - 1] == '\r' || raw[len - 1] == ' ' || raw[len - 1] == '\t'))
            raw[--len] = 0;
        char* line = raw;
        while (*line == ' ' || *line == '\t')
            ++line;

        bool suppress = false;
        if (*line == '@') {
            suppress = true;
            ++line;
        }
        if (!*line) {
            ++pc;
            continue;
        }
        if (word_is(line, "rem")) {
            ++pc;
            continue;
        }
        if (line[0] == ':') {
            ++pc;                       // label (single or double colon)
            continue;
        }

        if (starts_with_ci(line, "echo") &&
            (line[4] == 0 || line[4] == ' ' || line[4] == '\t' ||
             line[4] == '.' || line[4] == ':' || line[4] == ';' || line[4] == ',')) {
            const char* rest = line + 4;
            if (*rest == '.' || *rest == ':' || *rest == ';' || *rest == ',')
                ++rest;                 // "echo." prints a blank line
            while (*rest == ' ' || *rest == '\t')
                ++rest;
            if (starts_with_ci(rest, "off") && (rest[3] == 0 || rest[3] == ' ')) {
                echo = false;
                ++pc;
                continue;
            }
            if (starts_with_ci(rest, "on") && (rest[2] == 0 || rest[2] == ' ')) {
                echo = true;
                ++pc;
                continue;
            }
            char exp[256];
            batch_expand(rest, exp, sizeof(exp), argv, argc);
            ShellPrint("%s\n", exp);
            ++pc;
            continue;
        }

        if (word_is(line, "exit") || starts_with_ci(line, "exit /b"))
            break;

        if (word_is(line, "goto")) {
            const char* lab = line + 4;
            while (*lab == ' ' || *lab == '\t')
                ++lab;
            if (*lab == ':')
                ++lab;
            int found = -1;
            for (int k = 0; k < lineCount; ++k) {
                char* l = lines[k];
                while (*l == ' ' || *l == '\t')
                    ++l;
                if (*l != ':')
                    continue;
                ++l;
                if (*l == ':')
                    continue;
                if (strcmp(l, lab) == 0) {
                    found = k;
                    break;
                }
            }
            if (found < 0) {
                ShellPrint("cmd: label '%s' not found\n", lab);
                break;
            }
            pc = found;
            continue;
        }

        char exp[256];
        batch_expand(line, exp, sizeof(exp), argv, argc);
        if (echo && !suppress)
            ShellPrint("nova> %s\n", exp);
        run_command(exp);
        ++pc;
    }
    --g_batchDepth;
    ShellPrint("cmd: '%s' finished\n", path);
}

void ShellLaunchApp(const char* exe, const char* arg)
{
    if (!exe || !*exe) return;
    PeSetArg(arg ? arg : "");
    PeRunFile(exe);
}

void ShellInit()
{
    g_lineCount = 0;
    g_inputLen = 0;
    g_lastDraw = 0;
    g_commandCount = 0;
    // Install the default dark glass palette; Settings can swap to light.
    uiUseDarkPalette(design::accent());
    RamFsInit();
    // Seed a couple of starter documents so the file manager has writable
    // content to open on first boot.
    RamFsWriteText("README.TXT",
        "NovaOS 64-bit\n"
        "This file lives on the writable RAM drive.\n"
        "Open it with Notepad from the file manager.\n");
    WmInit((int)GpuWidth(), (int)GpuHeight());
    WifiInit();
    DrvInitAll();
    NetInit();
    VirtioInit();
    FilesInit();
    SettingsInit();
    StartMenuInit();
    g_htmlCount = HtmlParse(kBrowserHtml, g_htmlBlocks, 64);
    WmSetContentClick(content_click);
    emit("NovaOS 64  --  NASM + MSVC + QEMU\n");
    emit("GUI desktop online. Click the taskbar icons or type 'help'.\n");
    emit("Drag title bars to move windows; drag edges to resize.\n");
}

// ---------------------------------------------------------------------------
// Desktop layout
// ---------------------------------------------------------------------------
static int g_lw = 0, g_lh = 0;
static int g_fontH = 32, g_fontW = 16, g_lineH = 36, g_pad = 20;
static bool g_compact = false;
static u32* g_bg = nullptr;
static u32 g_bgW = 0, g_bgH = 0;

static void layout_init()
{
    g_lw = (int)GpuWidth();
    g_lh = (int)GpuHeight();
    g_compact = (g_lw < 1440);
    // Always use the crisp 8x16 bitmap face: Chinese then renders at its
    // native 16px width (square, never stretched) and the UI stays dense.
    GpuSetSmallFont(true);
    g_fontH = GpuTextHeight(1);
    g_fontW = GpuTextWidth("M", 1);
    g_pad = g_compact ? design::S2 : design::S5;
    g_lineH = g_fontH + 4;
}

// ---------------------------------------------------------------------------
// Window content renderers.  Each receives its window's client rectangle.
// ---------------------------------------------------------------------------
static void draw_terminal(int x, int y, int w, int h)
{
    int textX = x + g_pad + 4;
    int textY = y + g_pad + 2;
    int inputH = g_fontH + (g_compact ? 12 : 16);
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);
    int visible = (h - inputH - g_pad * 2) / g_lineH;
    if (visible < 1) visible = 1;
    int first = g_lineCount > visible ? g_lineCount - visible : 0;
    for (int i = first; i < g_lineCount; ++i) {
        GpuDrawText(g_lines[i], textX, textY + (i - first) * g_lineH,
                    design::text());
    }
    int promptY = y + h - inputH - g_pad / 2;
    if (promptY < textY) promptY = textY;
    GpuFillRoundRectAlpha(textX - 8, promptY - 4, w - 2 * g_pad, inputH,
                          design::S2, design::ink1(), 200);
    GpuDrawText("nova>", textX, promptY, design::textDim());
    char input[132];
    usize n = 0;
    for (int i = 0; i < g_inputLen && n < 120; ++i)
        input[n++] = g_input[i];
    input[n] = 0;
    int promptW = GpuTextWidth("nova>") + g_fontW;
    GpuDrawText(input, textX + promptW, promptY, design::text());
    if ((TimerTicks() / 25) & 1)
        GpuFillRect(textX + promptW + (int)n * g_fontW, promptY + 2,
                    design::S2, g_fontH - 4, design::accent());
    GpuResetClip();
}

// ---------------------------------------------------------------------------
// Widget grid: compact rounded cards, one metric per card.  The visual
// language is a dense widget board — a quiet card surface, a small label, one
// large value, and a tiny bar or sparkline where a trend is meaningful.
// Colours live inside the cards (content); the chrome stays neutral.
// ---------------------------------------------------------------------------
static u32 g_memHistory[24];
static u32 g_taskHistory[24];
static u64 g_widgetTick = ~0ULL;
static int g_widgetHistoryAt = 0;

static void widget_card(int x, int y, int w, int h, const char* label, u32 dot)
{
    GpuFillRoundRect(x, y, w, h, design::S3, design::ink2());
    GpuDrawRoundRectAlpha(x, y, w, h, design::S3, design::hairline(), 24, 1);
    if (dot)
        GpuFillCircle(x + w - design::S4, y + design::S4, 3, dot);
    GpuDrawText(label, x + design::S3, y + design::S2, design::textMuted());
}

static void widget_value(int x, int y, const char* value, int scale = 1,
                         int maxW = 0)
{
    // Values start below the small label.  Long subsystem strings are clipped
    // to the card so neighbouring cards never get painted over.
    char clipped[128];
    usize n = 0;
    const int limit = maxW > 0 ? maxW - design::S4 : 0;
    while (value[n] && n < sizeof(clipped) - 4) {
        clipped[n] = value[n];
        if (limit) {
            clipped[n + 1] = 0;
            if (GpuTextWidth(clipped, scale) > limit) {
                if (n > 3) {
                    clipped[n - 2] = '.';
                    clipped[n - 1] = '.';
                    clipped[n] = '.';
                    clipped[n + 1] = 0;
                } else {
                    clipped[n] = 0;
                }
                break;
            }
        }
        ++n;
    }
    clipped[n < sizeof(clipped) - 1 ? n : sizeof(clipped) - 1] = 0;
    GpuDrawText(clipped, x + design::S3, y + design::S3 + design::S3,
                design::text(), scale);
}

static void widget_bar(int x, int y, int w, int pct, u32 color)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    GpuFillRoundRect(x + design::S3, y, w - design::S4, design::S1,
                     design::S1 / 2, design::ink4());
    if (pct)
        GpuFillRoundRect(x + design::S3, y,
                         (w - design::S4) * pct / 100, design::S1,
                         design::S1 / 2, color);
}

static void widget_spark(int x, int y, int w, int h, const u32* values, int n,
                         u32 color)
{
    if (n < 2) return;
    int px = x + design::S3;
    int pw = w - design::S4;
    int lastY = 0;
    for (int i = 0; i < n; ++i) {
        int v = (int)values[i] > 100 ? 100 : (int)values[i];
        int yy = y + h - design::S2 - (h - design::S4) * v / 100;
        int xx = px + pw * i / (n - 1);
        if (i) GpuDrawLine(px + pw * (i - 1) / (n - 1), lastY, xx, yy, color);
        lastY = yy;
    }
}

static void draw_system_panel(int x, int y, int w, int h)
{
    char cpu[96];
    cpu_brand(cpu);
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);

    u64 tick = TimerTicks();
    if (tick - g_widgetTick >= 100 || g_widgetHistoryAt == 0) {
        g_widgetTick = tick;
        for (int i = 23; i > 0; --i) {
            g_memHistory[i] = g_memHistory[i - 1];
            g_taskHistory[i] = g_taskHistory[i - 1];
        }
        g_memHistory[0] = (u32)(HeapUsed() * 100 / HeapCapacity());
        g_taskHistory[0] = (u32)(TaskCount() * 8);
        ++g_widgetHistoryAt;
    }

    const int pad = design::S4;
    const int gap = design::S3;
    int cols = w >= 880 ? 4 : (w >= 560 ? 3 : 2);
    int wantRows = (h - pad * 2 + gap) / (design::S8 + gap + design::S4);
    if (wantRows < 3) wantRows = 3;
    if (wantRows > 8) wantRows = 8;
    int ch = (h - pad * 2 - gap * (wantRows - 1)) / wantRows;
    if (ch < 64) ch = 64;
    int cw = (w - pad * 2 - gap * (cols - 1)) / cols;
    int maxCards = cols * wantRows;
    int placed = 0;
    int col = 0;
    int yy = y + pad;
    int n = g_widgetHistoryAt < 24 ? g_widgetHistoryAt : 24;
    char buf[256];

    auto put = [&](const char* label, const char* value, u32 dot,
                   const u32* spark, u32 sparkColor) {
        if (placed >= maxCards) return;
        int cx = x + pad + col * (cw + gap);
        widget_card(cx, yy, cw, ch, label, dot);
        widget_value(cx, yy, value, 1, cw);
        if (spark)
            widget_spark(cx, yy + ch - design::S6, cw, design::S5,
                         spark, n, sparkColor);
        if (++col >= cols) { col = 0; yy += ch + gap; }
        ++placed;
    };

    // Clock: larger value, date underneath.
    {
        if (placed >= maxCards) goto done;
        int cx = x + pad + col * (cw + gap);
        widget_card(cx, yy, cw, ch, "Local time", design::accent());
        SystemTime now;
        SystemClockNow(&now);
        format(buf, sizeof(buf), "%02u:%02u:%02u", (u32)now.hour,
               (u32)now.minute, (u32)now.second);
        widget_value(cx, yy, buf, 1, cw);
        format(buf, sizeof(buf), "%04u/%02u/%02u", (u32)now.year,
               (u32)now.month, (u32)now.day);
        GpuDrawText(buf, cx + design::S3, yy + ch - g_fontH - design::S2,
                    design::textDim());
        if (++col >= cols) { col = 0; yy += ch + gap; }
        ++placed;
    }

    format(buf, sizeof(buf), "%u/%u MB", (u32)(HeapUsed() / 1024),
           (u32)(HeapCapacity() / 1024));
    put("Memory", buf, design::accent(), g_memHistory, design::accent());
    format(buf, sizeof(buf), "%d tasks", TaskCount());
    put("CPU", buf, design::good(), g_taskHistory, design::good());
    format(buf, sizeof(buf), "%ux%u", GpuNativeWidth(), GpuNativeHeight());
    put("Display", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%s", AudioReady() ? AudioDeviceName() : "none");
    put("Audio", buf, AudioReady() ? design::good() : design::textMuted(), nullptr, 0);
    format(buf, sizeof(buf), "%s", AtaDriveModel());
    put("Storage", buf[0] ? buf : "not detected", 0, nullptr, 0);
    format(buf, sizeof(buf), "%s", FsSource());
    put("File system", buf, 0, nullptr, 0);
    WifiStatusText(buf, sizeof(buf));
    put("Network", buf, WifiIsConnected() ? design::good() : design::textMuted(),
        nullptr, 0);
    format(buf, sizeof(buf), "%llu s", (unsigned long long)(tick / 100));
    put("Uptime", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%s", GpuDriverName());
    put("GPU driver", buf, design::accent(), nullptr, 0);
    format(buf, sizeof(buf), "%ux%u UI", GpuWidth(), GpuHeight());
    put("UI surface", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%u MB RAM", SystemMemoryMb());
    put("Physical RAM", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%llu ticks", (unsigned long long)tick);
    put("Scheduler", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "ring 0 / long mode");
    put("Privilege", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%s", cpu);
    put("Processor", buf, 0, nullptr, 0);

    // Second screen of cards: firmware, drivers and live subsystem state.
    NetStatus(buf, sizeof(buf));
    put("Ethernet", buf[0] ? buf : "not detected", 0, nullptr, 0);
    DrvInfo(buf, sizeof(buf));
    put("Drivers", buf, 0, nullptr, 0);
    VirtioSummary(buf, sizeof(buf));
    put("VirtIO", buf, VirtioGpuReady() ? design::good() : design::textMuted(),
        nullptr, 0);
    format(buf, sizeof(buf), "%u MiB", (u32)(HeapUsed() / 1048576));
    put("Heap used", buf, design::accent(), nullptr, 0);
    format(buf, sizeof(buf), "%u MiB", (u32)(HeapCapacity() / 1048576));
    put("Heap limit", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "0x%p", (void*)(usize)GpuFbPhys());
    put("Framebuffer", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%u B/row", GpuPitch());
    put("Scanline pitch", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%d GOP modes", GopModeCount());
    put("Firmware modes", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "mode %d", GopModeChosen());
    put("Mode selected", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%s", FsReady() ? "ready" : "offline");
    put("File system", buf, FsReady() ? design::good() : design::bad(), nullptr, 0);
    put("RAM disk", RamFsReady() ? "ready" : "offline",
        RamFsReady() ? design::good() : design::bad(), nullptr, 0);
    format(buf, sizeof(buf), "%d lines", g_lineCount);
    put("Shell history", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%d windows", WmCount());
    put("Window manager", buf, 0, nullptr, 0);
    format(buf, sizeof(buf), "%d animations", uiAnyAnimating() ? 1 : 0);
    put("Animations", buf, 0, nullptr, 0);
    put("Night light", SettingsNightLight() ? "on" : "off",
        SettingsNightLight() ? design::warn() : 0, nullptr, 0);
    format(buf, sizeof(buf), "%llu cmds", (unsigned long long)g_commandCount);
    put("Commands", buf, 0, nullptr, 0);
    put("Power state", "no battery data", 0, nullptr, 0);

done:
    GpuResetClip();
}

static void draw_browser(int x, int y, int w, int h)
{
    static bool webReady = false;
    if (!webReady) { WebLoad(""); webReady = true; }

    int barH = g_fontH + (g_compact ? design::S2 : design::S4);
    GpuFillRoundRect(x + g_pad, y + g_pad, w - 2 * g_pad, barH,
                     design::S2, design::ink2());
    GpuDrawText(WebUrl(), x + g_pad + design::S2,
                y + g_pad + (barH - g_fontH) / 2, design::text());
    const char* tag = WebExternal() ? "HTML/CSS file" : "HTML/CSS";
    int tagW = GpuTextWidth(tag);
    GpuDrawText(tag, x + w - g_pad - tagW - design::S2,
                y + g_pad + (barH - g_fontH) / 2, design::textMuted());

    int cx = x + g_pad;
    int cy = y + g_pad + barH + 6;
    int cw = w - 2 * g_pad;
    int ch = h - (cy - y) - g_pad;
    if (cw < 64 || ch < 32) return;

    WebEnsureLayout(cw);
    int maxScroll = WebContentHeight() - ch;
    if (maxScroll < 0) maxScroll = 0;
    if (g_browserScroll > maxScroll) g_browserScroll = maxScroll;
    if (g_browserScroll < 0) g_browserScroll = 0;

    WebPaint(cx, cy, cw, ch, g_browserScroll);

    // Scrollbar.
    if (maxScroll > 0) {
        int trackX = cx + cw - 4;
        GpuFillRect(trackX, cy, 3, ch, design::ink2());
        int total = WebContentHeight();
        int th = ch * ch / total;
        if (th < 24) th = 24;
        int ty = cy + (ch - th) * g_browserScroll / maxScroll;
        GpuFillRect(trackX, ty, 3, th, design::accent());
    }
}

// Wi-Fi settings panel: device list, signal bars and clickable networks.
static int wifi_rows(int w, int h)
{
    (void)w;
    int row = g_compact ? 28 : 40;
    int rows = (h - 2 * g_pad - (g_compact ? 80 : 110)) / row;
    return rows > WifiNetworkCount() ? WifiNetworkCount() : rows;
}

static void draw_wifi(int x, int y, int w, int h, int mx, int my)
{
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);
    char status[256];
    WifiStatusText(status, sizeof(status));
    GpuDrawText(status, x + g_pad, y + g_pad, design::text());
    char line[256];
    if (WifiHardwarePresent()) {
        const WifiDevice* dev = WifiDeviceAt(0);
        format(line, sizeof(line), "Adapter: %s [%04x:%04x]", dev->name,
               (u32)dev->vendor, (u32)dev->device);
    } else {
        format(line, sizeof(line), "Adapter: none");
    }
    GpuDrawText(line, x + g_pad, y + g_pad + g_lineH, design::textDim());
    char assoc[128];
    if (WifiIsConnected())
        format(assoc, sizeof(assoc), "Connected: %s (%d/4)",
               WifiCurrentSsid(), WifiSignalBars());
    else
        format(assoc, sizeof(assoc), "Not connected");
    GpuDrawText(assoc, x + g_pad, y + g_pad + g_lineH * 2,
                WifiIsConnected() ? design::good() : design::textMuted());
    GpuFillRect(x + g_pad, y + g_pad + g_lineH * 3 - design::S1, w - 2 * g_pad, 1,
                design::ink3());

    int rowH = g_compact ? 28 : 40;
    int y0 = y + g_pad + g_lineH * 3 + design::S2;
    int rows = wifi_rows(w, h);
    for (int i = 0; i < rows; ++i) {
        const WifiNetwork* net = WifiNetworkAt(i);
        if (!net) break;
        int ry = y0 + i * rowH;
        bool hover = mx >= x + g_pad - 6 && mx < x + w - g_pad + 6 &&
                     my >= ry - 4 && my < ry + rowH - 6;
        if (net->connected)
            GpuFillRoundRect(x + g_pad - 8, ry - design::S1, w - 2 * g_pad + design::S4,
                             rowH - design::S1, design::S2, design::ink2());
        else if (hover)
            GpuFillRoundRect(x + g_pad - 8, ry - design::S1, w - 2 * g_pad + design::S4,
                             rowH - design::S1, design::S2, design::ink3());

        // Signal arcs.
        int sx = x + g_pad, sy = ry + (rowH - g_fontH) / 2 + g_fontH - 4;
        for (int b = 0; b < 4; ++b) {
            u32 col = b < net->signal ? design::accent() : design::ink3();
            int rr = 2 + b * 3;
            GpuDrawRect(sx - rr, sy - rr, rr * 2, rr, col, 1);
        }
        char label[80];
        format(label, sizeof(label), "%c %s", net->connected ? '*' : ' ', net->ssid);
        GpuDrawText(label, sx + design::S5, ry, design::text());
        char detail[32];
        format(detail, sizeof(detail), "%s ch%d", net->secured ? "WPA" : "OPEN",
               net->channel);
        int dw = GpuTextWidth(detail);
        GpuDrawText(detail, x + w - g_pad - dw, ry, design::textDim());
    }
    if (rows == 0) {
        GpuDrawText(WifiHardwarePresent()
                        ? "Adapter found - scan driver not implemented"
                        : "No wireless adapter installed",
                    x + g_pad, y0, design::textDim());
        GpuDrawText("Wi-Fi is unavailable on this system", x + g_pad,
                    y + h - g_fontH - g_pad / 2, design::textMuted());
    } else {
        GpuDrawText("Click a network to connect", x + g_pad,
                    y + h - g_fontH - g_pad / 2, design::textMuted());
    }
    GpuResetClip();
}

static void content_click(int kind, int mx, int my)
{
    if (kind == WM_FILES) {
        FilesClick(mx, my);
        return;
    }
    if (kind == WM_SETTINGS) {
        SettingsClick(mx, my);
        return;
    }
    if (kind == WM_ARGUS) {
        ArgusClick(kind, mx, my);
        return;
    }
    if (kind != WM_WIFI)
        return;
    int idx = WmIndexByKind(WM_WIFI);
    if (idx < 0)
        return;
    WmWindow* win = WmAt(idx);
    int inset = (g_lw < 1440 ? 8 : 12) - 2;
    int x = win->x + inset, y = win->y + WmTitleHeight();
    int w = win->w - 2 * inset, h = win->h - WmTitleHeight() - inset;
    int rowH = g_compact ? 26 : 38;
    int y0 = y + g_pad + g_lineH * 3 + 6;
    int rows = wifi_rows(w, h);
    for (int i = 0; i < rows; ++i) {
        if (my >= y0 - 4 + i * rowH && my < y0 - 4 + (i + 1) * rowH &&
            mx >= x && mx < x + w) {
            const WifiNetwork* net = WifiNetworkAt(i);
            if (net) {
                if (net->connected)
                    WifiDisconnect();
                else
                    WifiConnect(net->ssid, nullptr);
            }
            return;
        }
    }
}

static void paint_content(int kind, int x, int y, int w, int h, int mx, int my)
{
    if (kind == WM_WIFI)
        draw_wifi(x, y, w, h, mx, my);
    else if (kind == WM_TERMINAL)
        draw_terminal(x, y, w, h);
    else if (kind == WM_SYSTEM)
        draw_system_panel(x, y, w, h);
    else if (kind == WM_BROWSER)
        draw_browser(x, y, w, h);
    else if (kind == WM_FILES)
        FilesDraw(x, y, w, h, mx, my);
    else if (kind == WM_SETTINGS)
        SettingsDraw(x, y, w, h, mx, my);
    else if (kind == WM_ARGUS)
        ArgusDraw(x, y, w, h, mx, my);
    else if (kind == WM_3D) {
        float yaw = (float)((TimerTicks() / 3) & 63) * 0.09817f;
        float pitch = 0.45f + (float)((TimerTicks() / 7) & 31) * 0.0196f;
        Gfx3dRender(x + 2, y + 2, w - 4, h - 4, yaw, pitch);
        int boxH = g_fontH + (g_compact ? design::S2 : design::S3);
        GpuFillRoundRect(x + g_pad, y + h - boxH - g_pad, w - 2 * g_pad, boxH,
                         design::S2, design::ink1());
        char fps[128];
        format(fps, sizeof(fps), "Frames: %u   Z-buffer: on   %ux%u",
               Gfx3dFrames(), (u32)(w - 4), (u32)(h - 4));
        GpuDrawText(fps, x + g_pad + design::S2,
                    y + h - boxH - g_pad + (boxH - g_fontH) / 2,
                    design::textDim());
    }
}

// ---------------------------------------------------------------------------
// Taskbar: centred Windows-style icon strip + right-aligned tray.
// ---------------------------------------------------------------------------
struct TaskButton {
    int x, y, w, h;
    int kind;                           // WM_* or 100 = power, 101 = reboot
    const char* tip;
};

// Capsule navigation: each button eases between its icon-only width and an
// expanded width that reveals its label.  g_btnAnim[] is 0..256; only the draw
// path advances it, so click hit-testing always sees a stable, consistent rect.
#define TB_MAX 12
static int  g_btnAnim[TB_MAX] = { 0 };
static bool g_btnAnimating = false;
static const char* k_btnLabels[TB_MAX] = {
    "开始", "搜索", "终端", "文件", "设置", "浏览器", "Wi-Fi", "监视器", "Argus", "3D", "电源"
};

// Shared dock geometry.  Layout, drawing and hit-testing all read this so a
// click always lands on the glyph the user sees.
struct DockGeom {
    int barH, pillY, pillH, padX, tile, gap, sep;
    int x0, x1;                       // dock pill left / right edges
};
static DockGeom g_dock = { 0 };

// Grouping drives the 1px separators: launcher+tray-ish actions | apps | power.
static int dock_group(int i) { return i <= 1 ? 0 : (i <= 9 ? 1 : 2); }

static int taskbar_buttons(TaskButton* buttons)
{
    int barH = WmTaskbarHeight();
    // Lume proportions: tiles nearly fill the pill, gaps are tight.
    int tile = g_compact ? 40 : 48;
    int gap  = g_compact ? design::S1 : design::S2;
    int sep  = g_compact ? design::S3 : design::S4;
    int padX = g_compact ? design::S2 : design::S3;
    int padY = design::S2;
    int pillH = tile + padY * 2;
    int pillY = g_lh - barH + (barH - pillH) / 2;

    // kind codes: 100 = search, 101 = power, 200 = start menu
    static const int kinds[] = { 200, 100, WM_TERMINAL, WM_FILES, WM_SETTINGS,
                                 WM_BROWSER, WM_WIFI, WM_SYSTEM, WM_ARGUS, WM_3D, 101 };
    static const char* tips[] = { "Start", "Search", "Terminal", "Files", "Settings",
                                  "Web", "Wi-Fi", "System", "Argus", "3D", "Power" };
    int count = (int)(sizeof(kinds) / sizeof(kinds[0]));

    int inner = 0;
    for (int i = 0; i < count; ++i) {
        inner += tile;
        if (i) inner += gap;
        if (i && dock_group(i) != dock_group(i - 1)) inner += sep;
    }
    int x = (g_lw - (inner + padX * 2)) / 2 + padX;
    int y = pillY + padY;
    int left = x;
    for (int i = 0; i < count; ++i) {
        if (i && dock_group(i) != dock_group(i - 1)) x += sep;
        buttons[i] = { x, y, tile, tile, kinds[i], tips[i] };
        x += tile + gap;
    }
    int right = x - gap;

    g_dock.barH = barH; g_dock.pillY = pillY; g_dock.pillH = pillH;
    g_dock.padX = padX; g_dock.tile = tile; g_dock.gap = gap; g_dock.sep = sep;
    g_dock.x0 = left - padX;
    g_dock.x1 = right + padX;
    return count;
}

// Ease hover animation state only (no width expansion — Lume keeps fixed tiles).
static void update_taskbar_anim(int mx, int my)
{
    TaskButton buttons[TB_MAX];
    int nb = taskbar_buttons(buttons);
    g_btnAnimating = false;
    for (int i = 0; i < nb; ++i) {
        const TaskButton& b = buttons[i];
        bool hover = mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h;
        int target = hover ? 256 : 0;
        int& a = g_btnAnim[i];
        if (a < target)      a = a + (target - a) / 4 + 1;
        else if (a > target) a = a - (a - target) / 4 - 1;
        if (a < 0) a = 0;
        if (a > 256) a = 256;
        if (a != target) g_btnAnimating = true;
    }
}

// App artwork for a dock tile.  The generated icon set already carries the
// app's own colour (blue folder, blue globe, white console…) which is exactly
// the Lume look: coloured glyph on a dark glass chip.
static void task_icon(int kind, int x, int y, int size)
{
    if (kind == 101) {                   // power: hand-drawn ring + stem
        int cx = x + size / 2, cy = y + size / 2, r = size / 4;
        u32 c = GpuColor(255, 255, 255);
        GpuDrawLine(cx, cy - r - 1, cx, cy, c);
        GpuDrawRect(cx - r, cy - 2, r * 2, 4, c, 2);
        return;
    }
    if (kind == WM_ARGUS) {              // Argus: the eye
        int cx = x + size / 2, cy = y + size / 2, r = size / 3;
        GpuFillCircle(cx, cy, r, GpuColor(255, 255, 255));
        GpuFillCircle(cx, cy, r * 2 / 3, GpuColor(20, 23, 29));
        GpuFillCircle(cx, cy, r / 3, design::accent());
        return;
    }
    int id = ICON_GRID;
    switch (kind) {
    case 200:         id = ICON_GRID;     break;
    case 100:         id = ICON_SEARCH;   break;
    case WM_TERMINAL: id = ICON_TERMINAL; break;
    case WM_FILES:    id = ICON_FOLDER;   break;
    case WM_SETTINGS: id = ICON_SETTINGS; break;
    case WM_BROWSER:  id = ICON_BROWSER;  break;
    case WM_WIFI:     id = ICON_WIFI;     break;
    case WM_SYSTEM:   id = ICON_COMPUTER; break;
    case WM_3D:       id = ICON_IMAGE;    break;
    default:          id = ICON_GRID;     break;
    }
    IconDraw(id, x, y, size);
}

static void draw_taskbar(int mx, int my)
{
    update_taskbar_anim(mx, my);
    int barH = WmTaskbarHeight();
    int y = g_lh - barH;
    const UiTheme& t = uiTheme();

    TaskButton buttons[TB_MAX];
    int nb = taskbar_buttons(buttons);
    int pillY  = g_dock.pillY, pillH = g_dock.pillH;
    int pillX  = g_dock.x0, pillW = g_dock.x1 - g_dock.x0;
    int pillR  = pillH / 2;

    // Lume dock: one floating pill hugging the tiles.  Heavy backdrop blur, a
    // very light dark wash (the wallpaper must read through), one bright
    // hairline and a specular top edge.  No full-width bar.
    GpuBlurRect(pillX, pillY, pillW, pillH, pillR);
    GpuFillRoundRectAlpha(pillX, pillY, pillW, pillH, pillR, t.window, 98);
    GpuDrawRoundRectAlpha(pillX, pillY, pillW, pillH, pillR,
                          design::hairline(), 40, 1);
    GpuTopHighlight(pillX, pillY, pillW, pillR, design::hairline(), 24);

    // Group separators (1px bright hairline, vertically inset).
    for (int i = 1; i < nb; ++i) {
        if (dock_group(i) == dock_group(i - 1)) continue;
        int sx = (buttons[i - 1].x + buttons[i - 1].w + buttons[i].x) / 2;
        int sh = pillH - design::S6;
        GpuFillRectAlpha(sx, pillY + design::S3, 1, sh, design::hairline(), 32);
    }

    for (int i = 0; i < nb; ++i) {
        const TaskButton& b = buttons[i];
        bool hover = mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h;
        bool active = b.kind < 100 && WmIndexByKind(b.kind) >= 0 &&
                      !WmAt(WmIndexByKind(b.kind))->minimized;
        float hk = uiAnim(0x6000 + i, hover ? 1.0f : 0.0f);
        int lift = (int)(hk * (g_compact ? 2 : 4));
        int ts = b.w, tx = b.x, ty = b.y - lift;
        int rr = g_compact ? 10 : 13;

        // Dark glass chip — the artwork on top carries the colour.
        u32 chip = hover ? t.surfaceHover : t.surface;
        GpuFillRoundRectAlpha(tx, ty, ts, ts, rr, chip, hover ? 230 : 152);
        GpuTopHighlight(tx, ty, ts, rr, design::hairline(), hover ? 48 : 24);
        GpuDrawRoundRectAlpha(tx, ty, ts, ts, rr, design::hairline(),
                              hover ? 64 : 32, 1);

        int isz = ts * 78 / 100;
        task_icon(b.kind, tx + (ts - isz) / 2, ty + (ts - isz) / 2, isz);

        // Soft mirrored sheen under the chip (fake reflection, 4 rows).
        for (int k = 0; k < 4; ++k)
            GpuFillRectAlpha(tx + 3 + k, ty + ts + k, ts - 6 - k * 2, 1,
                             design::hairline(), (u8)(12 - k * 3));

        // Running indicator: tiny dot below the pill, like Lume.
        if (active)
            GpuFillCircle(b.x + b.w / 2, pillY + pillH + design::S1, 2,
                          design::accent());

        // Hover label floating above the dock.
        if (hk > 0.15f) {
            const char* lbl = k_btnLabels[i];
            int tw = GpuTextWidth(lbl);
            int tipW = tw + design::S4, tipH = GpuTextHeight() + design::S2;
            int tipX = b.x + b.w / 2 - tipW / 2;
            int tipY = pillY - tipH - design::S2;
            GpuFillRoundRectAlpha(tipX, tipY, tipW, tipH, tipH / 2, t.surface,
                                  (u8)((int)(hk * 240)));
            GpuDrawRoundRectAlpha(tipX, tipY, tipW, tipH, tipH / 2,
                                  t.hairlineBright, (u8)((int)(hk * 90)), 1);
            GpuDrawText(lbl, tipX + design::S2, tipY + design::S1, t.text);
        }
    }

    // ---- tray -------------------------------------------------------------
    // Explicit left-to-right layout: [wifi][volume][battery] | clock/date.
    // The pill is drawn FIRST so it never paints over the glyphs or the text.
    SystemTime now;
    SystemClockNow(&now);
    char clock[16], date[24];
    format(clock, sizeof(clock), "%02u:%02u", (u32)now.hour, (u32)now.minute);
    format(date, sizeof(date), "%04u/%02u/%02u", (u32)now.year,
           (u32)now.month, (u32)now.day);

    int icoS   = g_compact ? 16 : 20;
    int gapIco = g_compact ? design::S2 : design::S3;
    int padT   = g_compact ? design::S4 : design::S5;
    int gapT   = g_compact ? design::S3 : design::S4;
    int clockW = GpuTextWidth(clock);
    int dateW  = GpuTextWidth(date);
    int infoW  = clockW > dateW ? clockW : dateW;
    int iconsW = icoS * 3 + gapIco * 2;

    int trayW = padT * 2 + iconsW + gapT * 2 + 1 + infoW;
    int trayX = g_lw - (g_compact ? 12 : 18) - trayW;

    GpuBlurRect(trayX, pillY, trayW, pillH, pillR);
    GpuFillRoundRectAlpha(trayX, pillY, trayW, pillH, pillR, t.window, 98);
    GpuDrawRoundRectAlpha(trayX, pillY, trayW, pillH, pillR,
                          design::hairline(), 40, 1);
    GpuTopHighlight(trayX, pillY, trayW, pillR, design::hairline(), 24);

    int cx = trayX + padT;
    int cy = pillY + pillH / 2;

    // Wi-Fi: four rising bars filled to the live signal strength.
    int bars = WifiSignalBars();
    for (int b = 0; b < 4; ++b) {
        int hh = 3 + b * 3;
        u32 bc = b < bars ? t.text : uiAlpha(t.textMuted, 110);
        GpuFillRect(cx + b * 3, cy + 6 - hh, 2, hh, bc);
    }
    cx += icoS + gapIco;

    // Volume: cone + body + two sound arcs.
    GpuFillRect(cx, cy - 2, 3, 4, t.textDim);
    GpuFillRect(cx + 2, cy - 5, 4, 10, t.textDim);
    GpuFillRect(cx + 11, cy - 7, 1, 4, t.textDim);
    GpuFillRect(cx + 12, cy - 3, 1, 6, t.textDim);
    GpuFillRect(cx + 11, cy + 3, 1, 4, t.textDim);
    cx += icoS + gapIco;

    // Battery: outline and cap only.  No ACPI EC/_BST driver exists yet, so the
    // gauge is drawn empty with a slash instead of inventing a charge level
    // (the old code painted a fixed 70% on every machine).
    int bw = g_compact ? 18 : 22, bh = g_compact ? 9 : 11;
    GpuDrawRect(cx, cy - bh / 2, bw, bh, t.textDim, 1);
    GpuFillRect(cx + bw, cy - 2, 2, 4, t.textDim);
    GpuFillRect(cx + 2, cy - 1, bw - 4, 2, uiAlpha(t.textMuted, 140));

    // Hairline divider, then the two-line clock.
    int sepX = trayX + padT + iconsW + gapT;
    GpuFillRectAlpha(sepX, pillY + design::S3, 1, pillH - design::S6,
                     design::hairline(), 32);

    int lineH = GpuTextHeight();
    int textX = sepX + gapT;
    int textY = pillY + (pillH - (lineH * 2 + 1)) / 2;
    GpuDrawText(clock, textX, textY, t.text);
    GpuDrawText(date, textX, textY + lineH + 1, t.textMuted);
}

// ---------------------------------------------------------------------------
// Cursor (unchanged fast path)
// ---------------------------------------------------------------------------
#define CURSOR_CW 16
#define CURSOR_CH 24
static u32 g_cursorSave[CURSOR_CW * CURSOR_CH];
static int g_cursorSavedX = -1, g_cursorSavedY = -1;

static void draw_cursor(int x, int y)
{
    static const char* shape[] = {
        "X...........", "XX..........", "XWX.........", "XWWX........",
        "XWWWX.......", "XWWWWX......", "XWWWWWX.....", "XWWWWWWX....",
        "XWWWWWWWX...", "XWWWWWWWWX..", "XWWWWWWWWWX.", "XWWWWWXXXXX.",
        "XWWXWWX.....", "XWX.XWWX....", "XX..XWWX....", "X....XWWX...",
        ".....XWWX...", "......XWWX..", "......XXXX..",
    };
    const int rows = (int)(sizeof(shape) / sizeof(shape[0]));
    for (int r = 0; r < rows; ++r)
        for (int c = 0; shape[r][c]; ++c)
            if (shape[r][c] != '.')
                GpuFillRect(x + c + 1, y + r + 1, 1, 1, GpuColor(0, 0, 0));
    for (int r = 0; r < rows; ++r)
        for (int c = 0; shape[r][c]; ++c)
            if (shape[r][c] != '.')
                GpuFillRect(x + c, y + r, 1, 1,
                            shape[r][c] == 'X' ? GpuColor(0, 0, 0)
                                               : GpuColor(255, 255, 255));
}

static void cursor_save(int x, int y)
{
    u32* back = GpuInfo().back;
    int w = (int)GpuWidth(), h = (int)GpuHeight();
    for (int r = 0; r < CURSOR_CH; ++r) {
        int yy = y + r;
        for (int c = 0; c < CURSOR_CW; ++c) {
            int xx = x + c;
            u32 v = (xx >= 0 && yy >= 0 && xx < w && yy < h)
                        ? back[(usize)yy * w + xx] : 0;
            g_cursorSave[r * CURSOR_CW + c] = v;
        }
    }
    g_cursorSavedX = x;
    g_cursorSavedY = y;
}

static void cursor_restore()
{
    if (g_cursorSavedX < 0)
        return;
    u32* back = GpuInfo().back;
    int w = (int)GpuWidth(), h = (int)GpuHeight();
    for (int r = 0; r < CURSOR_CH; ++r) {
        int yy = g_cursorSavedY + r;
        if (yy < 0 || yy >= h) continue;
        for (int c = 0; c < CURSOR_CW; ++c) {
            int xx = g_cursorSavedX + c;
            if (xx < 0 || xx >= w) continue;
            back[(usize)yy * w + xx] = g_cursorSave[r * CURSOR_CW + c];
        }
    }
    g_cursorSavedX = -1;
}

static void draw_desktop()
{
    layout_init();
    GpuResetClip();
    uiAnimBeginFrame();
    if (!g_bg || g_bgW != (u32)g_lw || g_bgH != (u32)g_lh) {
        g_bg = (u32*)kmalloc_aligned((usize)g_lw * g_lh * 4, 16);
        g_bgW = g_bg ? (u32)g_lw : 0;
        g_bgH = g_bg ? (u32)g_lh : 0;
        WmDrawWallpaper(g_lw, g_lh);
        if (g_bg)
            memcpy(g_bg, GpuInfo().back, (usize)g_lw * g_lh * 4);
    } else {
        memcpy(GpuInfo().back, g_bg, (usize)g_lw * g_lh * 4);
    }
    if (!g_bg)
        WmDrawWallpaper(g_lw, g_lh);

    draw_taskbar(g_mx, g_my);
    WmDrawAll(g_mx, g_my, paint_content);
    // Snap preview sits above windows but below the Start menu.
    WmDrawSnapPreview();
    // Start menu is a top-level overlay above the taskbar and windows.
    StartMenuDraw(g_mx, g_my, WmTaskbarHeight());

    GpuResetClip();
    cursor_save(g_mx, g_my);
    draw_cursor(g_mx, g_my);
}

static void handle_click(int mx, int my)
{
    // The Start menu, when open, consumes clicks over its panel and closes on
    // outside clicks.  It must run before taskbar hit-testing.
    if (StartMenuIsOpen()) {
        StartMenuClick(mx, my, WmTaskbarHeight());
        return;
    }
    TaskButton buttons[16];
    int nb = taskbar_buttons(buttons);
    for (int i = 0; i < nb; ++i) {
        const TaskButton& b = buttons[i];
        if (mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h) {
            if (b.kind == 200) {
                StartMenuToggle();
            } else if (b.kind == 100) {
                // Search button opens Start with the search box focused.
                StartMenuToggle();
            } else if (b.kind == 101) {
                PowerShutdown();
            } else if (b.kind < 100) {
                int idx = WmIndexByKind(b.kind);
                if (idx >= 0 && WmAt(idx)->minimized)
                    WmOpen(b.kind);
                else if (idx >= 0 && WmAt(WmFront()) != WmAt(idx))
                    WmFocus(idx);
                else
                    WmOpen(b.kind);
            }
            return;
        }
    }
}

void ShellRun()
{
    for (;;) {
        int c = KeyboardGetChar();
        if (c >= 0) {
            int front = WmFront();
            bool browserFront = front >= 0 && WmAt(front)->kind == WM_BROWSER;
            bool terminalFront = front >= 0 && WmAt(front)->kind == WM_TERMINAL;
            bool settingsFront = front >= 0 && WmAt(front)->kind == WM_SETTINGS;
            bool filesFront = front >= 0 && WmAt(front)->kind == WM_FILES;
            bool argusFront = front >= 0 && WmAt(front)->kind == WM_ARGUS;
            bool appFront = front >= 0 && WmAt(front)->kind == WM_APP;
            // Start menu consumes all keyboard input while open.
            if (StartMenuIsOpen()) {
                StartMenuKey(c);
                g_lastDraw = 0;
            }
            // Interactive app windows consume keyboard input (typing, shortcuts).
            else if (appFront) {
                // Encode Ctrl+letter as 0x200 | lower-case so apps can read
                // shortcuts (Ctrl+S etc.) alongside plain characters.
                int appKey = c;
                if (KeyboardCtrl() && c >= 'A' && c <= 'Z') appKey = c + 32;
                if (KeyboardCtrl() && c >= 'a' && c <= 'z') appKey = 0x200 | c;
                WmAppCallKey(front, appKey);
                g_lastDraw = 0;
            }
            // Settings forwards navigation keys (Escape closes it).
            else if (settingsFront) {
                SettingsKey(c);
                g_lastDraw = 0;
            }
            else if (argusFront) {
                if (c == 27) WmClose(WM_ARGUS);
                else         ArgusKey(c);
                g_lastDraw = 0;
            }
            else if (filesFront) {
                // Ctrl+C/V/X are copied as lowercase by the keyboard layer.
                FilesKey(c, KeyboardCtrl());
                g_lastDraw = 0;
            }
            else if (browserFront && (c == 'u' || c == 'd')) {
                g_browserScroll += (c == 'u') ? -(g_lineH * 2) : (g_lineH * 2);
                if (g_browserScroll < 0) g_browserScroll = 0;
                g_lastDraw = 0;
            } else if (c == '\n' && terminalFront) {
                char line[128];
                usize n = 0;
                for (int i = 0; i < g_inputLen && n < 127; ++i)
                    line[n++] = g_input[i];
                line[n] = 0;
                emit("nova> ");
                emit(line);
                g_inputLen = 0;
                g_input[0] = 0;
                serial_printf("Shell input: [%s]\n", line);
                run_command(line);
                g_lastDraw = 0;
            } else if (c == '\b' && terminalFront) {
                if (g_inputLen > 0) --g_inputLen;
                g_input[g_inputLen] = 0;
                g_lastDraw = 0;
            } else if (c >= 32 && c < 127 && g_inputLen < 120 && terminalFront) {
                g_input[g_inputLen++] = (char)c;
                g_input[g_inputLen] = 0;
                g_lastDraw = 0;
            }
        }

        // Navigation keys (arrows, Home/End, Delete) go to the active app,
        // encoded as 0x100 | code (see KeyboardGetSpecial).
        {
            int sk = KeyboardGetSpecial();
            if (sk >= 0) {
                int afront = WmFront();
                if (afront >= 0 && WmAt(afront)->kind == WM_APP)
                    WmAppCallKey(afront, 0x100 | sk);
                else if (afront >= 0 && WmAt(afront)->kind == WM_ARGUS)
                    ArgusSpecial(sk);
                else if (afront >= 0 && WmAt(afront)->kind == WM_FILES && sk == 7)
                    FilesKey(46, KeyboardCtrl());
                g_lastDraw = 0;
            }
        }

        u8 mb = 0;
        int prevMx = g_mx, prevMy = g_my;
        MouseRead(&g_mx, &g_my, &mb);
        bool moved = (g_mx != prevMx || g_my != prevMy);
        bool clicked = (mb & 1) && !(g_prevButtons & 1);
        bool rightClicked = (mb & 2) && !(g_prevButtons & 2);
        bool wmChanged = WmMouse(g_mx, g_my, mb, g_prevButtons);
        // An interactive app window receives mouse events in client coords.
        // Only dispatch press/release (and drag while held) so it can implement
        // click and paint gestures; the taskbar still wins via handle_click.
        {
            int afront = WmFront();
            if (afront >= 0 && WmAt(afront)->kind == WM_APP && !StartMenuIsOpen()) {
                int ax = 0, ay = 0;
                if (WmAppScreenToClient(afront, g_mx, g_my, &ax, &ay)) {
                    u8 appBtn = (u8)((mb & 1) ? 1 : 0) | (u8)((mb & 2) ? 2 : 0);
                    bool press = clicked || rightClicked || ((mb & 3) && (moved || appBtn));
                    if (press)
                        WmAppCallMouse(afront, ax, ay, appBtn);
                }
            }
        }
        if (clicked && !wmChanged)
            handle_click(g_mx, g_my);
        if (rightClicked) {
            // Dismiss Start menu first; otherwise route to Explorer's context
            // menu when its window is frontmost.
            if (StartMenuIsOpen())
                StartMenuClose();
            else if (FilesOverlayActive())
                FilesDismissOverlay();
            else {
                int front = WmFront();
                if (front >= 0 && WmAt(front)->kind == WM_FILES)
                    FilesRightClick(g_mx, g_my);
            }
        }
        g_prevButtons = mb;

        // Full repaint only when state actually changes (windows, input,
        // drag, animation) or the tray clock rolls over to a new minute.  The
        // old `now - g_lastDraw >= 100` forced a full-screen repaint every
        // second even when nothing changed; the tray shows HH:MM, so a minute
        // is the finest change that is actually visible.
        u64 now = TimerTicks();
        u64 minute = now / 6000;            // 100 Hz PIT
        bool clockDue = (minute != g_lastMinute);
        int front = WmFront();
        int argusIdx = WmIndexByKind(WM_ARGUS);
        bool argusLive = argusIdx >= 0 && !WmAt(argusIdx)->minimized;
        bool argusDue = argusLive && (now - g_lastDraw >= 10);   // 10 Hz refresh
        bool animated = (front >= 0 && WmAt(front)->kind == WM_3D) ||
                        WmAppsConsumeDirty() || argusDue ||
                        StartMenuIsOpen() || WmSnapTarget() != 0 ||
                        g_btnAnimating || uiAnyAnimating();
        bool fullDue = clicked || rightClicked || wmChanged || (mb & 1) ||
                       g_lastDraw == 0 || animated || clockDue;
        if (fullDue) {
            draw_desktop();
            GpuPresent();
            g_lastDraw = now;
            g_lastMinute = minute;
        } else if (moved) {
            int oldX = g_cursorSavedX, oldY = g_cursorSavedY;
            cursor_restore();
            cursor_save(g_mx, g_my);
            draw_cursor(g_mx, g_my);
            if (oldX >= 0)
                GpuPresentRect(oldX - 1, oldY - 1, CURSOR_CW + 2, CURSOR_CH + 2);
            GpuPresentRect(g_mx - 1, g_my - 1, CURSOR_CW + 2, CURSOR_CH + 2);
        } else {
            // Nothing changed: sleep until the timer / keyboard / mouse IRQ
            // wakes us.  Polling the PS/2 ports at full speed traps out of the
            // TCG block on every read and starves the guest timer.
            cpu_idle();
        }
        thread_yield();
    }
}
