//! Argus 设计 token 的 egui 版本 —— 逐值对应 resources/theme.json (dark)
//!
//! 与 Arke 不同：Argus 强调色是蓝色 #4cc2ff，图表有分类色。
//! 布局尺寸来自 theme.json 的 layout 段：toolbarHeight=48, vitalsHeight=128 等。

use egui::{Color32, CornerRadius, Stroke, Style, FontId, TextStyle, Visuals};

/// Argus dark 调色板（resources/theme.json dark，逐值）
pub struct ArgusPalette {
    pub accent: u32,
    pub on_accent: u32,
    pub ink: u32,
    pub ink_2: u32,
    pub ink_3: u32,
    pub window_bg: u32,
    pub monitor_floor: u32,
    pub cpu: u32,
    pub cpu_e: u32,
    pub cpu_lp: u32,
    pub mem: u32,
    pub io: u32,
    pub net: u32,
    pub gpu: u32,
    pub npu: u32,
    pub danger: u32,
    pub group_apps: u32,
    pub group_background: u32,
    pub group_windows: u32,
    // 半透明层（白色 + alpha）
    pub layer_a: f32,
    pub layer_strong_a: f32,
    pub hover_a: f32,
    pub stroke_a: f32,
    pub stroke_strong_a: f32,
    pub control_a: f32,
}

pub const DARK: ArgusPalette = ArgusPalette {
    accent: 0x4cc2ff,
    on_accent: 0x00213b,
    ink: 0xf1f2f6,
    ink_2: 0xa9adbb,
    ink_3: 0x6f7384,
    window_bg: 0x202020,
    monitor_floor: 0x1d1e21,
    cpu: 0x46cff4,
    cpu_e: 0x8eb2ff,
    cpu_lp: 0x93dd8f,
    mem: 0x9b8cff,
    io: 0xf4b446,
    net: 0x4fd18b,
    gpu: 0xff7aa8,
    npu: 0x8eb2ff,
    danger: 0xff6a5c,
    group_apps: 0x4cc2ff,
    group_background: 0xf28cb8,
    group_windows: 0x9aabbf,
    layer_a: 0.035,
    layer_strong_a: 0.06,
    hover_a: 0.045,
    stroke_a: 0.07,
    stroke_strong_a: 0.12,
    control_a: 0.06,
};

#[inline]
pub fn rgb(v: u32) -> Color32 {
    Color32::from_rgb(((v >> 16) & 0xff) as u8, ((v >> 8) & 0xff) as u8, (v & 0xff) as u8)
}

/// 白色 + alpha（对应 rgb(255 255 255 / a)）
#[inline]
pub fn white_a(a: f32) -> Color32 {
    Color32::from_rgba_premultiplied(
        (255.0 * a) as u8, (255.0 * a) as u8, (255.0 * a) as u8, (255.0 * a) as u8,
    )
}

/// 布局 token（theme.json layout）
pub mod layout {
    pub const TOOLBAR_H: f32 = 48.0;
    pub const VITALS_H: f32 = 128.0;
    pub const FIGURE_SIZE: f32 = 34.0;
    pub const METRIC_SIZE: f32 = 20.0;
    pub const PAGE_TITLE: f32 = 26.0;
    pub const DEVICE_RAIL_W: f32 = 248.0;
    pub const DETAILS_W: f32 = 348.0;
    pub const CHART_STROKE: f32 = 1.5;
    pub const UNIT: f32 = 16.0;
    pub const FONT_SIZE: f32 = 13.0;
}

pub fn install(ctx: &egui::Context, p: &ArgusPalette) {
    let mut style = Style::default();
    style.text_styles.insert(TextStyle::Body, FontId::proportional(layout::FONT_SIZE));
    style.text_styles.insert(TextStyle::Small, FontId::proportional(11.0));
    style.text_styles.insert(TextStyle::Button, FontId::proportional(layout::FONT_SIZE));
    style.text_styles.insert(TextStyle::Heading, FontId::proportional(layout::PAGE_TITLE));

    let mut v = Visuals::dark();
    v.window_fill = rgb(p.window_bg);
    v.panel_fill = rgb(p.window_bg);
    v.override_text_color = Some(rgb(p.ink));
    v.weak_text_color = Some(rgb(p.ink_3));
    v.hyperlink_color = rgb(p.accent);
    v.faint_bg_color = white_a(p.layer_a);
    v.extreme_bg_color = rgb(p.monitor_floor);
    v.selection.bg_fill = Color32::from_rgba_premultiplied(
        (0x4c * 100 / 255) as u8, (0xc2 * 100 / 255) as u8, (0xff * 100 / 255) as u8, 100,
    );
    v.selection.stroke = Stroke::new(1.0, rgb(p.accent));

    let r = CornerRadius::same(4);
    let wi = &mut v.widgets.noninteractive;
    wi.bg_fill = white_a(p.layer_a); wi.bg_stroke = Stroke::new(1.0, white_a(p.stroke_a));
    wi.fg_stroke = Stroke::new(1.0, rgb(p.ink_2)); wi.corner_radius = r;
    let wi = &mut v.widgets.inactive;
    wi.weak_bg_fill = white_a(p.control_a); wi.bg_fill = white_a(p.control_a);
    wi.bg_stroke = Stroke::new(1.0, white_a(p.stroke_strong_a));
    wi.fg_stroke = Stroke::new(1.0, rgb(p.ink)); wi.corner_radius = r;
    let wi = &mut v.widgets.hovered;
    wi.weak_bg_fill = white_a(p.hover_a); wi.bg_fill = white_a(p.hover_a);
    wi.bg_stroke = Stroke::new(1.0, white_a(p.stroke_strong_a));
    wi.fg_stroke = Stroke::new(1.0, rgb(p.ink)); wi.corner_radius = r;
    let wi = &mut v.widgets.active;
    wi.weak_bg_fill = white_a(p.layer_strong_a); wi.bg_fill = white_a(p.layer_strong_a);
    wi.bg_stroke = Stroke::new(1.0, rgb(p.accent));
    wi.fg_stroke = Stroke::new(1.0, rgb(p.ink)); wi.corner_radius = r;

    style.visuals = v;
    ctx.set_style_of(egui::Theme::Dark, style);
}
