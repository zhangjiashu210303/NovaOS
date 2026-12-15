//! 原版 SVG 图标 —— 用 resvg 逐像素栅格化，按 Arke 语义色着色。
//!
//! SVG 源文件直接来自 Arke 仓库 crates/ui/assets/icons/（单色 stroke mask）。
//! 渲染管线与 GPUI 一致：把 SVG 当 mask，用 theme 的语义色填充，alpha 来自 SVG。
//! 这样图标与原版逐像素一致（同一份 SVG + 同一套颜色）。

use egui::{Color32, Context, Image, TextureId, Vec2};
use epaint::{ColorImage, textures::TextureOptions};
use std::collections::HashMap;
use std::sync::RwLock;

/// 图标注册表：名字 -> 原版 SVG 内容
macro_rules! define_icons {
    ($($name:literal),* $(,)?) => {
        pub const ICON_SVGS: &[(&str, &str)] = &[
            $(($name, include_str!(concat!("../assets/icons/", $name, ".svg")))),*
        ];
    };
}

define_icons![
    "arrow-left", "arrow-right", "arrow-up", "chevron-right", "refresh",
    "search", "plus", "close", "drive", "net-drive", "folder", "folder-plus",
    "kf-home", "kf-desktop", "kf-documents", "kf-download", "kf-pictures",
    "kf-music", "kf-videos", "shelf", "explorer", "copy", "cut", "paste",
    "trash", "more", "view-list", "view-grid", "view-columns", "cloud",
];

/// 缓存：同一 (图标, 颜色, 尺寸) 只栅格化注册一次
static CACHE: RwLock<Option<HashMap<(String, u32, u32), (TextureId, Vec2)>>> = RwLock::new(None);

/// 把 SVG 渲染成着色的 RGBA 像素。size 为目标边长（正方形）。
fn rasterize(svg: &str, tint: Color32, size: u32) -> Option<Vec<u8>> {
    let opts = resvg::usvg::Options::default();
    let tree = resvg::usvg::Tree::from_str(svg, &opts).ok()?;
    let mut pixmap = resvg::tiny_skia::Pixmap::new(size, size)?;
    // SVG viewBox 通常是 0 0 16 16，缩放到目标尺寸
    let scale = size as f32 / 16.0;
    let transform = resvg::tiny_skia::Transform::from_scale(scale, scale);
    resvg::render(&tree, transform, &mut pixmap.as_mut());

    let src = pixmap.data(); // RGBA8 premultiplied, black stroke + alpha
    let mut out = Vec::with_capacity((size * size * 4) as usize);
    for px in src.chunks_exact(4) {
        let a = px[3] as u32;
        // mask 着色：tint * alpha（与原版 GPUI 的 svg mask 上色一致）
        out.push((tint.r() as u32 * a / 255) as u8);
        out.push((tint.g() as u32 * a / 255) as u8);
        out.push((tint.b() as u32 * a / 255) as u8);
        out.push(a as u8);
    }
    Some(out)
}

/// 取得某图标的纹理（按颜色/尺寸缓存）。name 为 SVG 名（不含 .svg）。
pub fn icon(ctx: &Context, name: &str, tint: Color32, size: u32) -> Option<Image<'static>> {
    let ckey = ((tint.r() as u32)<<24)|((tint.g() as u32)<<16)|((tint.b() as u32)<<8)|(tint.a() as u32);
    let key = (name.to_string(), ckey, size);
    // 查缓存
    if let Some(cache) = CACHE.read().ok() {
        if let Some((id, sz)) = cache.as_ref().and_then(|c| c.get(&key)) {
            return Some(Image::from_texture(egui::load::SizedTexture::new(*id, *sz)));
        }
    }
    let svg = ICON_SVGS.iter().find(|(n, _)| *n == name).map(|(_, s)| *s)?;
    let rgba = rasterize(svg, tint, size)?;
    // 注册纹理
    let image = ColorImage::from_rgba_premultiplied([size as usize, size as usize], &rgba);
    let options = TextureOptions::LINEAR;
    let id = ctx.tex_manager().write().alloc(
        format!("icon:{name}:{:08x}:{size}", ckey),
        image.into(),
        options,
    );
    let sz = Vec2::splat(size as f32);
    if let Some(mut cache) = CACHE.write().ok() {
        cache.get_or_insert_with(HashMap::new).insert(key, (id, sz));
    }
    Some(Image::from_texture(egui::load::SizedTexture::new(id, sz)))
}

/// 在 Ui 中画一个图标（theme 色）
pub fn paint(ui: &mut egui::Ui, name: &str, tint: Color32, size: u32) {
    if let Some(img) = icon(ui.ctx(), name, tint, size) {
        ui.add(img);
    }
}

/// 图标按钮：图标作为按钮内容，点击返回 bool
pub fn button(ui: &mut egui::Ui, name: &str, p: crate::theme::Palette, size: u32) -> bool {
    let tint = crate::theme::text(p);
    let img = match icon(ui.ctx(), name, tint, size) {
        Some(i) => i,
        None => return false,
    };
    let btn = egui::Button::image(img).min_size(Vec2::splat(26.0));
    ui.add(btn).clicked()
}
