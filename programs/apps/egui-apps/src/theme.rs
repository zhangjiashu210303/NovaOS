//! Arke 设计 token 的 egui 版本 —— 逐值对应原版 crates/ui/src/theme.rs
//!
//! 原版分两层：Raw 调色板（LIGHT/DARK）+ 语义色（ink 按透明度叠加）。
//! 这里保留同样的数值和叠加关系，让 egui 版配色与原版一致。
//!
//! 对应关系：
//!   theme.rs:712 LIGHT  -> LIGHT
//!   theme.rs:745 DARK   -> DARK
//!   theme.rs:1578 text  -> text()   (= ink)
//!   theme.rs:1586 text_muted -> ink @ a_muted
//!   theme.rs:1590 text_subtle -> ink @ a_subtle
//!   theme.rs:1616 line -> ink @ a_line
//!   theme.rs:1626 wash -> ink @ a_wash
//!   theme.rs:1639 signal -> 强调色

use egui::{Color32, CornerRadius, Stroke, Visuals, Style, FontId, TextStyle};

/// Raw 调色板，逐值搬自 Arke theme.rs LIGHT(712) / DARK(745)
#[derive(Clone, Copy)]
pub struct Palette {
    pub ground: u32,
    pub surface: u32,
    pub overlay: u32,
    pub ink: u32,
    pub signal: u32,
    pub danger: u32,
    pub on_signal: u32,
    pub a_muted: f32,
    pub a_subtle: f32,
    pub a_disabled: f32,
    pub a_line: f32,
    pub a_line_strong: f32,
    pub a_wash: f32,
    pub a_wash_strong: f32,
    pub a_signal_wash: f32,
}

pub const LIGHT: Palette = Palette {
    ground: 0xf3f3f3,
    surface: 0xfbfbfb,
    overlay: 0xffffff,
    ink: 0x1b1b1b,
    signal: 0xc2410c,
    danger: 0xc4314b,
    on_signal: 0xffffff,
    a_muted: 0.78,
    a_subtle: 0.63,
    a_disabled: 0.36,
    a_line: 0.10,
    a_line_strong: 0.22,
    a_wash: 0.045,
    a_wash_strong: 0.08,
    a_signal_wash: 0.12,
};

pub const DARK: Palette = Palette {
    ground: 0x101012,
    surface: 0x18191b,
    overlay: 0x222326,
    ink: 0xcdd0d5,
    signal: 0xfb923c,
    danger: 0xf07a8c,
    on_signal: 0x1a0f0a,
    a_muted: 0.77,
    a_subtle: 0.58,
    a_disabled: 0.34,
    a_line: 0.08,
    a_line_strong: 0.16,
    a_wash: 0.045,
    a_wash_strong: 0.08,
    a_signal_wash: 0.10,
};

#[inline]
pub fn rgb(v: u32) -> Color32 {
    Color32::from_rgb(((v >> 16) & 0xff) as u8, ((v >> 8) & 0xff) as u8, (v & 0xff) as u8)
}

/// ink 按 alpha 叠加（对应原版 alpha(p().ink, a)）
#[inline]
pub fn ink_a(p: Palette, a: f32) -> Color32 {
    let base = rgb(p.ink);
    Color32::from_rgba_premultiplied(
        (base.r() as f32 * a) as u8,
        (base.g() as f32 * a) as u8,
        (base.b() as f32 * a) as u8,
        (255.0 * a) as u8,
    )
}

// --- 语义色，函数名与原版 theme.rs 一一对应 ---

pub fn ground(p: Palette) -> Color32 { rgb(p.ground) }
pub fn surface(p: Palette) -> Color32 { rgb(p.surface) }
pub fn overlay(p: Palette) -> Color32 { rgb(p.overlay) }
pub fn text(p: Palette) -> Color32 { rgb(p.ink) }                       // theme.rs:1578
pub fn text_muted(p: Palette) -> Color32 { ink_a(p, p.a_muted) }         // :1586
pub fn text_subtle(p: Palette) -> Color32 { ink_a(p, p.a_subtle) }       // :1590
pub fn text_disabled(p: Palette) -> Color32 { ink_a(p, p.a_disabled) }   // :1606
pub fn line(p: Palette) -> Color32 { ink_a(p, p.a_line) }                // :1616
pub fn line_strong(p: Palette) -> Color32 { ink_a(p, p.a_line_strong) }  // :1621
pub fn wash(p: Palette) -> Color32 { ink_a(p, p.a_wash) }                // :1626
pub fn wash_strong(p: Palette) -> Color32 { ink_a(p, p.a_wash_strong) }  // :1632
pub fn signal(p: Palette) -> Color32 { rgb(p.signal) }                   // :1639
pub fn signal_wash(p: Palette) -> Color32 { ink_a_signal(p, p.a_signal_wash) }
pub fn on_signal(p: Palette) -> Color32 { rgb(p.on_signal) }

#[inline]
fn ink_a_signal(p: Palette, a: f32) -> Color32 {
    let base = rgb(p.signal);
    Color32::from_rgba_premultiplied(
        (base.r() as f32 * a) as u8,
        (base.g() as f32 * a) as u8,
        (base.b() as f32 * a) as u8,
        (255.0 * a) as u8,
    )
}

/// 字体刻度（theme.rs:193-204, scaled 基于 100% 缩放）
pub mod font {
    pub const FS_11: f32 = 11.0;
    pub const FS_12: f32 = 12.0;
    pub const FS_13: f32 = 13.0;
    pub const FS_14: f32 = 14.0;
    pub const FS_15: f32 = 15.0;
    pub const FS_20: f32 = 20.0;
    pub const FS_24: f32 = 24.0;
}

/// 间距与高度刻度（theme.rs:210-257）
pub mod metric {
    pub const S_2: f32 = 2.0;
    pub const S_4: f32 = 4.0;
    pub const S_6: f32 = 6.0;
    pub const S_8: f32 = 8.0;
    pub const S_12: f32 = 12.0;
    pub const S_16: f32 = 16.0;
    pub const S_20: f32 = 20.0;
    pub const S_24: f32 = 24.0;
    pub const H_ROW: f32 = 32.0;
    pub const H_CTL: f32 = 32.0;
    pub const H_BAR: f32 = 48.0;
    pub const H_CTX: f32 = 44.0;
    pub const H_HEADER: f32 = 30.0;
    pub const R_4: f32 = 4.0;
    pub const R_8: f32 = 8.0;
    pub const R_12: f32 = 12.0;
}

/// 生成完整的 egui Style，把 Arke 配色接到 egui 控件上。
pub fn arke_style(p: Palette) -> Style {
    let mut style = Style::default();
    // 字号：原版正文 14px（theme.rs FS_14）
    style.text_styles.insert(
        TextStyle::Body,
        FontId::proportional(font::FS_14),
    );
    style.text_styles.insert(TextStyle::Small, FontId::proportional(font::FS_12));
    style.text_styles.insert(TextStyle::Button, FontId::proportional(font::FS_13));
    style.text_styles.insert(TextStyle::Heading, FontId::proportional(font::FS_20));
    style.text_styles.insert(TextStyle::Monospace, FontId::monospace(font::FS_13));
    style.visuals = arke_visuals(p);
    style
}

/// 把 Arke 语义色映射成 egui visuals，使标准控件呈现原版观感。
pub fn arke_visuals(p: Palette) -> Visuals {
    // ink 比 ground 亮 => 深色主题（DARK: ink 0xcdd0d5 > ground 0x101012）
    let is_dark = p.ink > p.ground;
    let mut v = if is_dark { Visuals::dark() } else { Visuals::light() };

    let bg = ground(p);
    let panel = surface(p);
    let fg = text(p);
    let r8 = CornerRadius::same(metric::R_8 as u8);

    v.window_fill = panel;                  // 面板背景 = surface
    v.panel_fill = bg;                      // 窗口底色 = ground
    v.faint_bg_color = wash(p);             // 行 hover
    v.extreme_bg_color = bg;
    v.code_bg_color = wash_strong(p);

    // 文字颜色：override + 各控件 fg_stroke（0.37 里 text_color 是方法）
    v.override_text_color = Some(fg);
    v.weak_text_color = Some(text_disabled(p));
    v.hyperlink_color = signal(p);

    v.selection.bg_fill = signal_wash(p);   // 选中行
    v.selection.stroke = Stroke::new(1.0, signal(p));

    // 标准控件配色，逐项对应 Arke 语义色
    let wi = &mut v.widgets.noninteractive;
    wi.bg_fill = panel; wi.bg_stroke = Stroke::new(1.0, line(p));
    wi.fg_stroke = Stroke::new(1.0, text_muted(p)); wi.corner_radius = r8;
    let wi = &mut v.widgets.inactive;
    wi.weak_bg_fill = panel; wi.bg_fill = panel;
    wi.bg_stroke = Stroke::new(1.0, line_strong(p));
    wi.fg_stroke = Stroke::new(1.0, fg); wi.corner_radius = r8;
    let wi = &mut v.widgets.hovered;
    wi.weak_bg_fill = wash(p); wi.bg_fill = wash(p);
    wi.bg_stroke = Stroke::new(1.0, line_strong(p));
    wi.fg_stroke = Stroke::new(1.0, fg); wi.corner_radius = r8;
    let wi = &mut v.widgets.active;
    wi.weak_bg_fill = wash_strong(p); wi.bg_fill = wash_strong(p);
    wi.bg_stroke = Stroke::new(1.0, signal(p));
    wi.fg_stroke = Stroke::new(1.0, fg); wi.corner_radius = r8;

    v.collapsing_header_frame = true;
    v.window_corner_radius = CornerRadius::same(metric::R_12 as u8);
    v.dark_mode = is_dark;
    v
}

/// 把 Palette 里的强调色替换（对应原版 set_accent，默认 Arke 橙）
pub fn with_accent(p: Palette, accent: u32) -> Palette {
    Palette { signal: accent, ..p }
}

/// 把 Arke 配色装到 egui Context（0.37：style 按 Theme 存，dark/light 都装）
pub fn install(ctx: &egui::Context, p: Palette) {
    let is_dark = p.ink > p.ground;
    let theme = if is_dark { egui::Theme::Dark } else { egui::Theme::Light };
    ctx.set_style_of(theme, arke_style(p));
    ctx.set_visuals_of(theme, arke_visuals(p));
}
