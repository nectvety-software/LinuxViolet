//! Raw FFmpeg (libavformat/libavcodec/libswresample) access via dlopen.
//!
//! The OS ships no ffmpeg binary (the Alpine ffmpeg closure is ~50 MB,
//! too large for the 64 MB boot image). The Chromium chroot already
//! carries musl FFmpeg 9 loads (libavcodec/libavformat 63) for the web
//! player's HTML5 media stack; this module dlopens the same libraries
//! to play *local* files natively. Struct layouts come from bindgen
//! over the vendored FFmpeg 9 headers (see build.rs), function
//! pointers are resolved with dlsym and stored in `Ffmpeg`.

#![allow(non_camel_case_types, dead_code)]

use std::ffi::{c_char, c_int, c_longlong, c_void, CString};
use std::sync::OnceLock;

#[allow(clippy::all)]
pub mod sys {
    include!(concat!(env!("OUT_DIR"), "/ffmpeg_bindings.rs"));
}

use sys::*;

// ---------- dlopen plumbing ----------

extern "C" {
    fn dlopen(filename: *const c_char, flag: c_int) -> *mut c_void;
    fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
}

const RTLD_LAZY: c_int = 1;
const RTLD_NOW: c_int = 2;
const RTLD_GLOBAL: c_int = 0x100;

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

// Function-pointer types (own definitions; bindgen only supplies the
// structs/constants, which is where layout correctness matters).
pub type AvformatOpenInputFn = unsafe extern "C" fn(
    *mut *mut AVFormatContext,
    *const c_char,
    *mut c_void,
    *mut *mut AVDictionary,
) -> c_int;
pub type AvformatFindStreamInfoFn =
    unsafe extern "C" fn(*mut AVFormatContext, *mut *mut AVDictionary) -> c_int;
pub type AvformatFindBestStreamFn = unsafe extern "C" fn(
    *mut AVFormatContext,
    c_int,
    c_int,
    c_int,
    *mut *mut AVCodec,
    c_int,
) -> c_int;
pub type AvReadFrameFn = unsafe extern "C" fn(*mut AVFormatContext, *mut AVPacket) -> c_int;
pub type AvformatSeekFileFn = unsafe extern "C" fn(
    *mut AVFormatContext,
    c_int,
    i64,
    i64,
    i64,
    c_int,
) -> c_int;
pub type AvformatCloseInputFn = unsafe extern "C" fn(*mut *mut AVFormatContext);
pub type AvcodecFindDecoderFn = unsafe extern "C" fn(c_int) -> *mut AVCodec;
pub type AvcodecAllocContext3Fn = unsafe extern "C" fn(*const AVCodec) -> *mut AVCodecContext;
pub type AvcodecParametersToContextFn =
    unsafe extern "C" fn(*mut AVCodecContext, *const AVCodecParameters) -> c_int;
pub type AvcodecOpen2Fn = unsafe extern "C" fn(
    *mut AVCodecContext,
    *const AVCodec,
    *mut *mut AVDictionary,
) -> c_int;
pub type AvcodecSendPacketFn =
    unsafe extern "C" fn(*mut AVCodecContext, *const AVPacket) -> c_int;
pub type AvcodecReceiveFrameFn = unsafe extern "C" fn(*mut AVCodecContext, *mut AVFrame) -> c_int;
pub type AvcodecFlushBuffersFn = unsafe extern "C" fn(*mut AVCodecContext);
pub type AvcodecFreeContextFn = unsafe extern "C" fn(*mut *mut AVCodecContext);
pub type AvPacketAllocFn = unsafe extern "C" fn() -> *mut AVPacket;
pub type AvPacketFreeFn = unsafe extern "C" fn(*mut *mut AVPacket);
pub type AvPacketUnrefFn = unsafe extern "C" fn(*mut AVPacket);
pub type AvFrameAllocFn = unsafe extern "C" fn() -> *mut AVFrame;
pub type AvFrameFreeFn = unsafe extern "C" fn(*mut *mut AVFrame);
pub type AvFrameUnrefFn = unsafe extern "C" fn(*mut AVFrame);
pub type AvStrerrorFn = unsafe extern "C" fn(c_int, *mut c_char, usize) -> c_int;
pub type AvRescaleQFn =
    unsafe extern "C" fn(i64, AVRational, AVRational) -> i64;
pub type SwrAllocSetOpts2Fn = unsafe extern "C" fn(
    *mut *mut SwrContext,
    *const AVChannelLayout,
    c_int,
    c_int,
    *const AVChannelLayout,
    c_int,
    c_int,
    *mut *mut AVDictionary,
) -> c_int;
pub type SwrInitFn = unsafe extern "C" fn(*mut SwrContext) -> c_int;
pub type SwrConvertFn = unsafe extern "C" fn(
    *mut SwrContext,
    *mut *mut u8,
    c_int,
    *const *const u8,
    c_int,
) -> c_int;
pub type SwrFreeFn = unsafe extern "C" fn(*mut *mut SwrContext);
pub type SwrGetDelayFn = unsafe extern "C" fn(*mut SwrContext) -> i64;
pub type AvGetChannelLayoutNbChannelsFn = unsafe extern "C" fn(*const AVChannelLayout) -> c_int;
pub type AvDisplayRotationGetFn = unsafe extern "C" fn(*const i32) -> f64;

#[repr(C)]
pub struct DictEntry {
    pub key: *mut c_char,
    pub value: *mut c_char,
}
pub type AvDictGetFn = unsafe extern "C" fn(
    *const AVDictionary,
    *const c_char,
    *const DictEntry,
    c_int,
) -> *const DictEntry;

pub struct Ffmpeg {
    #[allow(dead_code)]
    handles: Vec<*mut c_void>,
    pub avformat_open_input: AvformatOpenInputFn,
    pub avformat_find_stream_info: AvformatFindStreamInfoFn,
    pub avformat_find_best_stream: AvformatFindBestStreamFn,
    pub av_read_frame: AvReadFrameFn,
    pub avformat_seek_file: AvformatSeekFileFn,
    pub avformat_close_input: AvformatCloseInputFn,
    pub avcodec_find_decoder: AvcodecFindDecoderFn,
    pub avcodec_alloc_context3: AvcodecAllocContext3Fn,
    pub avcodec_parameters_to_context: AvcodecParametersToContextFn,
    pub avcodec_open2: AvcodecOpen2Fn,
    pub avcodec_send_packet: AvcodecSendPacketFn,
    pub avcodec_receive_frame: AvcodecReceiveFrameFn,
    pub avcodec_flush_buffers: AvcodecFlushBuffersFn,
    pub avcodec_free_context: AvcodecFreeContextFn,
    pub av_packet_alloc: AvPacketAllocFn,
    pub av_packet_free: AvPacketFreeFn,
    pub av_packet_unref: AvPacketUnrefFn,
    pub av_frame_alloc: AvFrameAllocFn,
    pub av_frame_free: AvFrameFreeFn,
    pub av_frame_unref: AvFrameUnrefFn,
    pub av_strerror: AvStrerrorFn,
    pub av_rescale_q: AvRescaleQFn,
    pub swr_alloc_set_opts2: SwrAllocSetOpts2Fn,
    pub swr_init: SwrInitFn,
    pub swr_convert: SwrConvertFn,
    pub swr_free: SwrFreeFn,
    pub swr_get_delay: SwrGetDelayFn,
    pub av_display_rotation_get: AvDisplayRotationGetFn,
    pub av_dict_get: AvDictGetFn,
}

// Safety: handles/function pointers are process-wide and read-only after
// load; FFmpeg calls themselves are only made from the decode thread.
unsafe impl Send for Ffmpeg {}
unsafe impl Sync for Ffmpeg {}

fn lib_dirs() -> Vec<String> {
    let mut v = Vec::new();
    if let Ok(d) = std::env::var("NOVA_FFMPEG_LIBDIR") {
        if !d.is_empty() {
            v.push(d);
        }
    }
    v.push("/opt/chromeroot/usr/lib".into());
    v.push("/usr/lib".into());
    v.push("/lib".into());
    v
}

fn open_lib(name: &str) -> Result<*mut c_void, String> {
    for dir in lib_dirs() {
        let path = format!("{dir}/{name}");
        let cpath = CString::new(path.clone()).unwrap();
        let h = unsafe { dlopen(cpath.as_ptr(), RTLD_NOW | RTLD_GLOBAL) };
        if !h.is_null() {
            return Ok(h);
        }
        let h = unsafe { dlopen(cpath.as_ptr(), RTLD_LAZY | RTLD_GLOBAL) };
        if !h.is_null() {
            return Ok(h);
        }
    }
    Err(format!("dlopen {name} (tried {})", lib_dirs().join(",")))
}

static FF: OnceLock<Result<Ffmpeg, String>> = OnceLock::new();

pub fn load() -> Result<&'static Ffmpeg, String> {
    FF.get_or_init(|| unsafe { load_inner() })
        .as_ref()
        .map_err(|e| e.clone())
}

unsafe fn load_inner() -> Result<Ffmpeg, String> {
    // Load in dependency order with RTLD_GLOBAL so later libraries bind.
    let util = open_lib("libavutil.so.61")?;
    let swres = open_lib("libswresample.so.7")?;
    let codec = open_lib("libavcodec.so.63")?;
    let fmt = open_lib("libavformat.so.63")?;
    let handles = vec![util, swres, codec, fmt];
    let hfmt = fmt;
    let hcodec = codec;
    let hutil = util;
    let hswr = swres;
    Ok(Ffmpeg {
        handles,
        avformat_open_input: load_sym!(AvformatOpenInputFn, "avformat_open_input", hfmt),
        avformat_find_stream_info: load_sym!(
            AvformatFindStreamInfoFn,
            "avformat_find_stream_info",
            hfmt
        ),
        avformat_find_best_stream: load_sym!(
            AvformatFindBestStreamFn,
            "av_find_best_stream",
            hfmt
        ),
        av_read_frame: load_sym!(AvReadFrameFn, "av_read_frame", hfmt),
        avformat_seek_file: load_sym!(AvformatSeekFileFn, "avformat_seek_file", hfmt),
        avformat_close_input: load_sym!(AvformatCloseInputFn, "avformat_close_input", hfmt),
        avcodec_find_decoder: load_sym!(AvcodecFindDecoderFn, "avcodec_find_decoder", hcodec),
        avcodec_alloc_context3: load_sym!(AvcodecAllocContext3Fn, "avcodec_alloc_context3", hcodec),
        avcodec_parameters_to_context: load_sym!(
            AvcodecParametersToContextFn,
            "avcodec_parameters_to_context",
            hcodec
        ),
        avcodec_open2: load_sym!(AvcodecOpen2Fn, "avcodec_open2", hcodec),
        avcodec_send_packet: load_sym!(AvcodecSendPacketFn, "avcodec_send_packet", hcodec),
        avcodec_receive_frame: load_sym!(AvcodecReceiveFrameFn, "avcodec_receive_frame", hcodec),
        avcodec_flush_buffers: load_sym!(AvcodecFlushBuffersFn, "avcodec_flush_buffers", hcodec),
        avcodec_free_context: load_sym!(AvcodecFreeContextFn, "avcodec_free_context", hcodec),
        av_packet_alloc: load_sym!(AvPacketAllocFn, "av_packet_alloc", hcodec),
        av_packet_free: load_sym!(AvPacketFreeFn, "av_packet_free", hcodec),
        av_packet_unref: load_sym!(AvPacketUnrefFn, "av_packet_unref", hcodec),
        av_frame_alloc: load_sym!(AvFrameAllocFn, "av_frame_alloc", hutil),
        av_frame_free: load_sym!(AvFrameFreeFn, "av_frame_free", hutil),
        av_frame_unref: load_sym!(AvFrameUnrefFn, "av_frame_unref", hutil),
        av_strerror: load_sym!(AvStrerrorFn, "av_strerror", hutil),
        av_rescale_q: load_sym!(AvRescaleQFn, "av_rescale_q", hutil),
        swr_alloc_set_opts2: load_sym!(SwrAllocSetOpts2Fn, "swr_alloc_set_opts2", hswr),
        swr_init: load_sym!(SwrInitFn, "swr_init", hswr),
        swr_convert: load_sym!(SwrConvertFn, "swr_convert", hswr),
        swr_free: load_sym!(SwrFreeFn, "swr_free", hswr),
        swr_get_delay: load_sym!(SwrGetDelayFn, "swr_get_delay", hswr),
        av_display_rotation_get: load_sym!(
            AvDisplayRotationGetFn,
            "av_display_rotation_get",
            hutil
        ),
        av_dict_get: load_sym!(AvDictGetFn, "av_dict_get", hutil),
    })
}

pub fn strerror(ff: &Ffmpeg, err: c_int) -> String {
    let mut buf = [0u8; 128];
    let rc = unsafe { (ff.av_strerror)(err, buf.as_mut_ptr() as *mut c_char, buf.len()) };
    if rc < 0 {
        return format!("err {err}");
    }
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    String::from_utf8_lossy(&buf[..end]).into_owned()
}

/// AVERROR_EOF: FFERRTAG('E','O','F',' ')
pub const AVERROR_EOF: c_int = -0x2046_4F45i32;
// Error codes from send/receive: AVERROR(EAGAIN) = -11, AVERROR_EOF above.
pub const AVERROR_EAGAIN: c_int = -11;

// Enum values are part of the FFmpeg ABI (stable across versions).
// bindgen did not emit them because the enum types were not
// allowlisted, so they are spelled out here from the FFmpeg 9 headers.
pub const MEDIA_VIDEO: c_int = 0;
pub const MEDIA_AUDIO: c_int = 1;
pub const SEEK_BACKWARD: c_int = 1;
pub const PKT_DATA_DISPLAYMATRIX: u32 = 5;
pub const FRAME_DATA_DISPLAYMATRIX: u32 = 6;

pub const PF_YUV420P: c_int = 0;
pub const PF_RGB24: c_int = 2;
pub const PF_BGR24: c_int = 3;
pub const PF_YUV422P: c_int = 4;
pub const PF_YUV444P: c_int = 5;
pub const PF_GRAY8: c_int = 8;
pub const PF_YUVJ420P: c_int = 12;
pub const PF_YUVJ422P: c_int = 13;
pub const PF_YUVJ444P: c_int = 14;
pub const PF_UYVY422: c_int = 15;
pub const PF_NV12: c_int = 23;
pub const PF_NV21: c_int = 24;
pub const PF_YUVA420P: c_int = 33;
pub const PF_YUV420P10LE: c_int = 62;
pub const PF_P010LE: c_int = 158;
pub const PF_YUYV422: c_int = 1;

// AVSampleFormat values (audio frame.format).
pub const SF_S16: c_int = 1;
pub const SF_FLT: c_int = 3;
pub const SF_S16P: c_int = 6;
pub const SF_FLTP: c_int = 8;

// AVColSpace values.
pub const COL_BT709: c_int = 1;
pub const COL_UNSPECIFIED: c_int = 2;
pub const COL_BT470BG: c_int = 5;
pub const COL_SMPTE170M: c_int = 6;

pub fn rescale_us(ff: &Ffmpeg, v: i64, tb: AVRational) -> i64 {
    const US: AVRational = AVRational { num: 1, den: 1_000_000 };
    unsafe { (ff.av_rescale_q)(v, tb, US) }
}

pub type AVStreamPtr = *mut AVStream;
pub type AVPacketPtr = *mut AVPacket;
pub type AVFramePtr = *mut AVFrame;
pub type AVCodecContextPtr = *mut AVCodecContext;
pub type AVFormatContextPtr = *mut AVFormatContext;

pub fn cstr(s: &str) -> CString {
    CString::new(s).unwrap_or_else(|_| CString::new("").unwrap())
}

pub fn i64_is_averror_eof(v: c_longlong) -> bool {
    v == AVERROR_EOF as c_longlong
}
