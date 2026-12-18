//! YUV/packed → RGB888 conversion.
//!
//! Fast fixed-point path for the common 8-bit 4:2:0 formats
//! (YUV420P/YUVJ420P/NV12/NV21) at rotation 0: identity views use
//! nearest luma + shared chroma per 2×2 block; fit/zoom/pan views use
//! precomputed fixed-point x maps and bilinear sampling. Large outputs
//! are split across scoped worker threads, and the output Vec is
//! reused without a per-frame zero-fill.
//!
//! Packed/10-bit/rotated formats keep the floating-point bilinear
//! fallback.

use crate::ff;
use crate::video::VideoFrameData;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::OnceLock;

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

#[inline(always)]
fn clamp8(v: i32) -> u8 {
    if v < 0 {
        0
    } else if v > 255 {
        255
    } else {
        v as u8
    }
}

#[inline]
fn yuv_to_rgb(y: i32, u: i32, v: i32, bt709: bool, full: bool) -> (u8, u8, u8) {
    let (yy, uu, vv) = if full {
        (y, u - 128, v - 128)
    } else {
        (((y - 16) * 255) / 219, ((u - 128) * 255) / 224, ((v - 128) * 255) / 224)
    };
    let (r, g, b) = if bt709 {
        let r = yy + ((359 * vv) >> 8);
        let g = yy - ((88 * uu + 183 * vv) >> 8);
        let b = yy + ((454 * uu) >> 8);
        (r, g, b)
    } else {
        let r = yy + ((359 * vv) >> 8);
        let g = yy - ((88 * uu + 182 * vv) >> 8);
        let b = yy + ((454 * uu) >> 8);
        (r, g, b)
    };
    (clamp255(r), clamp255(g), clamp255(b))
}

struct Luts {
    yl: [i32; 256],
    rv: [i32; 256],
    gu: [i32; 256],
    gv: [i32; 256],
    bu: [i32; 256],
}

fn build_luts(bt709: bool, full: bool) -> Luts {
    let mut l = Luts {
        yl: [0; 256],
        rv: [0; 256],
        gu: [0; 256],
        gv: [0; 256],
        bu: [0; 256],
    };
    let kv = if bt709 { 183 } else { 182 };
    for i in 0..256 {
        let ii = i as i32;
        let y = if full {
            ii
        } else {
            (((ii - 16) * 255) / 219).clamp(0, 255)
        };
        let u = if full {
            ii - 128
        } else {
            ((ii - 128) * 255) / 224
        };
        let v = if full {
            ii - 128
        } else {
            ((ii - 128) * 255) / 224
        };
        l.yl[i] = y;
        l.rv[i] = (359 * v) >> 8;
        l.gu[i] = (88 * u) >> 8;
        l.gv[i] = (kv * v) >> 8;
        l.bu[i] = (454 * u) >> 8;
    }
    l
}

struct XMap {
    x0: Vec<u32>,
    x1: Vec<u32>,
    wx: Vec<i32>,
}

fn build_xmap(
    src_start: f32,
    src_len: f32,
    dst_w: usize,
    src_max: usize,
    chroma_half: bool,
) -> XMap {
    let mut x0 = Vec::with_capacity(dst_w);
    let mut x1 = Vec::with_capacity(dst_w);
    let mut wx = Vec::with_capacity(dst_w);
    let max_idx = (src_max.max(1) - 1) as f32;
    let inv = src_len / dst_w as f32;
    for dx in 0..dst_w {
        let mut sx = src_start + (dx as f32 + 0.5) * inv;
        if chroma_half {
            sx *= 0.5;
        }
        let sx = sx.clamp(0.0, max_idx);
        let i0 = sx.floor() as usize;
        let i1 = (i0 + 1).min(src_max.saturating_sub(1));
        let fx = sx - i0 as f32;
        let w = ((fx * 256.0) + 0.5) as i32;
        x0.push(i0 as u32);
        x1.push(i1 as u32);
        wx.push(w.clamp(0, 256));
    }
    XMap { x0, x1, wx }
}

/// Run `f` per row range, splitting large frames over several scoped
/// workers. Rows are claimed dynamically in small chunks so big.LITTLE
/// cores (2×A76 + 6×A55 on the device) stay balanced instead of one slow
/// worker holding up a static partition.
fn parallel_rows<F>(dst_w: usize, dst_h: usize, out: &mut [u8], f: &F)
where
    F: Fn(usize, usize, &mut [u8]) + Sync,
{
    let row_bytes = dst_w * 3;
    let pixels = (dst_w as u64) * (dst_h as u64);
    if pixels < 180_000 || dst_h < 16 {
        for dy in 0..dst_h {
            let start = dy * row_bytes;
            f(dy, dy + 1, &mut out[start..start + row_bytes]);
        }
        return;
    }
    static THREADS: OnceLock<usize> = OnceLock::new();
    let threads = *THREADS.get_or_init(|| {
        // Leave room for the decoder, audio thread and the UI thread:
        // the device exposes 6 usable CPUs (available_parallelism),
        // so 4 conversion workers keep all four stages concurrent.
        std::thread::available_parallelism()
            .map(|n| n.get().saturating_sub(2))
            .unwrap_or(4)
            .clamp(2, 6)
    });
    let chunk_rows = if dst_h > 320 { 8 } else { 4 };
    let next = AtomicUsize::new(0);
    let base = out.as_mut_ptr() as usize;
    std::thread::scope(|scope| {
        for _ in 0..threads {
            let next = &next;
            scope.spawn(move || loop {
                let y0 = next.fetch_add(chunk_rows, Ordering::Relaxed);
                if y0 >= dst_h {
                    break;
                }
                let y1 = (y0 + chunk_rows).min(dst_h);
                // Safety: worker chunks are disjoint row ranges claimed
                // atomically from the single output slice.
                let chunk = unsafe {
                    std::slice::from_raw_parts_mut(
                        (base as *mut u8).add(y0 * row_bytes),
                        (y1 - y0) * row_bytes,
                    )
                };
                f(y0, y1, chunk);
            });
        }
    });
}

fn fast_planar(
    frame: &VideoFrameData,
    view: &View,
    dst_w: usize,
    dst_h: usize,
    out: &mut [u8],
    luts: &Luts,
) {
    let w = frame.width as usize;
    let h = frame.height as usize;
    let cw = if frame.plane_w[1] > 0 {
        frame.plane_w[1] as usize
    } else {
        (w + 1) / 2
    };
    let ch = if frame.plane_h[1] > 0 {
        frame.plane_h[1] as usize
    } else {
        (h + 1) / 2
    };
    let ls0 = frame.linesize[0] as usize;
    let ls1 = frame.linesize[1] as usize;
    let ls2 = frame.linesize[2] as usize;
    let yp = &frame.planes[0];
    let up = &frame.planes[1];
    let vp = &frame.planes[2];
    let identity = view.src_x.abs() < 0.01
        && view.src_y.abs() < 0.01
        && (view.src_w - w as f32).abs() < 0.01
        && (view.src_h - h as f32).abs() < 0.01
        && dst_w == w
        && dst_h == h;

    if identity {
        let proc = |ys: usize, ye: usize, chunk: &mut [u8]| {
            let row_bytes = w * 3;
            let yp = yp.as_ptr();
            let up = up.as_ptr();
            let vp = vp.as_ptr();
            for dy in ys..ye {
                unsafe {
                    let lrow = yp.add(dy * ls0);
                    let urow = up.add((dy >> 1) * ls1);
                    let vrow = vp.add((dy >> 1) * ls2);
                    let orow = chunk.as_mut_ptr().add((dy - ys) * row_bytes);
                    let mut x = 0usize;
                    let mut o = 0usize;
                    while x < w {
                        let ci = x >> 1;
                        if ci >= cw {
                            break;
                        }
                        let u = *urow.add(ci) as usize;
                        let v = *vrow.add(ci) as usize;
                        let rv = *luts.rv.get_unchecked(v);
                        let gu = *luts.gu.get_unchecked(u);
                        let gv = *luts.gv.get_unchecked(v);
                        let bu = *luts.bu.get_unchecked(u);
                        let yv = *luts.yl.get_unchecked(*lrow.add(x) as usize);
                        *orow.add(o) = clamp8(yv + rv);
                        *orow.add(o + 1) = clamp8(yv - gu - gv);
                        *orow.add(o + 2) = clamp8(yv + bu);
                        if x + 1 < w {
                            let yv2 =
                                *luts.yl.get_unchecked(*lrow.add(x + 1) as usize);
                            *orow.add(o + 3) = clamp8(yv2 + rv);
                            *orow.add(o + 4) = clamp8(yv2 - gu - gv);
                            *orow.add(o + 5) = clamp8(yv2 + bu);
                        }
                        x += 2;
                        o += 6;
                    }
                }
            }
        };
        parallel_rows(w, h, out, &proc);
        return;
    }

    let xm = build_xmap(view.src_x, view.src_w, dst_w, w, false);
    let cxm = build_xmap(view.src_x, view.src_w, dst_w, cw, true);
    let proc = |ys: usize, ye: usize, chunk: &mut [u8]| {
        let row_bytes = dst_w * 3;
        let sy_step = view.src_h / dst_h as f32;
        let csy_step = sy_step * 0.5;
        let cy_base = view.src_y * 0.5;
        let x0p = xm.x0.as_ptr();
        let x1p = xm.x1.as_ptr();
        let wxp = xm.wx.as_ptr();
        let cx0p = cxm.x0.as_ptr();
        let cx1p = cxm.x1.as_ptr();
        let cwxp = cxm.wx.as_ptr();
        let ylp = luts.yl.as_ptr();
        let rvp = luts.rv.as_ptr();
        let gup = luts.gu.as_ptr();
        let gvp = luts.gv.as_ptr();
        let bup = luts.bu.as_ptr();
        let yp = yp.as_ptr();
        let up = up.as_ptr();
        let vp = vp.as_ptr();
        // Chroma is already half-resolution: use nearest chroma while
        // fitting/downscaling, bilinear only when pinch-zoomed in.
        let chroma_linear = (w as f32 / view.src_w.max(0.001)) > 1.25
            || (h as f32 / view.src_h.max(0.001)) > 1.25;
        for dy in ys..ye {
            let sy = (view.src_y + (dy as f32 + 0.5) * sy_step)
                .clamp(0.0, (h - 1) as f32);
            let y0 = sy.floor() as usize;
            let y1 = (y0 + 1).min(h - 1);
            let wy1 = ((((sy - y0 as f32) * 256.0) + 0.5) as i32).clamp(0, 256);
            let wy0 = 256 - wy1;

            let csy = (cy_base + (dy as f32 + 0.5) * csy_step)
                .clamp(0.0, (ch - 1) as f32);
            let cy0 = csy.floor() as usize;
            let cy1 = (cy0 + 1).min(ch - 1);
            let cwy1 = ((((csy - cy0 as f32) * 256.0) + 0.5) as i32).clamp(0, 256);
            let cwy0 = 256 - cwy1;

            unsafe {
                let lrow0 = yp.add(y0 * ls0);
                let lrow1 = yp.add(y1 * ls0);
                let urow0 = up.add(cy0 * ls1);
                let urow1 = up.add(cy1 * ls1);
                let vrow0 = vp.add(cy0 * ls2);
                let vrow1 = vp.add(cy1 * ls2);
                let orow = chunk.as_mut_ptr().add((dy - ys) * row_bytes);
                let mut o = 0usize;
                for dx in 0..dst_w {
                    let ax = *x0p.add(dx) as usize;
                    let bx = *x1p.add(dx) as usize;
                    let wx1 = *wxp.add(dx);
                    let wx0 = 256 - wx1;
                    let top = (*lrow0.add(ax) as i32) * wx0
                        + (*lrow0.add(bx) as i32) * wx1;
                    let bot = (*lrow1.add(ax) as i32) * wx0
                        + (*lrow1.add(bx) as i32) * wx1;
                    let yv = ((top * wy0 + bot * wy1) >> 16).clamp(0, 255) as usize;

                    let cax = *cx0p.add(dx) as usize;
                    let cbx = *cx1p.add(dx) as usize;
                    let cwx1 = *cwxp.add(dx);
                    let (uv, vv) = if chroma_linear {
                        let cwx0 = 256 - cwx1;
                        let utop = (*urow0.add(cax) as i32) * cwx0
                            + (*urow0.add(cbx) as i32) * cwx1;
                        let ubot = (*urow1.add(cax) as i32) * cwx0
                            + (*urow1.add(cbx) as i32) * cwx1;
                        let vtop = (*vrow0.add(cax) as i32) * cwx0
                            + (*vrow0.add(cbx) as i32) * cwx1;
                        let vbot = (*vrow1.add(cax) as i32) * cwx0
                            + (*vrow1.add(cbx) as i32) * cwx1;
                        (
                            ((utop * cwy0 + ubot * cwy1) >> 16).clamp(0, 255)
                                as usize,
                            ((vtop * cwy0 + vbot * cwy1) >> 16).clamp(0, 255)
                                as usize,
                        )
                    } else {
                        let ci = if cwx1 >= 128 { cbx } else { cax };
                        let (ur, vr) = if cwy1 >= 128 {
                            (urow1, vrow1)
                        } else {
                            (urow0, vrow0)
                        };
                        (
                            *ur.add(ci) as usize,
                            *vr.add(ci) as usize,
                        )
                    };

                    let yy = *ylp.add(yv);
                    *orow.add(o) = clamp8(yy + *rvp.add(vv));
                    *orow.add(o + 1) =
                        clamp8(yy - *gup.add(uv) - *gvp.add(vv));
                    *orow.add(o + 2) = clamp8(yy + *bup.add(uv));
                    o += 3;
                }
            }
        }
    };
    parallel_rows(dst_w, dst_h, out, &proc);
}

fn fast_nv(
    frame: &VideoFrameData,
    view: &View,
    dst_w: usize,
    dst_h: usize,
    out: &mut [u8],
    luts: &Luts,
    swap_uv: bool,
) {
    let w = frame.width as usize;
    let h = frame.height as usize;
    let cw = (w + 1) / 2;
    let ch = (h + 1) / 2;
    let ls0 = frame.linesize[0] as usize;
    let ls1 = frame.linesize[1] as usize;
    let yp = &frame.planes[0];
    let cp = &frame.planes[1];
    let identity = view.src_x.abs() < 0.01
        && view.src_y.abs() < 0.01
        && (view.src_w - w as f32).abs() < 0.01
        && (view.src_h - h as f32).abs() < 0.01
        && dst_w == w
        && dst_h == h;

    if identity {
        let proc = |ys: usize, ye: usize, chunk: &mut [u8]| {
            let row_bytes = w * 3;
            let yp = yp.as_ptr();
            let cp = cp.as_ptr();
            for dy in ys..ye {
                unsafe {
                    let lrow = yp.add(dy * ls0);
                    let crow = cp.add((dy >> 1) * ls1);
                    let orow = chunk.as_mut_ptr().add((dy - ys) * row_bytes);
                    let mut x = 0usize;
                    let mut o = 0usize;
                    while x < w {
                        let ci = x >> 1;
                        if ci >= cw {
                            break;
                        }
                        let a = *crow.add(ci * 2) as usize;
                        let b = *crow.add(ci * 2 + 1) as usize;
                        let (u, v) = if swap_uv { (b, a) } else { (a, b) };
                        let rv = *luts.rv.get_unchecked(v);
                        let gu = *luts.gu.get_unchecked(u);
                        let gv = *luts.gv.get_unchecked(v);
                        let bu = *luts.bu.get_unchecked(u);
                        let yv = *luts.yl.get_unchecked(*lrow.add(x) as usize);
                        *orow.add(o) = clamp8(yv + rv);
                        *orow.add(o + 1) = clamp8(yv - gu - gv);
                        *orow.add(o + 2) = clamp8(yv + bu);
                        if x + 1 < w {
                            let yv2 =
                                *luts.yl.get_unchecked(*lrow.add(x + 1) as usize);
                            *orow.add(o + 3) = clamp8(yv2 + rv);
                            *orow.add(o + 4) = clamp8(yv2 - gu - gv);
                            *orow.add(o + 5) = clamp8(yv2 + bu);
                        }
                        x += 2;
                        o += 6;
                    }
                }
            }
        };
        parallel_rows(w, h, out, &proc);
        return;
    }

    let xm = build_xmap(view.src_x, view.src_w, dst_w, w, false);
    let cxm = build_xmap(view.src_x, view.src_w, dst_w, cw, true);
    let proc = |ys: usize, ye: usize, chunk: &mut [u8]| {
        let row_bytes = dst_w * 3;
        let sy_step = view.src_h / dst_h as f32;
        let csy_step = sy_step * 0.5;
        let cy_base = view.src_y * 0.5;
        let x0p = xm.x0.as_ptr();
        let x1p = xm.x1.as_ptr();
        let wxp = xm.wx.as_ptr();
        let cx0p = cxm.x0.as_ptr();
        let cx1p = cxm.x1.as_ptr();
        let cwxp = cxm.wx.as_ptr();
        let ylp = luts.yl.as_ptr();
        let rvp = luts.rv.as_ptr();
        let gup = luts.gu.as_ptr();
        let gvp = luts.gv.as_ptr();
        let bup = luts.bu.as_ptr();
        let yp = yp.as_ptr();
        let cp = cp.as_ptr();
        let chroma_linear = (w as f32 / view.src_w.max(0.001)) > 1.25
            || (h as f32 / view.src_h.max(0.001)) > 1.25;
        for dy in ys..ye {
            let sy = (view.src_y + (dy as f32 + 0.5) * sy_step)
                .clamp(0.0, (h - 1) as f32);
            let y0 = sy.floor() as usize;
            let y1 = (y0 + 1).min(h - 1);
            let wy1 = ((((sy - y0 as f32) * 256.0) + 0.5) as i32).clamp(0, 256);
            let wy0 = 256 - wy1;

            let csy = (cy_base + (dy as f32 + 0.5) * csy_step)
                .clamp(0.0, (ch - 1) as f32);
            let cy0 = csy.floor() as usize;
            let cy1 = (cy0 + 1).min(ch - 1);
            let cwy1 = ((((csy - cy0 as f32) * 256.0) + 0.5) as i32).clamp(0, 256);
            let cwy0 = 256 - cwy1;

            unsafe {
                let lrow0 = yp.add(y0 * ls0);
                let lrow1 = yp.add(y1 * ls0);
                let crow0 = cp.add(cy0 * ls1);
                let crow1 = cp.add(cy1 * ls1);
                let orow = chunk.as_mut_ptr().add((dy - ys) * row_bytes);
                let mut o = 0usize;
                for dx in 0..dst_w {
                    let ax = *x0p.add(dx) as usize;
                    let bx = *x1p.add(dx) as usize;
                    let wx1 = *wxp.add(dx);
                    let wx0 = 256 - wx1;
                    let top = (*lrow0.add(ax) as i32) * wx0
                        + (*lrow0.add(bx) as i32) * wx1;
                    let bot = (*lrow1.add(ax) as i32) * wx0
                        + (*lrow1.add(bx) as i32) * wx1;
                    let yv = ((top * wy0 + bot * wy1) >> 16).clamp(0, 255) as usize;

                    let cax = *cx0p.add(dx) as usize;
                    let cbx = *cx1p.add(dx) as usize;
                    let cwx1 = *cwxp.add(dx);
                    let (uv, vv) = if chroma_linear {
                        let cwx0 = 256 - cwx1;
                        let p00 = cax * 2;
                        let p10 = cbx * 2;
                        let (mut u00, mut v00) =
                            (*crow0.add(p00) as i32, *crow0.add(p00 + 1) as i32);
                        let (mut u10, mut v10) =
                            (*crow0.add(p10) as i32, *crow0.add(p10 + 1) as i32);
                        let (mut u01, mut v01) =
                            (*crow1.add(p00) as i32, *crow1.add(p00 + 1) as i32);
                        let (mut u11, mut v11) =
                            (*crow1.add(p10) as i32, *crow1.add(p10 + 1) as i32);
                        if swap_uv {
                            std::mem::swap(&mut u00, &mut v00);
                            std::mem::swap(&mut u10, &mut v10);
                            std::mem::swap(&mut u01, &mut v01);
                            std::mem::swap(&mut u11, &mut v11);
                        }
                        let utop = u00 * cwx0 + u10 * cwx1;
                        let ubot = u01 * cwx0 + u11 * cwx1;
                        let vtop = v00 * cwx0 + v10 * cwx1;
                        let vbot = v01 * cwx0 + v11 * cwx1;
                        (
                            ((utop * cwy0 + ubot * cwy1) >> 16).clamp(0, 255)
                                as usize,
                            ((vtop * cwy0 + vbot * cwy1) >> 16).clamp(0, 255)
                                as usize,
                        )
                    } else {
                        let ci = if cwx1 >= 128 { cbx } else { cax };
                        let row = if cwy1 >= 128 { crow1 } else { crow0 };
                        let p = ci * 2;
                        let a = *row.add(p) as usize;
                        let b = *row.add(p + 1) as usize;
                        if swap_uv {
                            (b, a)
                        } else {
                            (a, b)
                        }
                    };

                    let yy = *ylp.add(yv);
                    *orow.add(o) = clamp8(yy + *rvp.add(vv));
                    *orow.add(o + 1) =
                        clamp8(yy - *gup.add(uv) - *gvp.add(vv));
                    *orow.add(o + 2) = clamp8(yy + *bup.add(uv));
                    o += 3;
                }
            }
        }
    };
    parallel_rows(dst_w, dst_h, out, &proc);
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
            ff::PF_RGB24 | ff::PF_BGR24 => 0,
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
                (self.get(&f.planes[1], ou), self.get(&f.planes[2], ov))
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
pub fn convert(
    frame: &VideoFrameData,
    view: &View,
    dst_w: i32,
    dst_h: i32,
    out: &mut Vec<u8>,
) {
    if dst_w <= 0 || dst_h <= 0 {
        out.clear();
        return;
    }
    let dw = dst_w as usize;
    let dh = dst_h as usize;
    let need = dw * dh * 3;
    if out.len() != need {
        out.resize(need, 0);
    }

    let fmt = frame.format;
    let rot = ((view.rotation % 360) + 360) % 360;
    let fast = rot == 0
        && (fmt == ff::PF_YUV420P
            || fmt == ff::PF_YUVJ420P
            || fmt == ff::PF_NV12
            || fmt == ff::PF_NV21);
    if fast && frame.width > 0 && frame.height > 0 {
        let luts = build_luts(view.bt709, view.full_range);
        match fmt {
            ff::PF_NV12 => fast_nv(frame, view, dw, dh, out, &luts, false),
            ff::PF_NV21 => fast_nv(frame, view, dw, dh, out, &luts, true),
            _ => fast_planar(frame, view, dw, dh, out, &luts),
        }
        return;
    }

    // General fallback (packed, 10-bit, rotated). Every output pixel is
    // written, so no zero-fill is required.
    let fw = frame.width as f32;
    let fh = frame.height as f32;
    let ten_bit = fmt == ff::PF_YUV420P10LE || fmt == ff::PF_P010LE;
    let s = Sampler { f: frame, fmt, ten_bit };
    let identity = rot == 0
        && view.src_x == 0.0
        && view.src_y == 0.0
        && (view.src_w - fw).abs() < 0.01
        && (view.src_h - fh).abs() < 0.01
        && dst_w as f32 == fw
        && dst_h as f32 == fh;
    for dy in 0..dst_h {
        for dx in 0..dst_w {
            let (sx, sy) = if identity {
                (dx as f32, dy as f32)
            } else {
                let u = (dx as f32 + 0.5) / dst_w as f32;
                let v = (dy as f32 + 0.5) / dst_h as f32;
                let px = view.src_x + u * view.src_w;
                let py = view.src_y + v * view.src_h;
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
    let w = frame.width as f32;
    let h = frame.height as f32;
    match rot {
        90 => (py, h - 1.0 - px),
        180 => (w - 1.0 - px, h - 1.0 - py),
        270 => (w - 1.0 - py, px),
        _ => (px, py),
    }
}
