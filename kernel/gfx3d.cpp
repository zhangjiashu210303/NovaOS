#include "gfx3d.h"
#include "gpu.h"
#include "heap.h"

struct Vec3 { float x, y, z; };
struct Point { float x, y, z; };

static u32* g_color = nullptr;
static float* g_depth = nullptr;
static u32 g_capacity = 0;
static u32 g_frames = 0;

static const int CUBE_VERTS = 8;
static const int CUBE_FACES = 12;
static const int faceIndex[CUBE_FACES][3] = {
    {0,1,2}, {0,2,3}, {4,6,5}, {4,7,6},
    {0,4,5}, {0,5,1}, {3,2,6}, {3,6,7},
    {0,3,7}, {0,7,4}, {1,5,6}, {1,6,2}
};
static const float faceShade[CUBE_FACES] = {
    0.62f, 0.62f, 0.30f, 0.30f, 0.85f, 0.85f,
    0.42f, 0.42f, 0.55f, 0.55f, 0.72f, 0.72f
};

bool Gfx3dInit(u32 width, u32 height)
{
    g_capacity = width * height;
    g_color = (u32*)kmalloc_aligned((usize)g_capacity * 4, 16);
    g_depth = (float*)kmalloc_aligned((usize)g_capacity * 4, 16);
    return g_color && g_depth;
}

void Gfx3dAdvance() { ++g_frames; }
u32 Gfx3dFrames() { return g_frames; }

static Vec3 rotate_vertex(Vec3 v, float yaw, float pitch)
{
    float cy = 1.0f, sy = 0.0f, cp = 1.0f, sp = 0.0f;
    // Small lookup-free approximations keep this freestanding (no libm).
    static const float SIN[16] = { 0.0f, 0.195f, 0.383f, 0.556f, 0.707f, 0.831f, 0.924f, 0.981f,
                                   1.0f, 0.981f, 0.924f, 0.831f, 0.707f, 0.556f, 0.383f, 0.195f };
    static const float COS[16] = { 1.0f, 0.981f, 0.924f, 0.831f, 0.707f, 0.556f, 0.383f, 0.195f,
                                   0.0f, -0.195f, -0.383f, -0.556f, -0.707f, -0.831f, -0.924f, -0.981f };
    int yi = ((int)(yaw * 2.546f)) & 15;
    int pi = ((int)(pitch * 2.546f)) & 15;
    if (yi < 0) yi += 16;
    if (pi < 0) pi += 16;
    sy = SIN[yi]; cy = COS[yi];
    sp = SIN[pi]; cp = COS[pi];

    float x1 = v.x * cy - v.z * sy;
    float z1 = v.x * sy + v.z * cy;
    float y1 = v.y * cp - z1 * sp;
    float z2 = v.y * sp + z1 * cp;
    Vec3 r = { x1, y1, z2 };
    return r;
}

static void raster_triangle(Point a, Point b, Point c, u32 color, int x0, int y0, int w, int h)
{
    float minx = a.x < b.x ? (a.x < c.x ? a.x : c.x) : (b.x < c.x ? b.x : c.x);
    float maxx = a.x > b.x ? (a.x > c.x ? a.x : c.x) : (b.x > c.x ? b.x : c.x);
    float miny = a.y < b.y ? (a.y < c.y ? a.y : c.y) : (b.y < c.y ? b.y : c.y);
    float maxy = a.y > b.y ? (a.y > c.y ? a.y : c.y) : (b.y > c.y ? b.y : c.y);

    int ix0 = (int)minx < 0 ? 0 : (int)minx;
    int iy0 = (int)miny < 0 ? 0 : (int)miny;
    int ix1 = (int)maxx >= w ? w - 1 : (int)maxx;
    int iy1 = (int)maxy >= h ? h - 1 : (int)maxy;
    if (ix0 > ix1 || iy0 > iy1)
        return;

    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area == 0.0f)
        return;
    float inv = 1.0f / area;
    float ia = 1.0f / a.z, ib = 1.0f / b.z, ic = 1.0f / c.z;

    for (int y = iy0; y <= iy1; ++y) {
        for (int x = ix0; x <= ix1; ++x) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) * inv;
            float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) * inv;
            float w2 = 1.0f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0)
                continue;
            float iz = w0 * ia + w1 * ib + w2 * ic;
            float z = 1.0f / iz;
            int idx = y * w + x;
            if (z >= g_depth[idx])
                continue;
            g_depth[idx] = z;
            g_color[idx] = color;
        }
    }
}

void Gfx3dRender(int x, int y, int w, int h, float yaw, float pitch)
{
    if (!g_color || !g_depth || w <= 0 || h <= 0 || (u32)(w * h) > g_capacity)
        return;
    u32 count = (u32)(w * h);
    for (u32 i = 0; i < count; ++i) {
        g_color[i] = GpuColor(7, 14, 26);
        g_depth[i] = 1000000.0f;
    }

    float scale = (w < h ? (float)w : (float)h) * 0.42f;
    float ox = (float)w * 0.5f;
    float oy = (float)h * 0.5f;

    // Reference grid on the floor helps convey depth.
    for (int i = -4; i <= 4; ++i) {
        float fi = (float)i;
        Vec3 p1 = rotate_vertex({ fi, -1.6f, -4.0f }, yaw, pitch);
        Vec3 p2 = rotate_vertex({ fi, -1.6f,  4.0f }, yaw, pitch);
        Vec3 q1 = rotate_vertex({ -4.0f, -1.6f, fi }, yaw, pitch);
        Vec3 q2 = rotate_vertex({  4.0f, -1.6f, fi }, yaw, pitch);
        u32 grid = GpuColor(20, 52, 78);
        if (p1.z > 0.2f && p2.z > 0.2f)
            GpuDrawLine(x + (int)(ox + p1.x * scale / p1.z), y + (int)(oy - p1.y * scale / p1.z),
                        x + (int)(ox + p2.x * scale / p2.z), y + (int)(oy - p2.y * scale / p2.z), grid);
        if (q1.z > 0.2f && q2.z > 0.2f)
            GpuDrawLine(x + (int)(ox + q1.x * scale / q1.z), y + (int)(oy - q1.y * scale / q1.z),
                        x + (int)(ox + q2.x * scale / q2.z), y + (int)(oy - q2.y * scale / q2.z), grid);
    }

    static const float V[CUBE_VERTS][3] = {
        {-1,-1,-1}, { 1,-1,-1}, { 1, 1,-1}, {-1, 1,-1},
        {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1}
    };
    Point projected[CUBE_VERTS];
    for (int i = 0; i < CUBE_VERTS; ++i) {
        Vec3 v = rotate_vertex({ V[i][0], V[i][1], V[i][2] }, yaw, pitch);
        v.z += 5.0f;
        projected[i].x = ox + v.x * scale / v.z;
        projected[i].y = oy - v.y * scale / v.z;
        projected[i].z = v.z;
    }

    for (int f = 0; f < CUBE_FACES; ++f) {
        Point a = projected[faceIndex[f][0]];
        Point b = projected[faceIndex[f][1]];
        Point c = projected[faceIndex[f][2]];
        float s = faceShade[f];
        u32 color = GpuColor((u8)(40 + 190 * s), (u8)(70 + 160 * s), (u8)(110 + 130 * s));
        raster_triangle(a, b, c, color, x, y, w, h);
    }

    for (u32 j = 0; j < (u32)h; ++j) {
        for (u32 i = 0; i < (u32)w; ++i)
            GpuPixel(x + (int)i, y + (int)j, g_color[j * (u32)w + i]);
    }
    Gfx3dAdvance();
}
