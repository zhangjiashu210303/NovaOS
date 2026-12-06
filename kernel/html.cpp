#include "html.h"
#include "gpu.h"

// ---------------------------------------------------------------------------
// CSS colour parsing: #rgb / #rrggbb and a handful of named colours.
// ---------------------------------------------------------------------------
struct NamedColor { const char* name; u32 color; };
static const NamedColor kNamedColors[] = {
    { "white", GpuColor(255, 255, 255) }, { "black", GpuColor(0, 0, 0) },
    { "red", GpuColor(235, 90, 90) }, { "green", GpuColor(110, 220, 140) },
    { "blue", GpuColor(110, 180, 255) }, { "cyan", GpuColor(120, 225, 255) },
    { "yellow", GpuColor(250, 215, 110) }, { "gray", GpuColor(150, 158, 168) },
};

u32 HtmlCssColor(const char* value, u32 fallback)
{
    if (!value) return fallback;
    while (*value == ' ' || *value == '\t') ++value;
    if (*value == '#') {
        ++value;
        char hex[16];
        usize n = 0;
        while (value[n] && n + 1 < sizeof(hex) &&
               ((value[n] >= '0' && value[n] <= '9') ||
                (value[n] >= 'a' && value[n] <= 'f') ||
                (value[n] >= 'A' && value[n] <= 'F')))
            { hex[n] = value[n]; ++n; }
        hex[n] = 0;
        unsigned v = 0;
        if (n == 3) {
            for (int i = 0; i < 3; ++i) {
                unsigned d = hex[i] <= '9' ? (unsigned)(hex[i] - '0') :
                             (unsigned)((hex[i] | 32) - 'a' + 10);
                v |= (d * 17u) << (16 - i * 8);
            }
        } else if (n == 6) {
            for (int i = 0; i < 6; i += 2) {
                unsigned hi = hex[i] <= '9' ? (unsigned)(hex[i] - '0') :
                              (unsigned)((hex[i] | 32) - 'a' + 10);
                unsigned lo = hex[i + 1] <= '9' ? (unsigned)(hex[i + 1] - '0') :
                              (unsigned)((hex[i + 1] | 32) - 'a' + 10);
                v |= (hi * 16u + lo) << (16 - i * 4);
            }
        } else return fallback;
        return GpuColor((u8)(v >> 16), (u8)(v >> 8), (u8)v);
    }
    for (unsigned i = 0; i < sizeof(kNamedColors) / sizeof(kNamedColors[0]); ++i) {
        const char* a = value, *b = kNamedColors[i].name;
        while (*a && *b) {
            char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
            if (ca != *b) break;
            ++a; ++b;
        }
        if (!*a && !*b) return kNamedColors[i].color;
    }
    return fallback;
}

// ---------------------------------------------------------------------------
// Minimal HTML parser.  It walks the source once, maintaining a style stack
// for nested inline tags and flushing a block on block-level tags.
// ---------------------------------------------------------------------------
struct Style {
    u32 color;
    u32 bg;
    int scale;
    bool bold;
};

static void append_text(char* dst, usize cap, const char* src, usize n)
{
    usize len = strlen(dst);
    if (len + n + 1 > cap) n = cap - len - 1;
    for (usize i = 0; i < n; ++i) dst[len + i] = src[i];
    dst[len + n] = 0;
}

static void apply_style_attr(Style& s, const char* attr, usize len)
{
    if (!attr || !len) return;
    char buf[256];
    usize n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    memcpy(buf, attr, n);
    buf[n] = 0;
    const char* p = buf;
    while (*p) {
        while (*p == ' ') ++p;
        const char* key = p;
        while (*p && *p != ':' && *p != ';') ++p;
        usize klen = (usize)(p - key);
        if (*p != ':') { while (*p && *p != ';') ++p; if (*p) ++p; continue; }
        ++p;
        while (*p == ' ') ++p;
        const char* val = p;
        while (*p && *p != ';') ++p;
        usize vlen = (usize)(p - val);
        if (*p) ++p;
        char k[32], v[64];
        usize kc = klen < sizeof(k) - 1 ? klen : sizeof(k) - 1;
        usize vc = vlen < sizeof(v) - 1 ? vlen : sizeof(v) - 1;
        memcpy(k, key, kc); k[kc] = 0;
        memcpy(v, val, vc); v[vc] = 0;
        if (strcmp(k, "color") == 0) s.color = HtmlCssColor(v, s.color);
        else if (strcmp(k, "background-color") == 0) s.bg = HtmlCssColor(v, s.bg);
        else if (strcmp(k, "font-weight") == 0) s.bold = strcmp(v, "bold") == 0;
        else if (strcmp(k, "font-size") == 0) {
            int size = 0, i = 0;
            while (v[i] >= '0' && v[i] <= '9') size = size * 10 + (v[i++] - '0');
            s.scale = size >= 20 ? 2 : 1;
        }
    }
}

static void flush(HtmlBlock* out, int& count, int max, int type,
                  const char* text, const Style& s, int indent)
{
    if (count >= max || !text || !text[0]) return;
    HtmlBlock& b = out[count++];
    b.type = type;
    b.color = s.color;
    b.bg = s.bg;
    b.scale = s.scale;
    b.bold = s.bold;
    b.indent = indent;
    usize n = 0;
    while (text[n] && n + 1 < sizeof(b.text)) { b.text[n] = text[n]; ++n; }
    b.text[n] = 0;
}

int HtmlParse(const char* html, HtmlBlock* out, int max)
{
    if (!html || !out || max <= 0) return 0;
    int count = 0;
    char text[256] = { 0 };
    Style base = { GpuColor(215, 228, 240), 0, 1, false };
    Style stack[8];
    int sp = 0;
    stack[sp++] = base;
    Style cur = base;
    int indent = 0;
    int pendingType = HB_TEXT;

    usize i = 0;
    while (html[i]) {
        if (html[i] != '<') {
            char c = html[i];
            if (c == '&') {
                // Named entities used by the local page.
                if (strncmp(html + i, "&lt;", 4) == 0) { c = '<'; i += 3; }
                else if (strncmp(html + i, "&gt;", 4) == 0) { c = '>'; i += 3; }
                else if (strncmp(html + i, "&amp;", 5) == 0) { c = '&'; i += 4; }
            }
            if (c == '\n' || c == '\r') {
                flush(out, count, max, pendingType, text, cur, indent);
                text[0] = 0;
                pendingType = HB_TEXT;
            } else append_text(text, sizeof(text), &c, 1);
            ++i;
            continue;
        }

        usize end = i + 1;
        while (html[end] && html[end] != '>') ++end;
        if (!html[end]) break;
        usize tagLen = end - i - 1;
        const char* tag = html + i + 1;
        bool closing = tagLen > 0 && tag[0] == '/';
        const char* nameStart = tag + (closing ? 1 : 0);
        usize nameLen = 0;
        while (nameStart[nameLen] && nameStart[nameLen] != ' ' &&
               nameStart[nameLen] != '>' && nameStart[nameLen] != '/') ++nameLen;
        char name[16];
        usize nl = nameLen < sizeof(name) - 1 ? nameLen : sizeof(name) - 1;
        for (usize k = 0; k < nl; ++k) name[k] = nameStart[k] >= 'A' && nameStart[k] <= 'Z'
            ? (char)(nameStart[k] + 32) : nameStart[k];
        name[nl] = 0;
        bool selfClose = tagLen > 0 && tag[tagLen - 1] == '/';
        const char* attrs = nameStart + nameLen;

        if (closing) {
            // Flush with the style active inside the element BEFORE popping.
            bool blockClose = strcmp(name, "div") == 0 || strcmp(name, "p") == 0 ||
                              strcmp(name, "h1") == 0 || strcmp(name, "h2") == 0 ||
                              strcmp(name, "h3") == 0 || strcmp(name, "li") == 0;
            if (blockClose) {
                flush(out, count, max, pendingType, text, cur, indent);
                text[0] = 0;
                pendingType = HB_TEXT;
            }
            if (sp > 1) --sp;
            cur = stack[sp - 1];
            if (strcmp(name, "ul") == 0 || strcmp(name, "ol") == 0) indent = 0;
        } else {
            Style next = cur;
            bool block = false;
            int type = HB_TEXT;
            if (strcmp(name, "h1") == 0 || strcmp(name, "h2") == 0 || strcmp(name, "h3") == 0) {
                next.scale = name[1] == '1' ? 2 : 1;
                next.bold = true;
                next.color = GpuColor(120, 225, 255);
                block = true; type = HB_HEADING;
            } else if (strcmp(name, "p") == 0) { block = true; type = HB_PARA; }
            else if (strcmp(name, "div") == 0) { block = true; }
            else if (strcmp(name, "b") == 0 || strcmp(name, "strong") == 0) next.bold = true;
            else if (strcmp(name, "i") == 0 || strcmp(name, "em") == 0)
                next.color = GpuColor(245, 205, 130);
            else if (strcmp(name, "a") == 0) next.color = GpuColor(110, 190, 255);
            else if (strcmp(name, "ul") == 0 || strcmp(name, "ol") == 0) indent = 2;
            else if (strcmp(name, "li") == 0) { block = true; type = HB_LIST; }
            else if (strcmp(name, "br") == 0) {
                flush(out, count, max, pendingType, text, cur, indent);
                text[0] = 0; pendingType = HB_TEXT;
            } else if (strcmp(name, "hr") == 0) {
                flush(out, count, max, pendingType, text, cur, indent);
                text[0] = 0; pendingType = HB_TEXT;
                flush(out, count, max, HB_RULE, "-", cur, 0);
            }
            usize attrLen = 0;
            while (attrs[attrLen] && attrs[attrLen] != '>') ++attrLen;
            const char* attrScan = attrs;
            while (*attrScan == ' ') ++attrScan;
            if (attrLen > 0 && strncmp(attrScan, "style", 5) == 0) {
                const char* eq = attrScan + 5;
                while (*eq == ' ') ++eq;
                if (*eq == '=') {
                    ++eq;
                    while (*eq == ' ') ++eq;
                    usize vlen = 0;
                    if (*eq == '"') {
                        ++eq;
                        while (eq[vlen] && eq[vlen] != '"') ++vlen;
                    } else while (eq[vlen] && eq[vlen] != ' ') ++vlen;
                    apply_style_attr(next, eq, vlen);
                }
            }
            if (block) {
                flush(out, count, max, pendingType, text, cur, indent);
                text[0] = 0;
                pendingType = type;
            }
            cur = next;
            if (!selfClose && strcmp(name, "br") != 0 && strcmp(name, "hr") != 0 &&
                strcmp(name, "img") != 0 && sp < 8) stack[sp++] = cur;
        }
        i = end + 1;
    }
    flush(out, count, max, pendingType, text, cur, indent);
    return count;
}

// ---------------------------------------------------------------------------
// Layout + rendering with word wrapping.
// ---------------------------------------------------------------------------
int HtmlLineCount(const HtmlBlock* blocks, int count, int w)
{
    int lines = 0;
    for (int i = 0; i < count; ++i) {
        const HtmlBlock& b = blocks[i];
        if (b.type == HB_RULE) { ++lines; continue; }
        int avail = w - b.indent * GpuTextWidth("M") - 4;
        if (avail < 16) avail = 16;
        int cur = 0;
        const char* p = b.text;
        while (*p) {
            if (*p == ' ') {
                ++cur; ++p; continue;
            }
            int cw = GpuTextWidth("M") * b.scale;
            if (cur * cw >= avail && cur > 0) { ++lines; cur = 0; }
            ++cur; ++p;
        }
        ++lines;
    }
    return lines;
}

static void draw_wrapped(const HtmlBlock& b, int x, int y, int w, int lineH,
                         int& row)
{
    if (b.type == HB_RULE) {
        GpuFillRect(x, y + row * lineH + lineH / 2, w - 8, 1, GpuColor(80, 100, 120));
        ++row;
        return;
    }
    int startX = x + b.indent * GpuTextWidth("M");
    int avail = x + w - startX - 4;
    if (avail < 16) avail = 16;
    int cw = GpuTextWidth("M") * b.scale;
    int col = 0, rowStart = row;
    char word[64];
    usize wn = 0;
    const char* p = b.text;
    auto emit_word = [&]() {
        if (!wn) return;
        word[wn] = 0;
        int tw = GpuTextWidth(word, b.scale);
        if (startX + col * cw + tw > x + w - 4 && col > 0) { ++row; col = 0; }
        if (b.bg) GpuFillRect(startX + col * cw - 2, y + row * lineH - 2, tw + 4, lineH, b.bg);
        GpuDrawText(word, startX + col * cw, y + row * lineH, b.color, b.scale);
        col += (tw + cw - 1) / cw;
        wn = 0;
    };
    while (*p) {
        if (*p == ' ') { emit_word(); ++col; ++p; continue; }
        if (wn + 1 < sizeof(word)) word[wn++] = *p;
        ++p;
    }
    emit_word();
    if (b.type == HB_HEADING || b.type == HB_PARA || b.type == HB_LIST) ++row;
    (void)rowStart;
}

void HtmlRender(const HtmlBlock* blocks, int count, int x, int y, int w, int h,
                int scroll, int lineH)
{
    if (!blocks || lineH < 1) return;
    GpuSetClip(x, y, w, h);
    int row = -scroll;
    for (int i = 0; i < count; ++i)
        draw_wrapped(blocks[i], x + 4, y, w - 8, lineH, row);
    GpuResetClip();
}
