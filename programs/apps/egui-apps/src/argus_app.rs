//! Argus 任务管理器 UI —— 进程页逐块复刻
//! 配色/尺寸逐值来自 resources/theme.json (dark) 与 frontend/pages/vitals.rs
//! 表格列来自 argus-view-logic/src/columns.rs 的 DEFAULTS

use egui::{
    Align, CentralPanel, Color32, CornerRadius, Frame, Layout, Margin, Panel, RichText,
    ScrollArea, Shape, Stroke, Ui, pos2, vec2,
};
use std::sync::OnceLock;
use crate::argus_theme::{self as at, layout, ArgusPalette, DARK};
use crate::data::{self, Snapshot};
use crate::host::render_frame;
use crate::icons;

/// 全局复用同一个 Context。icons.rs 的 SVG 纹理按 TextureId 缓存在全局 CACHE
/// 里；若每次 render 都新建 Context，缓存的 TextureId 在新 ctx 的纹理管理器
/// 中失效，图标会退化成白色方块（NovaOS 每 2s 重渲染时可见，Linux 单帧则
/// 恰好正常）。复用 ctx 使纹理 id 始终有效。
static CTX: OnceLock<egui::Context> = OnceLock::new();

/// 渲染一帧 Argus 进程页，返回 RGBA 像素缓冲。host 与 NovaOS 入口共用。
pub fn render() -> (crate::host::Frame, usize, usize) {
    let p: &ArgusPalette = &DARK;
    let ctx = CTX.get_or_init(egui::Context::default);
    at::install(&ctx, p);

    // 用真实系统 API 读取（Linux: /proc；NovaOS: 内核 ABI）
    let snap = data::snapshot();

    let w = 1200usize;
    let h = 760usize;
    let bg = at::rgb(p.window_bg);

    let frame = render_frame(&ctx, w, h, bg, |ui: &mut Ui| {
        title_bar(ui, p);
        tab_bar(ui, p);
        vitals_band(ui, p, &snap);
        status_bar(ui, p, &snap);

        CentralPanel::default()
            .frame(Frame::new().fill(at::rgb(p.window_bg)))
            .show(ui, |ui| {
                let avail_h = ui.available_height();
                let dw = layout::DETAILS_W;
                let tw = (ui.available_width() - dw - 8.0).max(240.0);
                ui.horizontal_top(|ui| {
                    ui.allocate_ui_with_layout(
                        vec2(tw, avail_h),
                        Layout::top_down(Align::Min),
                        |ui| process_table(ui, p, &snap),
                    );
                    ui.add_space(8.0);
                    ui.allocate_ui_with_layout(
                        vec2(dw, avail_h),
                        Layout::top_down(Align::Min),
                        |ui| details_panel(ui, p, &snap),
                    );
                });
            });
    });

    (frame, w, h)
}

// ---------------------------------------------------------------- 标题栏
fn title_bar(ui: &mut Ui, p: &ArgusPalette) {
    Panel::top("argus_title")
        .exact_size(layout::TOOLBAR_H)
        .show(ui, |ui| {
            ui.horizontal_centered(|ui| {
                ui.colored_label(at::rgb(p.accent), RichText::new("✦").size(15.0));
                ui.add_space(3.0);
                ui.label(RichText::new("Argus").strong().size(14.0));
                ui.add_space(28.0);
                // 搜索框
                Frame::new()
                    .fill(at::white_a(p.layer_a))
                    .corner_radius(CornerRadius::same(4))
                    .stroke(Stroke::new(1.0, at::white_a(p.stroke_a)))
                    .inner_margin(Margin::symmetric(10, 4))
                    .show(ui, |ui| {
                        ui.set_min_width(360.0);
                        ui.horizontal(|ui| {
                            icons::paint(ui, "search", at::rgb(p.ink_3), 12);
                            ui.add_space(4.0);
                            ui.colored_label(
                                at::rgb(p.ink_3),
                                "Search name, PID, path or service",
                            );
                            ui.add_space((ui.available_width() - 42.0).max(0.0));
                            ui.colored_label(at::rgb(p.ink_3), "Ctrl+F");
                        });
                    });
                // 右上角窗口按钮
                ui.add_space((ui.available_width() - 92.0).max(0.0));
                ui.colored_label(at::rgb(p.ink_2), RichText::new("⌕   −   □   ✕").size(13.0));
            });
        });
}

// ---------------------------------------------------------------- 标签栏
fn tab_bar(ui: &mut Ui, p: &ArgusPalette) {
    Panel::top("argus_tabs").show(ui, |ui| {
        ui.horizontal(|ui| {
            let tabs = [
                "Processes", "Performance", "Services", "Startup", "Connections",
                "History", "Components", "Settings", "About",
            ];
            for (i, t) in tabs.iter().enumerate() {
                let active = i == 0;
                let fg = if active { at::rgb(p.accent) } else { at::rgb(p.ink_2) };
                ui.colored_label(fg, RichText::new(*t).size(12.5).strong());
                ui.add_space(11.0);
            }
            ui.add_space((ui.available_width() - 210.0).max(0.0));
            // 右侧视图切换与工具按钮
            for name in ["view-grid", "view-list", "view-columns", "more"] {
                icons::paint(ui, name, at::rgb(p.ink_2), 14);
                ui.add_space(4.0);
            }
            ui.add_space(6.0);
            ui.colored_label(at::rgb(p.accent), RichText::new("▣").size(13.0));
            ui.add_space(4.0);
            icons::paint(ui, "plus", at::rgb(p.ink_2), 14);
            ui.add_space(4.0);
            ui.colored_label(at::rgb(p.ink_2), RichText::new("···").size(13.0));
        });
        // 选中标签的下划线
        ui.colored_label(at::rgb(p.accent), " ");
    });
}

// ---------------------------------------------------------------- vitals 带
fn vitals_band(ui: &mut Ui, p: &ArgusPalette, snap: &Snapshot) {
    Panel::top("argus_vitals")
        .exact_size(layout::VITALS_H)
        .show(ui, |ui| {
            ui.horizontal(|ui| {
                let gap = 8.0;
                let cw = (ui.available_width() - gap * 4.0) / 5.0;
                for i in 0..5 {
                    ui.allocate_ui_with_layout(
                        vec2(cw, layout::VITALS_H),
                        Layout::top_down(Align::Min),
                        |ui| vital_card(ui, p, &snap.vitals[i]),
                    );
                    if i < 4 {
                        ui.add_space(gap);
                    }
                }
            });
        });
}

const CPU_CURVE: &[f32] = &[
    0.34, 0.30, 0.28, 0.31, 0.36, 0.42, 0.38, 0.34, 0.40, 0.46, 0.43, 0.39, 0.44, 0.50,
    0.47, 0.52, 0.58, 0.54, 0.49, 0.56, 0.62, 0.58, 0.64, 0.70, 0.66, 0.60, 0.68, 0.74,
    0.70, 0.64, 0.58, 0.50, 0.42, 0.34, 0.28, 0.22, 0.18, 0.14, 0.12, 0.10,
];
const MEM_CURVE: &[f32] = &[
    0.30, 0.302, 0.305, 0.308, 0.312, 0.315, 0.319, 0.322, 0.326, 0.330, 0.333, 0.337,
    0.340, 0.344, 0.348, 0.351, 0.355, 0.358, 0.362, 0.366, 0.369, 0.373, 0.376, 0.380,
    0.383, 0.387, 0.390, 0.390, 0.391, 0.391, 0.392, 0.392, 0.393, 0.393, 0.394, 0.394,
    0.395, 0.395, 0.396, 0.396,
];
const DISK_CURVE: &[f32] = &[
    0.02, 0.02, 0.03, 0.02, 0.02, 0.02, 0.03, 0.02, 0.02, 0.03, 0.02, 0.02, 0.03, 0.02,
    0.03, 0.02, 0.03, 0.04, 0.03, 0.02, 0.03, 0.05, 0.03, 0.02, 0.15, 0.75, 0.30, 0.10,
    0.60, 0.25, 0.08, 0.05, 0.03, 0.02, 0.02, 0.03, 0.02, 0.02, 0.02, 0.02,
];
const NET_CURVE: &[f32] = &[
    0.32, 0.35, 0.30, 0.38, 0.34, 0.36, 0.31, 0.37, 0.33, 0.35, 0.30, 0.36, 0.32, 0.34,
    0.38, 0.33, 0.36, 0.31, 0.35, 0.32, 0.37, 0.34, 0.30, 0.36, 0.33, 0.35, 0.31, 0.38,
    0.34, 0.32, 0.36, 0.33, 0.35, 0.31, 0.37, 0.34, 0.32, 0.35, 0.33, 0.34,
];
const GPU_CURVE: &[f32] = &[
    0.45, 0.60, 0.35, 0.55, 0.70, 0.40, 0.65, 0.50, 0.75, 0.45, 0.60, 0.35, 0.55, 0.80,
    0.42, 0.68, 0.48, 0.72, 0.38, 0.58, 0.78, 0.45, 0.62, 0.40, 0.70, 0.50, 0.82, 0.44,
    0.66, 0.52, 0.74, 0.42, 0.60, 0.48, 0.70, 0.55, 0.62, 0.50, 0.68, 0.56,
];

fn vital_card(ui: &mut Ui, p: &ArgusPalette, v: &data::Vital) {
    use data::CurveKind;
    let (dot, curve): (u32, &[f32]) = match v.curve_kind {
        CurveKind::Cpu => (p.cpu, CPU_CURVE),
        CurveKind::Mem => (p.mem, MEM_CURVE),
        CurveKind::Disk => (p.io, DISK_CURVE),
        CurveKind::Net => (p.net, NET_CURVE),
        CurveKind::Gpu => (p.gpu, GPU_CURVE),
    };
    let label = v.label;
    let figure = v.figure.as_str();
    let unit = v.unit;
    let readings = v.readings.as_str();
    let top = ""; // 上限标签无真实来源，留空
    let c = at::rgb(dot);
    Frame::new()
        .fill(at::rgb(p.monitor_floor))
        .corner_radius(CornerRadius::same(7))
        .inner_margin(Margin::symmetric(9, 6))
        .show(ui, |ui| {
            ui.horizontal(|ui| {
                draw_dot(ui, c, 3.5);
                ui.add_space(4.0);
                ui.colored_label(at::rgb(p.ink_2), RichText::new(label).size(11.0));
                ui.add_space((ui.available_width() - 44.0).max(0.0));
                ui.colored_label(at::rgb(p.ink_3), RichText::new(top).size(10.5));
            });
            ui.horizontal(|ui| {
                ui.colored_label(
                    at::rgb(p.ink),
                    RichText::new(figure).size(layout::FIGURE_SIZE),
                );
                ui.add_space(2.0);
                ui.colored_label(at::rgb(p.ink_2), RichText::new(unit).size(11.0));
            });
            ui.colored_label(at::rgb(p.ink_3), RichText::new(readings).size(10.5));
            ui.add_space(2.0);
            sparkline(ui, c, curve, 22.0);
        });
}

fn draw_dot(ui: &mut Ui, color: Color32, radius: f32) {
    let (rect, _) = ui.allocate_exact_size(
        vec2(radius * 2.0, radius * 2.0 + 4.0),
        egui::Sense::hover(),
    );
    let center = rect.center();
    ui.painter().circle_filled(center, radius, color);
}

fn sparkline(ui: &mut Ui, color: Color32, data: &[f32], h: f32) {
    if data.len() < 2 {
        return;
    }
    let (rect, _) = ui.allocate_exact_size(vec2(ui.available_width(), h), egui::Sense::hover());
    let pts: Vec<_> = data
        .iter()
        .enumerate()
        .map(|(i, &v)| {
            let x = rect.left() + (i as f32 / (data.len() - 1) as f32) * rect.width();
            let y = rect.bottom() - v.clamp(0.0, 1.0) * rect.height();
            pos2(x, y)
        })
        .collect();
    ui.painter()
        .add(Shape::line(pts, Stroke::new(layout::CHART_STROKE, color)));
}

// ---------------------------------------------------------------- 进程表（真实数据）
fn fmt_kb(kb: u64) -> String {
    if kb >= 1024 { format!("{:.1} MB", kb as f64 / 1024.0) } else { format!("{} KB", kb) }
}

fn process_table(ui: &mut Ui, p: &ArgusPalette, snap: &Snapshot) {
    ui.horizontal(|ui| {
        ui.colored_label(
            at::rgb(p.ink),
            RichText::new(&snap.proc_count_label).size(14.0).strong(),
        );
        ui.add_space(6.0);
        ui.colored_label(at::rgb(p.ink_3), RichText::new(snap.source).size(9.5));
    });
    ui.separator();
    // 表头（列宽逐值：原版各列设计宽度）—— 与数据列严格一一对应
    // [箭头, Name, PID, CPU, Memory, Disk read, Disk write, Network, GPU]
    let widths = [22.0, 250.0, 50.0, 50.0, 74.0, 72.0, 72.0, 72.0, 48.0];
    let headers = [
        "", "Name  ↑", "PID", "CPU", "Memory", "Disk read", "Disk write", "Network", "GPU",
    ];
    ui.horizontal(|ui| {
        for (i, (h, w)) in headers.iter().zip(widths.iter()).enumerate() {
            cell(ui, *w, h, at::rgb(p.ink_3), 10.5, i >= 2);
        }
    });
    ui.separator();

    let selected = 0usize;
    ScrollArea::vertical().show(ui, |ui| {
        for (i, row) in snap.procs.iter().enumerate() {
            let is_sel = i == selected;
            let row_bg = if is_sel {
                Color32::from_rgba_premultiplied(0x2f, 0x86, 0xc9, 90)
            } else {
                Color32::TRANSPARENT
            };
            let name_fg = if is_sel { at::rgb(p.ink) } else { at::rgb(p.ink) };
            let pid = row.pid.to_string();
            let cpu = if row.cpu_pct >= 0.05 { format!("{:.1}%", row.cpu_pct) } else { "0%".into() };
            let mem = fmt_kb(row.mem_kb);
            let rd = if row.read_kb > 0 { fmt_kb(row.read_kb) } else { "0".into() };
            let wr = if row.write_kb > 0 { fmt_kb(row.write_kb) } else { "0".into() };
            let net = if row.net_kb > 0.0 { format!("{:.1} MB/s", row.net_kb) } else { "0".into() };
            let gpu = if row.gpu_pct > 0.0 { format!("{:.1}%", row.gpu_pct) } else { "0%".into() };
            Frame::new().fill(row_bg).show(ui, |ui| {
                ui.horizontal(|ui| {
                    ui.set_min_height(22.0);
                    cell(ui, widths[0], "", at::rgb(p.ink_3), 12.0, false);
                    ui.allocate_ui_with_layout(
                        vec2(widths[1], 22.0),
                        Layout::left_to_right(Align::Center),
                        |ui| {
                            icons::paint(ui, "folder", at::rgb(p.group_apps), 12);
                            ui.add_space(3.0);
                            let text = egui::RichText::new(&row.name).size(11.5).color(name_fg);
                            let label = egui::Label::new(text).truncate();
                            // 用名称列内的固定剩余宽度，而不是 ui.available_width()
                            // （后者会取到整行剩余宽度，把后面的数值列挤到右侧，造成串行）。
                            let label_w = (widths[1] - 12.0 - 3.0 - 2.0).max(20.0);
                            ui.add_sized([label_w, 20.0], label);
                        },
                    );
                    cell(ui, widths[2], &pid, at::rgb(p.ink_2), 11.0, true);
                    cell(ui, widths[3], &cpu, at::rgb(p.ink_2), 11.0, true);
                    cell(ui, widths[4], &mem, at::rgb(p.ink_2), 11.0, true);
                    cell(ui, widths[5], &rd, at::rgb(p.ink_3), 10.5, true);
                    cell(ui, widths[6], &wr, at::rgb(p.ink_3), 10.5, true);
                    cell(ui, widths[7], &net, at::rgb(p.ink_2), 10.5, true);
                    cell(ui, widths[8], &gpu, at::rgb(p.ink_2), 11.0, true);
                });
            });
        }
    });
}

fn cell(ui: &mut Ui, w: f32, text: &str, color: Color32, size: f32, right: bool) {
    let layout = if right {
        Layout::right_to_left(Align::Center)
    } else {
        Layout::left_to_right(Align::Center)
    };
    ui.allocate_ui_with_layout(vec2(w, 20.0), layout, |ui| {
        ui.colored_label(color, RichText::new(text).size(size));
    });
}

// ---------------------------------------------------------------- 详情面板（真实数据）
fn details_panel(ui: &mut Ui, p: &ArgusPalette, snap: &Snapshot) {
    let sel = snap.procs.first();
    let name = sel.map(|r| r.name.as_str()).unwrap_or("(无进程)");
    let pid = sel.map(|r| r.pid.to_string()).unwrap_or_default();
    let cpu = sel.map(|r| if r.cpu_pct >= 0.05 { format!("{:.1}%", r.cpu_pct) } else { "0%".into() }).unwrap_or_default();
    let mem = sel.map(|r| fmt_kb(r.mem_kb)).unwrap_or_default();
    let cpu_f = cpu.clone();
    let mem_f = mem.clone();
    Frame::new()
        .fill(at::rgb(p.monitor_floor))
        .corner_radius(CornerRadius::same(8))
        .inner_margin(Margin::symmetric(12, 10))
        .show(ui, |ui| {
            ui.horizontal(|ui| {
                ui.colored_label(at::rgb(p.accent), RichText::new("◉").size(20.0));
                ui.add_space(5.0);
                ui.colored_label(at::rgb(p.ink), RichText::new(name).strong().size(16.0));
                ui.add_space((ui.available_width() - 40.0).max(0.0));
                ui.colored_label(at::rgb(p.ink_3), RichText::new("⊡   ✕").size(12.0));
            });
            ui.add_space(1.0);
            ui.colored_label(at::rgb(p.ink_2), RichText::new(&pid).size(11.0));
            ui.colored_label(at::rgb(p.ink_3), RichText::new(snap.source).size(11.0));
            ui.add_space(10.0);
            ui.horizontal(|ui| {
                mini_card(ui, p, "CPU", &cpu_f, p.cpu, CPU_CURVE);
                mini_card(ui, p, "Memory", &mem_f, p.mem, MEM_CURVE);
            });
            ui.add_space(10.0);

            let threads = sel.map(|r| r.threads.to_string()).unwrap_or_default();
            let handles = sel.map(|r| r.handles.to_string()).unwrap_or_default();
            let alive = sel.map(|r| if r.alive { "Running" } else { "Ended" }).unwrap_or("");
            let info: Vec<(&str, String)> = vec![
                ("Process", pid.clone()),
                ("PID", pid.clone()),
                ("Threads", threads),
                ("Handles", handles),
                ("CPU", cpu),
                ("Memory", mem),
                ("Disk read", sel.map(|r| fmt_kb(r.read_kb)).unwrap_or_default()),
                ("Disk write", sel.map(|r| fmt_kb(r.write_kb)).unwrap_or_default()),
                ("Status", alive.into()),
                ("Source", snap.source.into()),
            ];
            for (k, v) in info.iter() {
                ui.horizontal(|ui| {
                    ui.colored_label(at::rgb(p.ink_3), RichText::new(*k).size(11.0));
                    ui.add_space((104.0 - k.len() as f32 * 6.0).max(4.0));
                    ui.colored_label(at::rgb(p.ink), RichText::new(v.as_str()).size(11.0));
                });
            }
            ui.add_space(12.0);
            ui.horizontal(|ui| {
                ui.add(
                    egui::Button::new(RichText::new("End task").color(at::rgb(0xffffff)).size(11.5))
                        .fill(at::rgb(p.danger)),
                );
                ui.add_space(6.0);
                ui.add(egui::Button::new(RichText::new("End process tree").size(11.5)));
            });
        });
}

fn mini_card(ui: &mut Ui, p: &ArgusPalette, label: &str, value: &str, color: u32, curve: &[f32]) {
    let c = at::rgb(color);
    // 详情面板宽 348，内边距 24 → 内容 324，两卡各 159，中间留 6。
    let card_w = 159.0;
    ui.allocate_ui_with_layout(
        vec2(card_w, 62.0),
        Layout::top_down(Align::Min),
        |ui| {
            Frame::new()
                .fill(at::white_a(p.layer_a))
                .corner_radius(CornerRadius::same(5))
                .inner_margin(Margin::symmetric(8, 6))
                .show(ui, |ui| {
                    ui.set_width(card_w - 16.0);
                    ui.colored_label(at::rgb(p.ink_3), RichText::new(label).size(10.5));
                    ui.colored_label(at::rgb(p.ink), RichText::new(value).size(15.0));
                    sparkline(ui, c, curve, 12.0);
                });
        },
    );
    ui.add_space(6.0);
}

// ---------------------------------------------------------------- 状态栏（真实数据）
fn status_bar(ui: &mut Ui, p: &ArgusPalette, snap: &Snapshot) {
    Panel::bottom("argus_status").show(ui, |ui| {
        ui.horizontal(|ui| {
            ui.colored_label(
                at::rgb(p.ink_3),
                RichText::new(format!(
                    "{}   Threads: {}   Handles: {}   Cached: {}   Paged pool: {}   Up time: {}",
                    snap.source, snap.threads_total, snap.handles_total,
                    snap.cached, snap.paged_pool, snap.uptime,
                )).size(10.0),
            );
            ui.add_space((ui.available_width() - 210.0).max(0.0));
            draw_dot(ui, at::rgb(p.accent), 2.5);
            ui.add_space(2.0);
            ui.colored_label(at::rgb(p.accent), RichText::new("Updates every: 1 s").size(10.0));
            ui.add_space(6.0);
            ui.colored_label(at::rgb(p.ink_3), RichText::new("Standard user").size(10.0));
        });
    });
}
