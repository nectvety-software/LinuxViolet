//! Vector icons drawn with primitives (no emoji, no image assets).

use crate::{arc_deg, disc, dp, fill, line, ring};

fn t() -> i32 { dp(2).max(2) }

pub fn draw(name: &str, x: i32, y: i32, s: i32, c: u32) {
    let cx = x + s / 2;
    let cy = y + s / 2;
    match name {
        "back" => {
            let w = t();
            line(x + s * 42 / 100, y + s * 20 / 100, x + s * 18 / 100, cy, w, c);
            line(x + s * 18 / 100, cy, x + s * 42 / 100, y + s * 80 / 100, w, c);
        }
        "forward" => {
            let w = t();
            line(x + s * 58 / 100, y + s * 20 / 100, x + s * 82 / 100, cy, w, c);
            line(x + s * 82 / 100, cy, x + s * 58 / 100, y + s * 80 / 100, w, c);
        }
        "reload" => {
            let r = s * 30 / 100;
            arc_deg(cx, cy, r, 30.0, 330.0, t(), c);
            let ax = cx + (r as f32 * 30f32.to_radians().cos()) as i32;
            let ay = cy + (r as f32 * 30f32.to_radians().sin()) as i32;
            line(ax, ay - s * 12 / 100, ax + s * 12 / 100, ay, t(), c);
            line(ax, ay - s * 12 / 100, ax - s * 6 / 100, ay - s * 4 / 100, t(), c);
        }
        "stop" => {
            let r = s * 30 / 100;
            ring(cx, cy, r, t(), c);
            let d = s * 18 / 100;
            line(cx - d, cy - d, cx + d, cy + d, t(), c);
            line(cx + d, cy - d, cx - d, cy + d, t(), c);
        }
        "home" => {
            let w = t();
            line(cx, y + s * 16 / 100, x + s * 14 / 100, y + s * 46 / 100, w, c);
            line(cx, y + s * 16 / 100, x + s * 86 / 100, y + s * 46 / 100, w, c);
            line(x + s * 22 / 100, y + s * 44 / 100, x + s * 22 / 100, y + s * 82 / 100, w, c);
            line(x + s * 78 / 100, y + s * 44 / 100, x + s * 78 / 100, y + s * 82 / 100, w, c);
            line(x + s * 22 / 100, y + s * 82 / 100, x + s * 78 / 100, y + s * 82 / 100, w, c);
        }
        "menu" | "more" => {
            let r = s * 5 / 100;
            disc(cx, y + s * 22 / 100, r.max(1), c);
            disc(cx, cy, r.max(1), c);
            disc(cx, y + s * 78 / 100, r.max(1), c);
        }
        "plus" => {
            line(cx, y + s * 20 / 100, cx, y + s * 80 / 100, t(), c);
            line(x + s * 20 / 100, cy, x + s * 80 / 100, cy, t(), c);
        }
        "close" => {
            line(x + s * 28 / 100, y + s * 28 / 100, x + s * 72 / 100, y + s * 72 / 100, t(), c);
            line(x + s * 72 / 100, y + s * 28 / 100, x + s * 28 / 100, y + s * 72 / 100, t(), c);
        }
        "search" => {
            ring(cx - s / 10, cy - s / 10, s * 24 / 100, t(), c);
            line(cx + s * 6 / 100, cy + s * 6 / 100,
                 x + s * 82 / 100, y + s * 82 / 100, t(), c);
        }
        "lock" => {
            let bw = s * 46 / 100;
            let bx = cx - bw / 2;
            crate::rrect(bx, y + s * 46 / 100, bw, s * 36 / 100, s * 6 / 100, c);
            arc_deg(cx, y + s * 46 / 100, s * 16 / 100, 180.0, 360.0, t(), c);
        }
        "globe" => {
            ring(cx, cy, s * 32 / 100, t(), c);
            line(x + s * 18 / 100, cy, x + s * 82 / 100, cy, t(), c);
            arc_deg(cx, cy, s * 32 / 100, 90.0, 270.0, t().max(1), c);
            // vertical ellipse via two arcs
            for i in 0..=30 {
                let a = std::f32::consts::PI * i as f32 / 30.0;
                let xx = cx as f32 + (s * 34 / 100) as f32 * a.sin() * 0.45;
                let yy = cy as f32 + (s * 32 / 100) as f32 * a.cos();
                fill(xx as i32, yy as i32, t(), t(), c);
                fill(2 * cx - xx as i32, yy as i32, t(), t(), c);
            }
        }
        "star" | "star_on" => {
            let r1 = s * 30 / 100;
            let r2 = s * 13 / 100;
            let mut px = [0i32; 10];
            let mut py = [0i32; 10];
            for i in 0..10 {
                let a = (-90.0f32 + i as f32 * 36.0).to_radians();
                let r = if i % 2 == 0 { r1 } else { r2 };
                px[i] = cx + (r as f32 * a.cos()) as i32;
                py[i] = cy + (r as f32 * a.sin()) as i32;
            }
            if name == "star_on" {
                for i in 0..10 {
                    let j = (i + 1) % 10;
                    tri_fill(cx, cy, px[i], py[i], px[j], py[j], c);
                }
            } else {
                for i in 0..10 {
                    let j = (i + 1) % 10;
                    line(px[i], py[i], px[j], py[j], t(), c);
                }
            }
        }
        "bookmark" => {
            let w = s * 34 / 100;
            let x0 = cx - w / 2;
            line(x0, y + s * 16 / 100, x0, y + s * 84 / 100, t(), c);
            line(x0 + w, y + s * 16 / 100, x0 + w, y + s * 84 / 100, t(), c);
            line(x0, y + s * 16 / 100, x0 + w, y + s * 16 / 100, t(), c);
            line(x0, y + s * 84 / 100, cx, y + s * 64 / 100, t(), c);
            line(x0 + w, y + s * 84 / 100, cx, y + s * 64 / 100, t(), c);
        }
        "history" | "clock" => {
            ring(cx, cy, s * 32 / 100, t(), c);
            line(cx, cy, cx, y + s * 24 / 100, t(), c);
            line(cx, cy, x + s * 68 / 100, cy, t(), c);
        }
        "settings" => {
            ring(cx, cy, s * 14 / 100, t(), c);
            ring(cx, cy, s * 30 / 100, t(), c);
            for i in 0..8 {
                let a = (i as f32 * 45.0).to_radians();
                let x0 = cx as f32 + (s * 30 / 100) as f32 * a.cos();
                let y0 = cy as f32 + (s * 30 / 100) as f32 * a.sin();
                fill(x0 as i32 - 1, y0 as i32 - 1, dp(3), dp(3), c);
            }
        }
        "desktop" | "monitor" => {
            let w = t();
            let x0 = x + s * 12 / 100;
            let y0 = y + s * 18 / 100;
            let x1 = x + s * 88 / 100;
            let y1 = y + s * 64 / 100;
            line(x0, y0, x1, y0, w, c);
            line(x1, y0, x1, y1, w, c);
            line(x1, y1, x0, y1, w, c);
            line(x0, y1, x0, y0, w, c);
            line(cx, y1, cx, y + s * 80 / 100, w, c);
            line(cx - s * 20 / 100, y + s * 80 / 100, cx + s * 20 / 100, y + s * 80 / 100, w, c);
        }
        "chevdown" => {
            let w = t();
            line(cx - s * 16 / 100, cy - s * 6 / 100, cx, cy + s * 10 / 100, w, c);
            line(cx, cy + s * 10 / 100, cx + s * 16 / 100, cy - s * 6 / 100, w, c);
        }
        "chevright" => {
            let w = t();
            line(cx - s * 6 / 100, cy - s * 16 / 100, cx + s * 10 / 100, cy, w, c);
            line(cx + s * 10 / 100, cy, cx - s * 6 / 100, cy + s * 16 / 100, w, c);
        }
        "delete" => {
            let w = t();
            let x0 = x + s * 10 / 100;
            let y0 = cy - s * 18 / 100;
            let x1 = x + s * 88 / 100;
            let y1 = cy + s * 18 / 100;
            line(x0, y0, x1, y0, w, c);
            line(x1, y0, x1, y1, w, c);
            line(x1, y1, x0, y1, w, c);
            line(x0, y1, x + s * 26 / 100, cy, w, c);
            line(x + s * 26 / 100, cy, x0, y0, w, c);
            line(x + s * 40 / 100, cy - s * 8 / 100, x + s * 62 / 100, cy + s * 8 / 100, w, c);
            line(x + s * 62 / 100, cy - s * 8 / 100, x + s * 40 / 100, cy + s * 8 / 100, w, c);
        }
        "check" => {
            line(x + s * 20 / 100, cy, x + s * 42 / 100, y + s * 72 / 100, t(), c);
            line(x + s * 42 / 100, y + s * 72 / 100, x + s * 82 / 100, y + s * 28 / 100, t(), c);
        }
        "warn" => {
            line(cx, y + s * 16 / 100, x + s * 88 / 100, y + s * 84 / 100, t(), c);
            line(x + s * 88 / 100, y + s * 84 / 100, x + s * 12 / 100, y + s * 84 / 100, t(), c);
            line(x + s * 12 / 100, y + s * 84 / 100, cx, y + s * 16 / 100, t(), c);
            line(cx, cy - s * 4 / 100, cx, cy + s * 16 / 100, t(), c);
            disc(cx, y + s * 68 / 100, t().max(1), c);
        }
        "tab" => {
            crate::rrect_out(x + s * 20 / 100, y + s * 26 / 100,
                             s * 60 / 100, s * 48 / 100, s * 8 / 100, t(), c);
        }
        "suggest" | "spark" => {
            line(cx, y + s * 18 / 100, cx, y + s * 82 / 100, t(), c);
            line(x + s * 18 / 100, cy, x + s * 82 / 100, cy, t(), c);
            line(x + s * 28 / 100, y + s * 30 / 100, x + s * 72 / 100,
                 y + s * 70 / 100, t().max(1), c);
        }
        "copy" => {
            let w = t();
            // back sheet (top-left), front sheet (bottom-right)
            line(x + s * 18 / 100, y + s * 34 / 100, x + s * 18 / 100, y + s * 16 / 100, w, c);
            line(x + s * 18 / 100, y + s * 16 / 100, x + s * 66 / 100, y + s * 16 / 100, w, c);
            line(x + s * 66 / 100, y + s * 16 / 100, x + s * 66 / 100, y + s * 30 / 100, w, c);
            crate::rrect_out(x + s * 32 / 100, y + s * 32 / 100,
                             s * 50 / 100, s * 54 / 100, s * 6 / 100, w, c);
        }
        "share" => {
            let r = (s * 9 / 100).max(2);
            let (ax, ay) = (x + s * 74 / 100, y + s * 24 / 100);
            let (bx, by) = (x + s * 74 / 100, y + s * 76 / 100);
            let (mx, my) = (x + s * 26 / 100, cy);
            let w = t();
            line(ax, ay, mx, my, w, c);
            line(bx, by, mx, my, w, c);
            disc(ax, ay, r, c);
            disc(bx, by, r, c);
            disc(mx, my, r, c);
        }
        "download" => {
            let w = t();
            line(cx, y + s * 18 / 100, cx, y + s * 56 / 100, w, c);
            line(cx, y + s * 56 / 100, x + s * 34 / 100, y + s * 42 / 100, w, c);
            line(cx, y + s * 56 / 100, x + s * 66 / 100, y + s * 42 / 100, w, c);
            line(x + s * 20 / 100, y + s * 78 / 100, x + s * 80 / 100, y + s * 78 / 100, w, c);
        }
        "volume" | "mute" => {
            let w = t();
            fill(x + s * 26 / 100, cy - s * 9 / 100, s * 12 / 100, s * 18 / 100, c);
            line(x + s * 38 / 100, cy - s * 9 / 100, x + s * 54 / 100, cy - s * 22 / 100, w, c);
            line(x + s * 38 / 100, cy + s * 9 / 100, x + s * 54 / 100, cy + s * 22 / 100, w, c);
            line(x + s * 54 / 100, cy - s * 22 / 100, x + s * 54 / 100, cy + s * 22 / 100, w, c);
            if name == "mute" {
                line(x + s * 66 / 100, cy - s * 12 / 100, x + s * 86 / 100, cy + s * 12 / 100, w, c);
                line(x + s * 86 / 100, cy - s * 12 / 100, x + s * 66 / 100, cy + s * 12 / 100, w, c);
            } else {
                arc_deg(cx + s * 8 / 100, cy, s * 20 / 100, -50.0, 50.0, w, c);
                arc_deg(cx + s * 8 / 100, cy, s * 32 / 100, -50.0, 50.0, w, c);
            }
        }
        "note" => {
            let r = (s * 10 / 100).max(2);
            disc(x + s * 34 / 100, cy + s * 20 / 100, r, c);
            fill(x + s * 42 / 100, cy - s * 18 / 100, t(), s * 40 / 100, c);
            line(x + s * 42 / 100, cy - s * 18 / 100, x + s * 62 / 100, cy - s * 6 / 100, t(), c);
        }
        _ => {
            ring(cx, cy, s * 30 / 100, t(), c);
        }
    }
}

fn tri_fill(ax: i32, ay: i32, bx: i32, by: i32, cx: i32, cy: i32, col: u32) {
    let minx = ax.min(bx).min(cx);
    let maxx = ax.max(bx).max(cx);
    let miny = ay.min(by).min(cy);
    let maxy = ay.max(by).max(cy);
    let area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if area == 0 { return }
    for yy in miny..=maxy {
        for xx in minx..=maxx {
            let w0 = ((bx - ax) * (yy - ay) - (by - ay) * (xx - ax)) as f32 / area as f32;
            let w1 = ((cx - bx) * (yy - by) - (cy - by) * (xx - bx)) as f32 / area as f32;
            let w2 = 1.0 - w0 - w1;
            if w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0 {
                fill(xx, yy, 1, 1, col);
            }
        }
    }
}
