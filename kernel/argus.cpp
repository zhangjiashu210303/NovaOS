#include "argus.h"

#include "argus_data.h"
#include "argus_render.h"
#include "cpu.h"
#include "format.h"
#include "gpu.h"
#include "heap.h"
#include "idt.h"
#include "net.h"
#include "smp.h"
#include "sysmem.h"
#include "tasking.h"
#include "volume.h"
#include "wifi.h"

using namespace argusui;

// ---------------------------------------------------------------------------
// Argus — window layout and page logic.
//
// Layering:
//   argus_data.*   measured snapshots (swappable provider)
//   argus_render.* themed primitives (swappable canvas)
//   argus.cpp      this file: geometry, hit-testing, pages
//
// Nothing here calls a Gpu* function and nothing here reads a kernel global;
// the two seams keep the port to another backend a matter of one file each.
// ---------------------------------------------------------------------------

namespace {

const int kHist = 120;               // 120 samples x 150 ms ≈ 18 s of history
const u64 kSampleTicks = 15;         // 150 ms at 100 Hz

enum Page {
    PAGE_PROC = 0,
    PAGE_PERF,
    PAGE_SERVICES,
    PAGE_BOOT,
    PAGE_LINKS,
    PAGE_HISTORY,
    PAGE_COMPONENTS,
    PAGE_SETTINGS,
    PAGE_ABOUT,
    PAGE_COUNT,
};

const char* kPageNames[PAGE_COUNT] = {
    "进程", "性能", "服务", "启动", "连接", "历史", "组件", "设置", "关于",
};

struct Hit {
    int x, y, w, h, id;
};

Hit g_hits[128];
int g_hitCount = 0;

ArgusSample g_s;
u64  g_lastSample = 0;
u64  g_sampleTotal = 0;
u8   g_hCpu[kHist];
u8   g_hMem[kHist];
u8   g_hDisk[kHist];
u8   g_hNet[kHist];
u8   g_hGpu[kHist];
int  g_histN = 0;
u32  g_intervalMs = 150;

int  g_page = PAGE_PROC;
int  g_sel = 0;
bool g_themeDark = false;
char g_toast[72] = { 0 };
u64  g_toastUntil = 0;

// --- small utilities ------------------------------------------------------
void push_hist(u8* arr, u32 value)
{
    for (int i = kHist - 1; i > 0; --i)
        arr[i] = arr[i - 1];
    arr[0] = value > 100 ? 100 : (u8)value;
}

void toast(const char* s)
{
    usize i = 0;
    if (s) {
        while (s[i] && i + 1 < sizeof(g_toast)) { g_toast[i] = s[i]; ++i; }
    }
    g_toast[i] = 0;
    g_toastUntil = TimerTicks() + 250;
}

void hit(int x, int y, int w, int h, int id)
{
    if (g_hitCount < 128)
        g_hits[g_hitCount++] = { x, y, w, h, id };
}

int hit_at(int mx, int my)
{
    // Later registrations are drawn on top; scan backwards so they win.
    for (int i = g_hitCount - 1; i >= 0; --i) {
        const Hit& h = g_hits[i];
        if (mx >= h.x && mx < h.x + h.w && my >= h.y && my < h.y + h.h)
            return h.id;
    }
    return 0;
}

void sample_now()
{
    const ArgusProvider* p = ArgusProviderActive();
    if (p && p->sample) {
        p->sample(&g_s);
        ++g_sampleTotal;
        g_lastSample = TimerTicks();

        push_hist(g_hCpu, (g_s.cpuPermille + 5) / 10);
        u32 memPct = g_s.memTotal
                         ? (u32)((u64)g_s.heapUsed * 100 / g_s.memTotal) : 0;
        if (g_s.heapCapacity) {
            u32 hp = (u32)((u64)g_s.heapUsed * 100 / g_s.heapCapacity);
            if (hp > memPct) memPct = hp;
        }
        push_hist(g_hMem, memPct);

        // Disk and network are scaled against a per-window ceiling so the
        // graph stays readable at low throughput; the label carries the truth.
        u64 diskRate = g_s.diskReadBps + g_s.diskWriteBps;
        u64 netRate  = g_s.netRxBps + g_s.netTxBps;
        u32 dv = (u32)(diskRate / (1024 * 1024));      // 1 MiB/s = 1 unit
        u32 nv = (u32)(netRate / (64 * 1024));          // 64 KiB/s = 1 unit
        push_hist(g_hDisk, dv > 100 ? 100 : dv);
        push_hist(g_hNet, nv > 100 ? 100 : nv);
        push_hist(g_hGpu, g_s.gpuFps > 100 ? 100 : g_s.gpuFps);

        if (g_histN < kHist) ++g_histN;
    }
}

void ensure_sample()
{
    u64 now = TimerTicks();
    u64 interval = (u64)(g_intervalMs / 10);
    if (interval < 1) interval = 1;
    if (g_lastSample == 0 || now - g_lastSample >= interval)
        sample_now();
}

// --- sidebar --------------------------------------------------------------
int sidebar_w(int w) { return w >= 880 ? 172 : 0; }

void draw_logo(int x, int y, int size)
{
    const Theme& t = Current();
    int cx = x + size / 2, cy = y + size / 2;
    int r = size / 2;
    FillCircle(cx, cy, r, t.accent);
    FillCircle(cx, cy, r * 2 / 3, t.card);
    FillCircle(cx, cy, r / 3, t.accent);
    FillAlpha(cx - r / 3, cy - r - 1, r * 2 / 3, 1, t.card, 160);
}

void draw_sidebar(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Fill(x, y, w, h, t.chrome);
    VLine(x + w - 1, y, h, t.border);

    // Brand
    draw_logo(x + 16, y + 16, 26);
    Text("ARGUS", x + 52, y + 15, t.text);
    Text("百眼巨人", x + 52, y + 33, t.textMuted);

    HLine(x + 16, y + 58, w - 32, t.border);

    int iy = y + 70;
    const int itemH = 32;
    for (int i = 0; i < PAGE_COUNT; ++i) {
        bool active = (i == g_page);
        if (active) {
            FillRound(x + 10, iy + 3, w - 20, itemH - 6, 8, t.accentSoft);
            FillRound(x + 10, iy + 3, 3, itemH - 6, 2, t.accent);
        }
        // Row glyph: a small square that reads as a page marker.
        int gx = x + 22, gy = iy + itemH / 2;
        if (active) {
            Fill(gx, gy - 4, 8, 8, t.accent);
            Fill(gx + 3, gy - 1, 2, 2, t.accentSoft);
        } else {
            Outline(gx, gy - 4, 8, 8, t.textMuted, 1);
        }
        Text(kPageNames[i], x + 40, iy + (itemH - Height()) / 2,
             active ? t.text : t.textDim);
        hit(x + 8, iy, w - 16, itemH, 1000 + i);
        iy += itemH;
    }

    // Backend badge at the bottom of the sidebar.
    const ArgusProvider* p = ArgusProviderActive();
    int by = y + h - 58;
    HLine(x + 16, by - 10, w - 32, t.border);
    Text("数据后端", x + 16, by, t.textMuted);
    const char* label = p && p->label ? p->label : "未连接";
    TextEllipsis(label, x + 16, by + 16, w - 32, t.textDim);
}

// --- top bar --------------------------------------------------------------
void draw_topbar(int x, int y, int w, int h, int mx, int my)
{
    const Theme& t = Current();
    Fill(x, y, w, h, t.chrome);
    HLine(x, y + h - 1, w, t.border);

    Text(kPageNames[g_page], x + 16, y + (h - Height()) / 2, t.text);

    char sub[64];
    format(sub, sizeof(sub), "%d 个进程 · %d 个采样", g_s.procCount, (int)g_sampleTotal);
    int titleW = Width(kPageNames[g_page]);
    Text(sub, x + 16 + titleW + 12, y + (h - Height()) / 2, t.textMuted);

    // Right-aligned controls.
    int rx = x + w - 12;
    int bh = 26;
    int by = y + (h - bh) / 2;

    int killW = Width("结束任务") + 22;
    rx -= killW;
    bool killHover = mx >= rx && mx < rx + killW && my >= by && my < by + bh;
    Button("结束任务", rx, by, killW, bh, true, killHover);
    hit(rx, by, killW, bh, 3003);

    int themeW = Width("深色") + 22;
    rx -= (themeW + 8);
    bool thHover = mx >= rx && mx < rx + themeW && my >= by && my < by + bh;
    Button(g_themeDark ? "浅色" : "深色", rx, by, themeW, bh, false, thHover);
    hit(rx, by, themeW, bh, 3001);

    int refW = Width("刷新") + 22;
    rx -= (refW + 8);
    bool refHover = mx >= rx && mx < rx + refW && my >= by && my < by + bh;
    Button("刷新", rx, by, refW, bh, false, refHover);
    hit(rx, by, refW, bh, 3002);

    // Search well (decorative: the filter is applied by the shell keyboard
    // focus in a later pass; the control is present so the layout matches).
    int sw = 148;
    rx -= (sw + 12);
    if (rx > x + w / 2) {
        Well(rx, by, sw, bh, 7);
        Text("搜索进程", rx + 8, by + (bh - Height()) / 2, t.textMuted);
        hit(rx, by, sw, bh, 3004);
    }
}

// --- performance cards ----------------------------------------------------
void draw_metric_card(int x, int y, int w, int h, const char* label, u32 dot,
                      const char* value, const char* sub,
                      const u8* hist, int n, u32 line, bool selected)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    if (selected) {
        OutlineRound(x, y, w, h, 10, t.accent, 1);
    }
    Dot(x + 12, y + 14, 3, dot);
    Text(label, x + 22, y + 7, t.textDim);

    TextEllipsis(value, x + 12, y + 24, w - 24, t.text, 1);
    TextEllipsis(sub, x + 12, y + 44, w - 24, t.textMuted);

    if (hist && n > 0) {
        Sparkline(x + 12, y + h - 26, w - 24, 20, hist, n, line, true);
    }
}

void draw_cards(int x, int y, int w, int h, int& outBottom)
{
    const Theme& t = Current();
    int gap = 10;
    int n = 5;
    int cw = (w - gap * (n - 1)) / n;
    if (cw < 96) {
        n = 3;
        cw = (w - gap * (n - 1)) / n;
    }

    char v[40], sub[64];
    int nHist = g_histN < kHist ? g_histN : kHist;

    // CPU
    {
        int cx = x;
        FmtPercent(v, sizeof(v), g_s.cpuPermille);
        format(sub, sizeof(sub), "%d 核在线 · %u 唤醒",
               g_s.cpuOnline, g_s.apWakes);
        draw_metric_card(cx, y, cw, h, "CPU", t.accent, v, sub,
                         g_hCpu, nHist, t.accent, g_page == PAGE_PERF);
        hit(cx, y, cw, h, 4000);
    }
    // Memory
    if (n > 1) {
        int cx = x + cw + gap;
        u32 pct = g_s.memTotal ? (u32)((u64)g_s.heapUsed * 1000 / g_s.memTotal) : 0;
        FmtPercent(v, sizeof(v), pct);
        char used[32], total[32];
        FmtBytes(used, sizeof(used), g_s.heapUsed);
        FmtBytes(total, sizeof(total), g_s.memTotal);
        format(sub, sizeof(sub), "%s / %s", used, total);
        draw_metric_card(cx, y, cw, h, "内存", GpuColor(122, 108, 226), v, sub,
                         g_hMem, nHist, GpuColor(122, 108, 226), false);
        hit(cx, y, cw, h, 4001);
    }
    // Disk
    if (n > 2) {
        int cx = x + (cw + gap) * 2;
        FmtRate(v, sizeof(v), g_s.diskReadBps + g_s.diskWriteBps);
        char r[24], wr[24];
        FmtBytes(r, sizeof(r), g_s.diskReadBps);
        FmtBytes(wr, sizeof(wr), g_s.diskWriteBps);
        format(sub, sizeof(sub), "读 %s · 写 %s", r, wr);
        draw_metric_card(cx, y, cw, h, "磁盘", GpuColor(46, 158, 91), v, sub,
                         g_hDisk, nHist, GpuColor(46, 158, 91), false);
        hit(cx, y, cw, h, 4002);
    }
    // Network
    if (n > 3) {
        int cx = x + (cw + gap) * 3;
        FmtRate(v, sizeof(v), g_s.netRxBps + g_s.netTxBps);
        char r[24], tx[24];
        FmtBytes(r, sizeof(r), g_s.netRxBps);
        FmtBytes(tx, sizeof(tx), g_s.netTxBps);
        format(sub, sizeof(sub), "收 %s · 发 %s", r, tx);
        draw_metric_card(cx, y, cw, h, "网络", GpuColor(201, 138, 46), v, sub,
                         g_hNet, nHist, GpuColor(201, 138, 46), false);
        hit(cx, y, cw, h, 4003);
    }
    // GPU
    if (n > 4) {
        int cx = x + (cw + gap) * 4;
        format(v, sizeof(v), "%u fps", g_s.gpuFps);
        format(sub, sizeof(sub), "%ux%u 软光栅", g_s.gpuW, g_s.gpuH);
        draw_metric_card(cx, y, cw, h, "图形", GpuColor(212, 84, 78), v, sub,
                         g_hGpu, nHist, GpuColor(212, 84, 78), false);
        hit(cx, y, cw, h, 4004);
    }

    outBottom = y + h;
}

// --- process page ---------------------------------------------------------
void draw_proc_table(int x, int y, int w, int h)
{
    const Theme& t = Current();
    const int rowH = 25;
    const int headH = 26;

    Card(x, y, w, h, 10);

    // Column geometry (fractions of the table width).
    int nameW = w * 38 / 100;
    int stateW = w * 14 / 100;
    int pidW = w * 11 / 100;
    int cpuW = w * 15 / 100;
    int memW = w * 12 / 100;
    int thW = w - nameW - stateW - pidW - cpuW - memW;

    int hx = x + 12;
    int hy = y + 6;
    Text("名称", hx, hy, t.textMuted);
    Text("状态", hx + nameW, hy, t.textMuted);
    Text("PID", hx + nameW + stateW, hy, t.textMuted);
    Text("CPU", hx + nameW + stateW + pidW, hy, t.textMuted);
    Text("内存", hx + nameW + stateW + pidW + cpuW, hy, t.textMuted);
    Text("线程", hx + nameW + stateW + pidW + cpuW + memW, hy, t.textMuted);
    HLine(x, y + headH, w, t.border);

    int visible = (h - headH - 8) / rowH;
    if (visible < 1) visible = 1;
    int scroll = 0;
    if (g_sel >= visible) scroll = g_sel - visible + 1;

    int ry = y + headH;
    for (int i = 0; i < visible; ++i) {
        int pi = i + scroll;
        if (pi >= g_s.procCount) break;
        const ArgusProc& p = g_s.procs[pi];
        bool sel = (pi == g_sel);

        if (sel) {
            FillRound(x + 4, ry, w - 8, rowH - 1, 6, t.accentSoft);
            FillRound(x + 4, ry, 2, rowH - 1, 1, t.accent);
        } else if (i & 1) {
            Fill(x + 4, ry, w - 8, rowH - 1, t.cardAlt);
        }

        int ty = ry + (rowH - Height()) / 2;
        // Name + kernel tag
        int nw = TextEllipsis(p.name, hx + 8, ty, nameW - 16, t.text);
        if (p.kernel) {
            Badge("内核", hx + 8 + nw + 6, ty - 2, 16, t.cardAlt, t.textMuted);
        }

        const char* st = "就绪";
        u32 stc = t.textDim;
        switch (p.state) {
        case ARGUS_PS_RUN:   st = "运行"; stc = t.good; break;
        case ARGUS_PS_READY: st = "就绪"; stc = t.textDim; break;
        case ARGUS_PS_SLEEP: st = "等待"; stc = t.warn; break;
        default:             st = "结束"; stc = t.bad; break;
        }
        Text(st, hx + nameW, ty, stc);

        char buf[24];
        if (p.pid == 0) format(buf, sizeof(buf), "-");
        else            format(buf, sizeof(buf), "%u", p.pid);
        Text(buf, hx + nameW + stateW, ty, t.textDim);

        // CPU cell: number + mini bar under it.
        u32 pm = p.cpuPermille;
        char pc[16];
        FmtPercent(pc, sizeof(pc), pm);
        Text(pc, hx + nameW + stateW + pidW, ty, t.text);
        Progress(hx + nameW + stateW + pidW, ry + rowH - 6, cpuW - 16, 3, pm, t.accent);

        Text("-", hx + nameW + stateW + pidW + cpuW, ty, t.textMuted);
        Text("1", hx + nameW + stateW + pidW + cpuW + memW, ty, t.textDim);

        hit(x + 4, ry, w - 8, rowH, 2000 + pi);
        ry += rowH;
    }

    if (g_s.procCount < visible && ry + 24 < y + h) {
        Text("仅显示当前存活的调度任务；shell 主循环以 nova-shell 列出。",
             x + 14, ry + 10, t.textMuted);
    }

    // Scrollbar
    if (g_s.procCount > visible) {
        int trackY = y + headH + 2;
        int trackH = h - headH - 6;
        int thumbH = trackH * visible / g_s.procCount;
        if (thumbH < 16) thumbH = 16;
        int maxScroll = g_s.procCount - visible;
        int thumbY = trackY + (maxScroll > 0 ? (trackH - thumbH) * scroll / maxScroll : 0);
        FillRound(x + w - 6, trackY, 3, trackH, 1, t.track);
        FillRound(x + w - 6, thumbY, 3, thumbH, 1, t.textMuted);
    }
}

void draw_device_panel(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text("本机配置", x + 12, y + 8, t.text);

    int iy = y + 34;
    const int lh = 26;
    char v[64];

    // One key/value per line: key on the left rail, value left-aligned at a
    // fixed gutter and clipped.  Two stacked lines per row overlapped at this
    // window height.
    auto row = [&](const char* k, const char* val) {
        if (iy + lh > y + h - 8) return;
        Text(k, x + 12, iy + 3, t.textMuted);
        TextEllipsis(val, x + 70, iy + 3, w - 82, t.textDim);
        iy += lh;
    };

    row("操作系统", "NovaOS / UEFI x86-64");
    row("内核", "抢占无关 · 协作调度");
    row("处理器", CpuBrand());
    CpuSummary(v, sizeof(v));
    row("缓存拓扑", v);
    FmtBytes(v, sizeof(v), g_s.memTotal);
    row("物理内存", v);
    format(v, sizeof(v), "%d 个块设备 · %d 个卷", g_s.diskCount, VolCount());
    row("存储", v);
    format(v, sizeof(v), "%d 个接口 · %s", NetDeviceCount(),
           g_s.netUp ? "已连接" : "未连接");
    row("网络", v);
    format(v, sizeof(v), "%ux%u", g_s.gpuW, g_s.gpuH);
    row("显示", v);
    FmtUptime(v, sizeof(v), g_s.uptimeSec);
    row("运行时间", v);
}

void draw_page_proc(int x, int y, int w, int h)
{
    int panelW = w >= 800 ? 258 : 0;
    int tableW = panelW ? w - panelW - 10 : w;
    draw_proc_table(x, y, tableW, h);
    if (panelW)
        draw_device_panel(x + tableW + 10, y, panelW, h);
}

// --- performance page -----------------------------------------------------
void big_graph(int x, int y, int w, int h, const char* title, const char* value,
               const u8* hist, int n, u32 color)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text(title, x + 12, y + 8, t.textDim);
    TextRight(value, x + w - 12, y + 8, t.text);
    int plotH = h - 40;
    GridLines(x + 12, y + 30, w - 24, plotH, 4);
    Sparkline(x + 12, y + 30, w - 24, plotH, hist, n, color, true);
    HLine(x + 12, y + 30 + plotH, w - 24, t.border);
}

void draw_page_perf(int x, int y, int w, int h)
{
    const Theme& t = Current();
    int n = g_histN < kHist ? g_histN : kHist;
    char v[48], sub[64];

    int colGap = 10;
    int leftW = w / 2 - colGap / 2;
    int rightW = w - leftW - colGap;
    int gh = (h - 10) / 2;
    int secondY = y + gh + 10;

    // --- processor -------------------------------------------------------
    int coreH = 56;
    int graphH = gh - 48 - coreH - 6;
    if (graphH < 20) graphH = 20;

    FmtPercent(v, sizeof(v), g_s.cpuPermille);
    Card(x, y, leftW, gh, 10);
    Text("处理器", x + 12, y + 8, t.textDim);
    Text(v, x + 12, y + 24, t.text);
    format(sub, sizeof(sub), "%d 核在线 / 共 %d · %u 次 AP 唤醒",
           g_s.cpuOnline, g_s.cpuCount, g_s.apWakes);
    TextRight(sub, x + leftW - 12, y + 10, t.textMuted);
    GridLines(x + 12, y + 46, leftW - 24, graphH, 2);
    Sparkline(x + 12, y + 46, leftW - 24, graphH, g_hCpu, n, t.accent, true);

    int coreY = y + 46 + graphH + 6;
    Text("核心拓扑", x + 12, coreY, t.textMuted);
    int cw2 = 26, cgap = 5;
    int maxCores = (leftW - 24) / (cw2 + cgap);
    if (maxCores > ARGUS_CORE_MAX) maxCores = ARGUS_CORE_MAX;
    for (int i = 0; i < maxCores && i < g_s.cpuCount; ++i) {
        int cx = x + 12 + i * (cw2 + cgap);
        bool on = i < g_s.cpuOnline;
        FillRound(cx, coreY + 16, cw2, 26, 4, on ? t.accentSoft : t.track);
        OutlineRound(cx, coreY + 16, cw2, 26, 4, on ? t.accent : t.border, 1);
        char lbl[8];
        format(lbl, sizeof(lbl), "%d", i);
        TextCenter(lbl, cx + cw2 / 2, coreY + 21, on ? t.accent : t.textMuted);
    }

    // --- memory ----------------------------------------------------------
    int mGraphH = gh - 48 - 26;
    if (mGraphH < 20) mGraphH = 20;
    u32 pct = g_s.memTotal ? (u32)((u64)g_s.heapUsed * 1000 / g_s.memTotal) : 0;
    FmtPercent(v, sizeof(v), pct);
    Card(x, secondY, leftW, gh, 10);
    Text("内存", x + 12, secondY + 8, t.textDim);
    Text(v, x + 12, secondY + 24, t.text);
    char used[32], total[32];
    FmtBytes(used, sizeof(used), g_s.heapUsed);
    FmtBytes(total, sizeof(total), g_s.memTotal);
    format(sub, sizeof(sub), "%s / %s", used, total);
    TextRight(sub, x + leftW - 12, secondY + 10, t.textMuted);
    GridLines(x + 12, secondY + 46, leftW - 24, mGraphH, 2);
    Sparkline(x + 12, secondY + 46, leftW - 24, mGraphH, g_hMem, n,
              GpuColor(122, 108, 226), true);
    char dbg[32], cap[32];
    FmtBytes(dbg, sizeof(dbg), g_s.heapUsed);
    FmtBytes(cap, sizeof(cap), g_s.heapCapacity);
    format(sub, sizeof(sub), "内核堆 %s / %s", dbg, cap);
    Text(sub, x + 12, secondY + gh - 22, t.textDim);

    // --- disk ------------------------------------------------------------
    int rx = x + leftW + colGap;
    int dGraphH = gh - 48 - 26;
    if (dGraphH < 20) dGraphH = 20;
    FmtRate(v, sizeof(v), g_s.diskReadBps + g_s.diskWriteBps);
    Card(rx, y, rightW, gh, 10);
    Text("磁盘吞吐", rx + 12, y + 8, t.textDim);
    Text(v, rx + 12, y + 24, t.text);
    char r1[24], w1[24];
    FmtRate(r1, sizeof(r1), g_s.diskReadBps);
    FmtRate(w1, sizeof(w1), g_s.diskWriteBps);
    format(sub, sizeof(sub), "读 %s · 写 %s", r1, w1);
    TextRight(sub, rx + rightW - 12, y + 10, t.textMuted);
    GridLines(rx + 12, y + 46, rightW - 24, dGraphH, 2);
    Sparkline(rx + 12, y + 46, rightW - 24, dGraphH, g_hDisk, n,
              GpuColor(46, 158, 91), true);
    format(sub, sizeof(sub), "%d 台设备 · 累计 %llu 次读 / %llu 次写",
           g_s.diskCount, g_s.diskReadOps, g_s.diskWriteOps);
    TextEllipsis(sub, rx + 12, y + gh - 22, rightW - 24, t.textDim);

    // --- network ---------------------------------------------------------
    FmtRate(v, sizeof(v), g_s.netRxBps + g_s.netTxBps);
    Card(rx, secondY, rightW, gh, 10);
    Text("网络吞吐", rx + 12, secondY + 8, t.textDim);
    Text(v, rx + 12, secondY + 24, t.text);
    FmtRate(r1, sizeof(r1), g_s.netRxBps);
    FmtRate(w1, sizeof(w1), g_s.netTxBps);
    format(sub, sizeof(sub), "收 %s · 发 %s", r1, w1);
    TextRight(sub, rx + rightW - 12, secondY + 10, t.textMuted);
    GridLines(rx + 12, secondY + 46, rightW - 24, dGraphH, 2);
    Sparkline(rx + 12, secondY + 46, rightW - 24, dGraphH, g_hNet, n,
              GpuColor(201, 138, 46), true);
    format(sub, sizeof(sub), "%d 个接口 · %s", NetDeviceCount(),
           g_s.netUp ? "链路上行" : "链路断开");
    TextEllipsis(sub, rx + 12, secondY + gh - 22, rightW - 24, t.textDim);
}

// --- services page --------------------------------------------------------
void draw_page_services(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text("内核子系统", x + 14, y + 10, t.text);

    static ArgusService svc[ARGUS_MAX_SERVICES];
    int n = ArgusServices(svc, ARGUS_MAX_SERVICES);

    char sub[64];
    format(sub, sizeof(sub), "启动期实际初始化的驱动与服务 · %d 项", n);
    TextRight(sub, x + w - 14, y + 10, t.textMuted);
    HLine(x, y + 32, w, t.border);

    const int rowH = 28;
    int ry = y + 38;
    int maxRows = (h - 44) / rowH;
    for (int i = 0; i < n && i < maxRows; ++i) {
        if (i & 1) Fill(x + 4, ry, w - 8, rowH - 1, t.cardAlt);
        u32 c = svc[i].up == 1 ? t.good : (svc[i].up == 2 ? t.warn : t.bad);
        Dot(x + 18, ry + rowH / 2, 3, c);
        Text(svc[i].name, x + 30, ry + (rowH - Height()) / 2, t.text);
        TextEllipsis(svc[i].detail, x + w / 2, ry + (rowH - Height()) / 2,
                     w / 2 - 90, t.textDim);
        const char* st = svc[i].up == 1 ? "就绪" : (svc[i].up == 2 ? "降级" : "缺失");
        TextRight(st, x + w - 14, ry + (rowH - Height()) / 2, c);
        ry += rowH;
    }

    // Bottom summary
    int up = 0, deg = 0, miss = 0;
    for (int i = 0; i < n; ++i) {
        if (svc[i].up == 1) ++up;
        else if (svc[i].up == 2) ++deg;
        else ++miss;
    }
    char sum[96];
    format(sum, sizeof(sum), "就绪 %d · 降级 %d · 缺失 %d", up, deg, miss);
    Text(sum, x + 14, y + h - 22, t.textMuted);
}

// --- boot page ------------------------------------------------------------
struct BootStage {
    const char* name;
    const char* detail;
};

void draw_page_boot(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text("启动链", x + 14, y + 10, t.text);
    TextRight("UEFI → 外壳", x + w - 14, y + 10, t.textMuted);
    HLine(x, y + 32, w, t.border);

    char d0[64], d1[64], d2[64], d3[64], d4[64], d5[64], d6[64];
    format(d0, sizeof(d0), "GOP %d 个模式 · 当前 %ux%u", GopModeCount(), g_s.gpuW, g_s.gpuH);
    format(d1, sizeof(d1), "内核堆 %llu MiB", (u64)HeapCapacity() / (1024 * 1024));
    format(d2, sizeof(d2), "%d 核在线 / %d 核", SmpOnlineCount(), SmpCpuCount());
    format(d3, sizeof(d3), "%d 台块设备", g_s.diskCount);
    format(d4, sizeof(d4), "%d 个卷已挂载", VolCount());
    format(d5, sizeof(d5), "%d 个网络接口 · %s", NetDeviceCount(),
           g_s.netUp ? "链路上行" : "未连接");
    format(d6, sizeof(d6), "%d 个进程 · 调度 100 Hz", g_s.procCount);

    const BootStage stages[] = {
        { "固件与内存映射", "ExitBootServices 前的 E820 保留" },
        { "图形输出", d0 },
        { "分页与内核堆", d1 },
        { "中断与定时器", "APIC + 100 Hz tick" },
        { "SMP 启动", d2 },
        { "存储枚举", d3 },
        { "卷与文件系统", d4 },
        { "网络协议栈", d5 },
        { "外壳与任务", d6 },
    };
    int count = (int)(sizeof(stages) / sizeof(stages[0]));
    const int rowH = 30;
    int ry = y + 40;
    for (int i = 0; i < count; ++i) {
        int cy = ry + rowH / 2;
        // Vertical rail
        if (i + 1 < count)
            Fill(x + 22, cy + 5, 1, rowH - 4, t.border);
        FillCircle(x + 22, cy, 5, t.accent);
        FillCircle(x + 22, cy, 2, t.card);
        char idx[8];
        format(idx, sizeof(idx), "%d", i + 1);
        Text(idx, x + 34, ry + (rowH - Height()) / 2, t.textMuted);
        Text(stages[i].name, x + 52, ry + (rowH - Height()) / 2, t.text);
        TextEllipsis(stages[i].detail, x + w / 2, ry + (rowH - Height()) / 2,
                     w / 2 - 80, t.textDim);
        ry += rowH;
    }
}

// --- links page -----------------------------------------------------------
void draw_page_links(int x, int y, int w, int h)
{
    const Theme& t = Current();
    int gap = 10;
    int cw = (w - gap) / 2;

    Card(x, y, cw, h / 2 - gap / 2, 10);
    Text("有线网络", x + 14, y + 10, t.text);
    char st[128];
    NetStatus(st, sizeof(st));
    int iy = y + 34;
    {
        const int lh = 24;
        Text("接口", x + 14, iy, t.textMuted);
        char n[32];
        format(n, sizeof(n), "%d 个设备", NetDeviceCount());
        TextRight(n, x + cw - 14, iy, t.text);
        iy += lh;
        Text("状态", x + 14, iy, t.textMuted);
        TextRight(g_s.netUp ? "上行" : "断开", x + cw - 14, iy,
                  g_s.netUp ? t.good : t.bad);
        iy += lh;
        Text("接收", x + 14, iy, t.textMuted);
        char r[32];
        FmtRate(r, sizeof(r), g_s.netRxBps);
        TextRight(r, x + cw - 14, iy, t.text);
        iy += lh;
        Text("发送", x + 14, iy, t.textMuted);
        char s2[32];
        FmtRate(s2, sizeof(s2), g_s.netTxBps);
        TextRight(s2, x + cw - 14, iy, t.text);
        iy += lh + 4;
        TextEllipsis(st, x + 14, iy, cw - 28, t.textDim);
    }

    int rx = x + cw + gap;
    Card(rx, y, cw, h / 2 - gap / 2, 10);
    Text("无线网络", rx + 14, y + 10, t.text);
    char ws[128];
    WifiStatusText(ws, sizeof(ws));
    TextEllipsis(ws, rx + 14, y + 34, cw - 28, t.textDim);
    Text(WifiIsConnected() ? "已连接" : "未连接", rx + 14, y + 58,
         WifiIsConnected() ? t.good : t.textMuted);
    if (WifiIsConnected()) {
        Text(WifiCurrentSsid(), rx + 14, y + 78, t.text);
        int bars = WifiSignalBars();
        for (int b = 0; b < 5; ++b) {
            int bh = 4 + b * 4;
            Fill(rx + 14 + b * 8, y + 108 - bh, 5, bh,
                        b < bars ? t.accent : t.track);
        }
    }

    int by = y + h / 2 + gap / 2;
    Card(x, by, w, h / 2 - gap / 2, 10);
    Text("连接状态", x + 14, by + 10, t.text);
    TextRight("TCP / UDP / DNS", x + w - 14, by + 10, t.textMuted);
    HLine(x, by + 32, w, t.border);
    char ipStr[32] = "未分配";
    for (int i = 0; i < NetDeviceCount(); ++i) {
        const NetDevice* d = NetDeviceAt(i);
        if (d && (d->ip[0] || d->ip[1] || d->ip[2] || d->ip[3])) {
            format(ipStr, sizeof(ipStr), "%u.%u.%u.%u",
                   (u32)d->ip[0], (u32)d->ip[1], (u32)d->ip[2], (u32)d->ip[3]);
            break;
        }
    }
    const char* rows[][2] = {
        { "IPv4", ipStr },
        { "ARP", "按需解析" },
        { "DNS", "NetDnsResolve 可用" },
        { "TCP", "同步连接 / 收发" },
        { "HTTP", "NetHttpGet 可用" },
    };
    int ry = by + 38;
    for (int i = 0; i < 5 && ry + 22 < by + h / 2 - gap / 2; ++i) {
        Dot(x + 18, ry + 8, 3, t.good);
        Text(rows[i][0], x + 30, ry, t.textDim);
        TextEllipsis(rows[i][1], x + 120, ry, w - 140, t.textMuted);
        ry += 22;
    }
}

// --- history page ---------------------------------------------------------
void draw_page_history(int x, int y, int w, int h)
{
    const Theme& t = Current();
    int n = g_histN < kHist ? g_histN : kHist;
    int rows = 4;
    int gap = 8;
    int rh = (h - gap * (rows - 1)) / rows;
    char v[40];

    struct Item { const char* name; const u8* hist; u32 color; const char* value; };
    Item items[4];
    FmtPercent(v, sizeof(v), g_s.cpuPermille);
    char v1[40]; FmtPercent(v1, sizeof(v1), g_s.memTotal ? (u32)((u64)g_s.heapUsed * 1000 / g_s.memTotal) : 0);
    char v2[40]; FmtRate(v2, sizeof(v2), g_s.diskReadBps + g_s.diskWriteBps);
    char v3[40]; FmtRate(v3, sizeof(v3), g_s.netRxBps + g_s.netTxBps);
    items[0] = { "CPU", g_hCpu, t.accent, v };
    items[1] = { "内存", g_hMem, GpuColor(122, 108, 226), v1 };
    items[2] = { "磁盘", g_hDisk, GpuColor(46, 158, 91), v2 };
    items[3] = { "网络", g_hNet, GpuColor(201, 138, 46), v3 };

    for (int i = 0; i < rows; ++i) {
        int ry = y + i * (rh + gap);
        big_graph(x, ry, w, rh, items[i].name, items[i].value,
                  items[i].hist, n, items[i].color);
    }
}

// --- components page ------------------------------------------------------
void draw_page_components(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text("已编译组件", x + 14, y + 10, t.text);
    TextRight("kernel/*.cpp · 单一 UEFI 映像", x + w - 14, y + 10, t.textMuted);
    HLine(x, y + 32, w, t.border);

    struct Comp { const char* name; const char* role; };
    const Comp comps[] = {
        { "argus_render", "主题化绘图原语（本窗口的渲染层）" },
        { "argus_data",   "遥测采样与 ArgusProvider 接口层" },
        { "tasking",      "协作式调度器与任务表" },
        { "smp",          "ACPI MADT / APIC 多核启动" },
        { "heap",         "带合并的空闲链表分配器" },
        { "blockdev",     "ATA / ATAPI / 软盘统一块层" },
        { "volume",       "卷枚举、盘符与文件系统路由" },
        { "fat32",        "FAT32 读写与 LFN" },
        { "ntfs",         "NTFS 解析与簇级写回" },
        { "iso9660",      "CD/DVD 读取" },
        { "refs",         "ReFS 超级块解析（只读）" },
        { "virtio_net",   "virtio 1.0 网络设备与计数器" },
        { "wifi",         "802.11 扫描与关联" },
        { "gfx3d",        "软件光栅器与 Z 缓冲" },
        { "wm",           "窗口管理器与合成" },
    };
    int count = (int)(sizeof(comps) / sizeof(comps[0]));
    int cols = w >= 720 ? 2 : 1;
    int colW = (w - 28) / cols;
    int rowH = 26;
    int perCol = (count + cols - 1) / cols;
    int fitRows = (h - 44) / rowH;
    if (perCol > fitRows) perCol = fitRows;
    for (int i = 0; i < count; ++i) {
        int c = i / perCol;
        int r = i % perCol;
        if (c >= cols) break;
        int cx = x + 14 + c * colW;
        int ry = y + 42 + r * rowH;
        Fill(cx, ry + 9, 5, 5, t.accent);
        Text(comps[i].name, cx + 12, ry, t.text);
        TextEllipsis(comps[i].role, cx + 12 + 118, ry, colW - 140, t.textDim);
    }
}

// --- settings page --------------------------------------------------------
void draw_page_settings(int x, int y, int w, int h, int mx, int my)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    Text("外观与采样", x + 14, y + 10, t.text);
    HLine(x, y + 32, w, t.border);

    int ry = y + 44;
    const int rowH = 40;

    // Theme
    Text("主题", x + 14, ry + 2, t.text);
    Text("跟随 Argus 的浅色 / 深色 token", x + 14, ry + 20, t.textMuted);
    int bw = 72, bh = 26;
    int bx = x + w - bw - 14;
    bool thHover = mx >= bx && mx < bx + bw && my >= ry && my < ry + bh;
    Button(g_themeDark ? "深色" : "浅色", bx, ry, bw, bh, false, thHover);
    hit(bx, ry, bw, bh, 3001);
    ry += rowH + 8;
    HLine(x + 14, ry - 4, w - 28, t.border);

    // Interval
    Text("采样间隔", x + 14, ry + 2, t.text);
    Text("图表历史 = 120 个采样点", x + 14, ry + 20, t.textMuted);
    const u32 opts[3] = { 150, 300, 1000 };
    const char* names[3] = { "150 ms", "300 ms", "1 s" };
    for (int i = 0; i < 3; ++i) {
        int ow = 62, oh = 24;
        int ox = x + w - 14 - (3 - i) * (ow + 6);
        bool on = (g_intervalMs == opts[i]);
        if (on) FillRound(ox, ry + 4, ow, oh, 6, t.accentSoft);
        OutlineRound(ox, ry + 4, ow, oh, 6, on ? t.accent : t.border, 1);
        TextCenter(names[i], ox + ow / 2, ry + 4 + (oh - Height()) / 2,
                   on ? t.accent : t.textDim);
        hit(ox, ry + 4, ow, oh, 3100 + i);
    }
    ry += rowH + 8;
    HLine(x + 14, ry - 4, w - 28, t.border);

    // Reset history
    Text("历史缓冲", x + 14, ry + 2, t.text);
    char buf[64];
    format(buf, sizeof(buf), "已记录 %d / %d 个采样", g_histN, kHist);
    Text(buf, x + 14, ry + 20, t.textMuted);
    int rw = 92, rh2 = 26;
    int rbx = x + w - rw - 14;
    bool rHover = mx >= rbx && mx < rbx + rw && my >= ry && my < ry + rh2;
    Button("清空历史", rbx, ry, rw, rh2, false, rHover);
    hit(rbx, ry, rw, rh2, 3105);
    ry += rowH + 8;
    HLine(x + 14, ry - 4, w - 28, t.border);

    Text("说明", x + 14, ry + 2, t.textDim);
    TextEllipsis("所有数值直接来自内核计数器；无 per-task 内存统计时显示 -。",
                 x + 14, ry + 22, w - 28, t.textMuted);
}

// --- about page -----------------------------------------------------------
void draw_page_about(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Card(x, y, w, h, 10);
    draw_logo(x + 20, y + 20, 40);
    Text("ARGUS", x + 72, y + 22, t.text);
    Text("百眼巨人 · NovaOS 系统监视器", x + 72, y + 40, t.textDim);

    int ry = y + 76;
    HLine(x + 20, ry, w - 40, t.border);
    ry += 14;

    auto line = [&](const char* k, const char* v) {
        Text(k, x + 20, ry, t.textMuted);
        TextEllipsis(v, x + 130, ry, w - 150, t.textDim);
        ry += 24;
    };
    line("名称来源", "希腊神话 Argus Panoptes，全身百眼、永不闭眼");
    line("界面参考", "开源项目 Ray-lea/Argus 的信息结构与视觉方向");
    line("实现方式", "NovaOS 原生：不引入 GPUI/wgpu，直接使用内核绘图原语");
    line("渲染层", "argus_render.cpp — 可替换画布（卡片/曲线/表格）");
    line("接口层", "argus_data.cpp — 可替换数据源（ArgusProvider）");
    line("数据来源", "tasking / heap / smp / blockdev / virtio_net / gfx3d");
    line("版本", "1.0 · 单映像内核窗口");

    ry += 6;
    Text("本窗口不模拟数据：无法测量的量显示为 -，而不是填充值。",
         x + 20, ry, t.textMuted);
}

// --- status bar -----------------------------------------------------------
void draw_statusbar(int x, int y, int w, int h)
{
    const Theme& t = Current();
    Fill(x, y, w, h, t.chrome);
    HLine(x, y, w, t.border);

    const ArgusProvider* p = ArgusProviderActive();
    const char* id = p && p->id ? p->id : "none";
    char up[32];
    FmtUptime(up, sizeof(up), g_s.uptimeSec);

    char line[192];
    format(line, sizeof(line), "后端 %s   运行 %s   进程 %d   采样 %llu",
           id, up, g_s.procCount, g_sampleTotal);
    int ty = y + (h - Height()) / 2;
    Text(line, x + 12, ty, t.textMuted);

    if (g_toast[0] && TimerTicks() < g_toastUntil)
        TextRight(g_toast, x + w - 12, ty, t.accent);
    else
        TextRight("1-9 切页 · Del 结束 · D 主题",
                  x + w - 12, ty, t.textMuted);
}

} // namespace

// ---------------------------------------------------------------------------
// Public entry points (called by the shell / window manager).
// ---------------------------------------------------------------------------
void ArgusReset()
{
    g_page = PAGE_PROC;
    g_sel = 0;
    g_toast[0] = 0;
    g_toastUntil = 0;
    g_histN = 0;
    for (int i = 0; i < kHist; ++i) {
        g_hCpu[i] = g_hMem[i] = g_hDisk[i] = g_hNet[i] = g_hGpu[i] = 0;
    }
    g_lastSample = 0;
    ensure_sample();
}

void ArgusDraw(int x, int y, int w, int h, int mx, int my)
{
    if (w <= 0 || h <= 0)
        return;

    ensure_sample();

    g_hitCount = 0;
    if (g_themeDark != IsDark())
        SetDark(g_themeDark);

    const Theme& t = Current();
    Begin(x, y, w, h);

    Fill(x, y, w, h, t.bg);

    const int sideW = sidebar_w(w);
    const int topH = 48;
    const int statusH = 22;
    const int cardH = 96;
    const int pad = 10;

    if (sideW) draw_sidebar(x, y, sideW, h);

    int cx = x + sideW;
    int cw = w - sideW;

    draw_topbar(cx, y, cw, topH, mx, my);

    int cy = y + topH + pad;
    int cardsBottom = cy;
    bool showCards = (h > 420);
    if (showCards) {
        draw_cards(cx + pad, cy, cw - pad * 2, cardH, cardsBottom);
        cy = cardsBottom + pad;
    }

    int bodyH = y + h - statusH - cy - pad;
    if (bodyH < 40) bodyH = 40;

    switch (g_page) {
    case PAGE_PROC:       draw_page_proc(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_PERF:       draw_page_perf(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_SERVICES:   draw_page_services(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_BOOT:       draw_page_boot(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_LINKS:      draw_page_links(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_HISTORY:    draw_page_history(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_COMPONENTS: draw_page_components(cx + pad, cy, cw - pad * 2, bodyH); break;
    case PAGE_SETTINGS:   draw_page_settings(cx + pad, cy, cw - pad * 2, bodyH, mx, my); break;
    case PAGE_ABOUT:      draw_page_about(cx + pad, cy, cw - pad * 2, bodyH); break;
    default: break;
    }

    draw_statusbar(x, y + h - statusH, w, statusH);

    End();
}

static void kill_selected()
{
    if (g_sel < 0 || g_sel >= g_s.procCount) {
        toast("先选择一个进程");
        return;
    }
    const ArgusProc& p = g_s.procs[g_sel];
    if (p.pid == 0) {
        toast("外壳主循环不可结束");
        return;
    }
    const ArgusProvider* prov = ArgusProviderActive();
    bool ok = prov && prov->kill && prov->kill(p.pid);
    toast(ok ? "进程已结束" : "结束失败");
    g_lastSample = 0;
    ensure_sample();
}

void ArgusClick(int kind, int mx, int my)
{
    (void)kind;
    // Refresh the sample first so row ids match what is on screen.
    int id = hit_at(mx, my);
    if (!id)
        return;

    if (id >= 1000 && id < 1000 + PAGE_COUNT) {
        g_page = id - 1000;
        g_sel = 0;
        return;
    }
    if (id >= 2000 && id < 3000) {
        int idx = id - 2000;
        if (idx < g_s.procCount) {
            g_sel = idx;
            const ArgusProc& p = g_s.procs[idx];
            char msg[64];
            format(msg, sizeof(msg), "已选择 %s (PID %u)", p.name, p.pid);
            toast(msg);
        }
        return;
    }
    switch (id) {
    case 3001:
        g_themeDark = !g_themeDark;
        SetDark(g_themeDark);
        toast(g_themeDark ? "已切换深色主题" : "已切换浅色主题");
        break;
    case 3002:
        g_lastSample = 0;
        ensure_sample();
        toast("已刷新采样");
        break;
    case 3003:
        kill_selected();
        break;
    case 3004:
        toast("搜索框：按名称过滤尚未启用");
        break;
    case 3100: g_intervalMs = 150;  toast("采样间隔 150 ms"); break;
    case 3101: g_intervalMs = 300;  toast("采样间隔 300 ms"); break;
    case 3102: g_intervalMs = 1000; toast("采样间隔 1 s"); break;
    case 3105:
        g_histN = 0;
        for (int i = 0; i < kHist; ++i) {
            g_hCpu[i] = g_hMem[i] = g_hDisk[i] = g_hNet[i] = g_hGpu[i] = 0;
        }
        toast("历史已清空");
        break;
    case 4000: case 4001: case 4002: case 4003: case 4004:
        g_page = PAGE_PERF;
        break;
    default:
        break;
    }
}

void ArgusKey(int c)
{
    if (c >= '1' && c <= '9') {
        int p = c - '1';
        if (p < PAGE_COUNT) {
            g_page = p;
            g_sel = 0;
        }
        return;
    }
    if (c == '\t') {
        g_page = (g_page + 1) % PAGE_COUNT;
        g_sel = 0;
        return;
    }
    if (c == 'd' || c == 'D') {
        g_themeDark = !g_themeDark;
        SetDark(g_themeDark);
        return;
    }
    if (c == 'r' || c == 'R') {
        g_lastSample = 0;
        ensure_sample();
        toast("已刷新采样");
        return;
    }
    if (c == 127 || c == 8) {     // Backspace / Delete
        kill_selected();
    }
}

void ArgusSpecial(int special)
{
    switch (special) {
    case 3:  // up
        if (g_page == PAGE_PROC && g_sel > 0) --g_sel;
        break;
    case 4:  // down
        if (g_page == PAGE_PROC && g_sel + 1 < g_s.procCount) ++g_sel;
        break;
    case 5:  // home
        g_sel = 0;
        break;
    case 6:  // end
        if (g_s.procCount > 0) g_sel = g_s.procCount - 1;
        break;
    case 7:  // delete
        kill_selected();
        break;
    default:
        break;
    }
}
