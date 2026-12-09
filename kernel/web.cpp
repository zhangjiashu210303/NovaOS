#include "web.h"
#include "gpu.h"
#include "fs.h"
#include "net.h"
#include "html.h"
#include "serial.h"

// ---------------------------------------------------------------------------
// Limits.  A page that exceeds them is clipped rather than trusted, so a
// hostile document cannot run the kernel out of memory.
// ---------------------------------------------------------------------------
enum {
    WEB_MAX_NODES  = 420,
    WEB_MAX_CHILD  = 12,
    WEB_MAX_RULES  = 64,
    WEB_MAX_CMDS   = 1400,
    WEB_POOL       = 24576,
    WEB_CSS        = 8192,
    WEB_MAX_RUNS   = 256,
};

enum WebTag {
    WT_ROOT = 0, WT_BODY, WT_BLOCK, WT_P, WT_H1, WT_H2, WT_H3, WT_H4,
    WT_UL, WT_OL, WT_LI, WT_INLINE, WT_B, WT_I, WT_CODE, WT_PRE,
    WT_HR, WT_BR, WT_TABLE, WT_TR, WT_TD, WT_TH, WT_TEXT,
};

struct WebNode {
    u8  tag;
    u8  is_head;
    u16 parent;
    u16 nchild;
    u16 child[WEB_MAX_CHILD];
    u32 toff, tlen;      // text (WT_TEXT) or nothing
    u32 coff, clen;      // class attribute
    u32 ioff, ilen;      // id attribute
};

struct WebRule {
    u8  has_tag, tag, bold, align;
    u32 coff, clen, ioff, ilen;
    u32 color, bg;
    u8  set_color, set_bg, set_scale;
    i32 scale, margin, padding;
    u8  set_margin, set_padding;
};

struct WebCmd {
    i32 x, y, w, h;
    u32 color;
    u32 off, len;
    i32 scale;
    u8  kind;            // 0 = rect, 1 = text
};

struct Style {
    u32 color, bg;
    i32 scale;
    bool bold;
    u8  align;           // 0 left, 1 center, 2 right
    i32 mt, mb, ml, mr, pad;
};

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static WebNode g_node[WEB_MAX_NODES];
static int     g_n;
static char    g_pool[WEB_POOL];
static int     g_poolN;
static char    g_css[WEB_CSS];
static int     g_cssN;
static WebRule g_rule[WEB_MAX_RULES];
static int     g_rules;
static WebCmd  g_bg[WEB_MAX_CMDS];
static int     g_nbg;
static WebCmd  g_fg[WEB_MAX_CMDS];
static int     g_nfg;
static int     g_layoutW = -1;
static int     g_contentH;
static char    g_title[64];
static char    g_url[96];
static bool    g_external;
static bool    g_failed;

static const u32 C_TEXT  = 0x00D6DDE8;
static const u32 C_HEAD  = 0x00FFFFFF;
static const u32 C_ACCENT= 0x008FD0FF;
static const u32 C_DIM   = 0x008B98A9;
static const u32 C_LINK  = 0x0059B0FF;
static const u32 C_CODE  = 0x009BE8B0;
static const u32 C_WARN  = 0x00FFD479;

// ---------------------------------------------------------------------------
// Byte helpers
// ---------------------------------------------------------------------------
static u8 lowerb(u8 c) { return (c >= 'A' && c <= 'Z') ? (u8)(c + 32) : c; }

static bool eqci(const char* a, const char* b)
{
    while (*a && *b) {
        if (lowerb((u8)*a) != lowerb((u8)*b)) return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static bool eqn_ci(const char* a, int n, const char* b)
{
    int i = 0;
    for (; i < n && b[i]; ++i)
        if (lowerb((u8)a[i]) != lowerb((u8)b[i])) return false;
    return i == n && b[i] == 0;
}

static int slen(const char* s) { int n = 0; while (s[n]) ++n; return n; }

static void copy_str(char* dst, int cap, const char* src)
{
    int i = 0;
    for (; src && src[i] && i + 1 < cap; ++i) dst[i] = src[i];
    dst[i] = 0;
}

static int parse_int(const char* s)
{
    int v = 0;
    while (*s == ' ' || *s == '\t') ++s;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
    return v;
}

static u8 tag_of(const char* n, int len)
{
    if (eqn_ci(n, len, "body")) return WT_BODY;
    if (eqn_ci(n, len, "div") || eqn_ci(n, len, "section") ||
        eqn_ci(n, len, "article") || eqn_ci(n, len, "header") ||
        eqn_ci(n, len, "footer") || eqn_ci(n, len, "nav") ||
        eqn_ci(n, len, "main")) return WT_BLOCK;
    if (eqn_ci(n, len, "p")) return WT_P;
    if (eqn_ci(n, len, "h1")) return WT_H1;
    if (eqn_ci(n, len, "h2")) return WT_H2;
    if (eqn_ci(n, len, "h3")) return WT_H3;
    if (eqn_ci(n, len, "h4") || eqn_ci(n, len, "h5") || eqn_ci(n, len, "h6")) return WT_H4;
    if (eqn_ci(n, len, "ul")) return WT_UL;
    if (eqn_ci(n, len, "ol")) return WT_OL;
    if (eqn_ci(n, len, "li")) return WT_LI;
    if (eqn_ci(n, len, "a") || eqn_ci(n, len, "span")) return WT_INLINE;
    if (eqn_ci(n, len, "b") || eqn_ci(n, len, "strong")) return WT_B;
    if (eqn_ci(n, len, "i") || eqn_ci(n, len, "em")) return WT_I;
    if (eqn_ci(n, len, "code") || eqn_ci(n, len, "kbd") || eqn_ci(n, len, "samp")) return WT_CODE;
    if (eqn_ci(n, len, "pre")) return WT_PRE;
    if (eqn_ci(n, len, "hr")) return WT_HR;
    if (eqn_ci(n, len, "br")) return WT_BR;
    if (eqn_ci(n, len, "table")) return WT_TABLE;
    if (eqn_ci(n, len, "tr")) return WT_TR;
    if (eqn_ci(n, len, "td")) return WT_TD;
    if (eqn_ci(n, len, "th")) return WT_TH;
    return 0xFF;
}

static bool is_inline(u8 tag)
{
    return tag == WT_INLINE || tag == WT_B || tag == WT_I || tag == WT_CODE;
}

static bool is_void(u8 tag) { return tag == WT_HR || tag == WT_BR; }

// ---------------------------------------------------------------------------
// Document construction
// ---------------------------------------------------------------------------
static int pool_add(const char* s, int len)
{
    if (len <= 0 || g_poolN + len + 1 >= WEB_POOL) return -1;
    int off = g_poolN;
    for (int i = 0; i < len; ++i) {
        char c = s[i];
        if (c == 0) c = ' ';
        g_pool[g_poolN++] = c;
    }
    g_pool[g_poolN++] = 0;
    return off;
}

static int node_add(u8 tag, int parent)
{
    if (g_n >= WEB_MAX_NODES) return parent;
    int idx = g_n++;
    WebNode& n = g_node[idx];
    memset(&n, 0, sizeof(n));
    n.tag = tag;
    n.parent = (u16)(parent < 0 ? 0 : parent);
    if (parent > 0 && parent < g_n) {
        WebNode& p = g_node[parent];
        if (p.nchild < WEB_MAX_CHILD) p.child[p.nchild++] = (u16)idx;
    }
    return idx;
}

static void add_text(int parent, const char* s, int len)
{
    // Collapse whitespace and decode the handful of entities that matter.
    char tmp[640];
    int k = 0, i = 0, prevSpace = 1;
    while (i < len && k + 6 < (int)sizeof(tmp)) {
        char c = s[i];
        if (c == '&') {
            int j = i + 1;
            while (j < len && j < i + 12 && s[j] != ';') ++j;
            if (j < len && s[j] == ';') {
                char ch = 0;
                int n = j - i - 1;
                if (eqn_ci(s + i + 1, n, "amp")) ch = '&';
                else if (eqn_ci(s + i + 1, n, "lt")) ch = '<';
                else if (eqn_ci(s + i + 1, n, "gt")) ch = '>';
                else if (eqn_ci(s + i + 1, n, "quot")) ch = '"';
                else if (eqn_ci(s + i + 1, n, "nbsp")) ch = ' ';
                else if (eqn_ci(s + i + 1, n, "#39") || eqn_ci(s + i + 1, n, "apos")) ch = '\'';
                if (ch) { tmp[k++] = ch; prevSpace = (ch == ' '); i = j + 1; continue; }
            }
        }
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prevSpace) { tmp[k++] = ' '; prevSpace = 1; }
        } else {
            tmp[k++] = c;
            prevSpace = 0;
        }
        ++i;
    }
    while (k > 0 && tmp[k - 1] == ' ') --k;
    if (k == 0) return;
    int off = pool_add(tmp, k);
    if (off < 0) return;
    int idx = node_add(WT_TEXT, parent);
    g_node[idx].toff = (u32)off;
    g_node[idx].tlen = (u32)k;
}

struct AttrScan {
    const char* s;
    int len;
    int i;
};

static bool next_attr(AttrScan& a, int* noff, int* nlen, int* voff, int* vlen)
{
    while (a.i < a.len && (a.s[a.i] == ' ' || a.s[a.i] == '\t' ||
                           a.s[a.i] == '\r' || a.s[a.i] == '\n' || a.s[a.i] == '/'))
        ++a.i;
    if (a.i >= a.len) return false;
    int ns = a.i;
    while (a.i < a.len && a.s[a.i] != '=' && a.s[a.i] != ' ' && a.s[a.i] != '\t' &&
           a.s[a.i] != '\r' && a.s[a.i] != '\n' && a.s[a.i] != '/')
        ++a.i;
    *noff = ns; *nlen = a.i - ns;
    *voff = 0; *vlen = 0;
    if (a.i < a.len && a.s[a.i] == '=') {
        ++a.i;
        if (a.i < a.len && (a.s[a.i] == '"' || a.s[a.i] == '\'')) {
            char q = a.s[a.i++];
            int vs = a.i;
            while (a.i < a.len && a.s[a.i] != q) ++a.i;
            *voff = vs; *vlen = a.i - vs;
            if (a.i < a.len) ++a.i;
        } else {
            int vs = a.i;
            while (a.i < a.len && a.s[a.i] != ' ' && a.s[a.i] != '\t' &&
                   a.s[a.i] != '\r' && a.s[a.i] != '\n')
                ++a.i;
            *voff = vs; *vlen = a.i - vs;
        }
    }
    return *nlen > 0;
}

static void parse_css(void);

static void parse_html(const char* src, int len)
{
    g_n = 0;
    g_poolN = 0;
    g_cssN = 0;
    g_rules = 0;
    g_node[0].tag = WT_ROOT;
    g_node[0].parent = 0;
    g_node[0].nchild = 0;
    g_n = 1;
    int body = node_add(WT_BODY, 0);

    int stack[32];
    int depth = 1;
    stack[0] = body;
    int i = 0;
    int inSkip = 0;          // 1 style, 2 script, 3 title
    int guard = 0;
    int last = -1;

    while (i < len) {
        if (++guard > 300000) break;
        if (i == last) ++i;
        last = i;

        if (src[i] != '<') {
            int start = i;
            while (i < len && src[i] != '<') ++i;
            int n = i - start;
            if (inSkip == 1) {
                for (int k = 0; k < n && g_cssN < WEB_CSS - 1; ++k) g_css[g_cssN++] = src[start + k];
                g_css[g_cssN] = 0;
            } else if (inSkip == 3) {
                int m = n < 63 ? n : 63;
                for (int k = 0; k < m; ++k) g_title[k] = src[start + k];
                g_title[m] = 0;
            } else if (inSkip == 0) {
                add_text(stack[depth - 1], src + start, n);
            }
            continue;
        }
        if (i + 3 < len && src[i + 1] == '!' && src[i + 2] == '-' && src[i + 3] == '-') {
            i += 4;
            while (i + 2 < len && !(src[i] == '-' && src[i + 1] == '-' && src[i + 2] == '>')) ++i;
            i = (i + 3 < len) ? i + 3 : len;
            continue;
        }
        if (i + 1 < len && (src[i + 1] == '!' || src[i + 1] == '?')) {
            while (i < len && src[i] != '>') ++i;
            ++i;
            continue;
        }
        if (i + 1 < len && src[i + 1] == '/') {
            int j = i + 2, ns = j;
            while (j < len && src[j] != '>') ++j;
            int nl = j - ns;
            while (nl > 0 && (src[ns] == ' ' || src[ns] == '\t')) { ++ns; --nl; }
            i = (j + 1 < len) ? j + 1 : len;
            if (inSkip && (eqn_ci(src + ns, nl, "style") || eqn_ci(src + ns, nl, "script") ||
                           eqn_ci(src + ns, nl, "title")))
                inSkip = 0;
            u8 want = tag_of(src + ns, nl);
            if (want != 0xFF) {
                for (int k = depth - 1; k >= 1; --k) {
                    if (g_node[stack[k]].tag == want) { depth = k; break; }
                }
            }
            continue;
        }
        // opening tag
        int j = i + 1, ns = j;
        while (j < len && src[j] != '>' && src[j] != ' ' && src[j] != '\t' &&
               src[j] != '\r' && src[j] != '\n' && src[j] != '/')
            ++j;
        int nl = j - ns;
        int q = j, attrsEnd = j;
        bool selfClose = false;
        char quote = 0;
        while (q < len) {
            char c = src[q];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '>') break;
            else if (c == '/' && q + 1 < len && src[q + 1] == '>') selfClose = true;
            ++q;
        }
        attrsEnd = q < len ? q : len;
        i = (q + 1 < len) ? q + 1 : len;

        if (nl == 0) continue;
        if (eqn_ci(src + ns, nl, "style")) { inSkip = 1; continue; }
        if (eqn_ci(src + ns, nl, "script")) { inSkip = 2; continue; }
        if (eqn_ci(src + ns, nl, "title")) { inSkip = 3; continue; }

        u8 tag = tag_of(src + ns, nl);
        if (tag == 0xFF) continue;
        if (is_void(tag)) {
            if (tag == WT_HR || tag == WT_BR) node_add(tag, stack[depth - 1]);
            continue;
        }
        int parent = stack[depth - 1];
        int idx = node_add(tag, parent);

        AttrScan a = { src + j, attrsEnd - j, 0 };
        int no, nlen2, vo, vl;
        while (next_attr(a, &no, &nlen2, &vo, &vl)) {
            if (eqn_ci(a.s + no, nlen2, "class")) {
                int off = pool_add(a.s + vo, vl);
                if (off >= 0) { g_node[idx].coff = (u32)off; g_node[idx].clen = (u32)vl; }
            } else if (eqn_ci(a.s + no, nlen2, "id")) {
                int off = pool_add(a.s + vo, vl);
                if (off >= 0) { g_node[idx].ioff = (u32)off; g_node[idx].ilen = (u32)vl; }
            }
        }
        if (!selfClose && depth < 31) stack[depth++] = idx;
    }
    parse_css();
}

// ---------------------------------------------------------------------------
// CSS
// ---------------------------------------------------------------------------
struct DeclSink { WebRule* r; };

static void parse_decls(const char* d, int len, WebRule* r)
{
    int i = 0;
    while (i < len) {
        int ps = i;
        while (i < len && d[i] != ':') ++i;
        if (i >= len) break;
        int pn = i - ps;
        ++i;
        int vs = i;
        while (i < len && d[i] != ';') ++i;
        int vn = i - vs;
        if (i < len) ++i;
        while (pn > 0 && (d[ps] == ' ' || d[ps] == '\t')) { ++ps; --pn; }
        while (vn > 0 && (d[vs] == ' ' || d[vs] == '\t')) { ++vs; --vn; }
        while (vn > 0 && (d[vs + vn - 1] == ' ' || d[vs + vn - 1] == '\t')) --vn;
        char val[64];
        int vc = vn < 63 ? vn : 63;
        for (int k = 0; k < vc; ++k) val[k] = d[vs + k];
        val[vc] = 0;

        if (eqn_ci(d + ps, pn, "color")) {
            r->color = HtmlCssColor(val, C_TEXT);
            r->set_color = 1;
        } else if (eqn_ci(d + ps, pn, "background") || eqn_ci(d + ps, pn, "background-color")) {
            r->bg = HtmlCssColor(val, 0);
            r->set_bg = 1;
        } else if (eqn_ci(d + ps, pn, "font-size")) {
            int px = parse_int(val);
            r->scale = px >= 40 ? 3 : px >= 24 ? 2 : 1;
            r->set_scale = 1;
        } else if (eqn_ci(d + ps, pn, "font-weight")) {
            r->bold = (eqci(val, "bold") || parse_int(val) >= 600) ? 1 : 2;
        } else if (eqn_ci(d + ps, pn, "text-align")) {
            r->align = eqci(val, "center") ? 1 : eqci(val, "right") ? 2 : 0;
        } else if (eqn_ci(d + ps, pn, "margin")) {
            r->margin = parse_int(val);
            r->set_margin = 1;
        } else if (eqn_ci(d + ps, pn, "padding")) {
            r->padding = parse_int(val);
            r->set_padding = 1;
        }
    }
}

static void parse_css(void)
{
    int i = 0;
    while (i < g_cssN && g_rules < WEB_MAX_RULES) {
        int ss = i;
        while (i < g_cssN && g_css[i] != '{') ++i;
        if (i >= g_cssN) break;
        int se = i++;
        int ds = i;
        while (i < g_cssN && g_css[i] != '}') ++i;
        int de = i;
        if (i < g_cssN) ++i;

        int a = ss;
        while (a <= se && g_rules < WEB_MAX_RULES) {
            int b = a;
            while (b < se && g_css[b] != ',') ++b;
            int s = a, e = b;
            while (s < e && (g_css[s] == ' ' || g_css[s] == '\t' || g_css[s] == '\n')) ++s;
            while (e > s && (g_css[e - 1] == ' ' || g_css[e - 1] == '\t' || g_css[e - 1] == '\n')) --e;
            a = b + 1;

            if (e <= s) continue;
            WebRule r;
            memset(&r, 0, sizeof(r));
            int k = s;
            if (g_css[k] == '*') {
                ++k;
            } else if (g_css[k] != '.' && g_css[k] != '#') {
                int ts = k;
                while (k < e && g_css[k] != '.' && g_css[k] != '#') ++k;
                u8 t = tag_of(g_css + ts, k - ts);
                if (t == 0xFF) continue;
                r.has_tag = 1;
                r.tag = t;
            }
            while (k < e) {
                char kind = g_css[k++];
                int ns = k;
                while (k < e && g_css[k] != '.' && g_css[k] != '#') ++k;
                if (kind == '.') {
                    int off = pool_add(g_css + ns, k - ns);
                    if (off >= 0) { r.coff = (u32)off; r.clen = (u32)(k - ns); }
                } else if (kind == '#') {
                    int off = pool_add(g_css + ns, k - ns);
                    if (off >= 0) { r.ioff = (u32)off; r.ilen = (u32)(k - ns); }
                }
            }
            parse_decls(g_css + ds, de - ds, &r);
            g_rule[g_rules++] = r;
        }
    }
}

// ---------------------------------------------------------------------------
// Cascade
// ---------------------------------------------------------------------------
static bool rule_match(const WebRule& r, const WebNode& n)
{
    if (r.has_tag && n.tag != r.tag) return false;
    if (r.clen) {
        if (!n.clen) return false;
        const char* cls = g_pool + n.coff;
        int cl = (int)n.clen;
        const char* want = g_pool + r.coff;
        int wl = (int)r.clen;
        int i = 0;
        while (i < cl) {
            while (i < cl && cls[i] == ' ') ++i;
            int s = i;
            while (i < cl && cls[i] != ' ') ++i;
            if (i - s == wl) {
                int k = 0;
                while (k < wl && cls[s + k] == want[k]) ++k;
                if (k == wl) return true;
            }
        }
        return false;
    }
    if (r.ilen) {
        if (n.ilen != r.ilen) return false;
        const char* a = g_pool + n.ioff;
        const char* b = g_pool + r.ioff;
        for (int i = 0; i < (int)n.ilen; ++i)
            if (a[i] != b[i]) return false;
        return true;
    }
    return true;
}

static Style base_style(u8 tag)
{
    Style s;
    memset(&s, 0, sizeof(s));
    s.color = C_TEXT;
    s.scale = 1;
    switch (tag) {
    case WT_H1: s.scale = 3; s.bold = true; s.color = C_HEAD; s.mt = 18; s.mb = 8; s.align = 1; break;
    case WT_H2: s.scale = 2; s.bold = true; s.color = C_ACCENT; s.mt = 16; s.mb = 6; break;
    case WT_H3:
    case WT_H4: s.scale = 2; s.bold = true; s.color = C_HEAD; s.mt = 12; s.mb = 4; break;
    case WT_P:  s.mt = 6; s.mb = 9; break;
    case WT_BLOCK: s.mt = 2; s.mb = 2; break;
    case WT_UL:
    case WT_OL: s.mt = 4; s.mb = 8; s.ml = 20; break;
    case WT_LI: s.mt = 2; s.mb = 2; s.ml = 12; break;
    case WT_INLINE: s.color = C_LINK; break;
    case WT_B:  s.bold = true; break;
    case WT_I:  s.color = C_DIM; break;
    case WT_CODE: s.color = C_CODE; break;
    case WT_PRE: s.color = C_CODE; s.bg = 0x00161C26; s.pad = 10; s.mt = 8; s.mb = 10; break;
    case WT_TD: s.pad = 8; s.bg = 0x00171E2A; s.mt = 2; s.mb = 2; s.color = C_TEXT; break;
    case WT_TH: s.pad = 8; s.bg = 0x00171E2A; s.mt = 2; s.mb = 2; s.color = C_HEAD; s.bold = true; break;
    default: break;
    }
    return s;
}

static Style style_of(int idx)
{
    const WebNode& n = g_node[idx];
    Style s = base_style(n.tag);
    if (idx <= 1) { s.ml = 22; s.mr = 22; s.mt = 10; }
    for (int i = 0; i < g_rules; ++i) {
        const WebRule& r = g_rule[i];
        if (!rule_match(r, n)) continue;
        if (r.set_color) s.color = r.color;
        if (r.set_bg) s.bg = r.bg;
        if (r.set_scale) s.scale = r.scale;
        if (r.bold == 1) s.bold = true;
        else if (r.bold == 2) s.bold = false;
        if (r.align == 1) s.align = 1;
        else if (r.align == 2) s.align = 2;
        if (r.set_margin) { s.mt = s.mb = s.ml = s.mr = r.margin; }
        if (r.set_padding) s.pad = r.padding;
    }
    return s;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
struct Run { u32 off, len; u32 color; i32 scale; };
static Run g_run[WEB_MAX_RUNS];
static int g_nrun;

static void push_rect(i32 x, i32 y, i32 w, i32 h, u32 c)
{
    if (w <= 0 || h <= 0 || g_nbg >= WEB_MAX_CMDS) return;
    WebCmd& m = g_bg[g_nbg++];
    m.x = x; m.y = y; m.w = w; m.h = h;
    m.color = c; m.off = 0; m.len = 0; m.scale = 1; m.kind = 0;
}

static void push_text(u32 off, u32 len, i32 x, i32 y, u32 c, i32 scale)
{
    if (!len || g_nfg >= WEB_MAX_CMDS) return;
    WebCmd& m = g_fg[g_nfg++];
    m.x = x; m.y = y; m.w = 0; m.h = 0;
    m.color = c; m.off = off; m.len = len; m.scale = scale; m.kind = 1;
}

static int measure(const char* s, int len, int scale)
{
    char buf[192];
    int n = len < 191 ? len : 191;
    memcpy(buf, s, n);
    buf[n] = 0;
    return GpuTextWidth(buf, scale);
}

static int text_h(i32 scale) { return GpuTextHeight(scale); }

static void collect_runs(int idx, i32 scale, u32 color, int depth)
{
    if (depth > 8 || idx <= 0 || idx >= g_n) return;
    const WebNode& n = g_node[idx];
    if (n.tag == WT_TEXT) {
        if (g_nrun < WEB_MAX_RUNS) {
            g_run[g_nrun].off = n.toff;
            g_run[g_nrun].len = n.tlen;
            g_run[g_nrun].color = color;
            g_run[g_nrun].scale = scale;
            ++g_nrun;
        }
        return;
    }
    for (int i = 0; i < n.nchild; ++i) {
        int c = n.child[i];
        u8 ct = g_node[c].tag;
        if (ct == WT_BR) {
            if (g_nrun < WEB_MAX_RUNS) {
                g_run[g_nrun].off = 0; g_run[g_nrun].len = 0;
                g_run[g_nrun].color = 0; g_run[g_nrun].scale = 0;
                ++g_nrun;
            }
            continue;
        }
        if (ct == WT_TEXT || is_inline(ct)) {
            Style cs = style_of(c);
            collect_runs(c, cs.scale, cs.color, depth + 1);
        }
    }
}

static int layout_inline(int idx, i32 x, i32 y, i32 w, const Style& st, int depth)
{
    g_nrun = 0;
    const WebNode& n = g_node[idx];
    if (n.tag == WT_TEXT) {
        collect_runs(idx, st.scale, st.color, 0);
    } else {
        for (int i = 0; i < n.nchild; ++i) {
            int c = n.child[i];
            u8 ct = g_node[c].tag;
            if (ct == WT_BR) { collect_runs(c, st.scale, st.color, 0); continue; }
            if (ct == WT_TEXT) {
                // Text inherits the block's computed style, not the anonymous
                // node's default; otherwise headings lose their size and colour.
                collect_runs(c, st.scale, st.color, 1);
            } else if (is_inline(ct)) {
                Style cs = style_of(c);
                collect_runs(c, cs.scale, cs.color, 1);
            }
        }
    }
    if (g_nrun == 0) return y;

    i32 maxScale = st.scale;
    for (int i = 0; i < g_nrun; ++i)
        if (g_run[i].scale > maxScale) maxScale = g_run[i].scale;
    i32 lineH = text_h(maxScale) + 4;

    i32 cx = x, cy = y + 2;
    bool lineStart = true;

    for (int ri = 0; ri < g_nrun; ++ri) {
        const Run& r = g_run[ri];
        if (r.scale == 0) { cy += lineH; cx = x; lineStart = true; continue; }
        const char* t = g_pool + r.off;
        int i = 0;
        while (i < (int)r.len) {
            int ws = i;
            while (i < (int)r.len && t[i] != ' ') ++i;
            int wl = i - ws;
            bool space = i < (int)r.len;
            if (space) ++i;
            if (wl == 0) {
                if (!lineStart) cx += measure(" ", 1, r.scale);
                continue;
            }
            int ww = measure(t + ws, wl, r.scale);
            if (cx + ww > x + w && !lineStart) {
                cy += lineH;
                cx = x;
                lineStart = true;
            }
            push_text((u32)(r.off + ws), (u32)wl, cx, cy, r.color, r.scale);
            cx += ww;
            if (space) cx += measure(" ", 1, r.scale);
            lineStart = false;
        }
    }
    (void)depth;
    return cy + lineH;
}

static bool has_block_child(int idx)
{
    const WebNode& n = g_node[idx];
    for (int i = 0; i < n.nchild; ++i) {
        u8 t = g_node[n.child[i]].tag;
        if (t == WT_TEXT || is_inline(t) || t == WT_BR) continue;
        return true;
    }
    return false;
}

static int layout_block(int idx, i32 x, i32 y, i32 w, int depth)
{
    if (depth > 18 || idx <= 0 || idx >= g_n) return y;
    Style st = style_of(idx);
    const WebNode& n = g_node[idx];

    i32 cy = y + st.mt;
    i32 bx = x + st.ml;
    i32 bw = w - st.ml - st.mr;
    if (bw < 32) bw = 32;
    i32 ix = bx + st.pad;
    i32 iw = bw - 2 * st.pad;
    if (iw < 24) iw = 24;

    if (n.tag == WT_HR) {
        push_rect(ix, cy + 8, iw, 1, 0x00344052);
        return cy + 18;
    }

    if (n.tag == WT_TABLE) {
        i32 ry = cy;
        bool rows = n.nchild > 0 && g_node[n.child[0]].tag == WT_TR;
        if (rows) {
            for (int i = 0; i < n.nchild; ++i) {
                int tr = n.child[i];
                if (g_node[tr].tag != WT_TR) continue;
                int cells = g_node[tr].nchild;
                if (!cells) continue;
                i32 cw = iw / cells;
                i32 top = ry;
                i32 maxh = 0;
                for (int c = 0; c < cells; ++c) {
                    int td = g_node[tr].child[c];
                    i32 hh = layout_block(td, ix + cw * c, ry, cw, depth + 1) - ry;
                    if (hh > maxh) maxh = hh;
                    if (c + 1 < cells) push_rect(ix + cw * (c + 1) - 1, top, 1, hh, 0x002A3546);
                }
                push_rect(ix, top + maxh, iw, 1, 0x002A3546);
                ry = top + maxh;
            }
        }
        return ry + st.mb;
    }

    if (has_block_child(idx)) {
        for (int i = 0; i < n.nchild; ++i) {
            int c = n.child[i];
            u8 t = g_node[c].tag;
            if (t == WT_TEXT) {
                cy = layout_inline(c, ix, cy, iw, st, depth + 1);
            } else if (is_inline(t) || t == WT_BR || t == WT_HR) {
                Style cs = style_of(c);
                cy = layout_inline(c, ix, cy, iw, cs, depth + 1);
            } else {
                cy = layout_block(c, ix, cy, iw, depth + 1);
            }
        }
    } else {
        cy = layout_inline(idx, ix, cy, iw, st, depth);
    }

    i32 h = cy - y;
    if (h < 2 * st.pad) h = 2 * st.pad;
    if (st.bg) push_rect(bx, y + st.mt, bw, h, st.bg);
    if (n.tag == WT_LI) push_rect(ix - 12, cy - text_h(st.scale) + 4, 5, 5, 0x004E7FB8);
    return cy + st.mb;
}

void WebEnsureLayout(int width)
{
    if (width < 64) width = 64;
    if (width == g_layoutW) return;
    g_layoutW = width;
    g_nbg = 0;
    g_nfg = 0;
    if (g_n < 2) { g_contentH = 0; return; }
    int body = 1;
    g_contentH = layout_block(body, 0, 0, width, 0) + 12;
}

int WebContentHeight() { return g_contentH; }

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------
static void draw_run_word(u32 off, u32 len, i32 x, i32 y, u32 color, i32 scale)
{
    char buf[192];
    int n = (int)len;
    if (n > 191) n = 191;
    memcpy(buf, g_pool + off, n);
    buf[n] = 0;
    GpuDrawText(buf, x, y, color, scale);
}

void WebPaint(int x, int y, int w, int h, int scroll)
{
    GpuSetClip(x, y, w, h);
    for (int i = 0; i < g_nbg; ++i) {
        const WebCmd& m = g_bg[i];
        i32 sy = m.y - scroll;
        if (sy + m.h < 0 || sy > h) continue;
        i32 yy = sy < 0 ? 0 : sy;
        i32 hh = (sy + m.h) - yy;
        if (hh > h - yy) hh = h - yy;
        GpuFillRect(x + m.x, y + yy, m.w, hh, m.color);
    }
    for (int i = 0; i < g_nfg; ++i) {
        const WebCmd& m = g_fg[i];
        i32 sy = m.y - scroll;
        i32 lh = text_h(m.scale);
        if (sy + lh < 0 || sy > h) continue;
        draw_run_word(m.off, m.len, x + m.x, y + sy, m.color, m.scale);
    }
    GpuResetClip();
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------
static const char* kStartPage =
"<!doctype html><html><head><title>NovaOS Web Engine</title><style>\n"
"body { background: #0d1117; color: #d6dde8; }\n"
"h1 { color: #ffffff; font-size: 42px; }\n"
"h2 { color: #8fd0ff; font-size: 26px; }\n"
".lead { color: #f0f4fa; font-size: 24px; }\n"
".dim { color: #8b98a9; font-size: 16px; }\n"
"a { color: #59b0ff; }\n"
"code { color: #9be8b0; background: #161c26; }\n"
"pre { color: #9be8b0; background: #161c26; }\n"
".note { color: #ffd479; }\n"
"th { color: #ffffff; }\n"
"</style></head><body>\n"
"<h1>NovaOS Web Engine</h1>\n"
"<p class='lead'>An HTML and CSS renderer running inside the kernel.</p>\n"
"<p>This page is parsed, styled, laid out and painted by NovaOS itself. The\n"
"engine builds a node tree, resolves a CSS cascade, computes block and inline\n"
"boxes, emits a display list, then draws that list into the window framebuffer.</p>\n"
"<hr>\n"
"<h2>Pipeline</h2>\n"
"<pre>bytes -&gt; tokens -&gt; tree -&gt; cascade -&gt; boxes -&gt; display list -&gt; pixels</pre>\n"
"<p class='dim'>Every stage is implemented here. No third-party engine, no\n"
"browser runtime, no JavaScript interpreter.</p>\n"
"<hr>\n"
"<h2>Supported constructs</h2>\n"
"<ul>\n"
"<li>Headings, paragraphs, divisions and horizontal rules</li>\n"
"<li><b>Bold</b>, <i>italic</i>, <a href='#'>links</a> and <code>inline code</code></li>\n"
"<li>Ordered and unordered lists with markers</li>\n"
"<li>Preformatted blocks with a background surface</li>\n"
"<li>Tables with per-row separators</li>\n"
"</ul>\n"
"<hr>\n"
"<h2>Layout sample</h2>\n"
"<table>\n"
"<tr><th>Stage</th><th>Input</th><th>Output</th></tr>\n"
"<tr><td>tokenise</td><td>HTML bytes</td><td>node tree</td></tr>\n"
"<tr><td>cascade</td><td>node tree</td><td>computed style</td></tr>\n"
"<tr><td>layout</td><td>computed style</td><td>boxes</td></tr>\n"
"<tr><td>paint</td><td>boxes</td><td>framebuffer</td></tr>\n"
"</table>\n"
"<p class='note'>Scroll with Up/Down, PgUp/PgDn, Home/End in the window.</p>\n"
"<hr>\n"
"<h2>Loading real documents</h2>\n"
"<p class='dim'>Run <code>web</code> for this page, or <code>web \\NOVAOS\\INDEX.HTM</code>\n"
"to render a file from disk. HTTP sources go through the kernel TCP client.</p>\n"
"</body></html>";

void WebInit()
{
    g_layoutW = -1;
    g_contentH = 0;
    g_title[0] = 0;
    g_url[0] = 0;
    g_external = false;
    g_failed = false;
}

static void load_builtin()
{
    int len = slen(kStartPage);
    parse_html(kStartPage, len);
    copy_str(g_title, sizeof(g_title), "NovaOS Web Engine");
    copy_str(g_url, sizeof(g_url), "nova://start");
    g_external = false;
}

bool WebLoad(const char* url)
{
    WebInit();
    copy_str(g_url, sizeof(g_url), url && *url ? url : "nova://start");

    if (!url || !*url) {
        load_builtin();
        return true;
    }

    static char buf[24576];
    int got = -1;
    if (url[0] == 'h' && url[1] == 't' && url[2] == 't' && url[3] == 'p' &&
        url[4] == ':' && url[5] == '/' && url[6] == '/') {
        const char* host = url + 7;
        const char* slash = host;
        while (*slash && *slash != '/') ++slash;
        char hostBuf[96];
        int hn = (int)(slash - host);
        if (hn > 95) hn = 95;
        memcpy(hostBuf, host, hn);
        hostBuf[hn] = 0;
        const char* path = *slash ? slash : "/";
        got = NetHttpGet(hostBuf, path, buf, sizeof(buf) - 1);
        if (got <= 0) {
            serial_printf("WEB: http fetch failed for %s\n", url);
            load_builtin();
            copy_str(g_url, sizeof(g_url), url);
            g_failed = true;
            return false;
        }
        buf[got] = 0;
        g_external = true;
        g_title[0] = 0;
        parse_html(buf, got);
        if (!g_title[0]) copy_str(g_title, sizeof(g_title), "HTTP document");
        return true;
    }

    if (!FsReady()) {
        load_builtin();
        g_failed = true;
        return false;
    }
    usize n = FsReadFile(url, buf, sizeof(buf) - 1);
    if (n < 8) {
        serial_printf("WEB: cannot read %s\n", url);
        load_builtin();
        g_failed = true;
        return false;
    }
    buf[n] = 0;
    g_external = true;
    g_title[0] = 0;
    parse_html(buf, (int)n);
    if (!g_title[0]) {
        const char* base = url;
        for (const char* p = url; *p; ++p)
            if (*p == '\\' || *p == '/') base = p + 1;
        copy_str(g_title, sizeof(g_title), base);
    }
    return true;
}

const char* WebTitle() { return g_title[0] ? g_title : "NovaOS Web"; }
const char* WebUrl() { return g_url[0] ? g_url : "nova://start"; }
bool WebExternal() { return g_external; }
int WebNodeCount() { return g_n; }
int WebRuleCount() { return g_rules; }
