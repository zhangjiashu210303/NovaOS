//! NovaOffice UI - a NovaOS word processor built on the ported rust-office
//! document engine (office-core-nova, MIT/Apache-2.0).
//!
//! The document model, editing, caret movement, undo/redo and styles come from
//! rust-office's `office-core`; this file is the NovaOS SDK front-end (drawing,
//! input, persistence to the writable RAM drive).

#![no_std]
#![no_builtins]
#![allow(non_snake_case)]

#[path = "../../../rustwei/src/runtime.rs"]
mod runtime;
#[path = "../../../rustwei/src/sdk.rs"]
mod sdk;

use office_core_nova as oc;
use runtime::print;

const K_LEFT: i32 = 0x100 | 1;
const K_RIGHT: i32 = 0x100 | 2;
const K_UP: i32 = 0x100 | 3;
const K_DOWN: i32 = 0x100 | 4;
const K_HOME: i32 = 0x100 | 5;
const K_END: i32 = 0x100 | 6;
const K_DELETE: i32 = 0x100 | 7;
const K_CTRL_S: i32 = 0x200 | b's' as i32;
const K_CTRL_O: i32 = 0x200 | b'o' as i32;
const K_CTRL_N: i32 = 0x200 | b'n' as i32;
const K_CTRL_Z: i32 = 0x200 | b'z' as i32;
const K_CTRL_Y: i32 = 0x200 | b'y' as i32;
const K_CTRL_B: i32 = 0x200 | b'b' as i32;
const K_CTRL_I: i32 = 0x200 | b'i' as i32;
const K_CTRL_U: i32 = 0x200 | b'u' as i32;
const K_CTRL_A: i32 = 0x200 | b'a' as i32;
const K_CTRL_C: i32 = 0x200 | b'c' as i32;
const K_CTRL_V: i32 = 0x200 | b'v' as i32;
const K_CTRL_X: i32 = 0x200 | b'x' as i32;

const TITLE: &str = "NovaOffice";
const VIEW_LINES: usize = 20;

struct App {
    id: i32,
    editor: oc::DocumentEditor,
    filename: oc::RunText,
    status: oc::RunText,
    scroll: usize,
    picker: bool,
    pick_sel: usize,
    clipboard: oc::RunText,
}

static mut APP: Option<App> = None;

fn app() -> &'static mut App {
    unsafe { (*core::ptr::addr_of_mut!(APP)).as_mut().unwrap() }
}

fn set_status(s: &str) { app().status = oc::RunText::from_str(s); }
fn c(r: u8, g: u8, b: u8) -> u32 { sdk::color(r, g, b) }

fn save_doc() {
    let a = app();
    if a.filename.is_empty() { a.filename = oc::RunText::from_str("文档.TXT"); }
    let text = a.editor.document().plain_text();
    if sdk::fs_write(a.filename.as_str(), text.as_str().as_bytes(), false) {
        a.editor.mark_clean();
        set_status("已保存 (Ctrl+S)");
    } else {
        set_status("保存失败");
    }
}

fn load_doc(name: &str) {
    let mut buf = [0u8; 8192];
    let n = sdk::fs_read(name, &mut buf) as usize;
    if n == 0 { set_status("文件为空或不存在"); return; }
    let text = match core::str::from_utf8(&buf[..n]) {
        Ok(s) => s,
        Err(_) => { set_status("文件不是 UTF-8 文本"); return; }
    };
    let a = app();
    a.editor.replace_document(oc::Document::with_text(text));
    a.filename = oc::RunText::from_str(name);
    a.scroll = 0;
    set_status("已打开");
}

extern "C" fn draw(id: i32) {
    let a = app();
    let w = unsafe { sdk::Window::from_id(id) };
    let W = w.width() as i32;
    let H = w.height() as i32;
    let bg = c(28, 28, 32);
    let panel = c(37, 37, 40);
    let accent = c(45, 127, 224);
    let text_col = c(216, 222, 232);
    let dim = c(150, 158, 170);
    let white = c(240, 244, 250);
    let heading = c(120, 180, 250);

    w.fill(0, 0, W, H, bg);

    w.fill(0, 0, W, 30, panel);
    w.text("文件", 14, 7, white);
    w.text("开始", 62, 7, text_col);
    w.text("插入", 110, 7, text_col);
    w.text("布局", 158, 7, text_col);
    w.text("视图", 206, 7, text_col);

    let tools = ["新建", "打开", "保存", "撤销", "重做", "B", "I", "U", "项目"];
    let mut tx = 12;
    for t in tools.iter() {
        w.roundrect(tx, 36, 58, 26, 5, accent);
        w.text(t, tx + 6, 42, white);
        tx += 64;
    }
    w.fill(0, 68, W, 1, c(60, 60, 66));

    w.text(a.filename.as_str(), 14, 74, dim);
    if a.editor.is_dirty() {
        w.text("*", 14 + a.filename.as_str().chars().count() as i32 * 8 + 2, 74, c(240, 170, 80));
    }

    let doc = a.editor.document();
    let sel = a.editor.selection();
    let text_y = 96;
    let line_h = 18;
    let mut vis = 0usize;
    let mut pi = a.scroll;
    while pi < doc.paragraph_count() && vis < VIEW_LINES {
        let yy = text_y + (vis as i32) * line_h;
        if yy + line_h > H - 24 { break; }
        if let Some(p) = doc.paragraph(pi) {
            let mut indent = 14;
            if let Some(ls) = p.style.list {
                let marker = match ls.kind { oc::ListKind::Bullet => "• ", oc::ListKind::Numbered => "1. " };
                w.text(marker, indent, yy, dim);
                indent += 16;
            }
            let ptext = p.plain_text();
            let col = match p.style.named {
                oc::NamedParagraphStyle::Heading1 | oc::NamedParagraphStyle::Heading2 |
                oc::NamedParagraphStyle::Heading3 => heading,
                oc::NamedParagraphStyle::Normal => text_col,
            };
            w.text(ptext.as_str(), indent, yy, col);
            let mut run_x = indent;
            for r in p.runs() {
                let rt = r.text.as_str();
                if r.style.bold && !rt.is_empty() {
                    w.fill(run_x, yy + line_h - 3, rt.chars().count() as i32 * 8, 1, c(120, 180, 250));
                }
                run_x += rt.chars().count() as i32 * 8;
            }
            if sel.focus.paragraph == pi {
                w.fill(12 + sel.focus.offset as i32 * 8, yy, 2, line_h - 2, accent);
            }
        }
        vis += 1;
        pi += 1;
    }
    if sel.focus.paragraph >= a.scroll + VIEW_LINES { a.scroll = sel.focus.paragraph + 1 - VIEW_LINES; }
    if sel.focus.paragraph < a.scroll { a.scroll = sel.focus.paragraph; }

    w.fill(0, H - 22, W, 22, panel);
    // Compute counts directly to avoid deep iterator chains in the embedded UI.
    let mut wc = 0usize;
    let mut cc = 0usize;
    {
        let mut pi = 0usize;
        while pi < doc.paragraph_count() {
            if let Some(par) = doc.paragraph(pi) {
                let pt = par.plain_text();
                cc += pt.as_str().chars().count();
                let mut inw = false;
                for ch in pt.as_str().chars() {
                    if ch.is_whitespace() { if inw { wc += 1; inw = false; } }
                    else { inw = true; }
                }
                if inw { wc += 1; }
            }
            pi += 1;
        }
    }
    let mut s = [0u8; 48];
    let head = "字数 "; s[..head.len()].copy_from_slice(head.as_bytes());
    let mut o = head.len();
    let mut nb1 = [0u8; 20]; let n1 = runtime::itoa(wc, &mut nb1);
    s[o..o + n1.len()].copy_from_slice(n1); o += n1.len();
    let sep = "  字符 "; s[o..o + sep.len()].copy_from_slice(sep.as_bytes()); o += sep.len();
    let mut nb2 = [0u8; 20]; let n2 = runtime::itoa(cc, &mut nb2);
    s[o..o + n2.len()].copy_from_slice(n2); o += n2.len();
    w.text(unsafe { core::str::from_utf8_unchecked(&s[..o]) }, 12, H - 18, dim);
    w.text(a.status.as_str(), W - 230, H - 18, dim);

    if a.picker {
        let px = 120; let py = 120; let pw = 300; let ph = 220;
        w.fill(px, py, pw, ph, c(32, 32, 36));
        w.roundrect(px, py, pw, 30, 6, accent);
        w.text("打开文件", px + 12, py + 7, white);
        let n = sdk::fs_count();
        let mut i = 0usize;
        while i < n as usize && i < 10 {
            let yy = py + 40 + (i as i32) * 20;
            if let Some(nb) = sdk::fs_name(i as u32) {
                let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                if i == a.pick_sel { w.fill(px + 6, yy - 2, pw - 12, 18, accent); }
                w.text(name, px + 12, yy, white);
            }
            i += 1;
        }
        if n == 0 { w.text("(RAM 盘为空)", px + 12, py + 44, dim); }
        w.text("↑↓ 选择  Enter 打开  Esc 取消", px + 12, py + ph - 24, dim);
    }

    w.present();
}

extern "C" fn key(id: i32, k: i32) {
    let _ = id;
    let a = app();

    if a.picker {
        match k {
            K_DOWN => { let n = sdk::fs_count() as usize; if n > 0 { a.pick_sel = (a.pick_sel + 1) % n; } }
            K_UP => { let n = sdk::fs_count() as usize; if n > 0 { a.pick_sel = (a.pick_sel + n - 1) % n; } }
            27 => a.picker = false,
            10 | 13 => {
                if let Some(nb) = sdk::fs_name(a.pick_sel as u32) {
                    let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                    let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                    a.picker = false;
                    load_doc(name);
                }
            }
            _ => {}
        }
        return;
    }

    match k {
        K_CTRL_S => save_doc(),
        K_CTRL_O => { a.picker = true; a.pick_sel = 0; },
        K_CTRL_N => { a.editor.new_document(); a.filename = oc::RunText::from_str("文档.TXT"); set_status("新建文档"); },
        K_CTRL_Z => { if a.editor.undo() { set_status("撤销"); } },
        K_CTRL_Y => { if a.editor.redo() { set_status("重做"); } },
        K_CTRL_B => { a.editor.toggle_bold(); set_status("切换粗体"); },
        K_CTRL_I => { a.editor.toggle_italic(); set_status("切换斜体"); },
        K_CTRL_U => { a.editor.toggle_underline(); set_status("切换下划线"); },
        K_CTRL_A => { a.editor.select_all(); set_status("全选"); },
        K_CTRL_C => { a.clipboard = a.editor.copy_text(); set_status("已复制"); },
        K_CTRL_X => { a.clipboard = a.editor.cut().unwrap_or_else(|_| oc::RunText::new()); set_status("已剪切"); },
        K_CTRL_V => {
            let clip = a.clipboard.clone();
            let _ = a.editor.paste_text(clip.as_str());
            set_status("已粘贴");
        }
        K_LEFT => a.editor.move_left(false),
        K_RIGHT => a.editor.move_right(false),
        K_UP => a.editor.move_up(false),
        K_DOWN => a.editor.move_down(false),
        K_HOME => a.editor.move_home(false),
        K_END => a.editor.move_end(false),
        K_DELETE => { let _ = a.editor.delete_forward(); },
        8 => { let _ = a.editor.delete_backward(); },
        10 | 13 => { let _ = a.editor.insert_text("\n"); },
        27 => a.picker = false,
        kk if kk >= 32 && kk < 127 => {
            let mut b = [0u8; 4];
            let s = (kk as u8 as char).encode_utf8(&mut b);
            let _ = a.editor.insert_text(s);
        }
        _ => {}
    }
}

extern "C" fn mouse(id: i32, x: i32, y: i32, buttons: i32) {
    let _ = id;
    if (buttons & 1) == 0 { return; }
    let a = app();

    if a.picker {
        if y >= 160 && y < 360 {
            let idx = ((y - 160) / 20) as usize;
            if idx < sdk::fs_count() as usize {
                if let Some(nb) = sdk::fs_name(idx as u32) {
                    let nl = nb.iter().position(|&v| v == 0).unwrap_or(64);
                    let name = unsafe { core::str::from_utf8_unchecked(&nb[..nl]) };
                    a.picker = false;
                    load_doc(name);
                }
            }
        }
        return;
    }

    if y >= 36 && y < 62 {
        let slot = ((x - 12) / 64) as i32;
        match slot {
            0 => { a.editor.new_document(); a.filename = oc::RunText::from_str("文档.TXT"); set_status("新建文档"); },
            1 => { a.picker = true; a.pick_sel = 0; },
            2 => save_doc(),
            3 => { if a.editor.undo() { set_status("撤销"); } },
            4 => { if a.editor.redo() { set_status("重做"); } },
            5 => a.editor.toggle_bold(),
            6 => a.editor.toggle_italic(),
            7 => a.editor.toggle_underline(),
            8 => { let _ = a.editor.toggle_bullet_list(); set_status("项目符号"); },
            _ => {}
        }
        return;
    }

    if y >= 96 {
        let row = ((y - 96) / 18) as usize;
        if row < VIEW_LINES && a.scroll + row < a.editor.document().paragraph_count() {
            let pi = a.scroll + row;
            let col = ((x - 14) / 8).max(0) as usize;
            let len = a.editor.document().paragraph(pi).map(|p| p.char_len()).unwrap_or(0);
            a.editor.set_selection(oc::Selection::caret(oc::DocPosition::new(pi, col.min(len))));
        }
    }
}

extern "C" {
    fn nova_exit(code: i32) -> !;
}

#[no_mangle]
pub extern "C" fn nova_start() -> ! {
    print("NovaOffice: starting (rust-office engine port)\n");
    if sdk::find_window(TITLE) >= 0 {
        print("NovaOffice: focusing existing window\n");
        unsafe { nova_exit(0) }
    }
    let win = match sdk::Window::new(TITLE, 180, 90, 640, 460) {
        Some(w) => w,
        None => { print("NovaOffice: no window slot\n"); unsafe { nova_exit(1) } }
    };
    let id = win.id();

    unsafe {
        *core::ptr::addr_of_mut!(APP) = Some(App {
            id,
            editor: oc::DocumentEditor::new(oc::Document::with_text(
                "欢迎使用 NovaOffice\n这是基于开源 rust-office 引擎的移植版。\n可在 RAM 盘上保存与打开文档。"
            )),
            filename: oc::RunText::from_str("文档.TXT"),
            status: oc::RunText::from_str("就绪 - Ctrl+S 保存, Ctrl+O 打开"),
            scroll: 0,
            picker: false,
            pick_sel: 0,
            clipboard: oc::RunText::new(),
        });
    }

    let arg = sdk::launch_arg();
    let arglen = arg.iter().position(|&v| v == 0).unwrap_or(64);
    if arglen > 0 {
        let name = unsafe { core::str::from_utf8_unchecked(&arg[..arglen]) };
        if sdk::fs_exists(name) { load_doc(name); }
    }

    sdk::set_callbacks(id, draw, key, mouse);
    draw(id);
    print("NovaOffice: window ready with rust-office editing engine\n");
    unsafe { nova_exit(0) }
}
