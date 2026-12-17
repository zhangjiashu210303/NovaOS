#include "shell.h"
#include "nvp.h"
#include "gpu.h"
#include "gpu_drv.h"
#include "fs.h"
#include "keyboard.h"
#include "mouse.h"
#include "tasking.h"
#include "heap.h"
#include "ntfs.h"
#include "pe.h"
#include "win32.h"
#include "audio.h"
#include "ata.h"
#include "bootfs.h"
#include "idt.h"
#include "power.h"
#include "gfx3d.h"
#include "format.h"
#include "serial.h"
#include "sysmem.h"
#include "wm.h"
#include "wifi.h"
#include "files.h"
#include "settings.h"
#include "startmenu.h"
#include "icons.h"
#include "lume_dock_data.h"
#include "drv.h"
#include "ramfs.h"
#include "virtio.h"
#include "d2d1.h"
#include "glass.h"
#include "ui.h"
#include "html.h"
#include "browser_page.h"
#include "mod.h"
#include "panic.h"
#include "subsys.h"
#include "net.h"
#include "media.h"
#include "lume_widgets.h"
#include "launchpad.h"
#include "lume_pixel.h"

// Set when the Lume renderer mode changes so the cached desktop background
// is repainted from the new source on the next draw.
static bool g_lumeModeDirty = false;

static const int MAX_LINES = 64;
static const int LINE_CHARS = 128;
static char g_lines[MAX_LINES][LINE_CHARS];
static int g_lineCount = 0;
static char g_input[128];
static int g_inputLen = 0;
static u64 g_lastDraw = 0;
static u64 g_commandCount = 0;
static int g_browserScroll = 0;
static HtmlBlock g_htmlBlocks[64];
static int g_htmlCount = 0;
static void content_click(int kind, int mx, int my);
static u8 g_prevButtons = 0;
static int g_mx = 960, g_my = 540;
// The pointer is drawn only once the user actually moves it: a freshly booted
// showcase desktop shows the pure wallpaper, like the official Lume frame.
static bool g_cursorShown = false;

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
         "  cat <file>    print a file\n"
         "  write <file> <text>   write/overwrite a file (FAT32/exFAT/RAM)\n"
         "  append <file> <text>  append text to a file\n"
         "  touch <file>  create an empty file\n"
         "  del <file>    delete a file\n"
         "  ntfsinfo      file system information\n"
         "  sysinfo       CPU / memory / GPU / audio\n"
         "  drivers       PCI devices and registered drivers\n"
         "  net           network interface status\n"
         "  net arp <ip>  send an ARP request\n"
         "  net udp <ip> <port> <text>  send a UDP datagram\n"
         "  gpu           GPU driver and mode details\n"
         "  modes         list firmware GOP modes\n"
         "  tasks         task monitor\n"
         "  beep [hz]     play a tone on AC97\n"
         "  ffmpeg -i IN [-f wav|pcm|bmp|rgb24] [-s WxH] OUT  convert media\n"
         "  ffprobe FILE  show WAV/PCM/BMP stream information\n"
         "  ffplay FILE   play WAV/PCM or view BMP in the media player\n"
         "  media [FILE]  open the built-in media player\n"
         "  run <file>    run a .EXE (PE64), .NVP package or .CMD script\n"
         "  nvp           list installed NVP packages\n"
         "  nvp info <f>  print a package manifest\n"
         "  nvp run <f>   launch a package\n"
         "  mod           list NOVAOS modules / driver DLLs\n"
         "  subsys        list UI/GL/VK subsystem DLLs\n"
         "  crash app     simulate a recoverable program fault\n"
         "  crash kernel  simulate a fatal fault (blue screen)\n"
         "  cmd <file>    run a .CMD/.BAT batch script\n"
         "  3d            open the 3D viewport\n"
         "  gui           open the terminal view\n"
         "  sys           open the system view\n"
         "  web           open the browser view\n"
         "  files         open the file manager\n"
         "  settings      open the Settings app\n"
         "  start         toggle the Start menu\n"
         "  launchpad     open the Launchpad app grid\n"
         "  desktop       show the desktop (minimise all)\n"
         "  lume exact    official UI material surfaces (pixel comparison only)\n"
         "  lume live     calibrated real-time liquid-glass renderer (default)\n"
         "  lume px       full official reference image (comparison only, NOT a render)\n"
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
         "  wifi connect <ssid>   associate with an AP\n"
         "  wifi disconnect       leave the current AP\n"
         "  poweroff      ACPI shutdown\n"
         "  reboot        reset the machine\n"
         "  clear         clear terminal\n");
}

static void cmd_gpu()
{
    ShellPrint("Driver    : %s\n", GpuDriverName());
    ShellPrint("Mode      : native %ux%u, UI %ux%u\n",
               GpuNativeWidth(), GpuNativeHeight(), GpuWidth(), GpuHeight());
    ShellPrint("Framebuffer: %p\n", (void*)(usize)GpuFbPhys());
    ShellPrint("Config    : GPU.CFG on NTFS or boot ESP (native PCI driver)\n");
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
        usize n = FsReadFile(arg, out, sizeof(out));
        if (n)
            emit(out);
        else
            ShellPrint("cat: cannot read '%s'\n", arg);
    } else if (strcmp(cmd, "ntfsinfo") == 0) {
        char out[1024];
        if (NtfsReady())
            NtfsInfo(out, sizeof(out));
        else
            FsList(out, sizeof(out));
        emit(out);
    } else if (strcmp(cmd, "sysinfo") == 0)
        cmd_sysinfo();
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
    } else if (strcmp(cmd, "ffmpeg") == 0 || strcmp(cmd, "ffprobe") == 0 ||
               strcmp(cmd, "ffplay") == 0 || strcmp(cmd, "media") == 0) {
        MediaShell(cmd, arg);
    }     else if (strcmp(cmd, "3d") == 0)
        WmOpen(WM_3D);
    else if (strcmp(cmd, "gui") == 0 || strcmp(cmd, "term") == 0)
        WmOpen(WM_TERMINAL);
    else if (strcmp(cmd, "sys") == 0)
        WmOpen(WM_SYSTEM);
    else if (strcmp(cmd, "web") == 0 || strcmp(cmd, "browser") == 0)
        WmOpen(WM_BROWSER);
    else if (strcmp(cmd, "files") == 0 || strcmp(cmd, "explorer") == 0) {
        // NovaOS 自带的 WM_FILES 面板已被基于 egui 的文件管理器替换。
        // 找不到新程序时仍回退到内置面板，保证系统可恢复。
        if (BootFsFileSize("FILEMGR.NVP") || BootFsFileSize("FILEMGR.EXE"))
            ShellLaunchApp(BootFsFileSize("FILEMGR.NVP") ? "FILEMGR.NVP" : "FILEMGR.EXE", "");
        else
            WmOpen(WM_FILES);
    }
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
                           d->enabled ? "ENABLED" : "DISABLED");
            }
            if (!nd)
                ShellPrint("  none (QEMU demo mode; no wireless PCI card)\n");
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
    else if (strcmp(cmd, "write") == 0 || strcmp(cmd, "append") == 0) {
        // usage: write NAME text...   (first token = file name, rest = content)
        char name[64] = { 0 };
        int k = 0;
        while (arg[k] && arg[k] != ' ' && k < 63) { name[k] = arg[k]; ++k; }
        while (arg[k] == ' ') ++k;
        const char* text = arg + k;
        bool app = strcmp(cmd, "append") == 0;
        // append a trailing newline so repeated writes remain readable
        char buf[1024];
        int n = 0;
        while (text[n] && n < (int)sizeof(buf) - 2) { buf[n] = text[n]; ++n; }
        buf[n++] = '\n'; buf[n] = 0;
        if (name[0] && FsWriteFile(name, buf, (usize)n, app))
            ShellPrint("%s: wrote %d bytes to '%s'\n", cmd, n, name);
        else
            ShellPrint("%s: failed for '%s' (need writable FAT32/exFAT/RAM drive)\n", cmd, name);
    } else if (strcmp(cmd, "del") == 0 || strcmp(cmd, "erase") == 0) {
        if (arg[0] && FsDeleteFile(arg))
            ShellPrint("del: removed '%s'\n", arg);
        else
            ShellPrint("del: failed for '%s'\n", arg);
    } else if (strcmp(cmd, "touch") == 0) {
        if (arg[0] && FsCreateFile(arg))
            ShellPrint("touch: created '%s'\n", arg);
        else
            ShellPrint("touch: failed for '%s'\n", arg);
    }
    else if (strcmp(cmd, "time") == 0)
        ShellPrint("uptime: %llu ticks (%u.%u s)\n",
                   (unsigned long long)TimerTicks(), (u32)(TimerTicks() / 100), (u32)(TimerTicks() % 100));
    else if (strcmp(cmd, "run") == 0 || strcmp(cmd, "exec") == 0)
        run_exec(arg);
    else if (strcmp(cmd, "nvp") == 0) {
        if (!arg[0]) {
            emit("installed NVP packages:\n");
            NvpListInstalled();
        } else if (strncmp(arg, "info ", 5) == 0) {
            NvpPrintInfo(arg + 5);
        } else if (strncmp(arg, "run ", 4) == 0) {
            // `nvp run PKG.NVP <args...>`: the tail becomes the guest's command
            // line so an app can be handed a document to open.
            char path[64];
            int i = 0;
            const char* spec = arg + 4;
            while (spec[i] && spec[i] != ' ' && i < 63) { path[i] = spec[i]; ++i; }
            path[i] = 0;
            while (spec[i] == ' ') ++i;
            serial_printf("[nvp] path='%s' arg='%s'\n", path, spec + i);
            PeSetArg(spec + i);
            NvpRunFile(path);
            PeSetArg("");
        } else {
            NvpPrintInfo(arg);
        }
    }
    else if (strcmp(cmd, "mod") == 0 || strcmp(cmd, "modules") == 0) {
        char buf[4096];
        NvaModList(buf, sizeof(buf));
        emit(buf);
        emit("\n");
    }
    else if (strcmp(cmd, "subsys") == 0) {
        char buf[1024];
        SubsysInfo(buf, sizeof(buf));
        emit(buf);
        emit("\n");
    }
    else if (strcmp(cmd, "launchpad") == 0) {
        if (!LaunchpadIsOpen()) LaunchpadToggle();
    }
    else if (strcmp(cmd, "lume") == 0) {
        if (strcmp(arg, "px") == 0 || strcmp(arg, "pixel") == 0 ||
            strcmp(arg, "official") == 0 || strcmp(arg, "showcase") == 0 ||
            strcmp(arg, "reference") == 0) {
            LumePixelSet(true);
            g_lumeModeDirty = true;
            emit("Lume desktop: full reference image overlay (NOT a render)\n");
        } else if (strcmp(arg, "live") == 0 || strcmp(arg, "api") == 0 ||
                   strcmp(arg, "vector") == 0 || strcmp(arg, "vec") == 0) {
            LumePixelSet(false);
            LumeMaterialsSet(false);
            g_lumeModeDirty = true;
            emit("Lume desktop: real-time Snell liquid-glass software renderer\n");
        } else if (strcmp(arg, "exact") == 0 || strcmp(arg, "material") == 0 ||
                   strcmp(arg, "materials") == 0) {
            LumePixelSet(false);
            LumeMaterialsSet(true);
            g_lumeModeDirty = true;
            emit("Lume desktop: official UI material surfaces (not full-screen reference)\n");
        } else {
            if (LumePixelMode())
                emit("Lume desktop: full reference image overlay (NOT a render; use 'lume exact')\n");
            else if (LumeMaterialsMode())
                emit("Lume desktop: official UI material surfaces (use 'lume live' for renderer)\n");
            else
                emit("Lume desktop: real-time Snell liquid-glass software renderer\n");
        }
    }
    else if (strcmp(cmd, "crash") == 0) {
        if (strcmp(arg, "app") == 0)
            PanicSelfTest(true);       // recoverable: returns to shell
        else if (strcmp(arg, "kernel") == 0 || strcmp(arg, "bsod") == 0)
            PanicSelfTest(false);      // fatal: blue screen + halt
        else
            emit("usage: crash app | crash kernel\n");
    }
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

    PeSetArg(args);
    if (ends_with_ci(path, ".EXE")) {
        PeRunFile(path);
        PeSetArg("");
        return;
    }
    if (ends_with_ci(path, ".NVP")) {
        NvpRunFile(path);
        PeSetArg("");
        return;
    }
    if (ends_with_ci(path, ".CMD") || ends_with_ci(path, ".BAT")) {
        run_batch_file(path, args);
        return;
    }

    // Unknown extension: sniff the NVP / MZ signature, otherwise treat as a script.
    if (NvpIsPackage(path)) {
        NvpRunFile(path);
        return;
    }
    if (FsFileSize(path) >= 2) {
        u8 sig[2];
        if (FsReadFile(path, (char*)sig, sizeof(sig)) >= 2 && sig[0] == 'M' && sig[1] == 'Z') {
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
    usize len = 0;
    while (exe[len]) ++len;
    if (len >= 4 && (exe[len - 4] == '.') &&
        (exe[len - 3] == 'N' || exe[len - 3] == 'n') &&
        (exe[len - 2] == 'V' || exe[len - 2] == 'v') &&
        (exe[len - 1] == 'P' || exe[len - 1] == 'p')) {
        NvpRunFile(exe);
        return;
    }
    PeRunFile(exe);
}

void ShellInit()
{
    g_lineCount = 0;
    g_inputLen = 0;
    g_lastDraw = 0;
    g_commandCount = 0;
    // Install the default dark glass palette; Settings can swap to light.
    uiUseDarkPalette(GpuColor(60, 150, 235));
    RamFsInit();
    // Seed a couple of starter documents so the file manager has writable
    // content to open on first boot.
    RamFsWriteText("README.TXT",
        "Welcome to NovaOS!\n"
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
    LaunchpadInit();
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
    g_pad = g_compact ? 10 : 20;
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
                    GpuColor(210, 232, 246));
    }
    int promptY = y + h - inputH - g_pad / 2;
    if (promptY < textY) promptY = textY;
    GpuFillRoundRectAlpha(textX - 8, promptY - 4, w - 2 * g_pad, inputH,
                          g_compact ? 8 : 12, GpuColor(10, 26, 38), 200);
    GpuDrawText("nova>", textX, promptY, GpuColor(100, 240, 190));
    char input[132];
    usize n = 0;
    for (int i = 0; i < g_inputLen && n < 120; ++i)
        input[n++] = g_input[i];
    input[n] = 0;
    int promptW = GpuTextWidth("nova>") + g_fontW;
    GpuDrawText(input, textX + promptW, promptY, GpuColor(255, 255, 255));
    if ((TimerTicks() / 25) & 1)
        GpuFillRect(textX + promptW + (int)n * g_fontW, promptY + 2,
                    g_compact ? 7 : 12, g_fontH - 4, GpuColor(110, 235, 190));
    GpuResetClip();
}

static void draw_system_panel(int x, int y, int w, int h)
{
    char cpu[96];
    cpu_brand(cpu);
    int yy = y + g_pad;
    int rowH = g_fontH + (g_compact ? 8 : 14);
    int labelW = g_compact ? 92 : 150;
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);
    const char* labels[7] = { "CPU", "MEMORY", "DISPLAY", "AUDIO", "STORAGE", "FILESYSTEM", "SCHEDULER" };
    char values[7][256];
    format(values[0], sizeof(values[0]), "%s", cpu);
    format(values[1], sizeof(values[1]), "%u MB RAM, %u/%u KB heap used",
           SystemMemoryMb(), (u32)(HeapUsed() / 1024), (u32)(HeapCapacity() / 1024));
    format(values[2], sizeof(values[2]), "%ux%u (%ux%u UI)", GpuNativeWidth(),
           GpuNativeHeight(), GpuWidth(), GpuHeight());
    format(values[3], sizeof(values[3]), "%s", AudioReady() ? AudioDeviceName() : "none");
    format(values[4], sizeof(values[4]), "%s", AtaDriveModel());
    format(values[5], sizeof(values[5]), "%s", FsSource());
    format(values[6], sizeof(values[6]), "%d tasks, %llu ticks", TaskCount(),
           (unsigned long long)TimerTicks());
    for (int i = 0; i < 7 && yy + rowH < y + h; ++i) {
        GpuFillRoundRect(x + g_pad, yy - 4, labelW, g_fontH + (g_compact ? 6 : 10),
                         g_compact ? 5 : 8, GpuColor(18, 52, 76));
        GpuDrawText(labels[i], x + g_pad + (g_compact ? 6 : 10), yy,
                    GpuColor(120, 225, 255));
        GpuDrawText(values[i], x + g_pad + labelW + (g_compact ? 10 : 14), yy,
                    GpuColor(220, 238, 250));
        yy += rowH;
    }
    yy += g_compact ? 6 : 12;
    GpuDrawText("RUNNING TASKS", x + g_pad, yy, GpuColor(120, 240, 190));
    yy += rowH;
    char tasks[1024];
    SchedulerDump(tasks, sizeof(tasks));
    const char* p = tasks;
    while (*p && yy < y + h - g_fontH) {
        const char* e = p;
        while (*e && *e != '\n') ++e;
        usize len = (usize)(e - p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        GpuFillCircle(x + g_pad + 8, yy + g_fontH / 2, g_compact ? 3 : 5,
                      GpuColor(90, 220, 160));
        GpuDrawText(line, x + g_pad + (g_compact ? 20 : 26), yy,
                    GpuColor(195, 220, 240));
        yy += g_compact ? 22 : 30;
        p = *e ? e + 1 : e;
    }
    GpuResetClip();
}

static void draw_browser(int x, int y, int w, int h)
{
    int barH = g_fontH + (g_compact ? 10 : 14);
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);
    GpuFillRoundRect(x + g_pad, y + g_pad, w - 2 * g_pad, barH,
                     g_compact ? 5 : 8, GpuColor(8, 30, 46));
    GpuDrawText("nova://home", x + g_pad + (g_compact ? 8 : 12),
                y + g_pad + (barH - g_fontH) / 2, GpuColor(120, 235, 210));
    int tagW = GpuTextWidth("HTML/CSS");
    GpuDrawText("HTML/CSS", x + w - g_pad - tagW - (g_compact ? 8 : 12),
                y + g_pad + (barH - g_fontH) / 2, GpuColor(150, 180, 205));
    y += g_pad + barH + 6;
    h -= g_pad * 2 + barH + 6;
    int totalLines = HtmlLineCount(g_htmlBlocks, g_htmlCount, w - 2 * g_pad);
    int visible = h / g_lineH;
    if (visible < 1) visible = 1;
    int maxScroll = totalLines - visible;
    if (maxScroll < 0) maxScroll = 0;
    if (g_browserScroll > maxScroll) g_browserScroll = maxScroll;
    if (g_browserScroll < 0) g_browserScroll = 0;
    HtmlRender(g_htmlBlocks, g_htmlCount, x + g_pad + 4, y,
               w - 2 * g_pad - 4, h, g_browserScroll, g_lineH);
    GpuResetClip();
}

// Wi-Fi settings panel: device list, signal bars and clickable networks.
static int wifi_rows(int w, int h)
{
    (void)w;
    int row = g_compact ? 26 : 38;
    int rows = (h - 2 * g_pad - (g_compact ? 80 : 110)) / row;
    return rows > WifiNetworkCount() ? WifiNetworkCount() : rows;
}

static void draw_wifi(int x, int y, int w, int h, int mx, int my)
{
    GpuSetClip(x + 2, y + 2, w - 4, h - 4);
    char status[256];
    WifiStatusText(status, sizeof(status));
    GpuDrawText(status, x + g_pad, y + g_pad,
                GpuColor(190, 225, 250));
    char line[256];
    if (WifiHardwarePresent()) {
        const WifiDevice* dev = WifiDeviceAt(0);
        format(line, sizeof(line), "ADAPTER: %s [%04x:%04x]", dev->name,
               (u32)dev->vendor, (u32)dev->device);
    } else {
        format(line, sizeof(line), "ADAPTER: QEMU demo (no wireless card)");
    }
    GpuDrawText(line, x + g_pad, y + g_pad + g_lineH,
                GpuColor(150, 180, 205));
    char assoc[128];
    if (WifiIsConnected())
        format(assoc, sizeof(assoc), "CONNECTED: %s (%d/4)",
               WifiCurrentSsid(), WifiSignalBars());
    else
        format(assoc, sizeof(assoc), "NOT CONNECTED");
    GpuDrawText(assoc, x + g_pad, y + g_pad + g_lineH * 2,
                WifiIsConnected() ? GpuColor(120, 235, 180) : GpuColor(200, 160, 120));
    GpuFillRect(x + g_pad, y + g_pad + g_lineH * 3 - 4, w - 2 * g_pad, 1,
                GpuColor(50, 80, 100));

    int rowH = g_compact ? 26 : 38;
    int y0 = y + g_pad + g_lineH * 3 + 6;
    int rows = wifi_rows(w, h);
    for (int i = 0; i < rows; ++i) {
        const WifiNetwork* net = WifiNetworkAt(i);
        if (!net) break;
        int ry = y0 + i * rowH;
        bool hover = mx >= x + g_pad - 6 && mx < x + w - g_pad + 6 &&
                     my >= ry - 4 && my < ry + rowH - 6;
        if (net->connected)
            GpuFillRoundRect(x + g_pad - 8, ry - 4, w - 2 * g_pad + 16,
                             rowH - 2, 6, GpuColor(20, 64, 52));
        else if (hover)
            GpuFillRoundRect(x + g_pad - 8, ry - 4, w - 2 * g_pad + 16,
                             rowH - 2, 6, GpuColor(36, 54, 70));

        // Signal arcs.
        int sx = x + g_pad, sy = ry + (rowH - g_fontH) / 2 + g_fontH - 4;
        for (int b = 0; b < 4; ++b) {
            u32 col = b < net->signal ? GpuColor(120, 225, 180) : GpuColor(60, 75, 85);
            int rr = 2 + b * 3;
            GpuDrawRect(sx - rr, sy - rr, rr * 2, rr, col, 1);
        }
        char label[80];
        format(label, sizeof(label), "%c %s", net->connected ? '*' : ' ', net->ssid);
        GpuDrawText(label, sx + 20, ry, GpuColor(222, 235, 245));
        char detail[32];
        format(detail, sizeof(detail), "%s ch%d", net->secured ? "WPA" : "OPEN",
               net->channel);
        int dw = GpuTextWidth(detail);
        GpuDrawText(detail, x + w - g_pad - dw, ry, GpuColor(150, 180, 205));
    }
    GpuDrawText("Click a network to connect", x + g_pad,
                y + h - g_fontH - g_pad / 2, GpuColor(140, 170, 195));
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
    if (kind == WM_MEDIA) {
        MediaClick(mx, my);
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
    else if (kind == WM_MEDIA)
        MediaDraw(x, y, w, h, mx, my);
    else if (kind == WM_3D) {
        float yaw = (float)((TimerTicks() / 3) & 63) * 0.09817f;
        float pitch = 0.45f + (float)((TimerTicks() / 7) & 31) * 0.0196f;
        Gfx3dRender(x + 2, y + 2, w - 4, h - 4, yaw, pitch);
        int boxH = g_fontH + (g_compact ? 8 : 12);
        GpuFillRoundRect(x + g_pad, y + h - boxH - g_pad, w - 2 * g_pad, boxH,
                         g_compact ? 5 : 8, GpuColor(8, 26, 42));
        char fps[128];
        format(fps, sizeof(fps), "FRAMES %u   Z-BUFFER ON   %ux%u",
               Gfx3dFrames(), (u32)(w - 4), (u32)(h - 4));
        GpuDrawText(fps, x + g_pad + 8, y + h - boxH - g_pad + (boxH - g_fontH) / 2,
                    GpuColor(140, 230, 255));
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
#define TB_MAX 20
static int  g_btnAnim[TB_MAX] = { 0 };
static bool g_btnAnimating = false;
static const char* k_btnLabels[TB_MAX] = {
    "开始", "搜索", "终端", "文件", "媒体", "设置", "浏览器", "Wi-Fi", "监视器", "3D", "电源"
};

// Shared dock geometry.  Layout, drawing and hit-testing all read this so a
// click always lands on the glyph the user sees.
struct DockGeom {
    int barH, pillY, pillH, padX, tile, gap, sep;
    int x0, x1;                       // dock pill left / right edges
};
static DockGeom g_dock = { 0 };

// Grouping drives the 1px separators. Official frame has two groups:
// first 8 tiles, then the rest.
static int dock_group(int i) { return i < 9 ? 0 : 1; }

// Decorative coloured app tiles (Lume-style dock glyphs).  These map to an
// existing window/app so every tile stays functional; >=300 is a "shortcut".
static const int kDockShortcutBase = 300;

static int taskbar_buttons(TaskButton* buttons)
{
    int barH = WmTaskbarHeight();
    // Lume proportions: many small squircle tiles, tight gaps.  The official
    // 1920 frame has a 1136px-wide translucent pill from x≈413..1559.
    int tile = g_compact ? 32 : 44;
    int gap  = g_compact ? 4  : 8;
    int sep  = g_compact ? 16 : 24;
    int padX = g_compact ? 8  : 20;
    int padY = g_compact ? 6  : 8;
    int pillH = tile + padY * 2;
    int pillY = g_lh - barH + (barH - pillH) / 2;

    // Lume-style dock: launchpad + coloured app glyphs + a few system tiles.
    // kind codes: 100 = search, 101 = power, 200 = launchpad/start,
    //             300+ = coloured app shortcuts mapped to a window below.
    static const int kinds[] = {
        200,                                   // Launchpad (9-dot grid)
        300 + ICON_DOCK_FINDER,                // Finder / desktop
        300 + ICON_DOCK_EDGE,                  // Edge
        300 + ICON_DOCK_QQ,                    // QQ / penguin
        300 + ICON_DOCK_CHROME,                // Chrome
        300 + ICON_DOCK_WECHAT,                // WeChat
        300 + ICON_DOCK_PHOTOS,                // Photos
        300 + ICON_DOCK_MUSIC,                 // Music
        WM_TERMINAL,                           // Monitor/terminal
        300 + ICON_DOCK_LAUNCHPAD,             // Files / folder
        300 + ICON_DOCK_CHROME,                // second Chrome group
        WM_FILES, WM_SETTINGS, WM_SYSTEM, WM_WIFI,
        300 + ICON_DOCK_EDGE,
        300 + ICON_DOCK_QQ
    };
    static const char* tips[] = {
        "LAUNCHPAD", "FINDER", "EDGE", "QQ", "CHROME", "WECHAT", "PHOTOS",
        "MUSIC", "TERM", "FILES", "CHROME", "FILES", "SETTINGS", "SYSTEM",
        "WIFI", "EDGE", "QQ"
    };
    int count = (int)(sizeof(kinds) / sizeof(kinds[0]));

    // Official 1920x1080 Lume dock geometry: 17 50px tiles, pitch 68, with a
    // 20px group gap before the ninth icon (the creator/studio cluster).
    if (g_lw == 1920 && g_lh == 1080) {
        static const int centers[17] = {
            406, 474, 542, 610, 678, 746, 814, 882, 950,
            1038, 1106, 1174, 1242, 1310, 1378, 1446, 1514
        };
        for (int i = 0; i < count && i < 17; ++i)
            buttons[i] = { centers[i] - 25, 1006, 50, 50, kinds[i], tips[i] };
        g_dock.barH = barH; g_dock.pillY = 989; g_dock.pillH = 84;
        g_dock.padX = 0; g_dock.tile = 50; g_dock.gap = 0; g_dock.sep = 0;
        g_dock.x0 = 411; g_dock.x1 = 1569;
        return count > 17 ? 17 : count;
    }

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

// App artwork for a dock tile.  Lume tiles are full-colour squircle glyphs,
// so the coloured icon fills most of the chip (no dark inlay).
static void task_icon(int kind, int x, int y, int size)
{
    if (kind == 101) {                   // power: hand-drawn ring + stem
        int cx = x + size / 2, cy = y + size / 2, r = size / 4;
        u32 c = GpuColor(255, 255, 255);
        GpuDrawLine(cx, cy - r - 1, cx, cy, c);
        GpuDrawRect(cx - r, cy - 2, r * 2, 4, c, 2);
        return;
    }
    int id = ICON_GRID;
    if (kind >= kDockShortcutBase) {
        id = kind - kDockShortcutBase;    // icon id encoded in the kind
        if (id < 0 || id >= ICON_COUNT) id = ICON_GRID;
    } else {
        switch (kind) {
        case 200:         id = ICON_DOCK_LAUNCHPAD; break;
        case 100:         id = ICON_SEARCH;   break;
        case WM_TERMINAL: id = ICON_TERMINAL; break;
        case WM_FILES:    id = ICON_FOLDER;   break;
        case WM_SETTINGS: id = ICON_SETTINGS; break;
        case WM_BROWSER:  id = ICON_BROWSER;  break;
        case WM_WIFI:     id = ICON_WIFI;     break;
        case WM_SYSTEM:   id = ICON_COMPUTER; break;
        case WM_3D:       id = ICON_IMAGE;    break;
        case WM_MEDIA:    id = ICON_DOCK_MUSIC; break;
        default:          id = ICON_GRID;     break;
        }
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
    // Official 1920 reference pill: x=411..1568, top y≈989, bottom y≈1072.
    int iconShift = 0;
    if (g_lw == 1920 && g_lh == 1080) {
        pillX = 411; pillW = 1158;
        pillY = 989;  pillH = 84;
        int rowTop = pillY + (pillH - g_dock.tile) / 2;
        iconShift = rowTop - buttons[0].y;
    }
    int pillR  = pillH / 2;

    // Official Lume dock: dark translucent capsule with a bright top rim,
    // thin side hairline, no strong fill so the forest shows through.
    GpuBlurRect(pillX, pillY, pillW, pillH, pillR);
    GpuFillRoundRectAlpha(pillX, pillY, pillW, pillH, pillR,
                          GpuColor(5, 14, 25), 112);
    GpuDrawRoundRectAlpha(pillX, pillY, pillW, pillH, pillR,
                          GpuColor(210, 232, 246), 72, 1);
    GpuTopHighlight(pillX, pillY, pillW, pillR, GpuColor(235, 248, 255), 118);

    // Group separators (bright vertical hairline between the two clusters).
    bool lumeExact = (g_lw == 1920 && g_lh == 1080);
    for (int i = 1; i < nb; ++i) {
        if (dock_group(i) == dock_group(i - 1)) continue;
        int sx = lumeExact ? 996
                           : (buttons[i - 1].x + buttons[i - 1].w + buttons[i].x) / 2;
        int sh = lumeExact ? 48 : pillH - 26;
        int sy = lumeExact ? pillY + 24 : pillY + 13;
        GpuFillRectAlpha(sx, sy, 1, sh, GpuColor(255, 255, 255), 70);
    }

    for (int i = 0; i < nb; ++i) {
        const TaskButton& b = buttons[i];
        bool hover = mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h;
        bool active = b.kind < 100 && WmIndexByKind(b.kind) >= 0 &&
                      !WmAt(WmIndexByKind(b.kind))->minimized;
        float hk = uiAnim(0x6000 + i, hover ? 1.0f : 0.0f);
        int lift = (int)(hk * (g_compact ? 2 : 4));
        int ts = b.w, tx = b.x, ty = b.y + iconShift - (lumeExact ? 0 : lift);
        int rr = g_compact ? 10 : 13;

        if (lumeExact && i < 17) {
            // Official Lume dock tiles are full-colour app icons; draw the
            // baked 50x50 icon artwork directly on the glass capsule.
            GpuDrawIcon(tx, ty, 50, g_lumeDock[i].px,
                        g_lumeDock[i].w, g_lumeDock[i].h);
        } else {
            // Generic fallback for other resolutions: white squircle + glyph.
            u32 chip = hover ? GpuColor(255, 255, 255) : GpuColor(246, 249, 252);
            GpuFillRoundRectAlpha(tx, ty, ts, ts, rr, chip, hover ? 246 : 232);
            GpuDrawRoundRectAlpha(tx, ty, ts, ts, rr, GpuColor(255, 255, 255),
                                  hover ? 170 : 110, 1);
            int isz = ts * 84 / 100;
            task_icon(b.kind, tx + (ts - isz) / 2, ty + (ts - isz) / 2, isz);
            for (int k = 0; k < 4; ++k)
                GpuFillRectAlpha(tx + 3 + k, ty + ts + k, ts - 6 - k * 2, 1,
                                 GpuColor(186, 206, 232), (u8)(24 - k * 6));
        }

        // Running indicator: tiny dot below the pill, like Lume.
        if (active)
            GpuFillCircle(b.x + b.w / 2, pillY + pillH + 4, 2,
                          GpuColor(255, 255, 255));

        // Hover label floating above the dock.
        if (hk > 0.15f) {
            const char* lbl = k_btnLabels[i];
            int tw = GpuTextWidth(lbl);
            int tipW = tw + 18, tipH = GpuTextHeight() + 8;
            int tipX = b.x + b.w / 2 - tipW / 2;
            int tipY = pillY - tipH - 7;
            GpuFillRoundRectAlpha(tipX, tipY, tipW, tipH, tipH / 2, t.surface,
                                  (u8)((int)(hk * 240)));
            GpuDrawRoundRectAlpha(tipX, tipY, tipW, tipH, tipH / 2,
                                  t.hairlineBright, (u8)((int)(hk * 90)), 1);
            GpuDrawText(lbl, tipX + 9, tipY + 4, t.text);
        }
    }

    // Lume has no corner system tray — status lives in the Dynamic Island at
    // the top centre and the calendar/clock widgets on the left.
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
    if (g_lumeModeDirty) {
        // Force a fresh background snapshot from the newly selected renderer.
        g_bg = nullptr;
        g_bgW = 0;
        g_bgH = 0;
        g_lumeModeDirty = false;
    }
    if (!g_bg || g_bgW != (u32)g_lw || g_bgH != (u32)g_lh) {
        g_bg = (u32*)kmalloc_aligned((usize)g_lw * g_lh * 4, 16);
        g_bgW = g_bg ? (u32)g_lw : 0;
        g_bgH = g_bg ? (u32)g_lh : 0;
        if (LumePixelMode())
            LumePixelDraw(g_lw, g_lh);
        else
            WmDrawWallpaper(g_lw, g_lh);
        if (g_bg)
            memcpy(g_bg, GpuInfo().back, (usize)g_lw * g_lh * 4);
    } else {
        memcpy(GpuInfo().back, g_bg, (usize)g_lw * g_lh * 4);
    }
    if (!g_bg) {
        if (LumePixelMode())
            LumePixelDraw(g_lw, g_lh);
        else
            WmDrawWallpaper(g_lw, g_lh);
    }

    // In pixel-exact material mode the official UI resources already contain
    // the widgets, dock and Dynamic Island; drawing the live layer again would
    // double them.  This is still a live desktop: only measured UI surfaces are
    // resources, while the wallpaper, windows and overlays remain OS-owned.
    const bool useMaterials = !LumePixelMode() && LumeMaterialsMode() &&
                              g_lw == 1920 && g_lh == 1080;
    if (useMaterials) {
        LumeMaterialsDraw();
    } else if (!LumePixelMode()) {
        // Lume widget column sits on the desktop, under windows and the dock.
        LumeWidgetsDraw(g_mx, g_my);
        draw_taskbar(g_mx, g_my);
    } else {
        // Calibration overlay only; never used as the default desktop.
        LumeWidgetsDraw(g_mx, g_my);
        draw_taskbar(g_mx, g_my);
        LumePixelOverlay(g_lw, g_lh, 0, 0);
    }
    WmDrawAll(g_mx, g_my, paint_content);
    // Snap preview sits above windows but below the Start menu.
    WmDrawSnapPreview();
    // Start menu is a top-level overlay above the taskbar and windows.
    StartMenuDraw(g_mx, g_my, WmTaskbarHeight());
    // Launchpad is the topmost overlay (full-screen app grid).
    LaunchpadDraw(g_mx, g_my, g_lw, g_lh);
    // Dynamic Island stays above every overlay, like the real hardware notch.
    if (!LumePixelMode() && !useMaterials)
        LumeIslandDraw(g_lw);

    GpuResetClip();
    cursor_save(g_mx, g_my);
    // Pixel-exact surfaces are showcase modes: keep the framebuffer
    // byte-identical apart from live windows.
    if (!LumePixelMode() && !useMaterials && g_cursorShown)
        draw_cursor(g_mx, g_my);
}

static void handle_click(int mx, int my)
{
    // The Launchpad overlay, when open, consumes all clicks first.
    if (LaunchpadIsOpen()) {
        LaunchpadClick(mx, my, g_lw, g_lh);
        return;
    }
    // The Start menu, when open, consumes clicks over its panel and closes on
    // outside clicks.  It must run before taskbar hit-testing.
    if (StartMenuIsOpen()) {
        StartMenuClick(mx, my, WmTaskbarHeight());
        return;
    }
    TaskButton buttons[TB_MAX];
    int nb = taskbar_buttons(buttons);
    for (int i = 0; i < nb; ++i) {
        const TaskButton& b = buttons[i];
        if (mx >= b.x && mx < b.x + b.w && my >= b.y && my < b.y + b.h) {
            if (b.kind == 200) {
                LaunchpadToggle();   // Launchpad app grid
            } else if (b.kind == 100) {
                // Search button opens Start with the search box focused.
                StartMenuToggle();
            } else if (b.kind == 101) {
                PowerShutdown();
            } else if (b.kind >= kDockShortcutBase) {
                // Coloured app shortcuts -> map to their real window/app.
                int icon = b.kind - kDockShortcutBase;
                if (icon == ICON_DOCK_FINDER || icon == ICON_DOCK_PHOTOS)
                    ShellLaunchApp(BootFsFileSize("FILEMGR.EXE") ? "FILEMGR.EXE" : "FILEMGR.NVP", "");
                else if (icon == ICON_DOCK_CHROME || icon == ICON_DOCK_EDGE)
                    WmOpen(WM_BROWSER);
                else if (icon == ICON_DOCK_MUSIC)
                    WmOpen(WM_MEDIA);
                else if (icon == ICON_DOCK_WECHAT || icon == ICON_DOCK_QQ)
                    StartMenuToggle();
                else
                    WmOpen(WM_TERMINAL);
            } else if (b.kind == WM_FILES) {
                // 任务栏文件夹图标启动新的 egui 文件管理器。
                ShellLaunchApp(BootFsFileSize("FILEMGR.EXE") ? "FILEMGR.EXE" : "FILEMGR.NVP", "");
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
            bool mediaFront = front >= 0 && WmAt(front)->kind == WM_MEDIA;
            bool appFront = front >= 0 && WmAt(front)->kind == WM_APP;
            // Launchpad consumes all keyboard input while open.
            if (LaunchpadIsOpen()) {
                LaunchpadKey(c);
                g_lastDraw = 0;
            }
            // Start menu consumes all keyboard input while open.
            else if (StartMenuIsOpen()) {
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
            else if (mediaFront) {
                MediaKey(c);
                g_lastDraw = 0;
            }
            else if (settingsFront) {
                SettingsKey(c);
                g_lastDraw = 0;
            }
            else if (filesFront) {
                // Ctrl+C/V/X are copied as lowercase by the keyboard layer.
                FilesKey(c, KeyboardCtrl());
                g_lastDraw = 0;
            }
            else if (browserFront && (c == 'u' || c == 'd')) {
                g_browserScroll += (c == 'u') ? -1 : 1;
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
                else if (afront >= 0 && WmAt(afront)->kind == WM_FILES && sk == 7)
                    FilesKey(46, KeyboardCtrl());
                g_lastDraw = 0;
            }
        }

        u8 mb = 0;
        int prevMx = g_mx, prevMy = g_my;
        MouseRead(&g_mx, &g_my, &mb);
        bool moved = (g_mx != prevMx || g_my != prevMy);
        if (moved || mb) g_cursorShown = true;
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
        // drag, clock tick or animation).  A steady desktop just blits the
        // small cursor rectangles, which keeps low-resolution panels fast.
        u64 now = TimerTicks();
        int front = WmFront();
        bool animated = (front >= 0 && WmAt(front)->kind == WM_3D) ||
                        WmAppsConsumeDirty() ||
                        StartMenuIsOpen() || WmSnapTarget() != 0 ||
                        g_btnAnimating || uiAnyAnimating();
        bool fullDue = clicked || rightClicked || wmChanged || (mb & 1) ||
                       g_lastDraw == 0 || animated || (now - g_lastDraw >= 100);
        if (fullDue) {
            // When the only thing that changed is the frontmost app repainting
            // itself (animation), everything outside its frame is still valid in
            // the native framebuffer, so only that rectangle has to be pushed
            // out.  A full-screen present copies the whole 1920x1080 surface on
            // every animation frame, which on an emulated adapter costs more
            // than the rendering itself.
            bool app_only = animated && !clicked && !rightClicked && !wmChanged &&
                            !(mb & 1) && !StartMenuIsOpen() && WmSnapTarget() == 0 &&
                            !g_btnAnimating && WmFront() >= 0 &&
                            WmAt(WmFront()) && WmAt(WmFront())->kind == WM_APP;
            draw_desktop();
            if (app_only) {
                const WmWindow* aw = WmAt(WmFront());
                GpuPresentRect(aw->x, aw->y, aw->w, aw->h);
            } else {
                GpuPresent();
            }
            g_lastDraw = now;
        } else if (moved) {
            if (!LumePixelMode() && !LumeMaterialsMode() && g_cursorShown) {
                int oldX = g_cursorSavedX, oldY = g_cursorSavedY;
                cursor_restore();
                cursor_save(g_mx, g_my);
                draw_cursor(g_mx, g_my);
                if (oldX >= 0)
                    GpuPresentRect(oldX - 1, oldY - 1, CURSOR_CW + 2, CURSOR_CH + 2);
                GpuPresentRect(g_mx - 1, g_my - 1, CURSOR_CW + 2, CURSOR_CH + 2);
            }
        } else {
            // Nothing changed: sleep until the timer / keyboard / mouse IRQ
            // wakes us.  Polling the PS/2 ports at full speed traps out of the
            // TCG block on every read and starves the guest timer.
            cpu_idle();
        }
        thread_yield();
    }
}
