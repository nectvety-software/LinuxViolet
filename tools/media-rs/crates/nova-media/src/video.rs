//! Synchronous FFmpeg demux/decode front-end over the dlopen layer.
//!
//! `Decoder` pulls packets, routes them to the video/audio codec
//! contexts and hands out owned frames. The threaded `VideoPlayer`
//! (player.rs) is built on top of this in the UI crate; keeping the
//! pull model here makes the library usable headless (thumbnails,
//! tests) as well.

use crate::ff::{self, sys, Ffmpeg};
use std::ffi::c_int;

#[derive(Clone)]
pub struct StreamInfo {
    pub width: u32,
    pub height: u32,
    pub duration_us: i64,
    pub video_index: i32,
    pub audio_index: i32,
    pub audio_sample_rate: i32,
    pub fps_num: i64,
    pub fps_den: i64,
    pub rotation: i32,
}

pub struct VideoFrameData {
    pub width: u32,
    pub height: u32,
    /// AV_PIX_FMT_* value of the decoded frame.
    pub format: i32,
    /// Packed plane copies; stride of plane i is `linesize[i]`.
    pub planes: Vec<Vec<u8>>,
    pub linesize: [i32; 8],
    pub plane_w: [u32; 8],
    pub plane_h: [u32; 8],
    pub pts_us: i64,
    /// AVColSpace (0 = unspecified).
    pub color_space: i32,
    /// Display rotation CW degrees (0/90/180/270) learned from the
    /// stream metadata or the first frame's displaymatrix.
    pub rotation: i32,
    /// Sample aspect ratio num/den (0/1 = square).
    pub sar_num: i64,
    pub sar_den: i64,
}

pub struct AudioFrameData {
    pub samples: Vec<i16>, // interleaved s16 at native layout/rate
    pub channels: i32,
    pub sample_rate: i32,
    pub pts_us: i64,
}

pub enum PacketOut {
    Video(VideoFrameData),
    Audio(AudioFrameData),
    Eof,
}

pub struct Decoder {
    ff: &'static Ffmpeg,
    fmt: *mut sys::AVFormatContext,
    vctx: *mut sys::AVCodecContext,
    actx: *mut sys::AVCodecContext,
    pkt: *mut sys::AVPacket,
    frame: *mut sys::AVFrame,
    info: StreamInfo,
    video_eof: bool,
    audio_eof: bool,
    audio_send_eof: bool,
    video_send_eof: bool,
}

unsafe impl Send for Decoder {}

fn grid(fmt: i32, w: u32, h: u32) -> Option<([u32; 8], [u32; 8])> {
    let f = fmt;
    let (mut pw, mut ph) = ([0u32; 8], [0u32; 8]);
    let half_w = (w + 1) / 2;
    let half_h = (h + 1) / 2;
    if f == ff::PF_YUV420P || f == ff::PF_YUVJ420P || f == ff::PF_YUV420P10LE {
        pw[0] = w; ph[0] = h; pw[1] = half_w; ph[1] = half_h; pw[2] = half_w; ph[2] = half_h;
        if f == ff::PF_YUV420P10LE { pw[0] *= 2; pw[1] *= 2; pw[2] *= 2; }
    } else if f == ff::PF_NV12 || f == ff::PF_NV21 || f == ff::PF_P010LE {
        pw[0] = w; ph[0] = h; pw[1] = w; ph[1] = half_h;
        if f == ff::PF_P010LE { pw[0] *= 2; pw[1] *= 2; }
    } else if f == ff::PF_YUV422P || f == ff::PF_YUVJ422P {
        pw[0] = w; ph[0] = h; pw[1] = half_w; ph[1] = h; pw[2] = half_w; ph[2] = h;
    } else if f == ff::PF_YUV444P || f == ff::PF_YUVJ444P {
        pw[0] = w; ph[0] = h; pw[1] = w; ph[1] = h; pw[2] = w; ph[2] = h;
    } else if f == ff::PF_YUYV422 || f == ff::PF_UYVY422 {
        pw[0] = w * 2; ph[0] = h;
    } else if f == ff::PF_RGB24 || f == ff::PF_BGR24 {
        pw[0] = w * 3; ph[0] = h;
    } else if f == ff::PF_GRAY8 {
        pw[0] = w; ph[0] = h;
    } else if f == ff::PF_YUVA420P {
        pw[0] = w; ph[0] = h; pw[1] = half_w; ph[1] = half_h; pw[2] = half_w; ph[2] = half_h; pw[3] = half_w; ph[3] = half_h;
    } else {
        return None;
    }
    Some((pw, ph))
}

pub fn format_supported(fmt: i32) -> bool {
    grid(fmt, 2, 2).is_some()
}


fn snap90(a: i32) -> i32 {
    ((a + 45) / 90 * 90) % 360
}

fn frame_rotation_cw(ff: &Ffmpeg, sd_data: *const u8) -> i32 {
    unsafe {
        let m = sd_data as *const i32;
        let ang = (ff.av_display_rotation_get)(m);
        if ang.is_finite() {
            let cw = ((-ang).round() as i32).rem_euclid(360);
            return snap90(cw);
        }
        0
    }
}

fn stream_rotation_cw(ff: &Ffmpeg, st: &sys::AVStream) -> i32 {
    unsafe {
        let key = ff::cstr("rotate");
        let e = (ff.av_dict_get)(st.metadata, key.as_ptr(), std::ptr::null(), 0);
        if !e.is_null() && !(*e).value.is_null() {
            let v = std::ffi::CStr::from_ptr((*e).value).to_string_lossy();
            if let Ok(n) = v.trim().parse::<i32>() {
                return snap90(n.rem_euclid(360));
            }
        }
        0
    }
}

impl Decoder {
    pub fn open(path: &str) -> Result<Decoder, String> {
        let ff = ff::load()?;
        let cpath = ff::cstr(path);
        let mut fmt: *mut sys::AVFormatContext = std::ptr::null_mut();
        let rc = unsafe { (ff.avformat_open_input)(&mut fmt, cpath.as_ptr(), std::ptr::null_mut(), std::ptr::null_mut()) };
        if rc < 0 {
            return Err(format!("cannot open {path}: {}", ff::strerror(ff, rc)));
        }
        let rc = unsafe { (ff.avformat_find_stream_info)(fmt, std::ptr::null_mut()) };
        if rc < 0 {
            unsafe { (ff.avformat_close_input)(&mut fmt) };
            return Err(format!("no streams in {path}"));
        }
        unsafe {
            let vi = (ff.avformat_find_best_stream)(
                fmt,
                ff::MEDIA_VIDEO,
                -1,
                -1,
                std::ptr::null_mut(),
                0,
            );
            let ai = (ff.avformat_find_best_stream)(
                fmt,
                ff::MEDIA_AUDIO,
                -1,
                -1,
                std::ptr::null_mut(),
                0,
            );
            let mut vctx: *mut sys::AVCodecContext = std::ptr::null_mut();
            let mut actx: *mut sys::AVCodecContext = std::ptr::null_mut();
            let mut width = 0u32;
            let mut height = 0u32;
            let mut fps_num = 0i64;
            let mut fps_den = 1i64;
            let mut rotation = 0i32;
            if vi >= 0 {
                let st = *(*fmt).streams.add(vi as usize);
                let par = (*st).codecpar;
                let dec = (ff.avcodec_find_decoder)((*par).codec_id as c_int);
                if dec.is_null() {
                    (ff.avformat_close_input)(&mut fmt);
                    return Err(format!("no decoder for video stream {}", (*par).codec_id));
                }
                vctx = (ff.avcodec_alloc_context3)(dec);
                (ff.avcodec_parameters_to_context)(vctx, par);
                // Keep decoder threads modest: FFmpeg otherwise auto-sizes
                // to av_cpu_count() (8) and its workers contend with the
                // UI/scaler threads on this 6-usable-core device. Three
                // frame threads gave the best headless decode+convert
                // throughput (2.0 ms vs 15.3 ms decode with one thread) while
                // leaving cores for YUV conversion and the UI.
                (*vctx).thread_count = std::env::var("NOVA_VIDEO_THREADS")
                    .ok()
                    .and_then(|v| v.parse::<i32>().ok())
                    .unwrap_or(3)
                    .clamp(1, 4);
                // Display rotation (clockwise degrees to apply to the
                // coded frames), from the stream displaymatrix or the
                // legacy "rotate" metadata tag.
                rotation = stream_rotation_cw(ff, &*st);
                if (ff.avcodec_open2)(vctx, dec, std::ptr::null_mut()) < 0 {
                    (ff.avformat_close_input)(&mut fmt);
                    return Err("avcodec_open2 video failed".into());
                }
                width = (*vctx).width as u32;
                height = (*vctx).height as u32;
                let fr = (*vctx).framerate;
                fps_num = fr.num as i64;
                fps_den = fr.den.max(1) as i64;
                if width == 0 { width = (*par).width as u32; }
                if height == 0 { height = (*par).height as u32; }
            }
            let mut sample_rate = 0i32;
            if ai >= 0 {
                let st = *(*fmt).streams.add(ai as usize);
                let par = (*st).codecpar;
                let dec = (ff.avcodec_find_decoder)((*par).codec_id as c_int);
                if !dec.is_null() {
                    actx = (ff.avcodec_alloc_context3)(dec);
                    (ff.avcodec_parameters_to_context)(actx, par);
                    (*actx).thread_count = 1;
                    if (ff.avcodec_open2)(actx, dec, std::ptr::null_mut()) >= 0 {
                        sample_rate = (*actx).sample_rate;
                    } else {
                        (ff.avcodec_free_context)(&mut actx);
                        actx = std::ptr::null_mut();
                    }
                }
            }
            if vctx.is_null() {
                let mut c = fmt;
                (ff.avformat_close_input)(&mut c);
                return Err("no decodable video stream".into());
            }
            let duration = (*fmt).duration;
            let srate = sample_rate;
            let pkt = (ff.av_packet_alloc)();
            let frame = (ff.av_frame_alloc)();
            Ok(Decoder {
                ff,
                fmt,
                vctx,
                actx,
                pkt,
                frame,
                info: StreamInfo {
                    width,
                    height,
                    duration_us: duration,
                    video_index: vi,
                    audio_index: if actx.is_null() { -1 } else { ai },
                    audio_sample_rate: srate,
                    fps_num,
                    fps_den,
                    rotation,
                },
                video_eof: false,
                audio_eof: false,
                audio_send_eof: false,
                video_send_eof: false,
            })
        }
    }

    pub fn info(&self) -> &StreamInfo {
        &self.info
    }

    fn stream_tb(&self, idx: i32) -> sys::AVRational {
        unsafe {
            let st = *(*self.fmt).streams.add(idx as usize);
            (*st).time_base
        }
    }

    fn packet_pts_us(&self, pkt: *mut sys::AVPacket) -> i64 {
        unsafe {
            let idx = (*pkt).stream_index;
            let pts = if (*pkt).pts != i64::MIN { (*pkt).pts } else { (*pkt).dts };
            if pts == i64::MIN { return -1; }
            ff::rescale_us(self.ff, pts, self.stream_tb(idx))
        }
    }

    fn copy_video_frame(&mut self) -> Result<VideoFrameData, String> {
        unsafe {
            let f = &*self.frame;
            let mut info_rotation = self.info.rotation;
            let w = f.width as u32;
            let h = f.height as u32;
            let (pw, ph) = grid(f.format, w, h)
                .ok_or_else(|| format!("unsupported pix_fmt {}", f.format))?;
            let mut planes = Vec::new();
            let mut linesize = [0i32; 8];
            for i in 0..8 {
                if f.data[i].is_null() || pw[i] == 0 {
                    planes.push(Vec::new());
                    continue;
                }
                let ls = f.linesize[i];
                linesize[i] = ls;
                let rows = ph[i] as usize;
                let lsu = ls.unsigned_abs() as usize;
                let mut buf = vec![0u8; lsu * rows];
                // Positive linesize = top-down (normal for decoded frames).
                let src = f.data[i];
                for r in 0..rows {
                    let s = src.add(r * lsu);
                    buf[r * lsu..(r + 1) * lsu].copy_from_slice(std::slice::from_raw_parts(s, lsu));
                }
                planes.push(buf);
            }
            if info_rotation == 0 {
                let mut i = 0;
                while i < f.nb_side_data {
                    let sd = &**f.side_data.add(i as usize);
                    if sd.type_ == ff::FRAME_DATA_DISPLAYMATRIX && sd.size >= 36 && !sd.data.is_null() {
                        info_rotation = frame_rotation_cw(self.ff, sd.data);
                        break;
                    }
                    i += 1;
                }
            }
            let pts = if f.pts != i64::MIN { f.pts } else { f.pkt_dts };
            let pts_us = if pts == i64::MIN {
                -1
            } else {
                ff::rescale_us(self.ff, pts, self.stream_tb(self.info.video_index))
            };
            if info_rotation != 0 {
                self.info.rotation = info_rotation;
            }
            Ok(VideoFrameData {
                width: w,
                height: h,
                format: f.format,
                planes,
                linesize,
                plane_w: pw,
                plane_h: ph,
                pts_us,
                color_space: f.colorspace as i32,
                rotation: info_rotation,
                sar_num: f.sample_aspect_ratio.num as i64,
                sar_den: f.sample_aspect_ratio.den.max(1) as i64,
            })
        }
    }

    fn copy_audio_frame(&self) -> Result<AudioFrameData, String> {
        // Native-layout s16 copy (planar formats deinterleaved by hand
        // for the common fltp/s16p cases; packed s16 copied directly).
        // The player resamples through SwrContext to stereo s16.
        unsafe {
            let f = &*self.frame;
            let nb = f.nb_samples as usize;
            let ch = f.ch_layout.nb_channels.max(1) as usize;
            let fmt = f.format;
            let mut out = vec![0i16; nb * ch];
            let is_float = fmt == ff::SF_FLTP || fmt == ff::SF_FLT;
            let planar = fmt == ff::SF_FLTP || fmt == ff::SF_S16P;
            for i in 0..nb {
                for c in 0..ch {
                    let v = if planar {
                        let plane = f.data[c];
                        if is_float {
                            let p = plane as *const f32;
                            *p.add(i)
                        } else {
                            let p = plane as *const i16;
                            *p.add(i) as f32 / 32768.0
                        }
                    } else if is_float {
                        let p = f.data[0] as *const f32;
                        *p.add(i * ch + c)
                    } else {
                        let p = f.data[0] as *const i16;
                        *p.add(i * ch + c) as f32 / 32768.0
                    };
                    let s = (v.clamp(-1.0, 1.0) * 32767.0).round() as i32;
                    out[i * ch + c] = s.clamp(-32768, 32767) as i16;
                }
            }
            let pts_us = if f.pts == i64::MIN {
                -1
            } else {
                ff::rescale_us(self.ff, f.pts, self.stream_tb(self.info.audio_index))
            };
            Ok(AudioFrameData {
                samples: out,
                channels: ch as i32,
                sample_rate: f.sample_rate,
                pts_us,
            })
        }
    }

    /// Pull the next decoded unit (video frame, audio frame, or EOF).
    pub fn next(&mut self) -> Result<PacketOut, String> {
        let ff = self.ff;
        loop {
            // Try to drain a pending video frame first.
            if !self.video_send_eof || !self.video_eof {
                let rc = unsafe { (ff.avcodec_receive_frame)(self.vctx, self.frame) };
                if rc >= 0 {
                    let vf = self.copy_video_frame()?;
                    unsafe { (ff.av_frame_unref)(self.frame) };
                    return Ok(PacketOut::Video(vf));
                }
                if rc == ff::AVERROR_EOF {
                    self.video_eof = true;
                } else if rc != ff::AVERROR_EAGAIN {
                    return Err(format!("video receive: {}", ff::strerror(ff, rc)));
                }
            }
            if !self.actx.is_null() && (!self.audio_send_eof || !self.audio_eof) {
                let rc = unsafe { (ff.avcodec_receive_frame)(self.actx, self.frame) };
                if rc >= 0 {
                    let af = self.copy_audio_frame()?;
                    unsafe { (ff.av_frame_unref)(self.frame) };
                    return Ok(PacketOut::Audio(af));
                }
                if rc == ff::AVERROR_EOF {
                    self.audio_eof = true;
                } else if rc != ff::AVERROR_EAGAIN {
                    return Err(format!("audio receive: {}", ff::strerror(ff, rc)));
                }
            }
            if (self.info.video_index < 0 || self.video_send_eof) && (self.actx.is_null() || self.audio_send_eof) {
                if self.video_eof && self.audio_eof {
                    return Ok(PacketOut::Eof);
                }
            }
            let rc = unsafe { (ff.av_read_frame)(self.fmt, self.pkt) };
            if rc < 0 {
                if !self.video_send_eof {
                    unsafe { (ff.avcodec_send_packet)(self.vctx, std::ptr::null()) };
                    self.video_send_eof = true;
                }
                if !self.actx.is_null() && !self.audio_send_eof {
                    unsafe { (ff.avcodec_send_packet)(self.actx, std::ptr::null()) };
                    self.audio_send_eof = true;
                }
                if self.video_eof && self.audio_eof {
                    return Ok(PacketOut::Eof);
                }
                continue;
            }
            let sidx = unsafe { (*self.pkt).stream_index };
            if sidx == self.info.video_index {
                let src = unsafe { (ff.avcodec_send_packet)(self.vctx, self.pkt) };
                let _ = self.packet_pts_us(self.pkt);
                if src < 0 && src != ff::AVERROR_EAGAIN {
                    unsafe { (ff.av_packet_unref)(self.pkt) };
                    return Err(format!("video send: {}", ff::strerror(ff, src)));
                }
            } else if sidx == self.info.audio_index && !self.actx.is_null() {
                let src = unsafe { (ff.avcodec_send_packet)(self.actx, self.pkt) };
                if src < 0 && src != ff::AVERROR_EAGAIN {
                    unsafe { (ff.av_packet_unref)(self.pkt) };
                    return Err(format!("audio send: {}", ff::strerror(ff, src)));
                }
            }
            unsafe { (ff.av_packet_unref)(self.pkt) };
        }
    }

    pub fn seek_us(&mut self, target_us: i64) -> Result<(), String> {
        let ff = self.ff;
        let idx = if self.info.audio_index >= 0 && self.info.audio_index < self.info.video_index {
            self.info.audio_index
        } else {
            self.info.video_index
        };
        let tb = self.stream_tb(idx);
        let ts = {
            const US: sys::AVRational = sys::AVRational { num: 1, den: 1_000_000 };
            unsafe { (ff.av_rescale_q)(target_us, US, tb) }
        };
        let rc = unsafe {
            (ff.avformat_seek_file)(self.fmt, idx, i64::MIN, ts, i64::MAX, 1)
        };
        if rc < 0 {
            return Err(format!("seek: {}", ff::strerror(ff, rc)));
        }
        unsafe {
            (ff.avcodec_flush_buffers)(self.vctx);
            if !self.actx.is_null() {
                (ff.avcodec_flush_buffers)(self.actx);
            }
            (ff.av_frame_unref)(self.frame);
            (ff.av_packet_unref)(self.pkt);
        }
        self.video_send_eof = false;
        self.audio_send_eof = false;
        self.video_eof = false;
        self.audio_eof = false;
        Ok(())
    }

    pub fn close(&mut self) {
        let ff = self.ff;
        unsafe {
            if !self.pkt.is_null() {
                (ff.av_packet_free)(&mut self.pkt);
            }
            if !self.frame.is_null() {
                (ff.av_frame_free)(&mut self.frame);
            }
            if !self.vctx.is_null() {
                (ff.avcodec_free_context)(&mut self.vctx);
            }
            if !self.actx.is_null() {
                (ff.avcodec_free_context)(&mut self.actx);
            }
            if !self.fmt.is_null() {
                (ff.avformat_close_input)(&mut self.fmt);
            }
        }
    }
}

impl Drop for Decoder {
    fn drop(&mut self) {
        self.close();
    }
}
