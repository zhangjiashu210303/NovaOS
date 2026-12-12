#include "ttf.h"
#include "fs.h"
#include "gpu.h"
#include "heap.h"
#include "serial.h"

// ---------------------------------------------------------------------------
// Big-endian readers.  TrueType is a big-endian format on every host.
// ---------------------------------------------------------------------------
static u16 be16(const u8* p) { return (u16)((u16)p[0] << 8 | p[1]); }
static i16 bei16(const u8* p) { return (i16)be16(p); }
static u32 be32(const u8* p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}
static i16 f2dot14(const u8* p) { return (i16)be16(p); }

struct TtfTable { u32 off, len; };

struct TtfFace {
    u8*  data;
    u32  size;
    // sfnt table directory (offsets are into `data`)
    u32  numTables;
    TtfTable cmap, glyf, loca, hmtx, head, hhea, maxp;

    u16  unitsPerEm;
    i16  indexToLocFormat;
    u16  numGlyphs;
    u16  numberOfHMetrics;
    i16  ascender, descender;
    i16  capHeight;              // OS/2 sCapHeight (fallback ascender*0.72)
    bool longLoca;

    // selected cmap subtable
    u32  cmapSub;        // offset of the subtable
    int  cmapFormat;
    u32  cmapSegCount;   // format 4
    u32  cmapGroups;     // format 12

    bool valid;
};

static TtfFace g_face;
static bool    g_inited = false;
static char    g_faceName[64] = "";

// ---------------------------------------------------------------------------
// Table directory
// ---------------------------------------------------------------------------
static bool find_table(TtfFace& f, const char* tag, TtfTable& out) {
    for (u32 i = 0; i < f.numTables; ++i) {
        const u8* e = f.data + 12 + i * 16;
        if (e[0] == (u8)tag[0] && e[1] == (u8)tag[1] &&
            e[2] == (u8)tag[2] && e[3] == (u8)tag[3]) {
            out.off = be32(e + 8);
            out.len = be32(e + 12);
            if ((u64)out.off + out.len > f.size) return false;
            return true;
        }
    }
    return false;
}

static bool parse_sfnt(TtfFace& f, u32 base, u32 limit) {
    if (base + 12 > limit) return false;
    u32 ver = be32(f.data + base);
    if (ver != 0x00010000u && ver != 0x74727565u /* 'true' */) return false;
    u16 n = be16(f.data + base + 4);
    if (base + 12u + (u32)n * 16u > limit) return false;

    // Temporarily point the directory reader at this sfnt by recording an
    // absolute base; find_table uses base+12+i*16, so fold base into lookups.
    f.numTables = n;
    // We store absolute table offsets by re-basing: use a local directory walk.
    TtfTable* tabs = (TtfTable*)kzalloc(sizeof(TtfTable) * n, 16);
    if (!tabs) return false;
    bool ok = true;
    for (u16 i = 0; i < n; ++i) {
        const u8* e = f.data + base + 12 + (u32)i * 16;
        tabs[i].off = base + be32(e + 8);
        tabs[i].len = be32(e + 12);
        if ((u64)tabs[i].off + tabs[i].len > limit) { ok = false; break; }
    }
    auto grab = [&](const char* tag, TtfTable& out) -> bool {
        for (u16 i = 0; i < n; ++i) {
            const u8* e = f.data + base + 12 + (u32)i * 16;
            if (e[0] == (u8)tag[0] && e[1] == (u8)tag[1] &&
                e[2] == (u8)tag[2] && e[3] == (u8)tag[3]) {
                out = tabs[i];
                return true;
            }
        }
        return false;
    };
    ok = ok && grab("cmap", f.cmap) && grab("glyf", f.glyf) &&
         grab("loca", f.loca) && grab("hmtx", f.hmtx) &&
         grab("head", f.head) && grab("hhea", f.hhea) &&
         grab("maxp", f.maxp);
    kfree(tabs);
    if (!ok) return false;

    const u8* h = f.data + f.head.off;
    f.unitsPerEm = be16(h + 18);
    f.indexToLocFormat = bei16(h + 50);
    f.longLoca = f.indexToLocFormat != 0;
    if (!f.unitsPerEm) return false;

    const u8* m = f.data + f.maxp.off;
    f.numGlyphs = be16(m + 4);
    const u8* hh = f.data + f.hhea.off;
    f.ascender = bei16(hh + 4);
    f.descender = bei16(hh + 6);
    f.numberOfHMetrics = be16(hh + 34);
    if (!f.numGlyphs) return false;

    // Cap height drives em scaling: ascender (typo ascender + line gap) is far
    // taller than the visible cap height, so using it makes UI text tiny and
    // thin (sub-pixel stems).  OS/2 v2+ stores sCapHeight at offset 88.
    f.capHeight = (i16)((i64)f.ascender * 72 / 100);
    TtfTable os2;
    if (grab("OS/2", os2) && os2.len >= 90) {
        u16 os2ver = be16(f.data + os2.off);
        if (os2ver >= 2) {
            i16 ch = bei16(f.data + os2.off + 88);
            if (ch > 0) f.capHeight = ch;
        }
    }
    if (f.capHeight <= 0) f.capHeight = f.ascender;

    // Validate loca array length.
    u64 need = (u64)(f.numGlyphs + 1) * (f.longLoca ? 4 : 2);
    if (need > f.loca.len) return false;

    // Pick the best Unicode cmap: prefer format 12 (full range), else 4.
    u16 subCount = be16(f.data + f.cmap.off + 2);
    f.cmapSub = 0; f.cmapFormat = 0;
    u32 best = 0; // rank: format 12 (windows full) > 4 (windows) > any
    for (u16 i = 0; i < subCount; ++i) {
        const u8* rec = f.data + f.cmap.off + 4 + (u32)i * 8;
        u16 plat = be16(rec), enc = be16(rec + 2);
        u32 off = f.cmap.off + be32(rec + 4);
        if (off + 2 > f.size) continue;
        int fmt = be16(f.data + off);
        u32 rank = 0;
        if (fmt == 12 && plat == 3) rank = 3;
        else if (fmt == 4 && plat == 3 && enc == 1) rank = 2;
        else if (fmt == 4 && plat == 3) rank = 1;
        else if (fmt == 4) rank = 1;
        if (rank > best) {
            best = rank; f.cmapSub = off; f.cmapFormat = fmt;
        }
    }
    if (!f.cmapSub) return false;
    if (f.cmapFormat == 4) {
        f.cmapSegCount = be16(f.data + f.cmapSub + 6) / 2;
    } else if (f.cmapFormat == 12) {
        f.cmapGroups = be32(f.data + f.cmapSub + 12);
    }
    f.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// cmap lookup: Unicode codepoint -> glyph index
// ---------------------------------------------------------------------------
static u16 cmap_lookup(const TtfFace& f, u32 cp) {
    if (!f.valid) return 0;
    const u8* s = f.data + f.cmapSub;
    if (f.cmapFormat == 4) {
        const u8* end = s + 14;                       // endCode[]
        const u8* start = end + (u32)f.cmapSegCount * 2 + 2; // + reservedPad
        const u8* delta = start + (u32)f.cmapSegCount * 2;
        const u8* range = delta + (u32)f.cmapSegCount * 2;
        for (u32 i = 0; i < f.cmapSegCount; ++i) {
            u16 e = be16(end + i * 2);
            if (cp > e) continue;
            u16 st = be16(start + i * 2);
            if (cp < st) return 0;
            u16 d = be16(delta + i * 2);
            u16 ro = be16(range + i * 2);
            if (ro == 0) return (u16)((cp + d) & 0xffff);
            u32 gi = ro + (cp - st);
            const u8* gp = range + i * 2 + ro + (cp - st) * 2;
            u16 g = be16(gp);
            return g ? (u16)(g + d) : 0;
            (void)gi;
        }
        return 0;
    } else if (f.cmapFormat == 12) {
        const u8* g = s + 16;
        // groups are sorted; linear scan is fine for the glyphs we touch.
        for (u32 i = 0; i < f.cmapGroups; ++i) {
            const u8* grp = g + (u64)i * 12;
            u32 st = be32(grp), en = be32(grp + 4), sg = be32(grp + 8);
            if (cp < st) return 0;
            if (cp <= en) return (u16)(sg + (cp - st));
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// glyf access
// ---------------------------------------------------------------------------
static u32 glyph_offset(const TtfFace& f, u16 gid) {
    if (gid >= f.numGlyphs) return 0;
    const u8* p = f.data + f.loca.off + (u64)gid * (f.longLoca ? 4 : 2);
    // indexToLocFormat=1 (long): entries are already byte offsets into glyf.
    // indexToLocFormat=0 (short): entries are word offsets -> multiply by 2.
    return f.longLoca ? be32(p) : (u32)be16(p) * 2;
}

static u32 glyph_length(const TtfFace& f, u16 gid) {
    u32 a = glyph_offset(f, gid), b = glyph_offset(f, gid + 1);
    return b > a ? b - a : 0;
}

static u16 hmetric_advance(const TtfFace& f, u16 gid) {
    if (!f.numberOfHMetrics) return f.unitsPerEm;
    u16 idx = gid < f.numberOfHMetrics ? gid : (u16)(f.numberOfHMetrics - 1);
    return be16(f.data + f.hmtx.off + (u32)idx * 4);
}

// ---------------------------------------------------------------------------
// Outline buffer: a polyline in font units.  Quadratic curves are flattened.
// ---------------------------------------------------------------------------
static void* ttf_realloc(void* old, usize oldBytes, usize newBytes) {
    void* p = kmalloc(newBytes, 16);
    if (!p) return 0;
    if (old && oldBytes) memcpy(p, old, oldBytes);
    if (old) kfree(old);
    return p;
}

struct Pt { i16 x, y; };

struct Outline {
    Pt*  pts;
    int  n;
    int  cap;
    // contour end indices (exclusive)
    int* ends;
    int  nEnds;
    int  endsCap;
};

static bool outline_push(Outline& o, i16 x, i16 y) {
    if (o.n >= o.cap) {
        int nc = o.cap ? o.cap * 2 : 128;
        Pt* p = (Pt*)ttf_realloc(o.pts, (usize)o.cap * sizeof(Pt), (usize)nc * sizeof(Pt));
        if (!p) return false;
        o.pts = p; o.cap = nc;
    }
    o.pts[o.n].x = x; o.pts[o.n].y = y; ++o.n;
    return true;
}
static bool outline_end(Outline& o) {
    if (o.nEnds >= o.endsCap) {
        int nc = o.endsCap ? o.endsCap * 2 : 16;
        int* p = (int*)ttf_realloc(o.ends, (usize)o.endsCap * sizeof(int), (usize)nc * sizeof(int));
        if (!p) return false;
        o.ends = p; o.endsCap = nc;
    }
    o.ends[o.nEnds++] = o.n;
    return true;
}
static void outline_clear(Outline& o) { o.n = 0; o.nEnds = 0; }

// Add a quadratic segment p0 -> ctrl -> p2, flattened with `steps`.
static bool add_quad(Outline& o, i16 x0, i16 y0, i16 cx, i16 cy,
                     i16 x2, i16 y2, int steps) {
    for (int i = 1; i <= steps; ++i) {
        float t = (float)i / steps, u = 1.0f - t;
        float x = u * u * x0 + 2 * u * t * cx + t * t * x2;
        float y = u * u * y0 + 2 * u * t * cy + t * t * y2;
        if (!outline_push(o, (i16)x, (i16)y)) return false;
    }
    return true;
}

// Parse a simple glyph's point list into contours (font units).
static bool parse_simple(const TtfFace& f, const u8* g, u32 len, Outline& o,
                         i16 dx, i16 dy, float sx, float sy) {
    if (len < 10) return false;
    int nCont = bei16(g);
    if (nCont <= 0) return false;
    const u8* p = g + 10;
    if ((u32)(p - g) + (u32)nCont * 2 > len) return false;
    const u8* endPts = p;
    int nPts = be16(endPts + (nCont - 1) * 2) + 1;
    if (nPts <= 0 || nPts > 4096) return false;
    p = endPts + (u32)nCont * 2;
    u16 instrLen = be16(p); p += 2 + instrLen;
    if ((u32)(p - g) > len) return false;

    const u8* flags = p;
    const u8* gend = g + len;                    // end of this glyph's data
    bool* onCurve = (bool*)kzalloc((usize)nPts, 1);
    u8*   perFlag = (u8*)kzalloc((usize)nPts, 1);
    i16* xs = (i16*)kzalloc((usize)nPts * 2, 16);
    i16* ys = (i16*)kzalloc((usize)nPts * 2, 16);
    if (!onCurve || !perFlag || !xs || !ys) {
        kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false;
    }
    // TrueType simple-glyph layout: [flag array (RLE)] [x deltas] [y deltas].
    // Expand the flag array once, recording each point's flag byte.
    const u8* fp = flags;
    for (int i = 0; i < nPts; ) {
        if (fp >= gend) { kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false; }
        u8 fl = *fp++;
        int rep = (fl & 0x08) ? ((fp < gend) ? *fp++ : 0) : 0;
        int count = rep + 1;
        for (int k = 0; k < count && i < nPts; ++k, ++i) {
            onCurve[i] = (fl & 0x01) != 0;
            perFlag[i] = fl;
        }
    }
    // x deltas begin right after the flag array, one signed value per point
    // whose flag requests it; y deltas follow the x block.
    int vx = 0, vy = 0;
    for (int i = 0; i < nPts; ++i) {
        u8 fl = perFlag[i];
        if (fl & 0x02) {                       // short (1 byte, signed by 0x10)
            if (fp >= gend) { kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false; }
            int d = *fp++;
            vx += (fl & 0x10) ? d : -d;
        } else if (!(fl & 0x10)) {             // 16-bit signed
            if (fp + 2 > gend) { kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false; }
            vx += bei16(fp); fp += 2;
        }                                      // else: same as previous (delta 0)
        xs[i] = (i16)vx;
    }
    for (int i = 0; i < nPts; ++i) {
        u8 fl = perFlag[i];
        if (fl & 0x04) {                       // short (1 byte, signed by 0x20)
            if (fp >= gend) { kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false; }
            int d = *fp++;
            vy += (fl & 0x20) ? d : -d;
        } else if (!(fl & 0x20)) {             // 16-bit signed
            if (fp + 2 > gend) { kfree(onCurve); kfree(perFlag); kfree(xs); kfree(ys); return false; }
            vy += bei16(fp); fp += 2;
        }
        ys[i] = (i16)vy;
    }
    kfree(perFlag);

    // Emit contours with quadratic flattening.
    int start = 0;
    bool ok = true;
    for (int c = 0; c < nCont; ++c) {
        int end = be16(endPts + c * 2) + 1;
        if (end <= start) { start = end; continue; }
        // First point; if it is off-curve, find the implied on-curve start.
        i16 fx = xs[start], fy = ys[start];
        bool fOn = onCurve[start];
        if (!fOn) {
            bool prevOn = onCurve[end - 1];
            i16 px = xs[end - 1], py = ys[end - 1];
            if (prevOn) { fx = (i16)((px + fx) / 2); fy = (i16)((py + fy) / 2); }
            else { fx = (i16)((px + fx) / 2); fy = (i16)((py + fy) / 2); }
        }
        i16 curx = fx, cury = fy;
        if (!outline_push(o, (i16)(dx + sx * curx), (i16)(dy + sy * cury))) { ok = false; break; }
        int i = start;
        // If first was off-curve, our loop should begin from the next point
        // but keep control at start; handle generically below.
        int begin = fOn ? start + 1 : start;
        i16 cx = 0, cy = 0; bool hasCtrl = false;
        for (i = begin; i < end; ++i) {
            i16 x = xs[i], y = ys[i];
            if (onCurve[i]) {
                if (hasCtrl) {
                    ok = add_quad(o, (i16)(dx + sx * curx), (i16)(dy + sy * cury),
                                  (i16)(dx + sx * cx), (i16)(dy + sy * cy),
                                  (i16)(dx + sx * x), (i16)(dy + sy * y), 6);
                    if (!ok) break;
                    hasCtrl = false;
                } else {
                    ok = outline_push(o, (i16)(dx + sx * x), (i16)(dy + sy * y));
                    if (!ok) break;
                }
                curx = x; cury = y;
            } else {
                if (hasCtrl) {
                    i16 mx = (i16)((cx + x) / 2), my = (i16)((cy + y) / 2);
                    ok = add_quad(o, (i16)(dx + sx * curx), (i16)(dy + sy * cury),
                                  (i16)(dx + sx * cx), (i16)(dy + sy * cy),
                                  (i16)(dx + sx * mx), (i16)(dy + sy * my), 6);
                    if (!ok) break;
                    curx = mx; cury = my;
                }
                cx = x; cy = y; hasCtrl = true;
            }
        }
        if (ok && hasCtrl) {
            ok = add_quad(o, (i16)(dx + sx * curx), (i16)(dy + sy * cury),
                          (i16)(dx + sx * cx), (i16)(dy + sy * cy),
                          (i16)(dx + sx * fx), (i16)(dy + sy * fy), 6);
        }
        if (!ok) break;
        outline_end(o);
        start = end;
    }
    kfree(onCurve); kfree(xs); kfree(ys);
    return ok;
}

// Recursively append a glyph's outline (handles composite components).
static bool build_outline(const TtfFace& f, u16 gid, Outline& o,
                          i16 dx, i16 dy, float sx, float sy, int depth) {
    if (depth > 6 || gid >= f.numGlyphs) return true;
    u32 off = glyph_offset(f, gid), len = glyph_length(f, gid);
    // loca entries are byte offsets RELATIVE TO the glyf table, not to the
    // file start.  Adding f.glyf.off is essential (else every glyph reads
    // garbage from the sfnt directory).
    if (!len || off + len > f.glyf.len) return true;
    const u8* g = f.data + f.glyf.off + off;
    i16 nCont = bei16(g);
    if (nCont >= 0) return parse_simple(f, g, len, o, dx, dy, sx, sy);

    // Composite glyph
    const u8* p = g + 10;
    u16 flags;
    do {
        if ((u32)(p - g) + 4 > len) return false;
        flags = be16(p); u16 gi = be16(p + 2); p += 4;
        i16 arg1, arg2;
        if (flags & 0x0001) { arg1 = bei16(p); arg2 = bei16(p + 2); p += 4; }
        else { arg1 = (i8)p[0]; arg2 = (i8)p[1]; p += 2; }
        float a = 1.f, b = 0.f, c = 0.f, d = 1.f;
        if (flags & 0x0008) { a = f2dot14(p) / 16384.f; p += 2; d = a; }
        else if (flags & 0x0040) {
            a = f2dot14(p) / 16384.f; b = f2dot14(p + 2) / 16384.f;
            c = f2dot14(p + 4) / 16384.f; d = f2dot14(p + 6) / 16384.f; p += 8;
        } else if (flags & 0x0080) { a = f2dot14(p)/16384.f; d = f2dot14(p+2)/16384.f; p += 4; }
        i16 cdx, cdy;
        if (flags & 0x0002) { cdx = arg1; cdy = arg2; } // args are xy values
        else { cdx = 0; cdy = 0; }                       // point matching: approximate
        i16 ndx = (i16)(dx + sx * (a * cdx + c * cdy));
        i16 ndy = (i16)(dy + sy * (b * cdx + d * cdy));
        if (!build_outline(f, gi, o, ndx, ndy, sx * a, sy * d, depth + 1)) return false;
    } while (flags & 0x0020);
    return true;
}

// ---------------------------------------------------------------------------
// Scanline fill with non-zero winding into the GPU framebuffer.
// Points are already in pixel coordinates relative to (x, baseline).
// ---------------------------------------------------------------------------
// Antialiased scanline fill with non-zero winding.  Points are in pixel space
// relative to the glyph origin.  We supersample 4x vertically and keep
// intersections at sub-pixel precision horizontally, accumulating coverage
// per output pixel into a small alpha column buffer.  This is what makes a
// 13px CJK ideograph legible instead of a crisp-but-gappy ink sketch: thin
// strokes cover a fraction of a pixel and now get a proportional grey level
// instead of vanishing at the integer cutoff.
static void fill_outline(const Outline& o, int x0, int y0, u32 color) {
    if (!o.n) return;
    int minY = 0x7fffffff, maxY = -0x7fffffff, minX = 0x7fffffff, maxX = -0x7fffffff;
    for (int i = 0; i < o.n; ++i) {
        if (o.pts[i].y < minY) minY = o.pts[i].y;
        if (o.pts[i].y > maxY) maxY = o.pts[i].y;
        if (o.pts[i].x < minX) minX = o.pts[i].x;
        if (o.pts[i].x > maxX) maxX = o.pts[i].x;
    }
    int yStart = minY, yEnd = maxY;
    if (yEnd - yStart > 256) yEnd = yStart + 256;
    int colCount = maxX - minX + 4;
    if (colCount < 1) colCount = 1;
    if (colCount > 512) colCount = 512;

    struct Cross { float x; int dir; };
    Cross* xs = (Cross*)kmalloc((usize)(o.n + 4) * sizeof(Cross), 16);
    u8* cover = (u8*)kzalloc((usize)colCount, 1);
    if (!xs || !cover) { if (xs) kfree(xs); if (cover) kfree(cover); return; }

    const float SUB[4] = { 0.125f, 0.375f, 0.625f, 0.875f };
    for (int py = yStart; py <= yEnd; ++py) {
        // Clear this row's horizontal coverage accumulator.
        for (int c = 0; c < colCount; ++c) cover[c] = 0;

        for (int sub = 0; sub < 4; ++sub) {
            float sy = py + SUB[sub];
            int cnt = 0;
            int contourStart = 0;
            for (int e = 0; e < o.nEnds; ++e) {
                int contourEnd = o.ends[e];
                for (int i = contourStart; i < contourEnd; ++i) {
                    int j = (i + 1 < contourEnd) ? (i + 1) : contourStart;
                    float y1 = o.pts[i].y, y2 = o.pts[j].y;
                    if (((y1 <= sy) && (y2 > sy)) || ((y2 <= sy) && (y1 > sy))) {
                        float t = (sy - y1) / (y2 - y1);
                        float xx = o.pts[i].x + t * (o.pts[j].x - o.pts[i].x);
                        if (cnt < o.n + 4) {
                            xs[cnt].x = xx - minX; xs[cnt].dir = (y2 > y1) ? 1 : -1; ++cnt;
                        }
                    }
                }
                contourStart = contourEnd;
            }
            if (o.nEnds == 0) {
                for (int i = 0; i < o.n; ++i) {
                    int j = (i + 1) % o.n;
                    float y1 = o.pts[i].y, y2 = o.pts[j].y;
                    if (((y1 <= sy) && (y2 > sy)) || ((y2 <= sy) && (y1 > sy))) {
                        float t = (sy - y1) / (y2 - y1);
                        float xx = o.pts[i].x + t * (o.pts[j].x - o.pts[i].x);
                        if (cnt < o.n + 4) {
                            xs[cnt].x = xx - minX; xs[cnt].dir = (y2 > y1) ? 1 : -1; ++cnt;
                        }
                    }
                }
            }
            if (cnt < 2) continue;
            // Sort crossings by x (insertion sort; outlines are small).
            for (int a = 1; a < cnt; ++a) {
                Cross key = xs[a]; int b = a - 1;
                while (b >= 0 && xs[b].x > key.x) { xs[b + 1] = xs[b]; --b; }
                xs[b + 1] = key;
            }
            // Non-zero winding: fill spans while winding != 0, with horizontal
            // anti-aliasing at the two span edges.
            int wind = 0;
            float spanStart = 0.f;
            for (int k = 0; k < cnt; ++k) {
                int prev = wind;
                wind += xs[k].dir;
                if (prev == 0 && wind != 0) spanStart = xs[k].x;
                else if (prev != 0 && wind == 0) {
                    float spanEnd = xs[k].x;
                    int xb = (int)spanStart, xe = (int)spanEnd;
                    for (int cx = xb; cx <= xe; ++cx) {
                        if (cx < 0 || cx >= colCount) continue;
                        float overlap = spanEnd - spanStart;
                        if (cx == xb) overlap -= (spanStart - (float)cx);
                        if (cx == xe) overlap -= ((float)(cx + 1) - spanEnd);
                        if (overlap <= 0.f) continue;
                        if (overlap > 1.f) overlap = 1.f;
                        int add = (int)(overlap * 64.f + 0.5f);  // 4 subrows * 64 = 255
                        int v = cover[cx] + add;
                        cover[cx] = (u8)(v > 255 ? 255 : v);
                    }
                    spanStart = spanEnd;
                }
            }
        }
        for (int cx = 0; cx < colCount; ++cx) {
            if (cover[cx]) GpuFillRectAlpha(x0 + minX + cx, y0 + py, 1, 1, color, cover[cx]);
        }
    }
    kfree(xs);
    kfree(cover);
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
bool TtfInit() {
    if (g_inited) return g_face.valid;
    g_inited = true;
    memset(&g_face, 0, sizeof(g_face));

    const char* names[] = { "float.ttf", "float.ttc", "FLOAT.TTF", "FLOAT.TTC" };
    u8* data = 0;
    u32 size = 0;
    u32 base = 0;
    for (int ni = 0; ni < 4 && !data; ++ni) {
        usize fsize = FsFileSize(names[ni]);
        if (!fsize || fsize > 128u * 1024 * 1024) continue;
        u8* buf = (u8*)kmalloc(fsize, 16);
        if (!buf) continue;
        usize got = FsReadFile(names[ni], buf, fsize);
        if (got < 12) { kfree(buf); continue; }
        // TTC: 'ttcf' then a table of sfnt offsets; pick the first face.
        if (buf[0] == 't' && buf[1] == 't' && buf[2] == 'c' && buf[3] == 'f') {
            u32 nFaces = be32(buf + 8);
            if (!nFaces) { kfree(buf); continue; }
            base = be32(buf + 12);
        } else {
            base = 0;
        }
        data = buf; size = (u32)got;
        strncpy(g_faceName, names[ni], sizeof(g_faceName) - 1);
    }
    if (!data) {
        serial_printf("TTF: no float.ttf/.ttc in root; using bitmap font\n");
        return false;
    }
    g_face.data = data; g_face.size = size;
    bool ok = parse_sfnt(g_face, base, size);
    if (!ok) {
        serial_printf("TTF: %s is not a usable TrueType face\n", g_faceName);
        kfree(data); memset(&g_face, 0, sizeof(g_face)); g_faceName[0] = 0;
        return false;
    }
    serial_printf("TTF: loaded %s - %u glyphs, %u upm, cmap fmt %d\n",
               g_faceName, g_face.numGlyphs, g_face.unitsPerEm, g_face.cmapFormat);
    return true;
}

bool TtfReady() { return g_inited && g_face.valid; }
const char* TtfFaceName() { return g_faceName; }

static int scale_px(int px) {
    if (!g_face.valid) return 0;
    // `px` is the requested on-screen glyph height.  Scale the em box so the
    // CAP height equals px: em = px * unitsPerEm / capHeight.  Using ascender
    // instead makes UI text ~30% smaller with sub-pixel (vanishing) stems.
    int cp = g_face.capHeight > 0 ? g_face.capHeight : g_face.ascender;
    if (cp <= 0) return px;
    return (int)((i64)px * g_face.unitsPerEm / cp);
}

// CJK ideographs fill nearly the whole em box (advance ~= 1em), while egui
// lays them out in a cell only `px` wide.  Two wrong fixes were tried before:
//   * cap scale for both axes -> glyph is ~1.3x the cell, neighbours overlap;
//   * ascender scale for both axes -> glyph squeezed to em=10 at px=12, every
//     stroke under a pixel, integer scanline fill collapses it to ink blobs.
// The correct answer: vertical size uses cap scale (full stroke detail), and
// the horizontal axis is squeezed to fit the cell (see CJK_X_SQUEEZE in
// TtfDraw).  That keeps strokes crisp and glyphs inside their reserved cell.
static int scale_px_for(u32 cp, int px) {
    (void)cp;  // vertical scale is the same for Latin and CJK: cap height
    return scale_px(px);
}

// Fraction of the vertical scale used for the horizontal axis of a CJK
// ideograph, so an em-wide glyph fits the point-size-wide cell egui reserved.
// 0.75 at px=12 maps em=16 -> 12px wide: strokes stay >=1px, no overlap.
static constexpr float CJK_X_SQUEEZE = 0.75f;

int TtfAdvance(u32 cp, int px) {
    if (!TtfReady()) return 0;
    u16 gid = cmap_lookup(g_face, cp);
    if (!gid) return 0;
    int em = scale_px_for(cp, px);
    return (int)((i64)hmetric_advance(g_face, gid) * em / g_face.unitsPerEm);
}

int TtfLineHeight(int px) {
    if (!TtfReady()) return px + 4;
    int em = scale_px(px);
    return (int)((i64)(g_face.ascender - g_face.descender) * em / g_face.unitsPerEm) + 2;
}

int TtfDraw(u32 cp, int x, int baseline, int px, u32 color) {
    if (!TtfReady()) return 0;
    u16 gid = cmap_lookup(g_face, cp);
    if (!gid) return 0;
    int em = scale_px_for(cp, px);
    float s = (float)em / g_face.unitsPerEm;
    bool cjk = cp >= 0x2E80;  // radicals / ideographs / compatibility
    float sx = cjk ? s * CJK_X_SQUEEZE : s;  // squeeze horizontally to fit cell
    Outline o = {0};
    build_outline(g_face, gid, o, 0, 0, sx, -s, 0); // y flips: font up, screen down
    if (!o.n) return (int)((i64)hmetric_advance(g_face, gid) * em / g_face.unitsPerEm);
    fill_outline(o, x, baseline, color);
    // egui already positions each glyph with its own `g.pos.x`, so our return
    // value is advisory.  Report the cell width for CJK (not the em width) to
    // stay consistent if a future caller ever chains advances.
    int adv = (int)((i64)hmetric_advance(g_face, gid) * em / g_face.unitsPerEm);
    if (cjk && adv > px) adv = px;
    kfree(o.pts); kfree(o.ends);
    return adv;
}

static u32 utf8_next(const char* s, int len, int& i) {
    if (i >= len) return 0;
    u8 c = (u8)s[i];
    if (c < 0x80) { ++i; return c; }
    if ((c & 0xe0) == 0xc0 && i + 1 < len) {
        u32 cp = ((u32)(c & 0x1f) << 6) | (s[i + 1] & 0x3f); i += 2; return cp;
    }
    if ((c & 0xf0) == 0xe0 && i + 2 < len) {
        u32 cp = ((u32)(c & 0x0f) << 12) | ((u32)(s[i + 1] & 0x3f) << 6) | (s[i + 2] & 0x3f);
        i += 3; return cp;
    }
    if ((c & 0xf8) == 0xf0 && i + 3 < len) {
        u32 cp = ((u32)(c & 0x07) << 18) | ((u32)(s[i + 1] & 0x3f) << 12) |
                 ((u32)(s[i + 2] & 0x3f) << 6) | (s[i + 3] & 0x3f);
        i += 4; return cp;
    }
    ++i; return 0xfffd;
}

static int utf8_len(const char* s) {
    int n = 0; while (s && s[n]) ++n; return n;
}

int TtfTextWidth(const char* utf8, int px) {
    if (!TtfReady() || !utf8) return 0;
    int len = utf8_len(utf8), i = 0, w = 0;
    while (i < len) {
        u32 cp = utf8_next(utf8, len, i);
        w += TtfAdvance(cp, px);
    }
    return w;
}

int TtfText(const char* utf8, int x, int baseline, int px, u32 color, int spacing) {
    if (!TtfReady() || !utf8) return x;
    int len = utf8_len(utf8), i = 0, pen = x;
    while (i < len) {
        u32 cp = utf8_next(utf8, len, i);
        int adv = TtfDraw(cp, pen, baseline, px, color);
        if (!adv) adv = px / 2;
        pen += adv + spacing;
    }
    return pen;
}
