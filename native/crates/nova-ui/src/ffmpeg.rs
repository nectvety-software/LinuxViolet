//! FFmpeg 9 (libavcodec + libavformat) through `dlopen`: JPEG stills and
//! MP4 (MPEG-4 Part 2) video for the camera app.
//!
//! The image already ships this exact runtime for the media players
//! (`/usr/lib/ffmpeg` in the initramfs, bind-mounted at `/opt/ffmpeg/lib`
//! when present), so the camera app adds no new dependency and no Alpine
//! tooling. The struct layouts come from the vendored bindgen output in
//! `ffmpeg_sys.rs` (generated from the same FFmpeg 9 headers the media
//! stack uses); function pointers are resolved with `dlsym`.
//!
//! Static musl cannot `dlopen`, so `novacam` is linked dynamically against
//! the musl loader already staged in the initramfs.

#![allow(non_camel_case_types, non_upper_case_globals, dead_code)]

use std::ffi::{c_char, c_int, c_void, CString};
use std::ptr;
use std::sync::OnceLock;

#[path = "ffmpeg_sys.rs"]
pub mod sys;

use sys::*;

// ---------- dlopen plumbing ----------

extern "C" {
    fn dlopen(filename: *const c_char, flag: c_int) -> *mut c_void;
    fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
}

const RTLD_LAZY: c_int = 1;
const RTLD_NOW: c_int = 2;
const RTLD_GLOBAL: c_int = 0x100;

const AVERROR_EAGAIN: c_int = -11;
const AVERROR_EOF: c_int = -0x2046_4F45;

const AV_CODEC_FLAG_QSCALE: c_int = 1 << 1;
const AV_CODEC_FLAG_GLOBAL_HEADER: c_int = 1 << 22;
const AVIO_FLAG_WRITE: c_int = 2;
const FF_QP2LAMBDA: c_int = 118;

const PF_YUV420P: c_int = AVPixelFormat_AV_PIX_FMT_YUV420P;
const PF_YUVJ420P: c_int = AVPixelFormat_AV_PIX_FMT_YUVJ420P;
const PF_YUV422P: c_int = AVPixelFormat_AV_PIX_FMT_YUV422P;
const PF_YUVJ422P: c_int = AVPixelFormat_AV_PIX_FMT_YUVJ422P;
const PF_YUV444P: c_int = AVPixelFormat_AV_PIX_FMT_YUV444P;
const PF_YUVJ444P: c_int = AVPixelFormat_AV_PIX_FMT_YUVJ444P;

fn dlsym_req(handle: *mut c_void, name: &str) -> Result<*mut c_void, String> {
    let cname = CString::new(name).unwrap();
    let p = unsafe { dlsym(handle, cname.as_ptr()) };
    if p.is_null() {
        Err(format!("dlsym {name}"))
    } else {
        Ok(p)
    }
}

macro_rules! load_sym {
    ($ty:ty, $name:expr, $handle:expr) => {{
        let p = dlsym_req($handle, $name)?;
        unsafe { std::mem::transmute::<*mut c_void, $ty>(p) }
    }};
}

type AvcodecFindCodecByNameFn = unsafe extern "C" fn(*const c_char) -> *const AVCodec;
type AvcodecAllocContext3Fn = unsafe extern "C" fn(*const AVCodec) -> *mut AVCodecContext;
type AvcodecOpen2Fn =
    unsafe extern "C" fn(*mut AVCodecContext, *const AVCodec, *mut *mut AVDictionary) -> c_int;
type AvcodecSendFrameFn =
    unsafe extern "C" fn(*mut AVCodecContext, *const AVFrame) -> c_int;
type AvcodecReceivePacketFn =
    unsafe extern "C" fn(*mut AVCodecContext, *mut AVPacket) -> c_int;
type AvcodecSendPacketFn =
    unsafe extern "C" fn(*mut AVCodecContext, *const AVPacket) -> c_int;
type AvcodecReceiveFrameFn =
    unsafe extern "C" fn(*mut AVCodecContext, *mut AVFrame) -> c_int;
type AvcodecFreeContextFn = unsafe extern "C" fn(*mut *mut AVCodecContext);
type AvFrameAllocFn = unsafe extern "C" fn() -> *mut AVFrame;
type AvFrameFreeFn = unsafe extern "C" fn(*mut *mut AVFrame);
type AvFrameUnrefFn = unsafe extern "C" fn(*mut AVFrame);
type AvFrameGetBufferFn = unsafe extern "C" fn(*mut AVFrame, c_int) -> c_int;
type AvFrameMakeWritableFn = unsafe extern "C" fn(*mut AVFrame) -> c_int;
type AvPacketAllocFn = unsafe extern "C" fn() -> *mut AVPacket;
type AvPacketFreeFn = unsafe extern "C" fn(*mut *mut AVPacket);
type AvPacketUnrefFn = unsafe extern "C" fn(*mut AVPacket);
type AvPacketRescaleTsFn =
    unsafe extern "C" fn(*mut AVPacket, AVRational, AVRational);
type AvformatAllocOutputContext2Fn = unsafe extern "C" fn(
    *mut *mut AVFormatContext,
    *const AVOutputFormat,
    *const c_char,
    *const c_char,
) -> c_int;
type AvformatNewStreamFn =
    unsafe extern "C" fn(*mut AVFormatContext, *const AVCodec) -> *mut AVStream;
type AvcodecParametersFromContextFn =
    unsafe extern "C" fn(*mut AVCodecParameters, *const AVCodecContext) -> c_int;
type AvioOpenFn = unsafe extern "C" fn(*mut *mut AVIOContext, *const c_char, c_int) -> c_int;
type AvioClosepFn = unsafe extern "C" fn(*mut *mut AVIOContext) -> c_int;
type AvformatWriteHeaderFn =
    unsafe extern "C" fn(*mut AVFormatContext, *mut *mut AVDictionary) -> c_int;
type AvInterleavedWriteFrameFn =
    unsafe extern "C" fn(*mut AVFormatContext, *mut AVPacket) -> c_int;
type AvWriteTrailerFn = unsafe extern "C" fn(*mut AVFormatContext) -> c_int;
type AvformatFreeContextFn = unsafe extern "C" fn(*mut AVFormatContext);
type AvStrerrorFn = unsafe extern "C" fn(c_int, *mut c_char, usize) -> c_int;

pub struct Ffmpeg {
    #[allow(dead_code)]
    handles: Vec<*mut c_void>,
    avcodec_find_encoder_by_name: AvcodecFindCodecByNameFn,
    avcodec_find_decoder_by_name: AvcodecFindCodecByNameFn,
    avcodec_alloc_context3: AvcodecAllocContext3Fn,
    avcodec_open2: AvcodecOpen2Fn,
    avcodec_send_frame: AvcodecSendFrameFn,
    avcodec_receive_packet: AvcodecReceivePacketFn,
    avcodec_send_packet: AvcodecSendPacketFn,
    avcodec_receive_frame: AvcodecReceiveFrameFn,
    avcodec_free_context: AvcodecFreeContextFn,
    av_frame_alloc: AvFrameAllocFn,
    av_frame_free: AvFrameFreeFn,
    av_frame_unref: AvFrameUnrefFn,
    av_frame_get_buffer: AvFrameGetBufferFn,
    av_frame_make_writable: AvFrameMakeWritableFn,
    av_packet_alloc: AvPacketAllocFn,
    av_packet_free: AvPacketFreeFn,
    av_packet_unref: AvPacketUnrefFn,
    av_packet_rescale_ts: AvPacketRescaleTsFn,
    avformat_alloc_output_context2: AvformatAllocOutputContext2Fn,
    avformat_new_stream: AvformatNewStreamFn,
    avcodec_parameters_from_context: AvcodecParametersFromContextFn,
    avio_open: AvioOpenFn,
    avio_closep: AvioClosepFn,
    avformat_write_header: AvformatWriteHeaderFn,
    av_interleaved_write_frame: AvInterleavedWriteFrameFn,
    av_write_trailer: AvWriteTrailerFn,
    avformat_free_context: AvformatFreeContextFn,
    av_strerror: AvStrerrorFn,
}

// SAFETY: handles and function pointers are process-wide and immutable after
// load; FFmpeg itself is only called from the app's single UI thread.
unsafe impl Send for Ffmpeg {}
unsafe impl Sync for Ffmpeg {}

fn lib_dirs() -> Vec<String> {
    let mut v = Vec::new();
    if let Ok(d) = std::env::var("NOVA_FFMPEG_LIBDIR") {
        if !d.is_empty() {
            v.push(d);
        }
    }
    // Initramfs staging dir first, then the legacy /opt bind mount.
    v.push("/usr/lib/ffmpeg".into());
    v.push("/opt/ffmpeg/lib".into());
    v.push("/usr/lib".into());
    v.push("/lib".into());
    v
}

fn open_lib(names: &[&str]) -> Result<*mut c_void, String> {
    for dir in lib_dirs() {
        for name in names {
            let path = format!("{dir}/{name}");
            let cpath = match CString::new(path) {
                Ok(c) => c,
                Err(_) => continue,
            };
            let h = unsafe { dlopen(cpath.as_ptr(), RTLD_NOW | RTLD_GLOBAL) };
            if !h.is_null() {
                return Ok(h);
            }
            let h = unsafe { dlopen(cpath.as_ptr(), RTLD_LAZY | RTLD_GLOBAL) };
            if !h.is_null() {
                return Ok(h);
            }
        }
    }
    Err(format!(
        "dlopen {} (tried {})",
        names.join("/"),
        lib_dirs().join(",")
    ))
}

static FF: OnceLock<Result<Ffmpeg, String>> = OnceLock::new();

/// Loads the shipped FFmpeg runtime once; `Err` explains what is missing.
pub fn load() -> Result<&'static Ffmpeg, String> {
    FF.get_or_init(|| unsafe { load_inner() })
        .as_ref()
        .map_err(|e| e.clone())
}

unsafe fn load_inner() -> Result<Ffmpeg, String> {
    // Dependency order, RTLD_GLOBAL so later libraries resolve earlier ones
    // (libavcodec NEEDED libswresample.so.7, which is not on the default
    // loader search path: it lives in /usr/lib/ffmpeg next to libavcodec).
    let util = open_lib(&["libavutil.so.61", "libavutil.so"])?;
    let swres = open_lib(&["libswresample.so.7", "libswresample.so"])?;
    let codec = open_lib(&["libavcodec.so.63", "libavcodec.so"])?;
    let fmt = open_lib(&["libavformat.so.63", "libavformat.so"])?;
    let handles = vec![util, swres, codec, fmt];
    let hutil = util;
    let hcodec = codec;
    let hfmt = fmt;
    Ok(Ffmpeg {
        handles,
        avcodec_find_encoder_by_name: load_sym!(
            AvcodecFindCodecByNameFn,
            "avcodec_find_encoder_by_name",
            hcodec
        ),
        avcodec_find_decoder_by_name: load_sym!(
            AvcodecFindCodecByNameFn,
            "avcodec_find_decoder_by_name",
            hcodec
        ),
        avcodec_alloc_context3: load_sym!(AvcodecAllocContext3Fn, "avcodec_alloc_context3", hcodec),
        avcodec_open2: load_sym!(AvcodecOpen2Fn, "avcodec_open2", hcodec),
        avcodec_send_frame: load_sym!(AvcodecSendFrameFn, "avcodec_send_frame", hcodec),
        avcodec_receive_packet: load_sym!(
            AvcodecReceivePacketFn,
            "avcodec_receive_packet",
            hcodec
        ),
        avcodec_send_packet: load_sym!(AvcodecSendPacketFn, "avcodec_send_packet", hcodec),
        avcodec_receive_frame: load_sym!(
            AvcodecReceiveFrameFn,
            "avcodec_receive_frame",
            hcodec
        ),
        avcodec_free_context: load_sym!(AvcodecFreeContextFn, "avcodec_free_context", hcodec),
        av_frame_alloc: load_sym!(AvFrameAllocFn, "av_frame_alloc", hutil),
        av_frame_free: load_sym!(AvFrameFreeFn, "av_frame_free", hutil),
        av_frame_unref: load_sym!(AvFrameUnrefFn, "av_frame_unref", hutil),
        av_frame_get_buffer: load_sym!(AvFrameGetBufferFn, "av_frame_get_buffer", hutil),
        av_frame_make_writable: load_sym!(
            AvFrameMakeWritableFn,
            "av_frame_make_writable",
            hutil
        ),
        av_packet_alloc: load_sym!(AvPacketAllocFn, "av_packet_alloc", hcodec),
        av_packet_free: load_sym!(AvPacketFreeFn, "av_packet_free", hcodec),
        av_packet_unref: load_sym!(AvPacketUnrefFn, "av_packet_unref", hcodec),
        av_packet_rescale_ts: load_sym!(
            AvPacketRescaleTsFn,
            "av_packet_rescale_ts",
            hcodec
        ),
        avformat_alloc_output_context2: load_sym!(
            AvformatAllocOutputContext2Fn,
            "avformat_alloc_output_context2",
            hfmt
        ),
        avformat_new_stream: load_sym!(AvformatNewStreamFn, "avformat_new_stream", hfmt),
        avcodec_parameters_from_context: load_sym!(
            AvcodecParametersFromContextFn,
            "avcodec_parameters_from_context",
            hcodec
        ),
        avio_open: load_sym!(AvioOpenFn, "avio_open", hfmt),
        avio_closep: load_sym!(AvioClosepFn, "avio_closep", hfmt),
        avformat_write_header: load_sym!(
            AvformatWriteHeaderFn,
            "avformat_write_header",
            hfmt
        ),
        av_interleaved_write_frame: load_sym!(
            AvInterleavedWriteFrameFn,
            "av_interleaved_write_frame",
            hfmt
        ),
        av_write_trailer: load_sym!(AvWriteTrailerFn, "av_write_trailer", hfmt),
        avformat_free_context: load_sym!(
            AvformatFreeContextFn,
            "avformat_free_context",
            hfmt
        ),
        av_strerror: load_sym!(AvStrerrorFn, "av_strerror", hutil),
    })
}

fn averr(ff: &Ffmpeg, rc: c_int) -> String {
    let mut buf = [0u8; 160];
    let n = unsafe { (ff.av_strerror)(rc, buf.as_mut_ptr() as *mut c_char, buf.len()) };
    if n < 0 {
        return format!("err {rc}");
    }
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    format!("{} ({rc})", String::from_utf8_lossy(&buf[..end]))
}

// ---------- colour conversion (pure, unit-tested) ----------

#[inline]
fn clamp_u8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

/// Packs packed RGB24 (w*h*3) into planar YUV 4:2:0 with 2x2 chroma
/// averaging. `full_range` selects JPEG/full-swing (BT.601) levels;
/// otherwise limited/studio swing (MPEG video).
pub fn rgb24_to_yuv420(
    rgb: &[u8],
    w: usize,
    h: usize,
    full_range: bool,
) -> Option<(Vec<u8>, Vec<u8>, Vec<u8>)> {
    if w == 0 || h == 0 || w % 2 != 0 || h % 2 != 0 || rgb.len() < w * h * 3 {
        return None;
    }
    let mut y = vec![0u8; w * h];
    let cw = w / 2;
    let ch = h / 2;
    let mut u = vec![0u8; cw * ch];
    let mut v = vec![0u8; cw * ch];
    let (yr, yg, yb, yoff) = if full_range {
        (77, 150, 29, 0)
    } else {
        (66, 129, 25, 16)
    };
    for row in 0..h {
        for col in 0..w {
            let p = (row * w + col) * 3;
            let r = rgb[p] as i32;
            let g = rgb[p + 1] as i32;
            let b = rgb[p + 2] as i32;
            y[row * w + col] = clamp_u8(((yr * r + yg * g + yb * b + 128) >> 8) + yoff);
        }
    }
    for cy in 0..ch {
        for cx in 0..cw {
            // Average the 2x2 block to avoid chroma aliasing.
            let mut rs = 0i32;
            let mut gs = 0i32;
            let mut bs = 0i32;
            for dy in 0..2 {
                for dx in 0..2 {
                    let p = ((cy * 2 + dy) * w + cx * 2 + dx) * 3;
                    rs += rgb[p] as i32;
                    gs += rgb[p + 1] as i32;
                    bs += rgb[p + 2] as i32;
                }
            }
            let (r, g, b) = (rs / 4, gs / 4, bs / 4);
            let (uu, vv) = if full_range {
                (
                    ((-43 * r - 85 * g + 128 * b + 128) >> 8) + 128,
                    ((128 * r - 107 * g - 21 * b + 128) >> 8) + 128,
                )
            } else {
                (
                    ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128,
                    ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128,
                )
            };
            u[cy * cw + cx] = clamp_u8(uu);
            v[cy * cw + cx] = clamp_u8(vv);
        }
    }
    Some((y, u, v))
}

/// Converts planar YUV (4:2:0 / 4:2:2 / 4:4:4) to packed RGB24.
fn yuv_planes_to_rgb(
    yp: &[u8],
    up: &[u8],
    vp: &[u8],
    w: usize,
    h: usize,
    y_stride: usize,
    u_stride: usize,
    v_stride: usize,
    cw: usize,
    ch: usize,
    full_range: bool,
) -> Vec<u8> {
    let mut out = vec![0u8; w * h * 3];
    let yoff = if full_range { 0 } else { 16 };
    let sx = w / cw;
    let sy = h / ch;
    for row in 0..h {
        let cy = (row / sy).min(ch - 1);
        for col in 0..w {
            let cx = (col / sx).min(cw - 1);
            let yv = yp[row * y_stride + col] as i32;
            let uv = up[cy * u_stride + cx] as i32 - 128;
            let vv = vp[cy * v_stride + cx] as i32 - 128;
            let c = if full_range {
                yv
            } else {
                ((yv - yoff) * 298 + 128) >> 8
            };
            let (r, g, b) = if full_range {
                (
                    (c + ((359 * vv) >> 8)),
                    (c - ((88 * uv + 183 * vv) >> 8)),
                    (c + ((454 * uv) >> 8)),
                )
            } else {
                (
                    (c + ((409 * vv + 128) >> 8)),
                    (c - ((100 * uv + 208 * vv + 128) >> 8)),
                    (c + ((516 * uv + 128) >> 8)),
                )
            };
            let p = (row * w + col) * 3;
            out[p] = clamp_u8(r);
            out[p + 1] = clamp_u8(g);
            out[p + 2] = clamp_u8(b);
        }
    }
    out
}

// ---------- frame plane helpers ----------

/// Copies RGB24 into an allocated YUV420P AVFrame's planes.
unsafe fn fill_frame_yuv420(
    frame: *mut AVFrame,
    rgb: &[u8],
    w: usize,
    h: usize,
    full_range: bool,
) -> Result<(), String> {
    let (yy, uu, vv) = rgb24_to_yuv420(rgb, w, h, full_range)
        .ok_or_else(|| format!("bad RGB frame {w}x{h} ({} bytes)", rgb.len()))?;
    let y_dst = (*frame).data[0];
    let u_dst = (*frame).data[1];
    let v_dst = (*frame).data[2];
    if y_dst.is_null() || u_dst.is_null() || v_dst.is_null() {
        return Err("encoder frame has no pixel buffer".into());
    }
    let ls_y = (*frame).linesize[0] as usize;
    let ls_u = (*frame).linesize[1] as usize;
    let ls_v = (*frame).linesize[2] as usize;
    if ls_y < w || ls_u < w / 2 || ls_v < w / 2 {
        return Err(format!(
            "frame linesize too small: {ls_y}/{ls_u}/{ls_v} for {w}x{h}"
        ));
    }
    for row in 0..h {
        ptr::copy_nonoverlapping(
            yy.as_ptr().add(row * w),
            y_dst.add(row * ls_y),
            w,
        );
    }
    let cw = w / 2;
    for row in 0..h / 2 {
        ptr::copy_nonoverlapping(uu.as_ptr().add(row * cw), u_dst.add(row * ls_u), cw);
        ptr::copy_nonoverlapping(vv.as_ptr().add(row * cw), v_dst.add(row * ls_v), cw);
    }
    Ok(())
}

/// Converts a decoded AVFrame (planar YUV, JPEG or video range) to RGB24.
unsafe fn frame_to_rgb24(frame: *mut AVFrame) -> Result<(Vec<u8>, u32, u32), String> {
    let w = (*frame).width as usize;
    let h = (*frame).height as usize;
    if w == 0 || h == 0 {
        return Err("decoded frame has no size".into());
    }
    let fmt = (*frame).format;
    let (full, cw, ch) = match fmt {
        f if f == PF_YUVJ420P => (true, (w + 1) / 2, (h + 1) / 2),
        f if f == PF_YUV420P => (false, (w + 1) / 2, (h + 1) / 2),
        f if f == PF_YUVJ422P => (true, (w + 1) / 2, h),
        f if f == PF_YUV422P => (false, (w + 1) / 2, h),
        f if f == PF_YUVJ444P => (true, w, h),
        f if f == PF_YUV444P => (false, w, h),
        other => return Err(format!("unsupported decoded pixel format {other}")),
    };
    let yp = (*frame).data[0];
    let up = (*frame).data[1];
    let vp = (*frame).data[2];
    if yp.is_null() || up.is_null() || vp.is_null() {
        return Err("decoded frame has no planes".into());
    }
    // The strides are positive for software decoders; guard the slice views.
    let ls_y = (*frame).linesize[0].abs() as usize;
    let ls_u = (*frame).linesize[1].abs() as usize;
    let ls_v = (*frame).linesize[2].abs() as usize;
    let ylen = ls_y * h;
    let ulen = ls_u * ch;
    let vlen = ls_v * ch;
    let ys = std::slice::from_raw_parts(yp, ylen);
    let us = std::slice::from_raw_parts(up, ulen);
    let vs = std::slice::from_raw_parts(vp, vlen);
    let rgb = yuv_planes_to_rgb(ys, us, vs, w, h, ls_y, ls_u, ls_v, cw, ch, full);
    Ok((rgb, w as u32, h as u32))
}

// ---------- JPEG still ----------

/// Encodes packed RGB24 to a JPEG (FFmpeg `mjpeg` encoder, full-range
/// YUVJ420P, quality 2). Width/height are rounded down to even.
#[allow(unused_assignments)]
pub fn encode_jpeg(rgb: &[u8], w: usize, h: usize) -> Result<Vec<u8>, String> {
    let ff = load()?;
    let w = w & !1;
    let h = h & !1;
    if w == 0 || h == 0 {
        return Err("empty image".into());
    }
    if rgb.len() < w * h * 3 {
        return Err(format!("rgb too short: {} < {}", rgb.len(), w * h * 3));
    }
    unsafe {
        let cname = CString::new("mjpeg").unwrap();
        let codec = (ff.avcodec_find_encoder_by_name)(cname.as_ptr());
        if codec.is_null() {
            return Err("FFmpeg encoder 'mjpeg' is not available".into());
        }
        let mut ctx = (ff.avcodec_alloc_context3)(codec);
        if ctx.is_null() {
            return Err("avcodec_alloc_context3 failed".into());
        }
        (*ctx).width = w as c_int;
        (*ctx).height = h as c_int;
        (*ctx).pix_fmt = PF_YUVJ420P;
        (*ctx).time_base = AVRational { num: 1, den: 1 };
        (*ctx).flags |= AV_CODEC_FLAG_QSCALE;
        let rc = (ff.avcodec_open2)(ctx, codec, ptr::null_mut());
        if rc < 0 {
            let e = averr(ff, rc);
            (ff.avcodec_free_context)(&mut ctx);
            return Err(format!("open mjpeg encoder: {e}"));
        }
        let mut frame = (ff.av_frame_alloc)();
        if frame.is_null() {
            (ff.avcodec_free_context)(&mut ctx);
            return Err("av_frame_alloc failed".into());
        }
        (*frame).format = PF_YUVJ420P;
        (*frame).width = w as c_int;
        (*frame).height = h as c_int;
        let mut res: Result<Vec<u8>, String> = Err("no jpeg packet produced".into());
        let rc = (ff.av_frame_get_buffer)(frame, 32);
        if rc < 0 {
            res = Err(format!("frame buffer: {}", averr(ff, rc)));
        } else if let Err(e) = fill_frame_yuv420(frame, rgb, w, h, true) {
            res = Err(e);
        } else {
            (*frame).quality = 2 * FF_QP2LAMBDA;
            (*frame).pts = 0;
            let rc = (ff.avcodec_send_frame)(ctx, frame);
            if rc < 0 {
                res = Err(format!("send_frame: {}", averr(ff, rc)));
            } else {
                let _ = (ff.avcodec_send_frame)(ctx, ptr::null());
                let mut pkt = (ff.av_packet_alloc)();
                if pkt.is_null() {
                    res = Err("av_packet_alloc failed".into());
                } else {
                    let rc = (ff.avcodec_receive_packet)(ctx, pkt);
                    if rc >= 0 {
                        let n = (*pkt).size.max(0) as usize;
                        let data = if n > 0 && !(*pkt).data.is_null() {
                            std::slice::from_raw_parts((*pkt).data, n).to_vec()
                        } else {
                            Vec::new()
                        };
                        if data.len() >= 2 && data[0] == 0xFF && data[1] == 0xD8 {
                            res = Ok(data);
                        } else {
                            res = Err("mjpeg encoder returned non-JPEG data".into());
                        }
                    } else {
                        res = Err(format!("receive_packet: {}", averr(ff, rc)));
                    }
                    (ff.av_packet_free)(&mut pkt);
                }
            }
        }
        (ff.av_frame_free)(&mut frame);
        (ff.avcodec_free_context)(&mut ctx);
        res
    }
}

// ---------- MP4 recorder ----------

/// Streams RGB frames into an MP4 file (MPEG-4 Part 2 video, no audio).
/// One instance per recording; `finish` flushes the encoder and writes the
/// moov atom so the file is playable even after a short clip.
pub struct Mp4Recorder {
    ff: &'static Ffmpeg,
    ctx: *mut AVCodecContext,
    fmt: *mut AVFormatContext,
    stream: *mut AVStream,
    frame: *mut AVFrame,
    pkt: *mut AVPacket,
    width: usize,
    height: usize,
    fps: u32,
    frames: u64,
    done: bool,
}

// SAFETY: the recorder owns all FFmpeg objects and is only used from one
// thread at a time.
unsafe impl Send for Mp4Recorder {}

impl Mp4Recorder {
    pub fn open(path: &str, width: usize, height: usize, fps: u32) -> Result<Self, String> {
        let ff = load()?;
        let w = width & !1;
        let h = height & !1;
        if w < 16 || h < 16 {
            return Err(format!("invalid video size {width}x{height}"));
        }
        let fps = fps.clamp(1, 60);
        let cpath = CString::new(path).map_err(|_| "invalid output path".to_string())?;
        unsafe {
            let cname = CString::new("mpeg4").unwrap();
            let codec = (ff.avcodec_find_encoder_by_name)(cname.as_ptr());
            if codec.is_null() {
                return Err("FFmpeg encoder 'mpeg4' is not available".into());
            }
            let mut ctx = (ff.avcodec_alloc_context3)(codec);
            if ctx.is_null() {
                return Err("avcodec_alloc_context3 failed".into());
            }
            (*ctx).width = w as c_int;
            (*ctx).height = h as c_int;
            (*ctx).time_base = AVRational { num: 1, den: fps as c_int };
            (*ctx).framerate = AVRational { num: fps as c_int, den: 1 };
            (*ctx).pix_fmt = PF_YUV420P;
            (*ctx).gop_size = fps as c_int;
            (*ctx).max_b_frames = 0;
            (*ctx).bit_rate = if w * h >= 640 * 480 { 4_000_000 } else { 1_500_000 };
            (*ctx).flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            let rc = (ff.avcodec_open2)(ctx, codec, ptr::null_mut());
            if rc < 0 {
                let e = averr(ff, rc);
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("open mpeg4 encoder: {e}"));
            }
            let mut fmt: *mut AVFormatContext = ptr::null_mut();
            let fname = CString::new("mp4").unwrap();
            let rc = (ff.avformat_alloc_output_context2)(
                &mut fmt,
                ptr::null(),
                fname.as_ptr(),
                cpath.as_ptr(),
            );
            if rc < 0 || fmt.is_null() {
                let e = if rc < 0 { averr(ff, rc) } else { "no context".into() };
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("alloc mp4 muxer: {e}"));
            }
            let stream = (ff.avformat_new_stream)(fmt, ptr::null());
            if stream.is_null() {
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err("avformat_new_stream failed".into());
            }
            (*stream).time_base = (*ctx).time_base;
            let rc = (ff.avcodec_parameters_from_context)((*stream).codecpar, ctx);
            if rc < 0 {
                let e = averr(ff, rc);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("codec parameters: {e}"));
            }
            let rc = (ff.avio_open)(&mut (*fmt).pb, cpath.as_ptr(), AVIO_FLAG_WRITE);
            if rc < 0 {
                let e = averr(ff, rc);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("open output file: {e}"));
            }
            let rc = (ff.avformat_write_header)(fmt, ptr::null_mut());
            if rc < 0 {
                let e = averr(ff, rc);
                (ff.avio_closep)(&mut (*fmt).pb);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("write mp4 header: {e}"));
            }
            let mut frame = (ff.av_frame_alloc)();
            if frame.is_null() {
                (ff.av_write_trailer)(fmt);
                (ff.avio_closep)(&mut (*fmt).pb);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err("av_frame_alloc failed".into());
            }
            (*frame).format = PF_YUV420P;
            (*frame).width = w as c_int;
            (*frame).height = h as c_int;
            let rc = (ff.av_frame_get_buffer)(frame, 32);
            if rc < 0 {
                let e = averr(ff, rc);
                (ff.av_frame_free)(&mut frame);
                (ff.av_write_trailer)(fmt);
                (ff.avio_closep)(&mut (*fmt).pb);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err(format!("frame buffer: {e}"));
            }
            let pkt = (ff.av_packet_alloc)();
            if pkt.is_null() {
                (ff.av_frame_free)(&mut frame);
                (ff.av_write_trailer)(fmt);
                (ff.avio_closep)(&mut (*fmt).pb);
                (ff.avformat_free_context)(fmt);
                (ff.avcodec_free_context)(&mut ctx);
                return Err("av_packet_alloc failed".into());
            }
            Ok(Mp4Recorder {
                ff,
                ctx,
                fmt,
                stream,
                frame,
                pkt,
                width: w,
                height: h,
                fps,
                frames: 0,
                done: false,
            })
        }
    }

    pub fn width(&self) -> usize {
        self.width
    }

    pub fn height(&self) -> usize {
        self.height
    }

    pub fn fps(&self) -> u32 {
        self.fps
    }

    pub fn frames(&self) -> u64 {
        self.frames
    }

    /// Appends one RGB24 frame of `width() x height()` pixels.
    pub fn push_rgb(&mut self, rgb: &[u8]) -> Result<(), String> {
        if self.done {
            return Err("recorder already closed".into());
        }
        let w = self.width;
        let h = self.height;
        if rgb.len() < w * h * 3 {
            return Err(format!(
                "rgb frame too short: {} < {}",
                rgb.len(),
                w * h * 3
            ));
        }
        let ff = self.ff;
        unsafe {
            let rc = (ff.av_frame_make_writable)(self.frame);
            if rc < 0 {
                return Err(format!("frame not writable: {}", averr(ff, rc)));
            }
            fill_frame_yuv420(self.frame, rgb, w, h, false)?;
            (*self.frame).pts = self.frames as i64;
            let rc = (ff.avcodec_send_frame)(self.ctx, self.frame);
            if rc < 0 {
                return Err(format!("send_frame: {}", averr(ff, rc)));
            }
            self.frames += 1;
            self.drain_packets()
        }
    }

    unsafe fn drain_packets(&mut self) -> Result<(), String> {
        let ff = self.ff;
        loop {
            let rc = (ff.avcodec_receive_packet)(self.ctx, self.pkt);
            if rc == AVERROR_EAGAIN || rc == AVERROR_EOF {
                return Ok(());
            }
            if rc < 0 {
                return Err(format!("receive_packet: {}", averr(ff, rc)));
            }
            (*self.pkt).stream_index = (*self.stream).index;
            let tb_in = (*self.ctx).time_base;
            let tb_out = (*self.stream).time_base;
            (ff.av_packet_rescale_ts)(self.pkt, tb_in, tb_out);
            let rc = (ff.av_interleaved_write_frame)(self.fmt, self.pkt);
            (ff.av_packet_unref)(self.pkt);
            if rc < 0 {
                return Err(format!("write frame: {}", averr(ff, rc)));
            }
        }
    }

    unsafe fn release(&mut self) {
        let ff = self.ff;
        if !self.frame.is_null() {
            (ff.av_frame_free)(&mut self.frame);
        }
        if !self.pkt.is_null() {
            (ff.av_packet_free)(&mut self.pkt);
        }
        if !self.ctx.is_null() {
            (ff.avcodec_free_context)(&mut self.ctx);
        }
        if !self.fmt.is_null() {
            if !(*self.fmt).pb.is_null() {
                (ff.avio_closep)(&mut (*self.fmt).pb);
            }
            (ff.avformat_free_context)(self.fmt);
            self.fmt = ptr::null_mut();
        }
    }

    /// Flushes the encoder and writes the MP4 trailer (moov). Returns the
    /// number of encoded frames.
    pub fn finish(mut self) -> Result<u64, String> {
        let ff = self.ff;
        unsafe {
            let rc = (ff.avcodec_send_frame)(self.ctx, ptr::null());
            let mut res = if rc < 0 && rc != AVERROR_EOF {
                Err(format!("flush encoder: {}", averr(ff, rc)))
            } else {
                self.drain_packets()
            };
            let rc = (ff.av_write_trailer)(self.fmt);
            if res.is_ok() && rc < 0 {
                res = Err(format!("write trailer: {}", averr(ff, rc)));
            }
            self.release();
            self.done = true;
            res.map(|_| self.frames)
        }
    }
}

impl Drop for Mp4Recorder {
    fn drop(&mut self) {
        if self.done {
            return;
        }
        unsafe {
            // Best effort: finish the container so a dropped recording is
            // still playable instead of leaving an unfinalized file.
            if !self.fmt.is_null() {
                let _ = (self.ff.av_write_trailer)(self.fmt);
            }
            self.release();
        }
    }
}

// ---------- MJPEG preview decode ----------

/// Decodes one camera MJPEG frame to RGB24 (FFmpeg `mjpeg` decoder).
#[allow(unused_assignments)]
pub fn decode_mjpeg(data: &[u8]) -> Result<(Vec<u8>, u32, u32), String> {
    let ff = load()?;
    if data.is_empty() {
        return Err("empty MJPEG frame".into());
    }
    unsafe {
        let cname = CString::new("mjpeg").unwrap();
        let codec = (ff.avcodec_find_decoder_by_name)(cname.as_ptr());
        if codec.is_null() {
            return Err("FFmpeg decoder 'mjpeg' is not available".into());
        }
        let mut ctx = (ff.avcodec_alloc_context3)(codec);
        if ctx.is_null() {
            return Err("avcodec_alloc_context3 failed".into());
        }
        let rc = (ff.avcodec_open2)(ctx, codec, ptr::null_mut());
        if rc < 0 {
            let e = averr(ff, rc);
            (ff.avcodec_free_context)(&mut ctx);
            return Err(format!("open mjpeg decoder: {e}"));
        }
        let mut pkt = (ff.av_packet_alloc)();
        let mut frame = (ff.av_frame_alloc)();
        let mut res: Result<(Vec<u8>, u32, u32), String> =
            Err("no frame decoded from MJPEG".into());
        if pkt.is_null() || frame.is_null() {
            res = Err("av_packet_alloc/av_frame_alloc failed".into());
        } else {
            (*pkt).data = data.as_ptr() as *mut u8;
            (*pkt).size = data.len().min(c_int::MAX as usize) as c_int;
            let rc = (ff.avcodec_send_packet)(ctx, pkt);
            if rc < 0 {
                res = Err(format!("send_packet: {}", averr(ff, rc)));
            } else {
                let rc = (ff.avcodec_receive_frame)(ctx, frame);
                if rc < 0 {
                    res = Err(format!("receive_frame: {}", averr(ff, rc)));
                } else {
                    res = frame_to_rgb24(frame);
                }
            }
        }
        if !pkt.is_null() {
            (ff.av_packet_free)(&mut pkt);
        }
        if !frame.is_null() {
            (ff.av_frame_free)(&mut frame);
        }
        (ff.avcodec_free_context)(&mut ctx);
        res
    }
}

/// True when the FFmpeg runtime is present (JPEG/MP4 export available).
pub fn available() -> bool {
    load().is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rgb_to_yuv420_full_range_white_black() {
        // 2x2 white block.
        let white = [255u8; 12];
        let (y, u, v) = rgb24_to_yuv420(&white, 2, 2, true).unwrap();
        assert!(y.iter().all(|&p| p == 255), "{y:?}");
        assert!(u.iter().all(|&p| (p as i32 - 128).abs() <= 1), "{u:?}");
        assert!(v.iter().all(|&p| (p as i32 - 128).abs() <= 1), "{v:?}");
        // 2x2 black block.
        let black = [0u8; 12];
        let (y, u, v) = rgb24_to_yuv420(&black, 2, 2, true).unwrap();
        assert!(y.iter().all(|&p| p == 0), "{y:?}");
        assert!(u.iter().all(|&p| (p as i32 - 128).abs() <= 1), "{u:?}");
        assert!(v.iter().all(|&p| (p as i32 - 128).abs() <= 1), "{v:?}");
    }

    #[test]
    fn rgb_to_yuv420_limited_range_levels() {
        let white = [255u8; 12];
        let (y, _, _) = rgb24_to_yuv420(&white, 2, 2, false).unwrap();
        // Studio swing white is ~235, black ~16.
        assert!(y.iter().all(|&p| (p as i32 - 235).abs() <= 2), "{y:?}");
        let black = [0u8; 12];
        let (y, _, _) = rgb24_to_yuv420(&black, 2, 2, false).unwrap();
        assert!(y.iter().all(|&p| (p as i32 - 16).abs() <= 2), "{y:?}");
    }

    #[test]
    fn rgb_to_yuv420_rejects_odd_or_short() {
        assert!(rgb24_to_yuv420(&[0u8; 27], 3, 3, true).is_none());
        assert!(rgb24_to_yuv420(&[0u8; 3], 2, 2, true).is_none());
    }

    #[test]
    fn yuv_roundtrip_colours() {
        // A 2x2 red block -> YUV -> RGB should stay red-dominant.
        let red = [255u8, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0];
        let (y, u, v) = rgb24_to_yuv420(&red, 2, 2, true).unwrap();
        let rgb = yuv_planes_to_rgb(&y, &u, &v, 2, 2, 2, 1, 1, 1, 1, true);
        assert!(rgb[0] > 240 && rgb[1] < 20 && rgb[2] < 20, "{rgb:?}");
        let blue = [0u8, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255];
        let (y, u, v) = rgb24_to_yuv420(&blue, 2, 2, true).unwrap();
        let rgb = yuv_planes_to_rgb(&y, &u, &v, 2, 2, 2, 1, 1, 1, 1, true);
        assert!(rgb[2] > 240 && rgb[0] < 20 && rgb[1] < 20, "{rgb:?}");
    }
}
