//! ARGUSUI —— Argus 任务管理器的 NovaOS 原生 PE32+ 入口。
//!
//! 入口是 mainCRTStartup：NovaOS 的 PE loader 直接跳进来，没有 MSVC CRT。
//! 数据来自内核导出的真实 API（nova_proc_count/info/sys_info），见 data.rs。
//! #![no_main] + /ENTRY:mainCRTStartup（.cargo/config.toml）。

#![no_main]
#![allow(non_snake_case, static_mut_refs)]

use egui_apps::novaos;

static mut FRAME: Vec<u32> = Vec::new();
static mut FW: usize = 0;
static mut FH: usize = 0;
static mut WIN_ID: i32 = -1;
static mut ORDER_BGR: bool = false;
static mut LAST_TICKS: u32 = 0;

// 把 RGBA8 转成 surface 期望的 u32 像素序。
fn rgba_to_u32(data: &[u8], order_bgr: bool) -> Vec<u32> {
    let mut out = Vec::with_capacity(data.len() / 4);
    for px in data.chunks_exact(4) {
        let (r, g, b, a) = (px[0] as u32, px[1] as u32, px[2] as u32, px[3] as u32);
        let v = if order_bgr {
            (a << 24) | (b << 16) | (g << 8) | r
        } else {
            (a << 24) | (r << 16) | (g << 8) | b
        };
        out.push(v);
    }
    out
}

unsafe fn rebuild() {
    let (frame, w, h) = egui_apps::argus_app::render();
    let px = rgba_to_u32(&frame.buf.data, ORDER_BGR);
    FRAME = px;
    FW = w;
    FH = h;
    LAST_TICKS = novaos::nova_ticks();
}

unsafe extern "C" fn draw(_id: i32) {
    let now = novaos::nova_ticks();
    // 每 ~2 秒刷新一次真实数据，避免 draw 里反复 /proc 采样卡顿。
    if now.wrapping_sub(LAST_TICKS) > 200 || FRAME.is_empty() {
        rebuild();
    }
    if WIN_ID >= 0 && !FRAME.is_empty() {
        novaos::nova_window_blit(
            WIN_ID,
            FRAME.as_ptr(),
            0, 0,
            FW as i32, FH as i32,
        );
        novaos::nova_window_present(WIN_ID);
    }
}

#[no_mangle]
pub extern "C" fn mainCRTStartup() -> ! {
    unsafe {
        // 探测颜色序：nova_color(255,0,0) 返回 0x00FF0000 表示 RGB，否则 BGR。
        ORDER_BGR = novaos::nova_color(255, 0, 0) != 0x00FF_0000;

        let scr_w = novaos::nova_width() as i32;
        let scr_h = novaos::nova_height() as i32;
        let win_w = 1200i32 + 20; // WM inset 预留
        let win_h = 760i32 + 48;  // 标题栏 + inset
        let x = ((scr_w - win_w) / 2).max(16);
        let y = ((scr_h - win_h) / 2).max(32);

        let title = novaos::cstr("Argus - Processes (NovaOS)");
        WIN_ID = novaos::nova_window_create(title.as_ptr(), x, y, win_w, win_h);
        if WIN_ID < 0 {
            novaos::log("ARGUSUI: window create failed\n");
            novaos::nova_exit(1);
        }

        rebuild();
        novaos::nova_app_callbacks(WIN_ID, Some(draw), None, None);
        novaos::log("ARGUSUI: running (real NovaOS API data)\n");
        // app_callbacks 交出控制权给合成器；正常不会返回。
        novaos::nova_exit(0);
    }
}
