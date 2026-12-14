// NovaOS OpenGL 1.x subset — software fixed-function pipeline.
//
// Everything here is freestanding: no libm, no CRT, no allocation after init
// beyond the per-window buffers.  Matrices are column-major like real OpenGL so
// code written against the desktop API keeps working.

#include "gl.h"
#include "gpu.h"
#include "heap.h"
#include "wm.h"
#include "serial.h"

typedef unsigned int GLenum;
typedef float GLfloat;
typedef int GLint;
typedef unsigned int GLuint;
typedef unsigned char GLubyte;
typedef unsigned int GLbitfield;
typedef int GLsizei;
typedef double GLdouble;

// ---------------------------------------------------------------------------
// Minimal float math (no libm in a freestanding kernel build).
// ---------------------------------------------------------------------------
static const float PI = 3.14159265358979f;
static const float TAU = 6.28318530717958f;
static const float HPI = 1.57079632679489f;

static float nsin(float x)
{
    // Range-reduce into [-pi, pi], then a 7th-order Taylor series.  About 1e-6
    // relative error on that interval, which is far below a pixel.
    while (x > PI) x -= TAU;
    while (x < -PI) x += TAU;
    float x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f))));
}

static float ncos(float x) { return nsin(x + HPI); }

static float nsqrt(float x)
{
    if (x <= 0.0f) return 0.0f;
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// ---------------------------------------------------------------------------
// Matrix stacks (column-major, M[col * 4 + row]).
// ---------------------------------------------------------------------------
enum { MAT_MODELVIEW = 0, MAT_PROJECTION = 1, MAT_MAX = 2 };
static const int STACK_DEPTH = 16;

struct MatStack {
    float m[STACK_DEPTH][16];
    int top;
};

static MatStack g_stacks[MAT_MAX];
static int g_mode = MAT_MODELVIEW;

static void mat_identity(float* m)
{
    for (int i = 0; i < 16; ++i) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

static void mat_mul(float* out, const float* a, const float* b)
{
    // out = a * b
    float t[16];
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a[k * 4 + r] * b[c * 4 + k];
            t[c * 4 + r] = s;
        }
    }
    for (int i = 0; i < 16; ++i) out[i] = t[i];
}

static float* cur_mat() { return g_stacks[g_mode].m[g_stacks[g_mode].top]; }

// ---------------------------------------------------------------------------
// Render state.
// ---------------------------------------------------------------------------
static const GLenum GL_DEPTH_TEST = 0x0B71;
static const GLenum GL_CULL_FACE = 0x0B44;
static const GLenum GL_LIGHTING = 0x0B50;
static const GLenum GL_TRIANGLES = 0x0004;
static const GLenum GL_QUADS = 0x0007;
static const GLenum GL_TRIANGLE_STRIP = 0x0005;
static const GLenum GL_LINES = 0x0001;
static const GLenum GL_LINE_LOOP = 0x0002;
static const GLenum GL_TRIANGLE_FAN = 0x0006;

static bool g_depth_test = true;
static bool g_cull = true;
static bool g_lighting = false;
static bool g_whole_mvp = false;

// --- 2D textures -----------------------------------------------------------
// Enough slots for egui's atlas plus a few images.  Sampling is bilinear and
// the texel is modulated by the vertex colour (premultiplied), then alpha
// blended, which is exactly what egui's meshes expect.
struct Tex2D {
    u32 w, h;
    u32* px;          // 0xAARRGGBB, straight alpha
    bool used;
};
static const int MAX_TEXTURES = 512;
static Tex2D g_tex[MAX_TEXTURES];
static int g_cur_tex = -1;
static bool g_texturing = false;
static float g_light_dir[3] = { 0.408248f, 0.707107f, 0.577350f };
static float g_ambient = 0.34f;
static float g_diffuse = 0.78f;
static GLfloat g_clear_color[3] = { 0.07f, 0.09f, 0.13f };

struct Vtx {
    float x, y, z;
    float nx, ny, nz;
    float r, g, b, a;
    float u, v;
};

static const int MAX_VERTS = 16384;
static Vtx g_v[MAX_VERTS];
static int g_nv = 0;
static GLenum g_begin = 0;
static bool g_in_begin = false;

static float g_cur_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
static float g_cur_normal[3] = { 0.0f, 0.0f, 1.0f };
static float g_cur_uv[2] = { 0.0f, 0.0f };

// Bound window + its buffers.
static int g_win = -1;
static u32* g_color = nullptr;
static float* g_depth = nullptr;
static int g_w = 0, g_h = 0;
static int g_vp[4] = { 0, 0, 0, 0 };

bool GlReady() { return g_color != nullptr && g_w > 0 && g_h > 0; }

void GlSetWholeTransform(bool on) { g_whole_mvp = on; }

// --- Tile-level dirty tracking -------------------------------------------
// The framebuffer persists between frames.  Instead of clearing and shading
// all w*h pixels every frame, the host marks only the tiles whose content
// changed; the rasterizer and the flush skip every other tile, so static UI
// pixels are reused verbatim from the previous frame ("tiled compositing").
static const int GD_TILE = 32;
static const int GD_MAXT = 96;                 // covers up to 3072x3072
static u8 g_dirty[GD_MAXT * GD_MAXT];
static bool g_dirty_mode = false;

void GlDirtyBegin()
{
    for (int i = 0; i < GD_MAXT * GD_MAXT; ++i) g_dirty[i] = 0;
    g_dirty_mode = true;
}

void GlDirtyAll()
{
    g_dirty_mode = false;   // no mask = full frame, the legacy path
}

void GlDirtyRect(int x, int y, int w, int h)
{
    if (!g_dirty_mode || w <= 0 || h <= 0) return;
    int tx = (g_w + GD_TILE - 1) / GD_TILE;
    int ty = (g_h + GD_TILE - 1) / GD_TILE;
    int x0 = x / GD_TILE, y0 = y / GD_TILE;
    int x1 = (x + w - 1) / GD_TILE, y1 = (y + h - 1) / GD_TILE;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 >= tx) x1 = tx - 1; if (y1 >= ty) y1 = ty - 1;
    for (int yy = y0; yy <= y1; ++yy)
        for (int xx = x0; xx <= x1; ++xx)
            if (xx < GD_MAXT && yy < GD_MAXT) g_dirty[yy * GD_MAXT + xx] = 1;
}

static inline bool tile_dirty(int x, int y)
{
    return !g_dirty_mode || g_dirty[(y / GD_TILE) * GD_MAXT + (x / GD_TILE)] != 0;
}

// ---------------------------------------------------------------------------
// GPU-side memory arena.
//
// The framebuffer, the depth buffer and the texture store are long-lived and
// must never move.  They are carved out of a dedicated static arena instead of
// the general kernel heap: the Win32 shim hands application allocations out of
// that same heap, and an application that frees a large block can otherwise
// coalesce across a GPU buffer and get it handed back -- which shows up as glyph
// data appearing inside a mesh's index buffer.
// ---------------------------------------------------------------------------
// PhotoCraft uploads every tile and every opened image's texture here, and the
// arena never reuses a freed block: 96 MB ran out while it decoded a 1600x1200
// PNG (used=100 MB when the window's own colour buffer was asked for).
static const usize GPU_ARENA_SIZE = 320u * 1024u * 1024u;
static u8 g_gpu_arena[GPU_ARENA_SIZE];
static usize g_gpu_arena_used = 0;

// Per-callsite accounting, to find who eats the arena.
static usize g_vk_bytes = 0, g_vk_allocs = 0;
static usize g_tex_bytes = 0, g_tex_allocs = 0;
static usize g_fb_bytes = 0, g_fb_allocs = 0;

static void* gpu_alloc(usize size)
{
    if (!size) return nullptr;
    usize p = (g_gpu_arena_used + 63u) & ~(usize)63u;
    if (p + size > GPU_ARENA_SIZE) return nullptr;
    g_gpu_arena_used = p + size;
    return (void*)(g_gpu_arena + p);
}

// Shared with the Vulkan layer: its device memory is just as long-lived and must
// not be carved out of the application heap.
extern "C" void* NovaGpuAlloc(u64 size)
{
    void* p = gpu_alloc((usize)size);
    if (p) { g_vk_bytes += size; ++g_vk_allocs; }
    return p;
}

static void free_buffers()
{
    g_color = nullptr;
    g_depth = nullptr;
    g_w = g_h = 0;
    g_depth_test = false;
}

void GlBindWindow(int winId)
{
    int w = 0, h = 0;
    u32* surface = WmAppSurface(winId, &w, &h);
    {
        static int dbg_last = -999;
        if (winId != dbg_last) {
            dbg_last = winId;
            int sw = 0, sh = 0;
            WmAppSurface(winId, &sw, &sh);
            serial_printf("[gl] bind win=%d surface=%d %dx%d arena=%u/%u\n",
                          winId, surface ? 1 : 0, sw, sh,
                          (unsigned)g_gpu_arena_used, (unsigned)GPU_ARENA_SIZE);
            for (int i = 0; i < 16; ++i) {
                int ww = 0, hh = 0;
                if (WmAppSurface(i, &ww, &hh))
                    serial_printf("[gl]   surf[%d]=%dx%d\n", i, ww, hh);
            }
        }
    }
    if (!surface || w <= 0 || h <= 0) {
        g_win = -1;
        free_buffers();
        return;
    }
    // Reuse the existing colour buffer when the window and its size are unchanged.
    // Depth is optional: egui never enables GL_DEPTH_TEST, so g_depth stays null.
    // Requiring g_depth here made every single frame re-allocate w*h*4 -- 59 frames
    // of a 1460x954 window burned 328 MB and starved the arena mid-decode.
    if (g_win == winId && g_w == w && g_h == h && g_color) return;

    g_win = winId;
    g_w = w;
    g_h = h;
    g_color = (u32*)gpu_alloc((usize)w * h * 4);
    if (g_color) { g_fb_bytes += (usize)w * h * 4; ++g_fb_allocs; }
    if (!g_color) {
        serial_printf("[gl] bind alloc failed need=%u used=%u/%u [vk=%u/%u tex=%u/%u fb=%u/%u]\n",
                      (unsigned)((usize)w * h * 4),
                      (unsigned)g_gpu_arena_used, (unsigned)GPU_ARENA_SIZE,
                      (unsigned)g_vk_bytes, (unsigned)g_vk_allocs,
                      (unsigned)g_tex_bytes, (unsigned)g_tex_allocs,
                      (unsigned)g_fb_bytes, (unsigned)g_fb_allocs);
        free_buffers();
        return;
    }
    // Depth stays null until the app enables GL_DEPTH_TEST (see glEnable).
    g_depth = nullptr;
    g_depth_test = false;
    for (int i = 0; i < w * h; ++i) g_color[i] = 0;
    g_vp[0] = 0;
    g_vp[1] = 0;
    g_vp[2] = w;
    g_vp[3] = h;
    mat_identity(g_stacks[MAT_MODELVIEW].m[0]);
    mat_identity(g_stacks[MAT_PROJECTION].m[0]);
    g_stacks[MAT_MODELVIEW].top = 0;
    g_stacks[MAT_PROJECTION].top = 0;
}

void GlFlush()
{
    if (!GlReady() || g_win < 0) return;
    int sw = 0, sh = 0;
    u32* surface = WmAppSurface(g_win, &sw, &sh);
    if (!surface) return;
    int rows = sh < g_h ? sh : g_h;
    int cols = sw < g_w ? sw : g_w;
    if (!g_dirty_mode) {
        for (int y = 0; y < rows; ++y) {
            u32* dst = surface + (usize)y * (usize)sw;
            const u32* src = g_color + (usize)y * (usize)g_w;
            for (int x = 0; x < cols; ++x) dst[x] = src[x];
        }
        return;
    }
    // Copy only dirty tiles, coalescing whole tile rows into spans.
    for (int ty = 0; ty < (rows + GD_TILE - 1) / GD_TILE; ++ty) {
        int y0 = ty * GD_TILE, y1 = y0 + GD_TILE;
        if (y1 > rows) y1 = rows;
        int run_x = -1;
        for (int tx = 0; tx <= (cols + GD_TILE - 1) / GD_TILE; ++tx) {
            bool dirty = tx < GD_MAXT && ty < GD_MAXT && g_dirty[ty * GD_MAXT + tx];
            if (dirty && run_x < 0) run_x = tx;
            if (!dirty && run_x >= 0) {
                int x0 = run_x * GD_TILE, x1 = tx * GD_TILE;
                if (x1 > cols) x1 = cols;
                for (int y = y0; y < y1; ++y) {
                    u32* dst = surface + (usize)y * (usize)sw + (usize)x0;
                    const u32* src = g_color + (usize)y * (usize)g_w + (usize)x0;
                    for (int x = x0; x < x1; ++x) dst[x - x0] = src[x - x0];
                }
                run_x = -1;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Vertex transform + lighting.
// ---------------------------------------------------------------------------
struct SVtx {
    float x, y, z;   // screen x, y and depth in [0, 1]
    float r, g, b, a;
    float u, v;
    bool ok;
};

static SVtx project_vertex(const Vtx& v)
{
    SVtx out;
    out.ok = false;

    const float* mv = g_stacks[MAT_MODELVIEW].m[g_stacks[MAT_MODELVIEW].top];
    const float* pr = g_stacks[MAT_PROJECTION].m[g_stacks[MAT_PROJECTION].top];

    float cx, cy, cz, cw;
    float r = v.r, g = v.g, b = v.b;

    if (g_whole_mvp) {
        // The caller handed us a complete model-view-projection matrix (Vulkan
        // style), so transform straight to clip space and skip the projection.
        cx = mv[0] * v.x + mv[4] * v.y + mv[8] * v.z + mv[12];
        cy = mv[1] * v.x + mv[5] * v.y + mv[9] * v.z + mv[13];
        cz = mv[2] * v.x + mv[6] * v.y + mv[10] * v.z + mv[14];
        cw = mv[3] * v.x + mv[7] * v.y + mv[11] * v.z + mv[15];
    } else {
        float ex = mv[0] * v.x + mv[4] * v.y + mv[8] * v.z + mv[12];
        float ey = mv[1] * v.x + mv[5] * v.y + mv[9] * v.z + mv[13];
        float ez = mv[2] * v.x + mv[6] * v.y + mv[10] * v.z + mv[14];

        if (g_lighting) {
            float nx = mv[0] * v.nx + mv[4] * v.ny + mv[8] * v.nz;
            float ny = mv[1] * v.nx + mv[5] * v.ny + mv[9] * v.nz;
            float nz = mv[2] * v.nx + mv[6] * v.ny + mv[10] * v.nz;
            float len = nsqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-6f) { nx /= len; ny /= len; nz /= len; }
            float d = nx * g_light_dir[0] + ny * g_light_dir[1] + nz * g_light_dir[2];
            if (d < 0.0f) d = 0.0f;
            float k = g_ambient + g_diffuse * d;
            if (k > 1.0f) k = 1.0f;
            r *= k;
            g *= k;
            b *= k;
        }

        cx = pr[0] * ex + pr[4] * ey + pr[8] * ez + pr[12];
        cy = pr[1] * ex + pr[5] * ey + pr[9] * ez + pr[13];
        cz = pr[2] * ex + pr[6] * ey + pr[10] * ez + pr[14];
        cw = pr[3] * ex + pr[7] * ey + pr[11] * ez + pr[15];
    }

    if (cw <= 0.0001f) return out;   // behind the eye: drop the triangle

    float inv = 1.0f / cw;
    float ndc_x = cx * inv;
    float ndc_y = cy * inv;
    float ndc_z = cz * inv;

    float vx = (float)g_vp[0];
    float vy = (float)g_vp[1];
    float vw = (float)(g_vp[2] > 0 ? g_vp[2] : g_w);
    float vh = (float)(g_vp[3] > 0 ? g_vp[3] : g_h);

    out.x = vx + (ndc_x * 0.5f + 0.5f) * vw;
    out.y = vy + (1.0f - (ndc_y * 0.5f + 0.5f)) * vh;
    out.z = ndc_z * 0.5f + 0.5f;
    out.r = clampf(r, 0.0f, 1.0f);
    out.g = clampf(g, 0.0f, 1.0f);
    out.b = clampf(b, 0.0f, 1.0f);
    out.a = clampf(v.a, 0.0f, 1.0f);
    out.u = v.u;
    out.v = v.v;
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Rasterizer: barycentric fill with depth test and colour interpolation.
// ---------------------------------------------------------------------------
// Sample a premultiplied 0xAARRGGBB texture.  egui renders its font atlas and
// solid meshes 1:1 (no minification), so nearest-neighbour sampling is visually
// identical to bilinear but avoids four texel fetches and 16 float lerps per
// pixel -- the dominant cost of the old software path.
static inline u32 sample_tex(const Tex2D& t, float u, float v)
{
    if (!t.px || t.w == 0 || t.h == 0) return 0xFFFFFFFFu;
    int x = (int)(u * (float)t.w);
    int y = (int)(v * (float)t.h);
    // (int) truncates toward zero; uv in [0,1] so clamp directly.
    if (x < 0) x = 0; else if (x >= (int)t.w) x = (int)t.w - 1;
    if (y < 0) y = 0; else if (y >= (int)t.h) y = (int)t.h - 1;
    return t.px[y * (int)t.w + x];
}

static inline u32 pack_rgb(u32 r, u32 g, u32 b)
{
    return GpuColor((u8)(r > 255 ? 255 : r), (u8)(g > 255 ? 255 : g), (u8)(b > 255 ? 255 : b));
}

// ---------------------------------------------------------------------------
// Rasterizer.  Two paths:
//
//   * "uniform" triangles (identical colour + UV on all three vertices) are
//     what egui uses for every filled rect, rounded panel and separator.  They
//     are drawn as one span per scanline: solve the three edge functions for
//     the x-interval and store/blend the span.  No per-pixel interpolation at
//     all, so a full-screen panel costs a few cycles per pixel.
//   * the general path interpolates barycentric weights incrementally and the
//     vertex attributes with constant per-pixel deltas (no per-pixel matrix of
//     multiplies), which is what glyph quads and gradients take.
//
// Both keep the exact same pixel-centre coverage rule as the old reference
// implementation, so output is bit-identical for solid shapes.
// ---------------------------------------------------------------------------
static inline u32 blend_px(u32 dst, u32 sr, u32 sg, u32 sb, u32 sa)
{
    if (sa == 0) return dst;
    if (sa >= 254) return pack_rgb(sr, sg, sb);
    u32 ia = 255u - sa;
    return pack_rgb(sr + ((dst >> 16) & 255u) * ia / 255u,
                    sg + ((dst >> 8) & 255u) * ia / 255u,
                    sb + (dst & 255u) * ia / 255u);
}

static inline u32 to255(float v)
{
    return (u32)(clampf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

static void raster_tri(const SVtx& a, const SVtx& b, const SVtx& c)
{
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area == 0.0f) return;
    // Screen y grows downwards, so a counter-clockwise triangle in GL space
    // has a negative area here.  Drop back faces only.
    if (g_cull && area >= 0.0f) return;

    float minx = a.x < b.x ? (a.x < c.x ? a.x : c.x) : (b.x < c.x ? b.x : c.x);
    float maxx = a.x > b.x ? (a.x > c.x ? a.x : c.x) : (b.x > c.x ? b.x : c.x);
    float miny = a.y < b.y ? (a.y < c.y ? a.y : c.y) : (b.y < c.y ? b.y : c.y);
    float maxy = a.y > b.y ? (a.y > c.y ? a.y : c.y) : (b.y > c.y ? b.y : c.y);

    int ix0 = (int)minx;
    int iy0 = (int)miny;
    int ix1 = (int)(maxx + 1.0f);
    int iy1 = (int)(maxy + 1.0f);
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > g_w) ix1 = g_w;
    if (iy1 > g_h) iy1 = g_h;
    if (ix0 >= ix1 || iy0 >= iy1) return;

    // Fold 1/area into the edge functions so w_i(x) = Q_i + KX_i * x with Q
    // recomputed once per scanline.  Same edge functions as the reference:
    //   w0 = ((b.x-px)*(c.y-py) - (b.y-py)*(c.x-px)) / area
    float inv = 1.0f / area;
    float A0 = (b.x * c.y - b.y * c.x) * inv;
    float KX0 = (b.y - c.y) * inv;
    float KY0 = (c.x - b.x) * inv;
    float A1 = (c.x * a.y - c.y * a.x) * inv;
    float KX1 = (c.y - a.y) * inv;
    float KY1 = (a.x - c.x) * inv;
    float A2 = (a.x * b.y - a.y * b.x) * inv;
    float KX2 = (a.y - b.y) * inv;
    float KY2 = (b.x - a.x) * inv;

    bool uniform = !g_depth_test && !g_lighting &&
                   a.r == b.r && b.r == c.r && a.g == b.g && b.g == c.g &&
                   a.b == b.b && b.b == c.b && a.a == b.a && b.a == c.a &&
                   a.u == b.u && b.u == c.u && a.v == b.v && b.v == c.v;

    if (uniform) {
        u32 sr = to255(a.r), sg = to255(a.g), sb = to255(a.b), sa = to255(a.a);
        if (g_texturing && g_cur_tex >= 0) {
            u32 texel = sample_tex(g_tex[g_cur_tex], a.u, a.v);
            sr = sr * ((texel >> 16) & 255u) / 255u;
            sg = sg * ((texel >> 8) & 255u) / 255u;
            sb = sb * (texel & 255u) / 255u;
            sa = sa * ((texel >> 24) & 255u) / 255u;
        } else {
            sr = sr * sa / 255u;
            sg = sg * sa / 255u;
            sb = sb * sa / 255u;
        }
        if (sa == 0) return;
        bool opaque = sa >= 254;
        u32 col = pack_rgb(sr, sg, sb);

        for (int y = iy0; y < iy1; ++y) {
            float py = (float)y + 0.5f;
            float q0 = A0 + KY0 * py + 0.5f * KX0;
            float q1 = A1 + KY1 * py + 0.5f * KX1;
            float q2 = A2 + KY2 * py + 0.5f * KX2;
            int lo = ix0, hi = ix1;

            // Three half-planes: w_i >= 0  =>  KX_i * x >= -Q_i.
            if (KX0 > 0.0f) {
                float t = -q0 / KX0;
                int xi = (int)t;
                if ((float)xi < t) ++xi;
                if (xi > lo) lo = xi;
            } else if (KX0 < 0.0f) {
                float t = -q0 / KX0;
                int xi = (int)t;
                if ((float)xi > t) --xi;
                if (xi + 1 < hi) hi = xi + 1;
            } else if (q0 < 0.0f) {
                lo = hi;
            }
            if (KX1 > 0.0f) {
                float t = -q1 / KX1;
                int xi = (int)t;
                if ((float)xi < t) ++xi;
                if (xi > lo) lo = xi;
            } else if (KX1 < 0.0f) {
                float t = -q1 / KX1;
                int xi = (int)t;
                if ((float)xi > t) --xi;
                if (xi + 1 < hi) hi = xi + 1;
            } else if (q1 < 0.0f) {
                lo = hi;
            }
            if (KX2 > 0.0f) {
                float t = -q2 / KX2;
                int xi = (int)t;
                if ((float)xi < t) ++xi;
                if (xi > lo) lo = xi;
            } else if (KX2 < 0.0f) {
                float t = -q2 / KX2;
                int xi = (int)t;
                if ((float)xi > t) --xi;
                if (xi + 1 < hi) hi = xi + 1;
            } else if (q2 < 0.0f) {
                lo = hi;
            }

            if (lo >= hi) continue;
            u32* row = g_color + (usize)y * (usize)g_w;
            if (!g_dirty_mode) {
                if (opaque) {
                    for (int x = lo; x < hi; ++x) row[x] = col;
                } else {
                    for (int x = lo; x < hi; ++x) row[x] = blend_px(row[x], sr, sg, sb, sa);
                }
            } else {
                int tile_row = (y / GD_TILE) * GD_MAXT;
                int x = lo;
                while (x < hi) {
                    int tx = x / GD_TILE;
                    int te = (tx + 1) * GD_TILE;
                    int e = te < hi ? te : hi;
                    if (g_dirty[tile_row + tx]) {
                        if (opaque) {
                            for (; x < e; ++x) row[x] = col;
                        } else {
                            for (; x < e; ++x) row[x] = blend_px(row[x], sr, sg, sb, sa);
                        }
                    } else {
                        x = e;
                    }
                }
            }
        }
        return;
    }

    // --- general path: interpolate ------------------------------------------
    if (a.a == 0.0f && b.a == 0.0f && c.a == 0.0f) return;

    float du = KX0 * (a.u - c.u) + KX1 * (b.u - c.u);
    float dv = KX0 * (a.v - c.v) + KX1 * (b.v - c.v);
    float dr = KX0 * (a.r - c.r) + KX1 * (b.r - c.r);
    float dg = KX0 * (a.g - c.g) + KX1 * (b.g - c.g);
    float db = KX0 * (a.b - c.b) + KX1 * (b.b - c.b);
    float da = KX0 * (a.a - c.a) + KX1 * (b.a - c.a);

    for (int y = iy0; y < iy1; ++y) {
        float py = (float)y + 0.5f;
        float px = (float)ix0 + 0.5f;
        float w0 = A0 + KX0 * px + KY0 * py;
        float w1 = A1 + KX1 * px + KY1 * py;
        float u = c.u + w0 * (a.u - c.u) + w1 * (b.u - c.u);
        float v = c.v + w0 * (a.v - c.v) + w1 * (b.v - c.v);
        float cr = c.r + w0 * (a.r - c.r) + w1 * (b.r - c.r);
        float cg = c.g + w0 * (a.g - c.g) + w1 * (b.g - c.g);
        float cb = c.b + w0 * (a.b - c.b) + w1 * (b.b - c.b);
        float ca = c.a + w0 * (a.a - c.a) + w1 * (b.a - c.a);

        int row_tile = (y / GD_TILE) * GD_MAXT;
        int idx = (int)((usize)y * (usize)g_w) + ix0;
        for (int x = ix0; x < ix1; ++x, w0 += KX0, w1 += KX1, u += du, v += dv,
                 cr += dr, cg += dg, cb += db, ca += da, ++idx) {
            if (g_dirty_mode && !g_dirty[row_tile + x / GD_TILE]) continue;
            if (w0 < 0.0f || w1 < 0.0f || w0 + w1 > 1.0f) continue;
            if (ca <= 0.0f) continue;

            u32 sr = to255(cr), sg = to255(cg), sb = to255(cb), sa = to255(ca);
            if (g_texturing && g_cur_tex >= 0) {
                u32 texel = sample_tex(g_tex[g_cur_tex], u, v);
                sr = sr * ((texel >> 16) & 255u) / 255u;
                sg = sg * ((texel >> 8) & 255u) / 255u;
                sb = sb * (texel & 255u) / 255u;
                sa = sa * ((texel >> 24) & 255u) / 255u;
            } else {
                sr = sr * sa / 255u;
                sg = sg * sa / 255u;
                sb = sb * sa / 255u;
            }
            if (sa == 0) continue;
            float z = 0.0f;
            if (g_depth_test) {
                z = w0 * a.z + w1 * b.z + (1.0f - w0 - w1) * c.z;
                if (z >= g_depth[idx]) continue;
            }
            g_color[idx] = blend_px(g_color[idx], sr, sg, sb, sa);
            // Only opaquely covered pixels occlude what comes later.
            if (g_depth_test && sa > 24) g_depth[idx] = z;
        }
    }
}

static void push_triangle(const Vtx& v0, const Vtx& v1, const Vtx& v2)
{
    SVtx a = project_vertex(v0);
    SVtx b = project_vertex(v1);
    SVtx c = project_vertex(v2);
    if (!a.ok || !b.ok || !c.ok) return;
    raster_tri(a, b, c);
}

static void push_line(const Vtx& v0, const Vtx& v1)
{
    SVtx a = project_vertex(v0);
    SVtx b = project_vertex(v1);
    if (!a.ok || !b.ok) return;
    int x0 = (int)a.x, y0 = (int)a.y, x1 = (int)b.x, y1 = (int)b.y;
    u32 col = GpuColor((u8)(a.r * 255.0f), (u8)(a.g * 255.0f), (u8)(a.b * 255.0f));
    // Bresenham into our own buffer (GpuDrawLine targets the WGpu surface).
    int dx = x1 - x0, dy = y1 - y0;
    int sx = dx >= 0 ? 1 : -1, sy = dy >= 0 ? 1 : -1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < g_w && y0 < g_h) {
            int idx = y0 * g_w + x0;
            if (!g_depth_test || a.z < g_depth[idx]) g_color[idx] = col;
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

// ---------------------------------------------------------------------------
// Command interpreters.
// ---------------------------------------------------------------------------
static void end_immediate()
{
    {
        static int dbg = 0;
        if (dbg < 3 && g_nv > 0) {
            SVtx t = project_vertex(g_v[0]);
            serial_printf("[gl] nv=%d ok=%d screen=%d,%d zx1000=%d c=%d,%d,%d buf=%ux%u\n",
                          g_nv, t.ok ? 1 : 0, (int)t.x, (int)t.y, (int)(t.z * 1000),
                          (int)(t.r * 255), (int)(t.g * 255), (int)(t.b * 255), g_w, g_h);
            ++dbg;
        }
    }
    switch (g_begin) {
    case GL_TRIANGLES:
        for (int i = 0; i + 2 < g_nv; i += 3) push_triangle(g_v[i], g_v[i + 1], g_v[i + 2]);
        break;
    case GL_TRIANGLE_STRIP:
        for (int i = 0; i + 2 < g_nv; ++i) {
            if (i & 1) push_triangle(g_v[i + 1], g_v[i], g_v[i + 2]);
            else       push_triangle(g_v[i], g_v[i + 1], g_v[i + 2]);
        }
        break;
    case GL_TRIANGLE_FAN:
        for (int i = 1; i + 1 < g_nv; ++i) push_triangle(g_v[0], g_v[i], g_v[i + 1]);
        break;
    case GL_QUADS:
        for (int i = 0; i + 3 < g_nv; i += 4) {
            push_triangle(g_v[i], g_v[i + 1], g_v[i + 2]);
            push_triangle(g_v[i], g_v[i + 2], g_v[i + 3]);
        }
        break;
    case GL_LINES:
        for (int i = 0; i + 1 < g_nv; i += 2) push_line(g_v[i], g_v[i + 1]);
        break;
    case GL_LINE_LOOP:
        for (int i = 0; i < g_nv; ++i) push_line(g_v[i], g_v[(i + 1) % g_nv]);
        break;
    default:
        break;
    }
    g_nv = 0;
    g_in_begin = false;
    g_begin = 0;
}

// ---------------------------------------------------------------------------
// Exported OpenGL entry points.
// ---------------------------------------------------------------------------
extern "C" {

void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    (void)a;
    g_clear_color[0] = r;
    g_clear_color[1] = g;
    g_clear_color[2] = b;
}

static const GLbitfield GL_COLOR_BUFFER_BIT = 0x4000;
static const GLbitfield GL_DEPTH_BUFFER_BIT = 0x0100;

static void clear_region(bool color, bool depth, u32 c)
{
    if (!g_dirty_mode) {
        for (int i = 0; i < g_w * g_h; ++i) {
            if (color) g_color[i] = c;
            if (depth && g_depth) g_depth[i] = 1.0f;
        }
        return;
    }
    // Only touch dirty tiles; static tiles keep last frame's pixels/depth.
    for (int ty = 0; ty < (g_h + GD_TILE - 1) / GD_TILE; ++ty) {
        for (int tx = 0; tx < (g_w + GD_TILE - 1) / GD_TILE; ++tx) {
            if (!g_dirty[ty * GD_MAXT + tx]) continue;
            int y0 = ty * GD_TILE, y1 = y0 + GD_TILE;
            int x0 = tx * GD_TILE, x1 = x0 + GD_TILE;
            if (y1 > g_h) y1 = g_h; if (x1 > g_w) x1 = g_w;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    int i = y * g_w + x;
                    if (color) g_color[i] = c;
                    if (depth && g_depth) g_depth[i] = 1.0f;
                }
            }
        }
    }
}

void glClear(GLbitfield mask)
{
    if (!GlReady()) return;
    u32 c = GpuColor((u8)(clampf(g_clear_color[0], 0, 1) * 255.0f),
                     (u8)(clampf(g_clear_color[1], 0, 1) * 255.0f),
                     (u8)(clampf(g_clear_color[2], 0, 1) * 255.0f));
    clear_region((mask & GL_COLOR_BUFFER_BIT) != 0,
                 (mask & GL_DEPTH_BUFFER_BIT) != 0, c);
}

void glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    g_vp[0] = x;
    g_vp[1] = y;
    g_vp[2] = w;
    g_vp[3] = h;
}

void glMatrixMode(GLenum mode)
{
    if (mode == 0x1700) g_mode = MAT_MODELVIEW;       // GL_MODELVIEW
    else if (mode == 0x1701) g_mode = MAT_PROJECTION; // GL_PROJECTION
}

void glLoadIdentity() { mat_identity(cur_mat()); }

void glLoadMatrixf(const GLfloat* m)
{
    float* d = cur_mat();
    for (int i = 0; i < 16; ++i) d[i] = m[i];
}

void glMultMatrixf(const GLfloat* m) { mat_mul(cur_mat(), cur_mat(), m); }

void glPushMatrix()
{
    MatStack& s = g_stacks[g_mode];
    if (s.top + 1 >= STACK_DEPTH) return;
    for (int i = 0; i < 16; ++i) s.m[s.top + 1][i] = s.m[s.top][i];
    ++s.top;
}

void glPopMatrix()
{
    MatStack& s = g_stacks[g_mode];
    if (s.top > 0) --s.top;
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    float t[16];
    mat_identity(t);
    t[12] = x;
    t[13] = y;
    t[14] = z;
    mat_mul(cur_mat(), cur_mat(), t);
}

void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    float t[16];
    mat_identity(t);
    t[0] = x;
    t[5] = y;
    t[10] = z;
    mat_mul(cur_mat(), cur_mat(), t);
}

void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    float len = nsqrt(x * x + y * y + z * z);
    if (len < 1e-6f) return;
    x /= len; y /= len; z /= len;
    float a = angle * (PI / 180.0f);
    float c = ncos(a), s = nsin(a);
    float t = 1.0f - c;
    float r[16];
    r[0] = t * x * x + c;      r[1] = t * x * y + s * z;  r[2] = t * x * z - s * y;  r[3] = 0.0f;
    r[4] = t * x * y - s * z;  r[5] = t * y * y + c;      r[6] = t * y * z + s * x;  r[7] = 0.0f;
    r[8] = t * x * z + s * y;  r[9] = t * y * z - s * x;  r[10] = t * z * z + c;     r[11] = 0.0f;
    r[12] = 0.0f; r[13] = 0.0f; r[14] = 0.0f; r[15] = 1.0f;
    mat_mul(cur_mat(), cur_mat(), r);
}

void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
               GLdouble znear, GLdouble zfar)
{
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    float rl = (float)(right - left), tb = (float)(top - bottom), fn = (float)(zfar - znear);
    m[0] = 2.0f * (float)znear / rl;
    m[5] = 2.0f * (float)znear / tb;
    m[8] = (float)(right + left) / rl;
    m[9] = (float)(top + bottom) / tb;
    m[10] = -(float)(zfar + znear) / fn;
    m[11] = -1.0f;
    m[14] = -2.0f * (float)zfar * (float)znear / fn;
    mat_mul(cur_mat(), cur_mat(), m);
}

void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top,
             GLdouble znear, GLdouble zfar)
{
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    m[0] = 2.0f / (float)(right - left);
    m[5] = 2.0f / (float)(top - bottom);
    m[10] = -2.0f / (float)(zfar - znear);
    m[12] = -(float)(right + left) / (float)(right - left);
    m[13] = -(float)(top + bottom) / (float)(top - bottom);
    m[14] = -(float)(zfar + znear) / (float)(zfar - znear);
    m[15] = 1.0f;
    mat_mul(cur_mat(), cur_mat(), m);
}

// gluPerspective, because every tutorial calls it.
void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble znear, GLdouble zfar)
{
    float half = (float)fovy * (PI / 360.0f);
    float f = ncos(half) / nsin(half);
    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    m[0] = f / (float)aspect;
    m[5] = f;
    m[10] = (float)(zfar + znear) / (float)(znear - zfar);
    m[11] = -1.0f;
    m[14] = 2.0f * (float)zfar * (float)znear / (float)(znear - zfar);
    mat_mul(cur_mat(), cur_mat(), m);
}

void glEnable(GLenum cap)
{
    if (cap == GL_DEPTH_TEST) {
        // Depth is only paid for when an app actually asks for it: egui's 2D
        // passes never do, and a 1460x974 window would otherwise burn 5.7 MB of
        // the (bump-allocated) GPU arena for nothing.
        if (!g_depth && g_w > 0 && g_h > 0) {
            g_depth = (float*)gpu_alloc((usize)g_w * (usize)g_h * 4);
            if (g_depth) {
                g_fb_bytes += (usize)g_w * g_h * 4; ++g_fb_allocs;
                for (int i = 0; i < g_w * g_h; ++i) g_depth[i] = 1.0f;
            }
        }
        g_depth_test = g_depth != nullptr;
    }
    else if (cap == GL_CULL_FACE) g_cull = true;
    else if (cap == GL_LIGHTING) g_lighting = true;
    else if (cap == 0x0DE1) g_texturing = true;
}

void glDisable(GLenum cap)
{
    if (cap == GL_DEPTH_TEST) g_depth_test = false;
    else if (cap == GL_CULL_FACE) g_cull = false;
    else if (cap == GL_LIGHTING) g_lighting = false;
    else if (cap == 0x0DE1) g_texturing = false;
}

void glShadeModel(GLenum mode) { (void)mode; }  // always smooth

void glLightfv(GLenum light, GLenum pname, const GLfloat* params)
{
    (void)light;
    if (pname == 0x1203) {  // GL_POSITION
        float x = params[0], y = params[1], z = params[2];
        float len = nsqrt(x * x + y * y + z * z);
        if (len > 1e-6f) {
            g_light_dir[0] = x / len;
            g_light_dir[1] = y / len;
            g_light_dir[2] = z / len;
        }
    }
}

void glColor3f(GLfloat r, GLfloat g, GLfloat b)
{
    g_cur_color[0] = r;
    g_cur_color[1] = g;
    g_cur_color[2] = b;
    g_cur_color[3] = 1.0f;
}

void glColor3ub(GLubyte r, GLubyte g, GLubyte b)
{
    g_cur_color[0] = (float)r / 255.0f;
    g_cur_color[1] = (float)g / 255.0f;
    g_cur_color[2] = (float)b / 255.0f;
    g_cur_color[3] = 1.0f;
}

void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    g_cur_color[0] = r;
    g_cur_color[1] = g;
    g_cur_color[2] = b;
    g_cur_color[3] = a;
}

void glNormal3f(GLfloat x, GLfloat y, GLfloat z)
{
    g_cur_normal[0] = x;
    g_cur_normal[1] = y;
    g_cur_normal[2] = z;
}

void glBegin(GLenum mode)
{
    g_begin = mode;
    g_nv = 0;
    g_in_begin = true;
}

void glEnd()
{
    if (!g_in_begin) return;
    end_immediate();
}

void glVertex3f(GLfloat x, GLfloat y, GLfloat z)
{
    if (!g_in_begin || g_nv >= MAX_VERTS) return;
    Vtx& v = g_v[g_nv++];
    v.x = x; v.y = y; v.z = z;
    v.nx = g_cur_normal[0];
    v.ny = g_cur_normal[1];
    v.nz = g_cur_normal[2];
    v.r = g_cur_color[0];
    v.g = g_cur_color[1];
    v.b = g_cur_color[2];
    v.a = g_cur_color[3];
    v.u = g_cur_uv[0];
    v.v = g_cur_uv[1];
}

void glVertex2f(GLfloat x, GLfloat y) { glVertex3f(x, y, 0.0f); }

void glVertex3fv(const GLfloat* p) { glVertex3f(p[0], p[1], p[2]); }
void glNormal3fv(const GLfloat* p) { glNormal3f(p[0], p[1], p[2]); }
void glColor3fv(const GLfloat* p) { glColor3f(p[0], p[1], p[2]); }


// --- textures --------------------------------------------------------------
void glGenTextures(GLsizei n, GLuint* ids)
{
    // Ids are slot indices.  Apps like PdfCraft keep one texture per icon,
    // page thumbnail and atlas, so the table has to be big enough that a new
    // id never wraps onto a live texture (a 16-entry table made the font
    // atlas get clobbered by the next icon, which is what shredded the text).
    static int next_id = 1;
    for (int i = 0; i < n; ++i) {
        GLuint id = 0;
        for (int tries = 0; tries < MAX_TEXTURES; ++tries) {
            if (next_id < 1 || next_id >= MAX_TEXTURES) next_id = 1;
            int cand = next_id++;
            if (!g_tex[cand - 1].used) { id = (GLuint)cand; break; }
        }
        if (!id) id = 1;                  // table full: last resort, reuse 1
        ids[i] = id;
        g_tex[id - 1].used = true;        // claim the slot before upload
        g_tex[id - 1].px = nullptr;
        g_tex[id - 1].w = 0;
        g_tex[id - 1].h = 0;
    }
}

void glDeleteTextures(GLsizei n, const GLuint* ids)
{
    for (int i = 0; i < n; ++i) {
        if (ids[i] >= 1 && ids[i] < MAX_TEXTURES) {
            g_tex[ids[i] - 1].used = false;
            g_tex[ids[i] - 1].px = nullptr;
        }
    }
}

void glBindTexture(GLenum target, GLuint id)
{
    (void)target;
    g_cur_tex = (id >= 1 && id < MAX_TEXTURES) ? (int)id - 1 : -1;
}

void glTexParameteri(GLenum target, GLenum pname, GLint param)
{
    (void)target; (void)pname; (void)param;   // bilinear + repeat are fixed
}

void glTexImage2D(GLenum target, GLint level, GLint internal_format,
                  GLsizei width, GLsizei height, GLint border,
                  GLenum format, GLenum type, const void* pixels)
{
    (void)target; (void)level; (void)internal_format; (void)border;
    (void)format; (void)type;
    if (g_cur_tex < 0 || width <= 0 || height <= 0 || !pixels) return;
    Tex2D& t = g_tex[g_cur_tex];
    // Re-uploading the same size (egui grows its atlas in place) reuses the
    // allocation; a fresh kmalloc per update would leak the old pixels.
    if (!t.px || t.w != (u32)width || t.h != (u32)height) {
        t.px = (u32*)gpu_alloc((usize)width * (usize)height * 4);
        if (!t.px) return;
        g_tex_bytes += (usize)width * (usize)height * 4; ++g_tex_allocs;
    }
    t.w = (u32)width;
    t.h = (u32)height;
    t.used = true;
    {
        static int once = 0;
        if (once < 4) { ++once; serial_printf("[gl] tex %dx%d buf=%p bytes=%u src=%p\n",
            (int)width, (int)height, (void*)t.px, (u32)(width * height * 4), pixels); }
    }
    const u8* src = (const u8*)pixels;   // RGBA8, premultiplied
    for (int i = 0; i < width * height; ++i) {
        u32 a = src[i * 4 + 3];
        u32 r = src[i * 4 + 0];
        u32 g = src[i * 4 + 1];
        u32 b = src[i * 4 + 2];
        t.px[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

void glTexCoord2f(GLfloat u, GLfloat v)
{
    g_cur_uv[0] = u;
    g_cur_uv[1] = v;
}

void glFinish() { GlFlush(); }
void glFlush() { GlFlush(); }

}  // extern "C"
