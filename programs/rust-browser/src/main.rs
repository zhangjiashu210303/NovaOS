//! NovaOS native browser — a Rust `no_std` NVP program.
//!
//! Build with `tools/build_rust_nvp.sh`; the result is a `.NVP` image, not a
//! PE/EXE, and it never links against a CRT, a DLL or the Win32 layer.

#![no_std]
#![no_main]
#![allow(static_mut_refs)]

mod api;
mod engine;

use engine::*;

// ---------------------------------------------------------------------------
// Fixed storage.  NVP images carry no allocator of their own; the kernel zeroes
// the .bss tail for us, so these are usable immediately.
// ---------------------------------------------------------------------------

static mut SRC: [u8; 98304] = [0; 98304];
static mut NODES: [Node; MAX_NODES] = [Node::EMPTY; MAX_NODES];
static mut RULES: [Rule; MAX_RULES] = [Rule::EMPTY; MAX_RULES];
static mut SCRATCH: [u8; SCRATCH_CAP] = [0; SCRATCH_CAP];
static mut CSS: [u8; SCRATCH_CAP] = [0; SCRATCH_CAP];
static mut LIST: core::mem::MaybeUninit<DisplayList> = core::mem::MaybeUninit::uninit();
static mut RUNS: [Run; MAX_RUNS] = [Run::EMPTY; MAX_RUNS];

const CHROME_H: i32 = 76;
const STATUS_H: i32 = 26;

// ---------------------------------------------------------------------------
// Built-in document, used when no external page is found.  It exercises every
// construct the engine supports: headings, paragraphs, inline emphasis, links,
// lists, preformatted text, rules, tables and a stylesheet.
// ---------------------------------------------------------------------------

const PAGE: &[u8] = b"\
<!doctype html><html><head><title>NovaOS Native Browser</title>
<style>
body { background: #0d1117; color: #d6dde8; }
h1 { color: #ffffff; font-size: 34px; }
h2 { color: #8fd0ff; font-size: 24px; }
p { color: #d6dde8; font-size: 16px; }
.lead { color: #f0f4fa; font-size: 22px; }
.dim { color: #8b98a9; font-size: 14px; }
a { color: #59b0ff; }
code { color: #9be8b0; background: #161c26; }
pre { color: #9be8b0; background: #161c26; }
td { color: #cdd6e2; } th { color: #ffffff; }
.note { color: #ffd479; }
</style></head><body>
<h1>NovaOS Native Browser</h1>
<p class='lead'>A rendering engine written in Rust, shipped as an NVP image.</p>
<p>This window is produced by <b>no Win32 call</b> and <b>no PE loader</b>. The
binary starts with the bytes <code>4E 56 4F 53</code> (&quot;NVOS&quot;), not
<code>MZ</code>, and it is loaded, relocated by construction, and executed by
the NovaOS native loader alone.</p>
<hr>
<h2>What actually runs here</h2>
<ul>
<li>An HTML tokeniser and tree builder over a 96 KB source buffer.</li>
<li>A CSS cascade: tag, class and id selectors, with a user agent sheet.</li>
<li>A block and inline layout pass producing a display list.</li>
<li>A painter driving the framebuffer through the NVP API table.</li>
</ul>
<hr>
<h2>Pipeline</h2>
<pre>bytes -&gt; tokens -&gt; tree -&gt; style -&gt; layout -&gt; display list -&gt; pixels</pre>
<p class='dim'>Every stage above is implemented in this program. Nothing is
delegated to a system library, because NovaOS does not have one.</p>
<hr>
<h2>Rendering sample</h2>
<table>
<tr><th>Stage</th><th>Input</th><th>Output</th></tr>
<tr><td>parse</td><td>HTML bytes</td><td>node tree</td></tr>
<tr><td>style</td><td>node tree</td><td>computed style</td></tr>
<tr><td>layout</td><td>computed style</td><td>boxes</td></tr>
<tr><td>paint</td><td>boxes</td><td>framebuffer</td></tr>
</table>
<p class='note'>Press Up/Down, PgUp/PgDn, Home/End to scroll. Q or Esc exits.</p>
<hr>
<h2>The NVP call table</h2>
<p>Nineteen entries, 160 bytes, passed in <code>RCX</code> on the first
instruction the program executes. There is no import directory to walk and no
symbol resolver: a program reaches the kernel by offset, and anything the table
does not expose is simply not available to it.</p>
<table>
<tr><th>Offset</th><th>Entry</th><th>Purpose</th></tr>
<tr><td>0x08</td><td>print</td><td>console line</td></tr>
<tr><td>0x50</td><td>fill</td><td>solid rectangle</td></tr>
<tr><td>0x58</td><td>text</td><td>glyph run, scale 1-4</td></tr>
<tr><td>0x78</td><td>present</td><td>flush the surface</td></tr>
<tr><td>0x90</td><td>http_get</td><td>fetch over TCP</td></tr>
<tr><td>0x98</td><td>read_file</td><td>read from BootFs</td></tr>
</table>
<h2>Faults stay local</h2>
<p>A program runs under a recovery point captured before its entry point is
called. A page fault, a divide error, an invalid opcode or a stack overflow
unwinds to that point, prints the vector and the faulting <code>RIP</code>, and
returns control to the shell. The scheduler, the window manager and every other
task keep running.</p>
<p class='dim'>This page is itself an NVP image: 260 KB of Rust, linked at a
fixed base, with zero relocations and no dynamic loader.</p>
</body></html>";

fn find_sub(hay: &[u8], needle: &[u8]) -> Option<usize> {
    if needle.len() > hay.len() {
        return None;
    }
    let mut i = 0;
    while i + needle.len() <= hay.len() {
        if &hay[i..i + needle.len()] == needle {
            return Some(i);
        }
        i += 1;
    }
    None
}

fn load_document() -> (&'static [u8], usize, bool) {
    let paths: [&[u8]; 2] = [b"\\NOVAOS\\INDEX.HTM\0", b"INDEX.HTM\0"];
    for p in paths.iter() {
        let n = unsafe { api::read_file(p, &mut SRC) };
        if n > 16 {
            return (unsafe { &SRC[..n as usize] }, n as usize, true);
        }
    }
    (PAGE, PAGE.len(), false)
}

fn draw_chrome(url: &[u8], title: &[u8], external: bool, w: i32) {
    let bg = api::rgb(14, 17, 23);
    let bar = api::rgb(22, 28, 38);
    let line = api::rgb(38, 48, 62);
    let fg = api::rgb(230, 236, 244);
    let dim = api::rgb(139, 152, 169);

    api::fill(0, 0, w, CHROME_H, bar);
    api::fill(0, CHROME_H - 1, w, 1, line);

    // window dots
    for i in 0..3 {
        let c = match i {
            0 => api::rgb(240, 96, 92),
            1 => api::rgb(245, 190, 80),
            _ => api::rgb(96, 200, 120),
        };
        api::fill(18 + i * 18, 16, 10, 10, c);
    }

    api::text(title, 84, 12, fg, 1);
    let tag: &[u8] = if external { b"local file" } else { b"built-in" };
    api::text(tag, w - 92, 12, dim, 1);

    // address bar
    let ax = 16;
    let ay = 40;
    let aw = w - 32;
    api::fill(ax, ay, aw, 26, bg);
    api::fill(ax, ay, aw, 1, line);
    api::fill(ax, ay + 25, aw, 1, line);
    api::fill(ax, ay, 1, 26, line);
    api::fill(ax + aw - 1, ay, 1, 26, line);
    api::text(b"nvp://", ax + 10, ay + 5, api::rgb(110, 180, 255), 1);
    let prefix = 48;
    api::text(url, ax + 10 + prefix, ay + 5, fg, 1);
}

fn draw_status(scroll: i32, max_scroll: i32, w: i32, h: i32) {
    let bg = api::rgb(18, 23, 31);
    let line = api::rgb(38, 48, 62);
    let y = h - STATUS_H;
    api::fill(0, y, w, STATUS_H, bg);
    api::fill(0, y, w, 1, line);

    let mut buf = [0u8; 24];
    let mut n = 0;
    // Percent of the scrollable range, so the bottom of the document reads
    // 100% instead of "viewport height / content height".
    let pct = if max_scroll > 0 {
        (scroll * 100) / max_scroll
    } else {
        100
    };
    n += put_int(&mut buf[n..], pct);
    buf[n] = b'%';
    n += 1;
    api::text(&buf[..n], 14, y + 5, api::rgb(150, 162, 178), 1);

    let msg: &[u8] = b"NVP native renderer - no PE, no Win32, no CRT";
    api::text(msg, 70, y + 5, api::rgb(110, 122, 138), 1);

    // scrollbar
    let track_x = w - 14;
    let track_y = CHROME_H;
    let track_h = h - CHROME_H - STATUS_H;
    api::fill(track_x, track_y, 8, track_h, api::rgb(20, 26, 35));
    if max_scroll > 0 {
        let th = (track_h * track_h / (track_h + max_scroll)).max(28);
        let ty = track_y + (track_h - th) * scroll / max_scroll;
        api::fill(track_x, ty, 8, th, api::rgb(70, 92, 118));
    }
}

fn put_int(out: &mut [u8], v: i32) -> usize {
    if out.is_empty() {
        return 0;
    }
    let mut tmp = [0u8; 12];
    let mut n = 0;
    let mut x = if v < 0 { 0 } else { v };
    if x == 0 {
        out[0] = b'0';
        return 1;
    }
    while x > 0 && n < 12 {
        tmp[n] = b'0' + (x % 10) as u8;
        x /= 10;
        n += 1;
    }
    for i in 0..n {
        out[i] = tmp[n - 1 - i];
    }
    n
}

#[inline(always)]
unsafe fn dbg(c: u8) {
    core::arch::asm!("out dx, al", in("dx") 0x3f8u16, in("al") c);
}

fn pump() {
    api::present();
}

#[no_mangle]
pub extern "win64" fn nvp_main(api_ptr: *const api::NvpApi) -> ! {
    unsafe { api::API = api_ptr };

    let w = api::width();
    let h = api::height();
    let view_h = h - CHROME_H - STATUS_H;

    let (src, _slen, external) = load_document();

    let doc = unsafe {
        Doc::parse(
            src,
            &mut *core::ptr::addr_of_mut!(NODES),
            &mut *core::ptr::addr_of_mut!(RULES),
            &mut *core::ptr::addr_of_mut!(SCRATCH),
            &mut *core::ptr::addr_of_mut!(CSS),
        )
    };

    // 82 KB of display list stays in .bss: zero it here instead of shipping a
    // giant const initialiser, which keeps the file image small and avoids
    // emitting a table of absolute pointers.
    let list = unsafe {
        let p = core::ptr::addr_of_mut!(LIST).cast::<DisplayList>();
        core::ptr::write_bytes(p as *mut u8, 0, core::mem::size_of::<DisplayList>());
        &mut *p
    };

    let runs = unsafe { &mut *core::ptr::addr_of_mut!(RUNS) };
    let content_h = {
        let mut lay = Layout::new(&doc, list, runs, w, view_h);
        lay.run();
        lay.content_h
    };

    let max_scroll = (content_h - view_h).max(0);
    let mut scroll = 0i32;

    let title: &[u8] = if doc.title.1 > 0 {
        &doc.scratch[doc.title.0 as usize..(doc.title.0 + doc.title.1) as usize]
    } else {
        b"NovaOS Browser"
    };
    let url: &[u8] = if external {
        b"\\NOVAOS\\INDEX.HTM"
    } else {
        b"about:builtin"
    };

    loop {
        api::clear(api::rgb(13, 17, 23));
        draw_chrome(url, title, external, w);
        draw_status(scroll, max_scroll, w, h);
        Painter::paint(list, &doc, scroll, view_h, CHROME_H);
        pump();

        let mut k = api::key();
        while k < 0 {
            api::sleep(30);
            k = api::key();
        }

        match k {
            0x103 => scroll -= 32,
            0x104 => scroll += 32,
            0x108 => scroll -= view_h - 40,
            0x109 => scroll += view_h - 40,
            0x105 => scroll = 0,
            0x106 => scroll = max_scroll,
            106 => scroll += 32,          // j
            107 => scroll -= 32,          // k
            32 => scroll += view_h - 40,  // space
            27 | 113 | 81 => api::exit(0),
            _ => {}
        }
        if scroll < 0 {
            scroll = 0;
        }
        if scroll > max_scroll {
            scroll = max_scroll;
        }
    }
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { dbg(b'P') };
    api::exit(101)
}
