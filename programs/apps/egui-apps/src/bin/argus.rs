//! Argus 进程页 —— Linux host 入口：出 PNG 做视觉验证。
//! 真实数据来自 /proc；NovaOS 入口见 src/bin/argus_novaos.rs。

fn main() {
    let (frame, w, h) = egui_apps::argus_app::render();
    // 相对 crate 根目录输出（cargo run 时 cwd 即 crate 根），便于 clone 后直接运行。
    let out = concat!(env!("CARGO_MANIFEST_DIR"), "/argus_stage1.png");
    egui_apps::host::write_png(&frame, out).expect("write png");
    println!("已输出 {} ({}x{})", out, w, h);
}
