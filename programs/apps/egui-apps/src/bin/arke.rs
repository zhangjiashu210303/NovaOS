//! Arke 文件管理器 UI —— 第二块：原版 SVG 图标 + 逐像素对齐
//! SVG 来自 Arke crates/ui/assets/icons/，配色逐值对应 theme.rs

use egui::{Color32, CentralPanel, Frame, Panel, RichText, ScrollArea, Ui};
use egui_apps::host::{render_frame, write_png};
use egui_apps::{icons, theme};
use egui_apps::theme::{Palette, DARK};

fn main() {
    let p: Palette = DARK;
    let ctx = egui::Context::default();
    theme::install(&ctx, p);

    let w = 1200usize;
    let h = 760usize;
    let bg = theme::ground(p);

    let frame = render_frame(&ctx, w, h, bg, |ui: &mut Ui| {
        // ---- 顶部工具栏 ----
        Panel::top("toolbar").show(ui, |ui| {
            ui.horizontal(|ui| {
                // 品牌标记：原版 arke.svg 的简化（用 accent 色的方形旋标）
                icons::paint(ui, "explorer", theme::signal(p), 16);
                ui.label(RichText::new("Arke").strong().size(theme::font::FS_14));
                ui.add_space(theme::metric::S_16);
                // 导航箭头：原版 arrow-left/right/up SVG
                icons::button(ui, "arrow-left", p, 16);
                icons::button(ui, "arrow-right", p, 16);
                icons::button(ui, "arrow-up", p, 16);
                ui.add_space(theme::metric::S_8);
                ui.label(RichText::new("Quick Access  ›  Documents").size(theme::font::FS_13));
                ui.add_space((ui.available_width() - 250.0).max(0.0));
                // 搜索框：原版 search SVG 作为提示图标
                ui.horizontal(|ui| {
                    icons::paint(ui, "search", theme::text_subtle(p), 14);
                    ui.text_edit_singleline(&mut String::new());
                });
            });
        });

        // ---- 左侧导航栏（图标全部用原版 SVG）----
        Panel::left("nav").exact_size(220.0).show(ui, |ui| {
            ui.add_space(theme::metric::S_8);
            nav_item(ui, "kf-home", "Home", true, p);
            nav_item(ui, "kf-pictures", "Gallery", false, p);
            nav_item(ui, "shelf", "Quick Access", false, p);
            ui.add_space(theme::metric::S_12);
            ui.colored_label(theme::text_subtle(p), "FAVORITES");
            nav_item(ui, "kf-desktop", "Desktop", false, p);
            nav_item(ui, "kf-documents", "Documents", false, p);
            nav_item(ui, "kf-download", "Downloads", false, p);
            ui.add_space(theme::metric::S_12);
            ui.colored_label(theme::text_subtle(p), "THIS PC");
            nav_item(ui, "drive", "Local Disk (C:)", false, p);
            nav_item(ui, "drive", "Nova 盘 (N:)", false, p);
            ui.add_space(theme::metric::S_12);
            ui.colored_label(theme::text_subtle(p), "NETWORK");
            nav_item(ui, "net-drive", "Network", false, p);
        });

        // ---- 中央文件列表 ----
        CentralPanel::default()
            .frame(Frame::new().fill(theme::surface(p)))
            .show(ui, |ui| {
                ui.horizontal(|ui| { ui.heading("Documents"); });
                ui.separator();
                ui.horizontal(|ui| {
                    ui.colored_label(theme::text_subtle(p), RichText::new("Name").strong());
                    ui.add_space(340.0);
                    ui.colored_label(theme::text_subtle(p), "Date modified");
                    ui.add_space(120.0);
                    ui.colored_label(theme::text_subtle(p), "Type");
                    ui.add_space(90.0);
                    ui.colored_label(theme::text_subtle(p), "Size");
                });
                ui.separator();
                ScrollArea::vertical().show(ui, |ui| {
                    // (SVG图标, 名称, 日期, 类型, 大小)
                    let rows = [
                        ("folder", "Projects", "2026/12/14", "File folder", ""),
                        ("folder", "Notes", "2026/12/12", "File folder", ""),
                        ("kf-documents", "readme.txt", "2026/12/10", "Text Document", "2 KB"),
                        ("kf-documents", "report.docx", "2026/12/08", "Word Document", "48 KB"),
                        ("kf-pictures", "photo.png", "2026/12/05", "PNG Image", "1.2 MB"),
                        ("kf-music", "demo.wav", "2026/12/01", "WAV Audio", "3.4 MB"),
                    ];
                    for (i, (icon, name, date, typ, size)) in rows.iter().enumerate() {
                        let selected = i == 1;
                        let (bg, fg) = if selected {
                            (theme::signal_wash(p), theme::text(p))
                        } else {
                            (Color32::TRANSPARENT, theme::text(p))
                        };
                        let icon_col = if selected { theme::signal(p) } else { theme::text_muted(p) };
                        Frame::new().fill(bg).show(ui, |ui| {
                            ui.horizontal(|ui| {
                                ui.set_min_height(theme::metric::H_ROW);
                                ui.add_space(theme::metric::S_8);
                                icons::paint(ui, icon, icon_col, 16);
                                ui.colored_label(fg, *name);
                                ui.add_space((340.0 - name.len() as f32 * 7.5).max(4.0));
                                ui.colored_label(theme::text_muted(p), *date);
                                ui.add_space(110.0);
                                ui.colored_label(theme::text_muted(p), *typ);
                                ui.add_space(70.0);
                                ui.colored_label(theme::text_muted(p), *size);
                            });
                        });
                    }
                });
            });
    });

    let out = concat!(env!("CARGO_MANIFEST_DIR"), "/arke_stage2.png");
    write_png(&frame, out).expect("write png");
    println!("已输出 {} ({}x{})", out, w, h);
}

fn nav_item(ui: &mut Ui, icon: &str, name: &str, active: bool, p: Palette) {
    let (bg, fg) = if active {
        (theme::signal_wash(p), theme::signal(p))
    } else {
        (Color32::TRANSPARENT, theme::text(p))
    };
    Frame::new()
        .fill(bg)
        .corner_radius(theme::metric::R_8)
        .show(ui, |ui| {
            ui.horizontal(|ui| {
                ui.set_min_height(28.0);
                ui.add_space(theme::metric::S_8);
                icons::paint(ui, icon, fg, 16);
                ui.add_space(theme::metric::S_4);
                ui.colored_label(fg, name);
            });
        });
}
