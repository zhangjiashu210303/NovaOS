//! Host 驱动：在 Linux 上把同一份 UI 代码跑一帧，输出 PNG 做视觉验证。
//! 与 NovaOS 后端共用同一份 theme + UI 代码，只是把最后的上屏换成写 PNG。

use crate::raster::{PixelBuffer, TextureStore};
use egui::{Context, RawInput, Rect, ViewportId};
use std::sync::{Mutex, OnceLock};

/// 纹理存储必须跨帧持久：SVG 图标首次 alloc 时才产生上传 delta，后续帧
/// CACHE 命中不再 alloc。若每帧新建 TextureStore，NovaOS 多帧重渲染时
/// 新 store 里没有图标纹理，图标退化成白色方块。
static TEX_STORE: OnceLock<Mutex<TextureStore>> = OnceLock::new();

pub struct Frame {
    pub buf: PixelBuffer,
    pub pixels_per_point: f32,
}

/// 跑一帧：run_ui -> tessellate -> CPU 光栅化 -> 像素。
pub fn render_frame(
    ctx: &Context,
    w: usize,
    h: usize,
    bg: egui::Color32,
    mut ui_fn: impl FnMut(&mut egui::Ui),
) -> Frame {
    let ppp = ctx.pixels_per_point();
    let raw = RawInput {
        viewport_id: ViewportId::ROOT,
        screen_rect: Some(Rect::from_min_size(
            egui::pos2(0.0, 0.0),
            egui::vec2(w as f32 / ppp, h as f32 / ppp),
        )),
        time: Some(1.0),
        ..Default::default()
    };
    let mut out = ctx.run_ui(raw, |ui| ui_fn(ui));

    // 用 take 拿走纹理增量，避免 drop 时 epaint 报 "unapplied deltas"
    let mut delta = std::mem::take(&mut out.textures_delta);
    let store = TEX_STORE.get_or_init(|| Mutex::new(TextureStore::new()));
    let mut tex = store.lock().unwrap();
    for (id, deltas) in &delta.set {
        for d in deltas {
            tex.apply_delta(*id, d);
        }
    }
    delta.clear(); // 标记全部已处理

    let prims = ctx.tessellate(out.shapes, out.pixels_per_point);
    let mut buf = PixelBuffer::new(w, h, bg);
    buf.paint(&prims, &tex, bg);

    for id in &delta.free {
        tex.free(*id);
    }

    Frame { buf, pixels_per_point: out.pixels_per_point }
}

/// 写 RGBA -> PNG（host 验证用）
pub fn write_png(frame: &Frame, path: &str) -> Result<(), String> {
    let w = frame.buf.w as u32;
    let h = frame.buf.h as u32;
    let img = image::RgbaImage::from_raw(w, h, frame.buf.data.clone())
        .ok_or("bad buffer size")?;
    img.save(path).map_err(|e| e.to_string())
}
