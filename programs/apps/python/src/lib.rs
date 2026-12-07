//! NovaPython: a small Python source editor with a live RustPython output
//! panel.  Source and output live in fixed buffers; the interpreter itself is
//! PYTHON.EXE (RustPython), launched through the nova_python_run bridge.

#![no_std]
#![no_builtins]
#![allow(non_snake_case)]

#[path = "../../../rustwei/src/runtime.rs"]
mod runtime;
#[path = "../../../rustwei/src/sdk.rs"]
mod sdk;

use runtime::print;

const TITLE: &str = "NovaPython";
const SCRIPT: &str = "PYEDIT.PY";
const K_BACK: i32 = 8;
const K_ENTER: i32 = 13;
const K_UP: i32 = 0x100 | 3;
const K_DOWN: i32 = 0x100 | 4;
const K_CTRL_S: i32 = 0x200 | b's' as i32;
const K_CTRL_O: i32 = 0x200 | b'o' as i32;
const K_CTRL_R: i32 = 0x200 | b'r' as i32;

struct App {
    id: i32,
    src: [u8; 4096],
    len: usize,
    cur: usize,
    out: [u8; 4096],
    out_len: usize,
    status: [u8; 80],
    status_len: usize,
    scroll: usize,
    out_scroll: usize,
}

static mut APP: Option<App> = None;

extern "C" {
    fn nova_exit(code: i32) -> !;
}

fn app() -> &'static mut App {
    unsafe { (*core::ptr::addr_of_mut!(APP)).as_mut().unwrap() }
}

fn set_status(s: &str) {
    let a = app();
    let n = s.len().min(a.status.len());
    a.status[..n].copy_from_slice(&s.as_bytes()[..n]);
    a.status_len = n;
}

fn source(a: &App) -> &str {
    unsafe { core::str::from_utf8_unchecked(&a.src[..a.len]) }
}
fn output(a: &App) -> &str {
    unsafe { core::str::from_utf8_unchecked(&a.out[..a.out_len]) }
}
fn status(a: &App) -> &str {
    unsafe { core::str::from_utf8_unchecked(&a.status[..a.status_len]) }
}
fn c(r: u8, g: u8, b: u8) -> u32 { sdk::color(r, g, b) }

fn insert(ch: u8) {
    let a = app();
    if a.len + 1 >= a.src.len() { set_status("源码缓冲区已满"); return; }
    for i in (a.cur..a.len).rev() { a.src[i + 1] = a.src[i]; }
    a.src[a.cur] = ch;
    a.cur += 1;
    a.len += 1;
}

fn backspace() {
    let a = app();
    if a.cur == 0 { return; }
    for i in a.cur..a.len { a.src[i - 1] = a.src[i]; }
    a.cur -= 1;
    a.len -= 1;
}

fn save_script() {
    let a = app();
    if sdk::fs_write(SCRIPT, &a.src[..a.len], false) {
        set_status("已保存 PYEDIT.PY");
    } else {
        set_status("保存失败");
    }
}

fn open_script() {
    let a = app();
    let n = sdk::fs_read(SCRIPT, &mut a.src) as usize;
    if n == 0 { set_status("PYEDIT.PY 不存在"); return; }
    a.len = n;
    a.cur = n;
    set_status("已打开 PYEDIT.PY");
}

fn run_script() {
    let a = app();
    let code = source(a);
    sdk::python_run(code);
    a.out_len = 0;
    let n = sdk::python_output(&mut a.out) as usize;
    a.out_len = n.min(a.out.len());
    a.out_scroll = 0;
    set_status("运行完成");
}

fn draw_lines(w: &sdk::Window, text: &str, x: i32, y: i32,
              max_lines: usize, scroll: usize, color: u32) {
    let mut line = 0usize;
    let mut start = 0usize;
    for (i, ch) in text.bytes().enumerate() {
        if ch == b'\n' {
            if line >= scroll && line - scroll < max_lines {
                w.text(&text[start..i], x, y + ((line - scroll) * 16) as i32, color);
            }
            line += 1;
            start = i + 1;
            if line >= scroll + max_lines { return; }
        }
    }
    if line >= scroll && line - scroll < max_lines {
        w.text(&text[start..], x, y + ((line - scroll) * 16) as i32, color);
    }
}

extern "C" fn draw(id: i32) {
    let a = app();
    let w = unsafe { sdk::Window::from_id(id) };
    let W = w.width() as i32;
    let H = w.height() as i32;
    let bg = c(24, 26, 31);
    let panel = c(32, 35, 42);
    let accent = c(70, 150, 240);
    let text_col = c(220, 228, 240);
    let dim = c(140, 150, 165);
    let line = c(55, 60, 70);

    w.fill(0, 0, W, H, bg);
    w.fill(0, 0, W, 30, panel);
    w.text("NovaPython - RustPython 编辑器", 12, 7, text_col);

    let buttons = ["打开", "保存", "运行"];
    for (i, label) in buttons.iter().enumerate() {
        let bx = 12 + i as i32 * 66;
        w.roundrect(bx, 36, 60, 26, 5, accent);
        w.text(label, bx + 14, 42, c(255, 255, 255));
    }
    w.fill(0, 68, W, 1, line);

    w.fill(12, 78, W - 24, 210, panel);
    w.text("源码 (Ctrl+O 打开  Ctrl+S 保存  Ctrl+R 运行)", 20, 84, dim);
    draw_lines(&w, source(a), 20, 104, 11, a.scroll, text_col);

    w.fill(12, 298, W - 24, H - 320, panel);
    w.text("输出", 20, 304, dim);
    let mut out = output(a);
    if out.is_empty() { out = "尚未运行。点击“运行”或按 Ctrl+R。"; }
    draw_lines(&w, out, 20, 324, 11, a.out_scroll, text_col);

    w.text(status(a), 12, H - 18, c(120, 200, 140));
}

extern "C" fn key(id: i32, k: i32) {
    let _ = id;
    let a = app();
    match k {
        K_CTRL_R => run_script(),
        K_CTRL_S => save_script(),
        K_CTRL_O => open_script(),
        K_UP => { if a.scroll > 0 { a.scroll -= 1; } }
        K_DOWN => { a.scroll += 1; }
        K_ENTER => insert(b'\n'),
        K_BACK => backspace(),
        27 => { let _ = unsafe { sdk::Window::from_id(a.id) }.close(); }
        32..=126 => insert(k as u8),
        _ => {}
    }
}

extern "C" fn mouse(id: i32, x: i32, y: i32, buttons: i32) {
    let _ = id;
    if (buttons & 1) == 0 || y < 36 || y >= 62 { return; }
    let slot = (x - 12) / 66;
    match slot {
        0 => open_script(),
        1 => save_script(),
        2 => run_script(),
        _ => {}
    }
}

#[no_mangle]
pub extern "C" fn nova_start() -> ! {
    print("NovaPython: starting editor\n");
    if sdk::find_window(TITLE) >= 0 {
        print("NovaPython: focusing existing window\n");
        unsafe { nova_exit(0) }
    }
    let win = match sdk::Window::new(TITLE, 140, 80, 760, 520) {
        Some(w) => w,
        None => { print("NovaPython: no window slot\n"); unsafe { nova_exit(1) } }
    };
    let id = win.id();
    unsafe {
        *core::ptr::addr_of_mut!(APP) = Some(App {
            id,
            src: [0; 4096], len: 0, cur: 0,
            out: [0; 4096], out_len: 0,
            status: [0; 80], status_len: 0,
            scroll: 0, out_scroll: 0,
        });
    }
    let a = app();
    for &b in b"print(\"Hello from RustPython on NovaOS\")\nfor i in range(5):\n    print(i * i)\n" {
        a.src[a.len] = b;
        a.len += 1;
    }
    a.cur = a.len;
    set_status("就绪 - Ctrl+R 运行");

    sdk::set_callbacks(id, draw, key, mouse);
    draw(id);
    print("NovaPython: editor ready\n");
    unsafe { nova_exit(0) }
}
