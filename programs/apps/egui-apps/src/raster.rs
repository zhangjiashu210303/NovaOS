//! 精简 CPU 光栅化器：把 egui/epaint 输出的三角形网格画进 RGBA 缓冲。
//!
//! 纯 Rust、无平台依赖 —— 既能编到 Linux（host 出 PNG 验证），
//! 也能编到 x86_64-pc-windows-msvc（NovaOS PE32+）。
//! 混合方程与 egui 的 OpenGL/wgpu 后端一致：
//!   dst = src + dst * (1 - src.a)   （预乘 sRGB）

use epaint::{ClippedPrimitive, Color32, Mesh, Primitive, TextureId, Vertex};
use std::collections::HashMap;

pub struct PixelBuffer {
    pub w: usize,
    pub h: usize,
    pub data: Vec<u8>, // RGBA8, top-down
}

impl PixelBuffer {
    pub fn new(w: usize, h: usize, bg: Color32) -> Self {
        let mut data = Vec::with_capacity(w * h * 4);
        for _ in 0..w * h {
            data.extend_from_slice(&[bg.r(), bg.g(), bg.b(), 255]);
        }
        Self { w, h, data }
    }

    #[inline]
    fn blend(&mut self, x: i32, y: i32, src: [u8; 4]) {
        if x < 0 || y < 0 || x >= self.w as i32 || y >= self.h as i32 {
            return;
        }
        let i = ((y as usize) * self.w + x as usize) * 4;
        let sa = src[3] as f32 / 255.0;
        if sa <= 0.0 { return; }
        if sa >= 1.0 {
            self.data[i] = src[0];
            self.data[i + 1] = src[1];
            self.data[i + 2] = src[2];
            self.data[i + 3] = 255;
            return;
        }
        // src 为预乘色；按 egui shader 的方式混合
        let d0 = self.data[i] as f32;
        let d1 = self.data[i + 1] as f32;
        let d2 = self.data[i + 2] as f32;
        let inv = 1.0 - sa;
        self.data[i] = (src[0] as f32 + d0 * inv).min(255.0) as u8;
        self.data[i + 1] = (src[1] as f32 + d1 * inv).min(255.0) as u8;
        self.data[i + 2] = (src[2] as f32 + d2 * inv).min(255.0) as u8;
        self.data[i + 3] = ((sa + (self.data[i + 3] as f32 / 255.0) * inv) * 255.0).min(255.0) as u8;
    }

    /// 画一个三角形（屏幕坐标，2×2 子采样 + 重心坐标；字形细笔画靠覆盖率保留）。
    fn triangle(&mut self, a: &Vertex, b: &Vertex, c: &Vertex, tex: Option<&[[u8; 4]]>, tex_w: usize, tex_h: usize) {
        let area = edge(a.pos.x, a.pos.y, b.pos.x, b.pos.y, c.pos.x, c.pos.y);
        if area.abs() < 1e-6 { return; }
        let min_x = a.pos.x.min(b.pos.x).min(c.pos.x).floor() as i32;
        let max_x = a.pos.x.max(b.pos.x).max(c.pos.x).ceil() as i32;
        let min_y = a.pos.y.min(b.pos.y).min(c.pos.y).floor() as i32;
        let max_y = a.pos.y.max(b.pos.y).max(c.pos.y).ceil() as i32;
        let inv = 1.0 / area;
        let sub = [(0.25_f32, 0.25_f32), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)];
        for y in min_y..=max_y {
            for x in min_x..=max_x {
                let mut acc = [0.0_f32; 4];
                for &(sx, sy) in &sub {
                    let px = x as f32 + sx;
                    let py = y as f32 + sy;
                    let w0 = edge(b.pos.x, b.pos.y, c.pos.x, c.pos.y, px, py) * inv;
                    let w1 = edge(c.pos.x, c.pos.y, a.pos.x, a.pos.y, px, py) * inv;
                    let w2 = edge(a.pos.x, a.pos.y, b.pos.x, b.pos.y, px, py) * inv;
                    if w0 < 0.0 || w1 < 0.0 || w2 < 0.0 { continue; }
                    let u = w0 * a.uv.x + w1 * b.uv.x + w2 * c.uv.x;
                    let v = w0 * a.uv.y + w1 * b.uv.y + w2 * c.uv.y;
                    let mut col = [
                        w0 * a.color.r() as f32 + w1 * b.color.r() as f32 + w2 * c.color.r() as f32,
                        w0 * a.color.g() as f32 + w1 * b.color.g() as f32 + w2 * c.color.g() as f32,
                        w0 * a.color.b() as f32 + w1 * b.color.b() as f32 + w2 * c.color.b() as f32,
                        w0 * a.color.a() as f32 + w1 * b.color.a() as f32 + w2 * c.color.a() as f32,
                    ];
                    if let Some(t) = tex {
                        // UV 以 texel 中心为准：u*W-0.5，双线性采样 alpha。
                        let fx = u.clamp(0.0, 1.0) * tex_w as f32 - 0.5;
                        let fy = v.clamp(0.0, 1.0) * tex_h as f32 - 0.5;
                        let ix = fx.floor() as i32;
                        let iy = fy.floor() as i32;
                        let tx = fx - ix as f32;
                        let ty = fy - iy as f32;
                        let a_at = |xx: i32, yy: i32| -> f32 {
                            let cx = xx.clamp(0, tex_w as i32 - 1) as usize;
                            let cy = yy.clamp(0, tex_h as i32 - 1) as usize;
                            t[cy * tex_w + cx][3] as f32 / 255.0
                        };
                        let tex_a = (a_at(ix, iy) * (1.0 - tx) + a_at(ix + 1, iy) * tx) * (1.0 - ty)
                            + (a_at(ix, iy + 1) * (1.0 - tx) + a_at(ix + 1, iy + 1) * tx) * ty;
                        // 字体图集为白色 + coverage(alpha)，顶点 color 是文字色。
                        let v_rgb = [col[0], col[1], col[2]];
                        let v_a = col[3] / 255.0;
                        col[0] = v_rgb[0] * tex_a;
                        col[1] = v_rgb[1] * tex_a;
                        col[2] = v_rgb[2] * tex_a;
                        col[3] = tex_a * v_a * 255.0;
                    }
                    acc[0] += col[0]; acc[1] += col[1]; acc[2] += col[2]; acc[3] += col[3];
                }
                let col = [
                    (acc[0] / 4.0) as u8, (acc[1] / 4.0) as u8,
                    (acc[2] / 4.0) as u8, (acc[3] / 4.0) as u8,
                ];
                if col[3] == 0 { continue; }
                self.blend(x, y, col);
            }
        }
    }

    fn mesh(&mut self, mesh: &Mesh, tex: Option<&[[u8; 4]]>, tex_w: usize, tex_h: usize) {
        let verts = &mesh.vertices;
        for tri in mesh.indices.chunks_exact(3) {
            self.triangle(&verts[tri[0] as usize], &verts[tri[1] as usize], &verts[tri[2] as usize], tex, tex_w, tex_h);
        }
    }

    /// 用一帧的 ClippedPrimitive 列表重建整幅画面。
    pub fn paint(&mut self, prims: &[ClippedPrimitive], textures: &TextureStore, bg: Color32) {
        let data = self.data.as_mut_slice();
        for p in data.chunks_exact_mut(4) {
            p[0] = bg.r(); p[1] = bg.g(); p[2] = bg.b(); p[3] = 255;
        }
        for clipped in prims {
            let mesh = match &clipped.primitive {
                Primitive::Mesh(m) => m,
                Primitive::Callback(_) => continue,
            };
            let tex = textures.get(mesh.texture_id);
            self.mesh(mesh, tex.map(|t| t.pixels.as_slice()), tex.map(|t| t.w).unwrap_or(1), tex.map(|t| t.h).unwrap_or(1));
        }
    }
}

#[inline]
fn edge(ax: f32, ay: f32, bx: f32, by: f32, px: f32, py: f32) -> f32 {
    (bx - ax) * (py - ay) - (by - ay) * (px - ax)
}

pub struct Texture {
    pub w: usize,
    pub h: usize,
    pub pixels: Vec<[u8; 4]>,
}

pub struct TextureStore(HashMap<TextureId, Texture>);

impl TextureStore {
    pub fn new() -> Self { Self(HashMap::new()) }
    /// 处理 ImageDelta：pos=None 整张替换；pos=Some 局部更新到已有纹理。
    pub fn apply_delta(&mut self, id: TextureId, d: &epaint::ImageDelta) {
        let epaint::ImageData::Color(c) = &d.image;
        let patch_w = c.size[0];
        let patch_h = c.size[1];
        let patch: Vec<[u8; 4]> = c.pixels.iter().map(|p| [p.r(), p.g(), p.b(), p.a()]).collect();

        match d.pos {
            None => {
                self.0.insert(id, Texture { w: patch_w, h: patch_h, pixels: patch });
            }
            Some([ox, oy]) => {
                let need_w = ox + patch_w;
                let need_h = oy + patch_h;
                if !self.0.contains_key(&id) {
                    self.0.insert(id, Texture {
                        w: need_w,
                        h: need_h,
                        pixels: vec![[0, 0, 0, 0]; need_w * need_h],
                    });
                }
                let tex = self.0.get_mut(&id).unwrap();
                // 字体图集是逐步增大的：局部更新超出当前尺寸时扩展画布并保留旧字形。
                if need_w > tex.w || need_h > tex.h {
                    let old_w = tex.w;
                    let old_h = tex.h;
                    let old = std::mem::replace(
                        &mut tex.pixels,
                        vec![[0, 0, 0, 0]; need_w * need_h],
                    );
                    for y in 0..old_h {
                        for x in 0..old_w {
                            tex.pixels[y * need_w + x] = old[y * old_w + x];
                        }
                    }
                    tex.w = need_w;
                    tex.h = need_h;
                }
                for y in 0..patch_h {
                    for x in 0..patch_w {
                        let dx = ox + x;
                        let dy = oy + y;
                        if dx < tex.w && dy < tex.h {
                            tex.pixels[dy * tex.w + dx] = patch[y * patch_w + x];
                        }
                    }
                }
            }
        }
    }
    pub fn free(&mut self, id: TextureId) { self.0.remove(&id); }
    pub fn get(&self, id: TextureId) -> Option<&Texture> { self.0.get(&id) }
}
