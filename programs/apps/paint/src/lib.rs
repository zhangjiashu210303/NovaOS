//! NovaPaint - a Rust raster image editor for NovaOS.
//!
//! Provides a canvas, palette, pen/eraser/line/rectangle/fill tools, undo and
//! save/open to the writable RAM drive.  Interactive via SDK callbacks.

#![no_std]
#![no_builtins]
#![allow(non_snake_case)]

#[path = "../../../rustwei/src/runtime.rs"]
mod runtime;
#[path = "../../../rustwei/src/sdk.rs"]
mod sdk;

use runtime::print;

const K_LEFT: i32 = 0x100 | 1;
const K_RIGHT: i32 = 0x100 | 2;
const K_DELETE: i32 = 0x100 | 7;
const K_CTRL_S: i32 = 0x200 | b's' as i32;
const K_CTRL_O: i32 = 0x200 | b'o' as i32;
const K_CTRL_Z: i32 = 0x200 | b'z' as i32;
const K_CTRL_N: i32 = 0x200 | b'n' as i32;

const CW: usize = 64;
const CH: usize = 40;
const TITLE: &str = "NovaPaint";

// Palette stored as RGB triplets; converted at use time (no static init).
const PALETTE: &[(u8, u8, u8)] = &[
    (0, 0, 0), (255, 255, 255), (200, 30, 40), (255, 150, 30),
    (250, 220, 60), (40, 190, 90), (30, 130, 220), (120, 70, 200),
    (230, 100, 170), (120, 80, 50), (90, 90, 100), (180, 200, 220),
    (60, 200, 210), (140, 220, 120), (255, 190, 150), (70, 70, 80),
];

#[derive(Clone, Copy, PartialEq)]
enum Tool { Pen, Eraser, Line, Rect, FilledRect, Circle, Fill }

struct Paint {
    id: i32,
    canvas: [u32; CW * CH],
    undo: [u32; CW * CH],
    has_undo: bool,
    tool: Tool,
    color_idx: usize,
    drawing: bool,
    start_x: i32,
    start_y: i32,
    last_x: i32,
    last_y: i32,
    filename: [u8; 64],
    fnlen: usize,
    status: [u8; 96],
    status_len: usize,
    picker: bool,
    pick_sel: usize,
}

static mut P: Option<Paint> = None;

fn p() -> &'static mut Paint {
    unsafe { (*core::ptr::addr_of_mut!(P)).as_mut().unwrap() }
}

fn c(r: u8, g: u8, b: u8) -> u32 { sdk::color(r, g, b) }

fn active_color() -> u32 {
    let (r, g, b) = PALETTE[p().color_idx];
    c(r, g, b)
}

fn set_status(s: &str) {
    let x = p();
    let n = s.len().min(x.status.len());
    x.status[..n].copy_from_slice(&s.as_bytes()[..n]);
    x.status_len = n;
}

fn filename_str() -> &'static str {
    let x = p();
    unsafe { core::str::from_utf8_unchecked(&x.filename[..x.fnlen]) }
}

fn set_filename(name: &str) {
    let x = p();
    let n = name.len().min(x.filename.len());
    x.filename[..n].copy_from_slice(&name.as_bytes()[..n]);
    x.fnlen = n;
}

fn push_undo() {
    let x = p();
    x.undo.copy_from_slice(&x.canvas);
    x.has_undo = true;
}

fn in_canvas(px: i32, py: i32) -> bool {
    px >= 0 && px < CW as i32 && py >= 0 && py < CH as i32
}

fn plot(px: i32, py: i32, color: u32) {
    let x = p();
    if in_canvas(px, py) {
        x.canvas[(py as usize) * CW + (px as usize)] = color;
    }
}

fn line(x0: i32, y0: i32, x1: i32, y1: i32, color: u32) {
    let mut x = x0; let mut y = y0;
    let dx = (x1 - x0).abs();
    let dy = -(y1 - y0).abs();
    let sx = if x0 < x1 { 1 } else { -1 };
    let sy = if y0 < y1 { 1 } else { -1 };
    let mut err = dx + dy;
    loop {
        plot(x, y, color);
        if x == x1 && y == y1 { break; }
        let e2 = 2 * err;
        if e2 >= dy { err += dy; x += sx; }
        if e2 <= dx { err += dx; y += sy; }
    }
}

fn circle(cx: i32, cy: i32, r: i32, color: u32) {
    let mut x = r; let mut y = 0i32;
    let mut err = 1 - r;
    while x >= y {
        plot(cx + x, cy + y, color); plot(cx + y, cy + x, color);
        plot(cx - y, cy + x, color); plot(cx - x, cy + y, color);
        plot(cx - x, cy - y, color); plot(cx - y, cy - x, color);
        plot(cx + y, cy - x, color); plot(cx + x, cy - y, color);
        y += 1;
        if err < 0 { err += 2 * y + 1; }
        else { x -= 1; err += 2 * (y - x) + 1; }
    }
}

fn flood_fill(sx: i32, sy: i32, color: u32) {
    let x = p();
    if !in_canvas(sx, sy) { return; }
    let target = x.canvas[(sy as usize) * CW + sx as usize];
    if target == color { return; }
    // Iterative scanline-ish fill using a fixed stack of coordinates.
    let mut stack = [(0i32, 0i32); 4096];
    let mut top = 0usize;
    stack[top] = (sx, sy); top += 1;
    while top > 0 {
        top -= 1;
        let (cx, cy) = stack[top];
        if !in_canvas(cx, cy) { continue; }
        let idx = (cy as usize) * CW + cx as usize;
        if x.canvas[idx] != target { continue; }
        x.canvas[idx] = color;
        if top + 4 < stack.len() {
            stack[top] = (cx + 1, cy); top += 1;
            stack[top] = (cx - 1, cy); top += 1;
            stack[top] = (cx, cy + 1); top += 1;
            stack[top] = (cx, cy - 1); top += 1;
        }
    }
}

fn clear_canvas() {
    let x = p();
    let white = c(255, 255, 255);
    for i in 0..CW * CH { x.canvas[i] = white; }
}

// --- Persistence: 16-byte header + raw RGBA pixel data --------------------
fn save_image() {
    let x = p();
    if x.fnlen == 0 { set_filename("画图.PIC"); }
    let name = filename_str();
    let mut buf = [0u8; 16 + CW * CH * 4];
    buf[0] = b'N'; buf[1] = b'V'; buf[2] = b'P'; buf[3] = b'1';
    buf[4] = CW as u8; buf[5] = (CW >> 8) as u8;
    buf[6] = CH as u8; buf[7] = (CH >> 8) as u8;
    for i in 0..CW * CH {
        let pix = x.canvas[i];
        let o = 16 + i * 4;
        buf[o] = (pix & 0xFF) as u8;
        buf[o + 1] = ((pix >> 8) & 0xFF) as u8;
        buf[o + 2] = ((pix >> 16) & 0xFF) as u8;
        buf[o + 3] = 0xFF;
    }
    if sdk::fs_write(name, &buf, false) { set_status("已保存图像"); }
    else { set_status("保存失败"); }
}

fn load_image(name: &str) {
    let mut buf = [0u8; 16 + CW * CH * 4];
    let n = sdk::fs_read(name, &mut buf) as usize;
    if n < 16 || buf[0] != b'N' || buf[1] != b'V' || buf[2] != b'P' {
        set_status("不是有效的图像文件"); return;
    }
    let w = buf[4] as usize | ((buf[5] as usize) << 8);
    let h = buf[6] as usize | ((buf[7] as usize) << 8);
    if w != CW || h != CH { set_status("图像尺寸不匹配"); return; }
    push_undo();
    let x = p();
    for i in 0..CW * CH {
        let o = 16 + i * 4;
        // Pixel values in the SDK are already in framebuffer channel order;
        // store/read the raw word directly to preserve colors exactly.
        x.canvas[i] = buf[o] as u32 | ((buf[o + 1] as u32) << 8) |
                      ((buf[o + 2] as u32) << 16);
    }
    set_filename(name);
    set_status("已打开图像");
}

// --- Drawing --------------------------------------------------------------
extern "C" fn draw(id: i32) {
    let x = p();
    let w = unsafe { sdk::Window::from_id(id) };
    let W = w.width() as i32;
    let H = w.height() as i32;
    let bg = c(30, 30, 34);
    let panel = c(38, 38, 42);
    let accent = c(45, 127, 224);
    let text = c(220, 226, 234);
    let dim = c(150, 158, 170);
    let white = c(245, 248, 252);

    w.fill(0, 0, W, H, bg);

    // Header + toolbar.
    w.fill(0, 0, W, 30, panel);
    w.text("NovaPaint", 12, 7, white);
    w.fill(0, 70, W, 1, c(60, 60, 66));

    // Tool buttons.
    let tools = ["画笔", "橡皮", "直线", "矩形", "填充矩形", "圆", "填充", "撤销", "清空", "保存", "打开"];
    let mut bx = 12;
    for (i, t) in tools.iter().enumerate() {
        let active = (i == 0 && x.tool == Tool::Pen) || (i == 1 && x.tool == Tool::Eraser) ||
                     (i == 2 && x.tool == Tool::Line) || (i == 3 && x.tool == Tool::Rect) ||
                     (i == 4 && x.tool == Tool::FilledRect) || (i == 5 && x.tool == Tool::Circle) ||
                     (i == 6 && x.tool == Tool::Fill);
        w.roundrect(bx, 36, 52, 28, 5, if active { accent } else { panel });
        w.text(t, bx + 3, 44, if active { white } else { text });
        bx += 58;
    }

    // Palette swatches.
    let py = 74;
    for (i, &(r, g, b)) in PALETTE.iter().enumerate() {
        let sx = 12 + (i as i32) * 22;
        w.fill(sx, py, 18, 18, c(r, g, b));
        if i == x.color_idx {
            w.rect_thick(sx - 2, py - 2, 22, 22, white, 2);
        }
    }
    w.fill(0, 98, W, 1, c(60, 60, 66));

    // Canvas: scale each pixel cell to fit.
    let ox = 16;
    let oy = 106;
    let avail_w = (W - 32) / CW as i32;
    let avail_h = (H - 130) / CH as i32;
    let cell = if avail_w < avail_h { avail_w } else { avail_h };
    let cell = cell.max(1);
    // Draw canvas via blit into a temp scaled buffer would be expensive; use
    // direct GPU primitives on the window surface through fill per cell.
    for cy in 0..CH {
        for cx in 0..CW {
            let col = x.canvas[cy * CW + cx];
            let px = ox + cx as i32 * cell;
            let pyy = oy + cy as i32 * cell;
            // Clamp to surface.
            if px + cell <= W && pyy + cell <= H {
                w.fill(px, pyy, cell, cell, col);
            }
        }
    }
    // Canvas border.
    w.rect_thick(ox - 1, oy - 1, CW as i32 * cell + 2, CH as i32 * cell + 2, c(90, 90, 98), 1);

    // Status bar.
    w.fill(0, H - 22, W, 22, panel);
    let status = unsafe { core::str::from_utf8_unchecked(&x.status[..x.status_len]) };
    w.text(status, 12, H - 18, dim);
    w.text(filename_str(), W - 160, H - 18, dim);

    if x.picker {
        let px = 140; let py = 130; let pw = 320; let ph = 220;
        w.fill(px, py, pw, ph, c(32, 32, 36));
        w.roundrect(px, py, pw, 30, 6, accent);
        w.text("打开图像", px + 12, py + 7, white);
        let n = sdk::fs_count();
        let mut i = 0usize;
        while i < n as usize && i < 10 {
            let yy = py + 40 + (i as i32) * 20;
            if let Some(nb) = sdk::fs_name(i as u32) {
                let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                if i == x.pick_sel { w.fill(px + 6, yy - 2, pw - 12, 18, accent); }
                w.text(name, px + 12, yy, white);
            }
            i += 1;
        }
        if n == 0 { w.text("(RAM 盘为空)", px + 12, py + 44, dim); }
        w.text("↑↓ 选择  Enter 打开  Esc 取消", px + 12, py + ph - 24, dim);
    }

    w.present();
}

fn screen_to_canvas(x: i32, y: i32) -> Option<(i32, i32)> {
    let W = unsafe { sdk::Window::from_id(p().id).width() as i32 };
    let H = unsafe { sdk::Window::from_id(p().id).height() as i32 };
    let ox = 16; let oy = 106;
    let avail_w = (W - 32) / CW as i32;
    let avail_h = (H - 130) / CH as i32;
    let cell = if avail_w < avail_h { avail_w } else { avail_h };
    let cell = cell.max(1);
    let cx = (x - ox) / cell;
    let cy = (y - oy) / cell;
    if in_canvas(cx, cy) { Some((cx, cy)) } else { None }
}

extern "C" fn key(id: i32, k: i32) {
    let _ = id;
    let x = p();
    if x.picker {
        match k {
            K_DELETE | 4 => { if sdk::fs_count() > 0 { x.pick_sel = (x.pick_sel + 1) % sdk::fs_count() as usize; } }
            3 => { let n = sdk::fs_count() as usize; if n > 0 { x.pick_sel = (x.pick_sel + n - 1) % n; } }
            27 => x.picker = false,
            10 | 13 => {
                if let Some(nb) = sdk::fs_name(x.pick_sel as u32) {
                    let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                    let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                    x.picker = false; load_image(name);
                }
            }
            _ => {}
        }
        return;
    }
    match k {
        K_CTRL_S => save_image(),
        K_CTRL_O => { x.picker = true; x.pick_sel = 0; },
        K_CTRL_Z => {
            if x.has_undo {
                let tmp = x.canvas;
                x.canvas = x.undo;
                x.undo = tmp;
                set_status("已撤销");
            }
        }
        K_CTRL_N => { push_undo(); clear_canvas(); set_filename("画图.PIC"); set_status("新建画布"); },
        49 => { x.tool = Tool::Pen; set_status("画笔"); },
        50 => { x.tool = Tool::Eraser; set_status("橡皮"); },
        _ => {}
    }
}

extern "C" fn mouse(id: i32, x: i32, y: i32, buttons: i32) {
    let _ = id;
    let left = (buttons & 1) != 0;
    let right = (buttons & 2) != 0;
    let p = super_p();

    if p.picker {
        if left && y >= 170 && y < 370 {
            let idx = ((y - 170) / 20) as usize;
            if idx < sdk::fs_count() as usize {
                p.pick_sel = idx;
                if let Some(nb) = sdk::fs_name(idx as u32) {
                    let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                    let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                    p.picker = false; load_image(name);
                }
            }
        }
        return;
    }

    // Toolbar row y in [36,64].
    if y >= 36 && y < 64 {
        if left {
            let slot = ((x - 12) / 58) as i32;
            match slot {
                0 => { p.tool = Tool::Pen; set_status("画笔"); },
                1 => { p.tool = Tool::Eraser; set_status("橡皮"); },
                2 => { p.tool = Tool::Line; set_status("直线"); },
                3 => { p.tool = Tool::Rect; set_status("矩形"); },
                4 => { p.tool = Tool::FilledRect; set_status("填充矩形"); },
                5 => { p.tool = Tool::Circle; set_status("圆"); },
                6 => { p.tool = Tool::Fill; set_status("填充"); },
                7 => {
                    if p.has_undo {
                        let tmp = p.canvas; p.canvas = p.undo; p.undo = tmp;
                        set_status("已撤销");
                    }
                },
                8 => { push_undo(); clear_canvas(); set_status("新建画布"); },
                9 => save_image(),
                10 => { p.picker = true; p.pick_sel = 0; },
                _ => {}
            }
        }
        return;
    }
    // Palette row y in [74,92].
    if y >= 74 && y < 92 {
        if left {
            let idx = ((x - 12) / 22) as usize;
            if idx < PALETTE.len() {
                p.color_idx = idx;
                let (r, g, b) = PALETTE[idx];
                let mut s = [0u8; 40];
                let h = "颜色 "; s[..h.len()].copy_from_slice(h.as_bytes());
                let mut o = h.len();
                let mut nb = [0u8; 20];
                let rr = runtime::itoa(r as usize, &mut nb);
                s[o..o+rr.len()].copy_from_slice(rr); o += rr.len();
                s[o] = b','; o += 1;
                let gg = runtime::itoa(g as usize, &mut nb);
                s[o..o+gg.len()].copy_from_slice(gg); o += gg.len();
                s[o] = b','; o += 1;
                let bb = runtime::itoa(b as usize, &mut nb);
                s[o..o+bb.len()].copy_from_slice(bb); o += bb.len();
                set_status(unsafe { core::str::from_utf8_unchecked(&s[..o]) });
            }
        }
        return;
    }

    let pos = match screen_to_canvas(x, y) { Some(v) => v, None => return };
    let (cx, cy) = pos;

    if left && !p.drawing {
        push_undo();
        p.drawing = true;
        p.start_x = cx; p.start_y = cy; p.last_x = cx; p.last_y = cy;
        match p.tool {
            Tool::Pen => plot(cx, cy, active_color()),
            Tool::Eraser => plot(cx, cy, c(255, 255, 255)),
            Tool::Fill => flood_fill(cx, cy, active_color()),
            _ => {}
        }
    } else if left && p.drawing {
        match p.tool {
            Tool::Pen => line(p.last_x, p.last_y, cx, cy, active_color()),
            Tool::Eraser => line(p.last_x, p.last_y, cx, cy, c(255, 255, 255)),
            _ => {}
        }
        p.last_x = cx; p.last_y = cy;
    } else if !left && !right && p.drawing {
        // Released: finalise shape tools using start position.
        match p.tool {
            Tool::Line => line(p.start_x, p.start_y, p.last_x, p.last_y, active_color()),
            Tool::Rect => {
                let (x0, x1) = if p.start_x < p.last_x { (p.start_x, p.last_x) } else { (p.last_x, p.start_x) };
                let (y0, y1) = if p.start_y < p.last_y { (p.start_y, p.last_y) } else { (p.last_y, p.start_y) };
                line(x0, y0, x1, y0, active_color()); line(x1, y0, x1, y1, active_color());
                line(x1, y1, x0, y1, active_color()); line(x0, y1, x0, y0, active_color());
            },
            Tool::FilledRect => {
                let (x0, x1) = if p.start_x < p.last_x { (p.start_x, p.last_x) } else { (p.last_x, p.start_x) };
                let (y0, y1) = if p.start_y < p.last_y { (p.start_y, p.last_y) } else { (p.last_y, p.start_y) };
                for yy in y0..=y1 { for xx in x0..=x1 { plot(xx, yy, active_color()); } }
            },
            Tool::Circle => {
                let r = ((p.last_x - p.start_x).abs()).max((p.last_y - p.start_y).abs());
                circle(p.start_x, p.start_y, r, active_color());
            },
            _ => {}
        }
        p.drawing = false;
    }
}

fn super_p() -> &'static mut Paint { p() }

extern "C" {
    fn nova_exit(code: i32) -> !;
}

#[no_mangle]
pub extern "C" fn nova_start() -> ! {
    print("NovaPaint: starting\n");
    if sdk::find_window(TITLE) >= 0 {
        print("NovaPaint: focusing existing window\n");
        unsafe { nova_exit(0) }
    }
    let win = match sdk::Window::new(TITLE, 120, 60, 560, 440) {
        Some(w) => w,
        None => { print("NovaPaint: no window slot\n"); unsafe { nova_exit(1) } }
    };
    let id = win.id();

    unsafe {
        *core::ptr::addr_of_mut!(P) = Some(Paint {
            id,
            canvas: [0; CW * CH],
            undo: [0; CW * CH],
            has_undo: false,
            tool: Tool::Pen,
            color_idx: 6,
            drawing: false,
            start_x: 0, start_y: 0, last_x: 0, last_y: 0,
            filename: [0; 64], fnlen: 0,
            status: [0; 96], status_len: 0,
            picker: false, pick_sel: 0,
        });
    }
    clear_canvas();
    set_filename("画图.PIC");
    set_status("就绪 - 拖动画图, Ctrl+S 保存");

    let arg = sdk::launch_arg();
    let arglen = arg.iter().position(|&v| v == 0).unwrap_or(64);
    let argname = unsafe { core::str::from_utf8_unchecked(&arg[..arglen]) };
    if arglen > 0 { load_image(argname); }

    sdk::set_callbacks(id, draw, key, mouse);
    draw(id);
    print("NovaPaint: canvas ready with interactive callbacks\n");
    unsafe { nova_exit(0) }
}
