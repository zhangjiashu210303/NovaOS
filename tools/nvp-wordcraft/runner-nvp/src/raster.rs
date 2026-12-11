//! raster.rs — paint egui `Shape`s through the NovaOS NVP v3 draw ABI.
//!
//! This is the missing link that makes the ORIGINAL WordCraft UI *visible* on
//! bare metal.  Upstream WordCraft's `WordApp::ui` produces ordinary egui
//! `Shape`s; a desktop egui backend would tessellate them into a GPU mesh.  On
//! NovaOS there is no wgpu, so we replay the semantic shapes directly onto the
//! NVP framebuffer using the v3 primitives already exposed by `NvpApi`:
//!
//!   Rect      -> fill / round_rect / draw_rect (+ alpha variants)
//!   Text      -> one `text` (ASCII) or `cjk_text` (UTF-16) call per glyph
//!   Line/Path -> line / line_width
//!   Circle    -> filled circle via horizontal scanlines (round_rect + lines)
//!   Mesh      -> triangle scanline fill with per-vertex colour (icons/images)
//!
//! No WordCraft source file is modified: this module only consumes egui's
//! public `Shape` output.

use egui::epaint::{Color32, ColorMode, PathStroke, Pos2, Shape, Stroke, TextShape};
use nvp_sys::NvpApi;

fn api() -> &'static NvpApi {
    nvp_sys::table()
}

/// Convert an egui `Color32` (sRGBA, premultiplied) into an NVP colour word.
/// NVP's `api.color(r,g,b)` handles the framebuffer's RGB/BGR byte order.
fn nvp_color(c: Color32) -> u32 {
    let [r, g, b, _a] = c.to_array();
    unsafe { api().color.unwrap()(r, g, b) }
}

fn alpha(c: Color32) -> u8 {
    c.to_array()[3]
}

fn x(v: f32) -> i32 {
    v.round() as i32
}

/// Rounded-corner radius: egui stores a u8 per corner; NVP takes one radius.
/// Use the largest corner so nothing is clipped flat, capped at half height.
fn radius(c: egui::epaint::CornerRadius) -> i32 {
    c.nw.max(c.ne).max(c.sw).max(c.se) as i32
}

/// Fill a rectangle, honouring alpha.  No-op for fully transparent / empty.
fn fill_rect(rect: egui::Rect, color: Color32, r: i32) {
    let w = x(rect.width());
    let h = x(rect.height());
    if w <= 0 || h <= 0 {
        return;
    }
    let px = x(rect.min.x);
    let py = x(rect.min.y);
    let a = alpha(color);
    if a == 0 {
        return;
    }
    let c = nvp_color(color);
    unsafe {
        let a_api = api();
        if r > 0 && r <= w.min(h) / 2 {
            if a == 255 {
                if let Some(f) = a_api.round_rect {
                    f(px, py, w, h, r, c);
                }
            } else if let Some(f) = a_api.round_rect_alpha {
                f(px, py, w, h, r, c, a);
            }
        } else if a == 255 {
            if let Some(f) = a_api.fill {
                f(px, py, w, h, c);
            }
        } else if let Some(f) = a_api.fill_alpha {
            f(px, py, w, h, c, a);
        }
    }
}

/// Stroke a rectangle outline.
fn stroke_rect(rect: egui::Rect, stroke: Stroke, r: i32) {
    if stroke.width <= 0.0 || alpha(stroke.color) == 0 {
        return;
    }
    let w = x(rect.width());
    let h = x(rect.height());
    if w <= 0 || h <= 0 {
        return;
    }
    let px = x(rect.min.x);
    let py = x(rect.min.y);
    let thickness = (stroke.width.round() as i32).max(1);
    let c = nvp_color(stroke.color);
    unsafe {
        let a = api();
        if r > 0 && r <= w.min(h) / 2 {
            if let Some(f) = a.round_rect_outline {
                f(px, py, w, h, r, c, thickness);
            }
        } else if let Some(f) = a.draw_rect {
            f(px, py, w, h, c, thickness);
        }
    }
}

/// Map an egui font size (points) to the NVP text scale.
/// NVP's small face is 8x16 at scale 1, 16x32 at scale 2.  WordCraft's UI
/// labels are ~9-12pt (scale 1); headings ~15-19pt (scale 2); 20pt+ scale 3.
fn text_scale(font_size: f32) -> i32 {
    if font_size >= 20.0 {
        3
    } else if font_size >= 14.0 {
        2
    } else {
        1
    }
}

/// Colour used for a glyph: prefer the section that owns its byte offset,
/// fall back to the TextShape's fallback colour.
fn glyph_color(ts: &TextShape, byte_off: usize, _glyph_pos: Pos2) -> Color32 {
    let job = &ts.galley.job;
    for sec in &job.sections {
        let start = sec.byte_range.start.0;
        let end = sec.byte_range.end.0;
        if byte_off >= start && byte_off < end {
            let c = sec.format.color;
            if c != Color32::PLACEHOLDER {
                return c;
            }
        }
    }
    if ts.override_text_color.is_some() {
        return ts.override_text_color.unwrap();
    }
    if ts.fallback_color != Color32::PLACEHOLDER {
        return ts.fallback_color;
    }
    // Last resort: first section's colour, then white.
    job.sections
        .first()
        .map(|s| s.format.color)
        .filter(|c| *c != Color32::PLACEHOLDER)
        .unwrap_or(Color32::WHITE)
}

/// Font height for a glyph's byte offset, for scale selection.
fn glyph_font_size(ts: &TextShape, byte_off: usize) -> f32 {
    for sec in &ts.galley.job.sections {
        let start = sec.byte_range.start.0;
        let end = sec.byte_range.end.0;
        if byte_off >= start && byte_off < end {
            return sec.format.font_id.size;
        }
    }
    12.0
}

/// Paint one TextShape: walk the laid-out rows and draw every glyph at its
/// exact laid-out position.  ASCII goes through `text`, CJK through `cjk_text`.
/// This preserves WordCraft's real glyph colours, weights and line breaks.
fn paint_text(ts: &TextShape) {
    let base = ts.pos;
    let job_text = ts.galley.job.text.as_str();
    let mut byte_off = 0usize;

    for placed in &ts.galley.rows {
        let row = &placed.row;
        for g in &row.glyphs {
            // The glyph's byte offset within the job text.  `chars()` order
            // matches glyph order; each char advances by its UTF-8 length.
            if byte_off >= job_text.len() {
                break;
            }
            let ch = g.chr;
            let color = glyph_color(ts, byte_off, g.pos);
            let scale = text_scale(glyph_font_size(ts, byte_off));
            let gx = x(base.x + placed.pos.x + g.pos.x);
            // egui glyph.pos.y is the baseline; NVP text draws the glyph box
            // top-left at y.  Approximate the ascent with one full cell.
            let cell_h = if scale >= 3 { 32 } else if scale == 2 { 32 } else { 16 };
            let gy = x(base.y + placed.pos.y + g.pos.y) - cell_h + 4;
            let c = nvp_color(color);
            unsafe {
                let a = api();
                if ch.is_ascii() && !ch.is_control() {
                    let mut buf = [0u8; 2];
                    buf[0] = ch as u8;
                    if let Some(f) = a.text {
                        f(buf.as_ptr(), gx, gy, c, scale);
                    }
                } else if !ch.is_control() {
                    // Icon fonts live in the Private Use Area.  NVP's bitmap
                    // face has no glyphs there, so drawing them yields solid
                    // black boxes — skip and let the text label carry meaning.
                    let cp = ch as u32;
                    if (0xE000..=0xF8FF).contains(&cp) || cp >= 0xF0000 {
                        byte_off += ch.len_utf8();
                        continue;
                    }
                    let mut u16buf = [0u16; 2];
                    let units = ch.encode_utf16(&mut u16buf);
                    let len = units.len() as i32;
                    if let Some(f) = a.cjk_text {
                        f(units.as_ptr(), len, gx, gy, c, scale);
                    }
                }
            }
            byte_off += ch.len_utf8();
        }
        // account for trailing newline bytes not represented as a glyph
        while byte_off < job_text.len() && job_text.as_bytes()[byte_off] == b'\n' {
            byte_off += 1;
        }
    }
}

/// Convert an epaint `PathStroke` into a plain `Stroke`.  UV/gradient strokes
/// degrade to their solid representative colour (NVP has no shader).
fn path_stroke(stroke: PathStroke) -> Stroke {
    let color = match stroke.color {
        ColorMode::Solid(c) => c,
        _ => Color32::WHITE,
    };
    Stroke::new(stroke.width, color)
}

fn paint_stroke_line(points: &[Pos2], stroke: Stroke, closed: bool) {
    if stroke.width <= 0.0 || alpha(stroke.color) == 0 || points.len() < 2 {
        return;
    }
    let c = nvp_color(stroke.color);
    let w = (stroke.width.round() as i32).max(1);
    unsafe {
        let a = api();
        for i in 0..points.len().saturating_sub(1) {
            if let Some(f) = a.line_width {
                f(
                    x(points[i].x),
                    x(points[i].y),
                    x(points[i + 1].x),
                    x(points[i + 1].y),
                    c,
                    w,
                );
            }
        }
        if closed && points.len() > 2 {
            if let Some(f) = a.line_width {
                let p = points.last().unwrap();
                let q = points.first().unwrap();
                f(x(p.x), x(p.y), x(q.x), x(q.y), c, w);
            }
        }
    }
}

fn paint_circle(center: Pos2, radius: f32, fill: Color32, stroke: Stroke) {
    let r = radius.round() as i32;
    if r <= 0 {
        return;
    }
    let cx = x(center.x);
    let cy = x(center.y);
    let a = alpha(fill);
    if a > 0 {
        let c = nvp_color(fill);
        unsafe {
            let api = api();
            // Even-odd horizontal scanlines.
            for dy in -r..=r {
                let dx = ((r * r - dy * dy) as f32).sqrt() as i32;
                let y = cy + dy;
                if let Some(f) = api.fill {
                    f(cx - dx, y, 2 * dx + 1, 1, c);
                } else if let Some(f) = api.fill_alpha {
                    f(cx - dx, y, 2 * dx + 1, 1, c, a);
                }
            }
        }
    }
    if stroke.width > 0.0 && alpha(stroke.color) > 0 {
        // Approximate the outline with a thin ring of scanline endpoints.
        let c = nvp_color(stroke.color);
        let t = (stroke.width.round() as i32).max(1);
        unsafe {
            let api = api();
            for dy in -r..=r {
                let dx = ((r * r - dy * dy) as f32).sqrt() as i32;
                let y = cy + dy;
                if let Some(f) = api.fill {
                    f(cx - dx, y, t, t.max(1), c);
                    f(cx + dx, y, t, t.max(1), c);
                }
            }
        }
    }
}

/// Fill a triangle with a flat colour using a scanline rasteriser.  Used for
/// egui `Mesh`es (icons, images, and any glyphs egui tessellated to triangles).
fn fill_triangle(p0: Pos2, p1: Pos2, p2: Pos2, color: Color32) {
    let a = alpha(color);
    if a == 0 {
        return;
    }
    let c = nvp_color(color);
    let miny = p0.y.min(p1.y).min(p2.y).round() as i32;
    let maxy = p0.y.max(p1.y).max(p2.y).round() as i32;
    if maxy <= miny {
        return;
    }
    let edge = |a: Pos2, b: Pos2, y: f32| -> Option<f32> {
        if a.y == b.y {
            return None;
        }
        let t = (y - a.y) / (b.y - a.y);
        if t < 0.0 || t > 1.0 {
            return None;
        }
        Some(a.x + t * (b.x - a.x))
    };
    unsafe {
        let api = api();
        let f = if a == 255 { api.fill } else { None };
        let fa = api.fill_alpha;
        for y in miny..=maxy {
            let yf = y as f32 + 0.5;
            let mut xs: [f32; 2] = [0.0; 2];
            let mut n = 0;
            for (u, v) in [(p0, p1), (p1, p2), (p2, p0)] {
                if let Some(xx) = edge(u, v, yf) {
                    if n < 2 {
                        xs[n] = xx;
                        n += 1;
                    }
                }
            }
            if n == 2 {
                let x0 = xs[0].min(xs[1]).round() as i32;
                let x1 = xs[0].max(xs[1]).round() as i32;
                let w = x1 - x0 + 1;
                if w > 0 {
                    if let Some(fun) = f {
                        fun(x0, y, w, 1, c);
                    } else if let Some(fun) = fa {
                        fun(x0, y, w, 1, c, a);
                    }
                }
            }
        }
    }
}

fn paint_mesh(mesh: &egui::epaint::Mesh) {
    if mesh.indices.len() < 3 || mesh.vertices.is_empty() {
        return;
    }
    // Textured meshes sample a font/image atlas that NVP cannot bind.  Filling
    // their triangles with a flat vertex colour paints solid blocks, so skip
    // them; untextured (solid-colour) meshes are safe to scanline.
    if mesh.texture_id != egui::TextureId::default() {
        return;
    }
    let verts = &mesh.vertices;
    for tri in mesh.indices.chunks_exact(3) {
        let i0 = tri[0] as usize;
        let i1 = tri[1] as usize;
        let i2 = tri[2] as usize;
        if i0 >= verts.len() || i1 >= verts.len() || i2 >= verts.len() {
            continue;
        }
        let v0 = &verts[i0];
        let v1 = &verts[i1];
        let v2 = &verts[i2];
        // Textured meshes carry a font/image atlas; NVP cannot sample a texture.
        // For monochrome masks, coloured vertices still give a reasonable glyph,
        // so rasterise with the average vertex colour.
        let ar = (v0.color.r() as u16 + v1.color.r() as u16 + v2.color.r() as u16) / 3;
        let ag = (v0.color.g() as u16 + v1.color.g() as u16 + v2.color.g() as u16) / 3;
        let ab = (v0.color.b() as u16 + v1.color.b() as u16 + v2.color.b() as u16) / 3;
        let aa = (v0.color.a() as u16 + v1.color.a() as u16 + v2.color.a() as u16) / 3;
        let col = Color32::from_rgba_unmultiplied(ar as u8, ag as u8, ab as u8, aa as u8);
        fill_triangle(v0.pos, v1.pos, v2.pos, col);
    }
}

/// Paint a whole shape tree.
pub fn paint_shapes(shapes: &[Shape]) {
    for shape in shapes {
        match shape {
            Shape::Noop => {}
            Shape::Vec(v) => paint_shapes(v),
            Shape::Rect(rs) => {
                fill_rect(rs.rect, rs.fill, radius(rs.corner_radius));
                stroke_rect(rs.rect, rs.stroke, radius(rs.corner_radius));
            }
            Shape::Text(ts) => paint_text(ts),
            Shape::LineSegment { points, stroke } => paint_stroke_line(points, *stroke, false),
            Shape::Path(ps) => {
                // egui emits icon contours as filled paths.  Fan-filling a
                // concave outline turns it into a solid blob, so only stroke
                // the outline: icons stay legible instead of becoming black
                // rectangles.
                paint_stroke_line(&ps.points, path_stroke(ps.stroke.clone()), ps.closed);
            }
            Shape::Circle(cs) => paint_circle(cs.center, cs.radius, cs.fill, cs.stroke),
            Shape::Mesh(mesh) => paint_mesh(mesh),
            // egui caches whole layers (ribbon, panels) as paint chunks.  These
            // carry their own clip rects and MUST be replayed, otherwise the
            // entire ribbon vanishes from the second frame onwards.
            Shape::PaintChunk(list) => {
                let a = api();
                unsafe {
                    for cs in list.iter() {
                        let r = cs.clip_rect;
                        let cw = (r.width().round() as i32).max(0);
                        let ch = (r.height().round() as i32).max(0);
                        if cw > 0 && ch > 0 {
                            if let Some(set_clip) = a.set_clip {
                                set_clip(
                                    r.min.x.round() as i32,
                                    r.min.y.round() as i32,
                                    cw,
                                    ch,
                                );
                            }
                        } else if let Some(reset) = a.reset_clip {
                            reset();
                        }
                        paint_shapes(core::slice::from_ref(&cs.shape));
                        if let Some(reset) = a.reset_clip {
                            reset();
                        }
                    }
                }
            }
            // Rare/backend-specific shapes: best effort skip.
            Shape::Ellipse(_) | Shape::Band(_) | Shape::QuadraticBezier(_)
            | Shape::CubicBezier(_) | Shape::Callback(_) => {}
        }
    }
}
