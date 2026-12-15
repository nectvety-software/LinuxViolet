//! YUV/packed → RGB888 conversion with bilinear sampling.
//!
//! The video UI renders through a view transform (fit + pinch zoom +
//! pan + rotation). Instead of scaling a decoded bitmap (which
//! pixelates), the converter samples the decoded planes directly:
//! each destination pixel bilinearly interpolates luma and chroma from
//! the source planes, so zoomed frames stay smooth. A direct row
//! conversion fast path covers the common 1:1 case.

use crate::ff;
use crate::video::VideoFrameData;

/// Source rectangle (in frame pixels) mapped onto the destination.
#[derive(Clone, Copy, Debug)]
pub struct View {
    pub src_x: f32,
    pub src_y: f32,
    pub src_w: f32,
    pub src_h: f32,
    /// 0, 90, 180, 270 (clockwise, from codecpar rotation).
    pub rotation: i32,
    /// Full-range (yuvj) flag.
    pub full_range: bool,
    /// BT.709 instead of BT.601.
    pub bt709: bool,
}

fn clamp255(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

#[inline]
fn yuv_to_rgb(y: i32, u: i32, v: i32, bt709: bool, full: bool) -> (u8, u8, u8) {
    // Fixed-point (8 fractional bits) BT.601/BT.709 limited range.
    let (yy, uu, vv) = if full {
        (y, u - 128, v - 128)
    } else {
        // expand 16..235 / 16..240
        (((y - 16) * 255) / 219, ((u - 128) * 255) / 224, ((v - 128) * 255) / 224)
    };
    let (r, g, b) = if bt709 {
        // Y'CbCr BT.709: Kr=0.2126 Kb=0.0722
        let r = yy + ((359 * vv) >> 8);
        let g = yy - ((88 * uu + 183 * vv) >> 8);
        let b = yy + ((454 * uu) >> 8);
        (r, g, b)
    } else {
        // BT.601
        let r = yy + ((359 * vv) >> 8);
        let g = yy - ((88 * uu + 182 * vv) >> 8);
        let b = yy + ((454 * uu) >> 8);
        (r, g, b)
    };
    (clamp255(r), clamp255(g), clamp255(b))
}

struct Sampler<'a> {
    f: &'a VideoFrameData,
    fmt: i32,
    ten_bit: bool,
}

impl<'a> Sampler<'a> {
    #[inline]
    fn luma(&self, x: i32, y: i32) -> i32 {
        let f = self.f;
        let x = x.clamp(0, f.width as i32 - 1);
        let y = y.clamp(0, f.height as i32 - 1);
        match self.fmt {
            ff::PF_RGB24 | ff::PF_BGR24 => 0, // unused
            ff::PF_YUYV422 => {
                let row = &f.planes[0];
                let ls = f.linesize[0] as usize;
                let o = y as usize * ls + (x as usize) * 2;
                row[o] as i32
            }
            ff::PF_UYVY422 => {
                let row = &f.planes[0];
                let ls = f.linesize[0] as usize;
                let o = y as usize * ls + (x as usize) * 2;
                row[o + 1] as i32
            }
            _ => {
                let plane = &f.planes[0];
                let ls = f.linesize[0] as usize;
                let o = y as usize * ls + x as usize * if self.ten_bit { 2 } else { 1 };
                self.get(plane, o)
            }
        }
    }

    #[inline]
    fn get(&self, plane: &[u8], o: usize) -> i32 {
        if self.ten_bit {
            let v = plane[o] as i32 | ((plane[o + 1] as i32) << 8);
            (v >> 2) & 0xFF
        } else {
            plane[o] as i32
        }
    }

    /// Chroma (u,v) at frame position (x,y) honoring subsampling.
    fn chroma(&self, x: i32, y: i32) -> (i32, i32) {
        let f = self.f;
        let (sw, sh) = subsample(self.fmt);
        let cx = (x / sw).clamp(0, (f.width as i32 / sw).max(1) - 1);
        let cy = (y / sh).clamp(0, (f.height as i32 / sh).max(1) - 1);
        match self.fmt {
            ff::PF_NV12 | ff::PF_NV21 | ff::PF_P010LE => {
                let plane = &f.planes[1];
                let ls = f.linesize[1] as usize;
                let step = if self.ten_bit { 4 } else { 2 };
                let o = cy as usize * ls + cx as usize * step;
                let (a, b) = if self.ten_bit {
                    (self.get(plane, o), self.get(plane, o + 2))
                } else {
                    (plane[o] as i32, plane[o + 1] as i32)
                };
                if self.fmt == ff::PF_NV21 {
                    (b, a)
                } else {
                    (a, b)
                }
            }
            ff::PF_YUYV422 => {
                let row = &f.planes[0];
                let ls = f.linesize[0] as usize;
                let o = cy as usize * ls + cx as usize * 4;
                (row[o + 1] as i32, row[o + 3] as i32)
            }
            ff::PF_UYVY422 => {
                let row = &f.planes[0];
                let ls = f.linesize[0] as usize;
                let o = cy as usize * ls + cx as usize * 4;
                (row[o] as i32, row[o + 2] as i32)
            }
            ff::PF_GRAY8 => (128, 128),
            _ => {
                let ls_u = f.linesize[1] as usize;
                let step = if self.ten_bit { 2 } else { 1 };
                let ou = cy as usize * ls_u + cx as usize * step;
                let ls_v = f.linesize[2] as usize;
                let ov = cy as usize * ls_v + cx as usize * step;
                (
                    self.get(&f.planes[1], ou),
                    self.get(&f.planes[2], ov),
                )
            }
        }
    }

    fn bilinear(&self, x: f32, y: f32) -> (i32, i32, i32) {
        let x0 = x.floor() as i32;
        let y0 = y.floor() as i32;
        let fx = x - x0 as f32;
        let fy = y - y0 as f32;
        let lerp = |a: i32, b: i32, c: i32, d: i32| -> i32 {
            let top = a as f32 + (b as f32 - a as f32) * fx;
            let bot = c as f32 + (d as f32 - c as f32) * fx;
            (top + (bot - top) * fy).round() as i32
        };
        let yy = lerp(
            self.luma(x0, y0),
            self.luma(x0 + 1, y0),
            self.luma(x0, y0 + 1),
            self.luma(x0 + 1, y0 + 1),
        );
        // Chroma sample positions are in frame pixels; bilinear over the
        // four neighboring frame pixels approximates chroma filtering well.
        let (u00, v00) = self.chroma(x0, y0);
        let (u10, v10) = self.chroma(x0 + 1, y0);
        let (u01, v01) = self.chroma(x0, y0 + 1);
        let (u11, v11) = self.chroma(x0 + 1, y0 + 1);
        (yy, lerp(u00, u10, u01, u11), lerp(v00, v10, v01, v11))
    }
}

pub fn subsample(fmt: i32) -> (i32, i32) {
    match fmt {
        ff::PF_YUV420P | ff::PF_YUVJ420P | ff::PF_YUV420P10LE | ff::PF_NV12 | ff::PF_NV21
        | ff::PF_P010LE | ff::PF_YUVA420P => (2, 2),
        ff::PF_YUYV422 | ff::PF_UYVY422 | ff::PF_YUV422P | ff::PF_YUVJ422P => (2, 1),
        _ => (1, 1),
    }
}

/// Convert a frame through `view` into RGB888 (row-major, dst_w*dst_h*3).
/// Destination pixel (dx, dy) samples the view source rect at
/// proportional position, with rotation applied to the source rect.
pub fn convert(
    frame: &VideoFrameData,
    view: &View,
    dst_w: i32,
    dst_h: i32,
    out: &mut Vec<u8>,
) {
    out.clear();
    out.resize((dst_w.max(0) * dst_h.max(0) * 3) as usize, 0);
    if dst_w <= 0 || dst_h <= 0 {
        return;
    }
    let fw = frame.width as f32;
    let fh = frame.height as f32;
    let fmt = frame.format;
    let ten_bit = fmt == ff::PF_YUV420P10LE || fmt == ff::PF_P010LE;
    let s = Sampler { f: frame, fmt, ten_bit };

    // Fast path: identity view, no rotation, 1:1 size.
    let identity = view.rotation == 0
        && view.src_x == 0.0
        && view.src_y == 0.0
        && (view.src_w - fw).abs() < 0.01
        && (view.src_h - fh).abs() < 0.01
        && dst_w as f32 == fw
        && dst_h as f32 == fh;

    let rot = ((view.rotation % 360) + 360) % 360;
    for dy in 0..dst_h {
        for dx in 0..dst_w {
            let (sx, sy) = if identity {
                (dx as f32, dy as f32)
            } else {
                let u = (dx as f32 + 0.5) / dst_w as f32;
                let v = (dy as f32 + 0.5) / dst_h as f32;
                // View rect is in display (post-rotation) source coords.
                let (sw2, sh2) = display_size(frame, rot);
                let px = view.src_x + u * view.src_w;
                let py = view.src_y + v * view.src_h;
                let _ = (sw2, sh2);
                unrotate(px, py, frame, rot)
            };
            let o = (dy as usize * dst_w as usize + dx as usize) * 3;
            if fmt == ff::PF_RGB24 || fmt == ff::PF_BGR24 {
                let rgb = sample_packed(&s, sx, sy);
                out[o] = rgb.0;
                out[o + 1] = rgb.1;
                out[o + 2] = rgb.2;
            } else if fmt == ff::PF_GRAY8 {
                let g = bilinear_gray(&s, sx, sy);
                out[o] = g;
                out[o + 1] = g;
                out[o + 2] = g;
            } else {
                let (yy, uu, vv) = if identity {
                    let (u, v) = s.chroma(sx as i32, sy as i32);
                    (s.luma(sx as i32, sy as i32), u, v)
                } else {
                    s.bilinear(sx, sy)
                };
                let (r, g, b) = yuv_to_rgb(yy, uu, vv, view.bt709, view.full_range);
                out[o] = r;
                out[o + 1] = g;
                out[o + 2] = b;
            }
        }
    }
}

fn bilinear_gray(s: &Sampler, x: f32, y: f32) -> u8 {
    let x0 = x.floor() as i32;
    let y0 = y.floor() as i32;
    let fx = x - x0 as f32;
    let fy = y - y0 as f32;
    let a = s.luma(x0, y0) as f32;
    let b = s.luma(x0 + 1, y0) as f32;
    let c = s.luma(x0, y0 + 1) as f32;
    let d = s.luma(x0 + 1, y0 + 1) as f32;
    let top = a + (b - a) * fx;
    let bot = c + (d - c) * fx;
    clamp255((top + (bot - top) * fy).round() as i32)
}

fn sample_packed(s: &Sampler, x: f32, y: f32) -> (u8, u8, u8) {
    // Nearest-pixel fetch for packed RGB (rare for video; keep simple).
    let f = s.f;
    let xi = (x.round() as i32).clamp(0, f.width as i32 - 1) as usize;
    let yi = (y.round() as i32).clamp(0, f.height as i32 - 1) as usize;
    let ls = f.linesize[0] as usize;
    let o = yi * ls + xi * 3;
    let p = &f.planes[0];
    if s.fmt == ff::PF_BGR24 {
        (p[o + 2], p[o + 1], p[o])
    } else {
        (p[o], p[o + 1], p[o + 2])
    }
}

/// Display-space dimensions (after rotation).
pub fn display_size(frame: &VideoFrameData, rotation: i32) -> (f32, f32) {
    let rot = ((rotation % 360) + 360) % 360;
    if rot == 90 || rot == 270 {
        (frame.height as f32, frame.width as f32)
    } else {
        (frame.width as f32, frame.height as f32)
    }
}

fn unrotate(px: f32, py: f32, frame: &VideoFrameData, rot: i32) -> (f32, f32) {
    // Map display coords back to coded-frame coords.
    let w = frame.width as f32;
    let h = frame.height as f32;
    match rot {
        90 => (py, h - 1.0 - px),
        180 => (w - 1.0 - px, h - 1.0 - py),
        270 => (w - 1.0 - py, px),
        _ => (px, py),
    }
}
