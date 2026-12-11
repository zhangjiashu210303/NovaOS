//! runner-nvp — drives the ORIGINAL WordCraft UI (unmodified upstream source)
//! as a native NovaOS NVP program on bare metal, using the real build-std std
//! bridged to NVP ABI v4 by `nvp-sys`, and paints the resulting egui shapes
//! onto the NVP framebuffer through the v3 draw ABI (see `raster.rs`).
//!
//! This binary contains NO reimplementation of the UI.  It only:
//!   1. installs the craft runtime on an egui Context (headless, no winit/wgpu),
//!   2. constructs a WordApp over a blank document,
//!   3. runs real egui frames (`ctx.run_ui`) calling the upstream `WordApp::ui`,
//!   4. rasterises the resulting shapes to the screen via `raster.rs`,
//!   5. loops, feeding keyboard input back as egui events — a real, live UI.

#![no_std]
#![no_main]

extern crate alloc;
extern crate std;

mod raster;

use alloc::format;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec::Vec;

use egui::{Event, Key, Modifiers, RawInput};
use wordcraft_ui_egui::WordApp;

#[global_allocator]
static ALLOC: std::alloc::System = std::alloc::System;

fn say(s: &str) {
    unsafe {
        if let Some(f) = nvp_sys::table().print {
            let mut buf = [0u8; 512];
            let n = core::cmp::min(s.len(), buf.len() - 1);
            buf[..n].copy_from_slice(&s.as_bytes()[..n]);
            buf[n] = 0;
            f(buf.as_ptr());
        }
    }
}

fn now_ms() -> u64 {
    unsafe {
        nvp_sys::table()
            .now_ms
            .map(|f| f())
            .unwrap_or(0)
    }
}

/// Translate one NVP key code into an egui event.  `key()` returns a printable
/// ASCII code, or 0x100 + semantic code for special keys (see kernel/nvp.cpp).
fn key_event(code: i32) -> Option<Event> {
    if code >= 0x100 {
        let key = match code - 0x100 {
            1 => Key::ArrowLeft,
            2 => Key::ArrowRight,
            3 => Key::ArrowUp,
            4 => Key::ArrowDown,
            5 => Key::Home,
            6 => Key::End,
            7 => Key::Delete,
            8 => Key::PageUp,
            9 => Key::PageDown,
            _ => return None,
        };
        return Some(Event::Key {
            key,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers: Modifiers::NONE,
        });
    }
    if code < 0 || code > 0x7f {
        return None;
    }
    let ch = code as u8 as char;
    match ch {
        '\n' | '\r' => Some(Event::Key {
            key: Key::Enter,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers: Modifiers::NONE,
        }),
        '\t' => Some(Event::Key {
            key: Key::Tab,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers: Modifiers::NONE,
        }),
        '\x08' => Some(Event::Key {
            key: Key::Backspace,
            physical_key: None,
            pressed: true,
            repeat: false,
            modifiers: Modifiers::NONE,
        }),
        c if c.is_ascii_graphic() || c == ' ' => Some(Event::Text(String::from(c))),
        _ => None,
    }
}

// Called by hermit std's runtime_entry AFTER args/ENV are initialized.  Never
// returns: we exit through the NVP ABI, avoiding std's thread_cleanup().
#[unsafe(no_mangle)]
pub extern "C" fn main(_argc: isize, _argv: *const *const i8) -> i32 {
    say("WordCraft/NVP: booting ORIGINAL 438k-line UI (live, rasterised)\n");

    // --- 1. headless egui context + craft runtime --------------------------
    let ctx = egui::Context::default();
    ctx.set_fonts(craft::ui::fonts::deflated_default_definitions());

    let spec = craft::ui::InstallSpec::new(
        craft::host::target::ShellInfo::default(),
        Arc::new(craft::window::system::NoWindows),
    );
    if let Err(e) = craft::ui::install(&ctx, spec) {
        let msg = format!("WordCraft/NVP: runtime install failed: {:?}\n", e);
        say(&msg);
        exit(2);
    }
    say("WordCraft/NVP: craft runtime installed\n");

    // --- 2. construct the original WordApp over a blank document -----------
    let host = Arc::new(
        craft::host::Host::builder(wordcraft_ui_egui::APP).build(),
    );
    let session = wordcraft_engine::Session::new(wordcraft_doc::Document::new());
    let mut app = WordApp::new(session, wordcraft_ui_egui::Services::default())
        .with_host(host);
    say("WordCraft/NVP: WordApp constructed\n");

    // Ask the kernel for the real screen size so the UI fills the display.
    let (sw, sh) = unsafe {
        let a = nvp_sys::table();
        let w = a.width.map(|f| f()).unwrap_or(1280).max(320) as f32;
        let h = a.height.map(|f| f()).unwrap_or(800).max(240) as f32;
        (w, h)
    };
    say(&format!("WordCraft/NVP: screen {} x {}\n", sw as i32, sh as i32));

    // Small font face matches WordCraft's dense ribbon at scale 1.
    unsafe {
        if let Some(f) = nvp_sys::table().set_small_font {
            f(true);
        }
    }

    // --- 3. live frame loop: input -> UI -> rasterise -> present -----------
    let mut raw = RawInput {
        screen_rect: Some(egui::Rect::from_min_size(egui::Pos2::ZERO, egui::vec2(sw, sh))),
        ..Default::default()
    };
    let mut events: Vec<Event> = Vec::with_capacity(32);
    let mut time = 0.0f64;
    let mut frame = 0u32;

    loop {
        // Drain keyboard input from the kernel into egui's event queue.
        events.clear();
        loop {
            let k = unsafe { nvp_sys::table().key.map(|f| f()).unwrap_or(-1) };
            if k < 0 {
                break;
            }
            if k == 27 {
                // Esc: leave the loop through the NVP ABI (no std cleanup).
                say("WordCraft/NVP: Esc pressed, exiting\n");
                exit(0);
            }
            if let Some(ev) = key_event(k) {
                events.push(ev);
            }
        }

        time += 1.0 / 30.0;
        raw.events = core::mem::take(&mut events);
        raw.predicted_dt = 1.0 / 30.0;
        raw.time = Some(time);

        let t_ui0 = now_ms();
        let mut app_ref = &mut app;
        let full = ctx.run_ui(raw.clone(), |ui| {
            app_ref.ui(ui);
        });
        let t_ui1 = now_ms();

        // Clear to WordCraft's neutral canvas, then replay every egui shape.
        unsafe {
            let a = nvp_sys::table();
            if let Some(clear) = a.clear {
                clear(0xF2F2F2);
            }
            if let Some(reset) = a.reset_clip {
                reset();
            }
        }
        let mut rects = 0u32;
        let mut texts = 0u32;
        let mut meshes = 0u32;
        let mut paths = 0u32;
        let mut chunks = 0u32;
        let mut bad_clip = 0u32;
        unsafe {
            let a = nvp_sys::table();
            for cs in &full.shapes {
                let r = cs.clip_rect;
                let cw = (r.width().round() as i32).max(0);
                let ch = (r.height().round() as i32).max(0);
                if cw > 0 && ch > 0 {
                    if let Some(set_clip) = a.set_clip {
                        set_clip(r.min.x.round() as i32, r.min.y.round() as i32, cw, ch);
                    }
                } else {
                    // Never inherit the previous shape's clip: that would blank
                    // whole ribbons when egui reports an empty clip rect.
                    bad_clip += 1;
                    if let Some(reset) = a.reset_clip {
                        reset();
                    }
                }
                match &cs.shape {
                    egui::epaint::Shape::Rect(_) => rects += 1,
                    egui::epaint::Shape::Text(_) => texts += 1,
                    egui::epaint::Shape::Mesh(_) => meshes += 1,
                    egui::epaint::Shape::Path(_) => paths += 1,
                    egui::epaint::Shape::PaintChunk(_) => chunks += 1,
                    _ => {}
                }
                raster::paint_shapes(core::slice::from_ref(&cs.shape));
                if let Some(reset) = a.reset_clip {
                    reset();
                }
            }
            if let Some(present) = a.present {
                present();
            }
        }
        let t_ui2 = now_ms();

        frame = frame.wrapping_add(1);
        if frame <= 6 {
            say(&format!(
                "WC frame {}: ui={}ms paint={}ms shapes={} rect={} text={} mesh={} path={} chunk={} badclip={}\n",
                frame,
                t_ui1.saturating_sub(t_ui0),
                t_ui2.saturating_sub(t_ui1),
                full.shapes.len(),
                rects, texts, meshes, paths, chunks, bad_clip
            ));
        }

        // ~30 fps: 33 ms.  nvp_sleep uses the 100 Hz PIT (10 ms granularity).
        unsafe {
            if let Some(sleep) = nvp_sys::table().sleep {
                sleep(30);
            }
        }
    }
}

fn exit(code: i32) -> ! {
    unsafe {
        if let Some(f) = nvp_sys::table().exit {
            f(code)
        }
    }
    loop { core::hint::spin_loop() }
}
