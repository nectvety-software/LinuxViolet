//! nova-livewall — headless media helper for the Wallpaper app.
//!
//! Two modes:
//!   pack  <video> <out.pack> [w h fps frames]
//!       Decode the video with FFmpeg (via nova-media) and write a looping
//!       NVLP v1 pack: 64-byte little-endian header followed by RGB565
//!       frames, cover-cropped to the target portrait size.
//!   still <video> <out.bmp> [w h at_ms]
//!       Decode one cover-cropped frame and write a 24-bit BMP image that
//!       the shell's stb_image decoder can load as a static wallpaper.
//!
//! The shell mmaps the pack directly; this binary only runs while the user
//! applies a wallpaper from the Wallpaper app.

use nova_media::convert::{convert, display_size, View};
use nova_media::video::{Decoder, PacketOut, VideoFrameData};
use nova_media::ff;
use std::env;
use std::fs::File;
use std::io::{BufWriter, Seek, SeekFrom, Write};
use std::process::exit;

const SIG: &str = "nova-livewall";

fn usage() -> ! {
    eprintln!("usage:");
    eprintln!("  {SIG} pack <video> <out.pack> [w h fps frames]");
    eprintln!("  {SIG} still <video> <out.bmp> [w h at_ms]");
    exit(2);
}

fn parse_u(s: &str, what: &str) -> u32 {
    s.parse::<u32>().unwrap_or_else(|_| {
        eprintln!("{SIG}: invalid {what}: {s}");
        exit(2);
    })
}

fn view_for(f: &VideoFrameData, tw: i32, th: i32) -> View {
    let rot = f.rotation;
    let (dw, dh) = display_size(f, rot);
    let dw = dw.max(1.0);
    let dh = dh.max(1.0);
    // Cover-crop in display space: keep the aspect of the target frame.
    let scale = (tw as f32 / dw).max(th as f32 / dh);
    let mut sw = tw as f32 / scale;
    let mut sh = th as f32 / scale;
    if sw > dw {
        sw = dw;
    }
    if sh > dh {
        sh = dh;
    }
    View {
        src_x: (dw - sw) * 0.5,
        src_y: (dh - sh) * 0.5,
        src_w: sw.max(1.0),
        src_h: sh.max(1.0),
        rotation: rot,
        full_range: matches!(
            f.format,
            ff::PF_YUVJ420P | ff::PF_YUVJ422P | ff::PF_YUVJ444P
        ),
        bt709: f.color_space == ff::COL_BT709,
    }
}

fn frame_rgb(f: &VideoFrameData, tw: i32, th: i32, rgb: &mut Vec<u8>) {
    let view = view_for(f, tw, th);
    convert(f, &view, tw, th, rgb);
}

fn rgb_to_565(rgb: &[u8], out: &mut Vec<u8>) {
    out.clear();
    out.reserve(rgb.len() / 3 * 2);
    let mut i = 0;
    while i + 2 < rgb.len() {
        let r = (rgb[i] as u16) >> 3;
        let g = (rgb[i + 1] as u16) >> 2;
        let b = (rgb[i + 2] as u16) >> 3;
        let v = (r << 11) | (g << 5) | b;
        out.push((v & 0xFF) as u8);
        out.push((v >> 8) as u8);
        i += 3;
    }
}

fn write_bmp(path: &str, rgb: &[u8], w: i32, h: i32) -> Result<(), String> {
    let f = File::create(path).map_err(|e| format!("create {path}: {e}"))?;
    let mut bw = BufWriter::new(f);
    let row_bytes = (w as usize) * 3;
    let pad = (4 - (row_bytes % 4)) % 4;
    let img_size = ((row_bytes + pad) * h as usize) as u32;
    let file_size = 54 + img_size;
    let mut hdr = [0u8; 54];
    hdr[0] = b'B';
    hdr[1] = b'M';
    hdr[2..6].copy_from_slice(&file_size.to_le_bytes());
    hdr[10..14].copy_from_slice(&54u32.to_le_bytes());
    hdr[14..18].copy_from_slice(&40u32.to_le_bytes());
    hdr[18..22].copy_from_slice(&(w as i32).to_le_bytes());
    hdr[22..26].copy_from_slice(&(h as i32).to_le_bytes());
    hdr[26..28].copy_from_slice(&1u16.to_le_bytes());
    hdr[28..30].copy_from_slice(&24u16.to_le_bytes());
    hdr[34..38].copy_from_slice(&img_size.to_le_bytes());
    bw.write_all(&hdr).map_err(|e| format!("write bmp hdr: {e}"))?;
    let mut row = vec![0u8; row_bytes + pad];
    for y in (0..h as usize).rev() {
        for x in 0..w as usize {
            let s = (y * w as usize + x) * 3;
            // BMP rows are BGR, bottom-up.
            row[x * 3] = rgb[s + 2];
            row[x * 3 + 1] = rgb[s + 1];
            row[x * 3 + 2] = rgb[s];
        }
        for p in row_bytes..row_bytes + pad {
            row[p] = 0;
        }
        bw.write_all(&row).map_err(|e| format!("write bmp row: {e}"))?;
    }
    bw.flush().map_err(|e| format!("flush bmp: {e}"))?;
    Ok(())
}

fn cmd_pack(args: &[String]) -> Result<(), String> {
    if args.len() < 2 || args.len() > 6 {
        usage();
    }
    let input = &args[0];
    let output = &args[1];
    let tw = if args.len() > 2 { parse_u(&args[2], "width") as i32 } else { 540 };
    let th = if args.len() > 3 { parse_u(&args[3], "height") as i32 } else { 1170 };
    let fps = if args.len() > 4 { parse_u(&args[4], "fps") } else { 8 };
    let frames = if args.len() > 5 { parse_u(&args[5], "frames") as usize } else { 48 };
    if tw <= 0 || th <= 0 || tw > 4096 || th > 4096 {
        return Err("invalid target size".into());
    }
    if fps < 1 || fps > 60 {
        return Err("fps must be 1..60".into());
    }
    if frames < 1 || frames > 20000 {
        return Err("frames must be 1..20000".into());
    }
    let frame_bytes = (tw as u32) * (th as u32) * 2;
    let mut dec = Decoder::open(input)?;
    let mut file = File::create(output).map_err(|e| format!("create {output}: {e}"))?;
    let mut hdr = [0u8; 64];
    hdr[0..4].copy_from_slice(b"NVLP");
    hdr[4..6].copy_from_slice(&1u16.to_le_bytes());
    hdr[6..8].copy_from_slice(&64u16.to_le_bytes());
    hdr[8..10].copy_from_slice(&(tw as u16).to_le_bytes());
    hdr[10..12].copy_from_slice(&(th as u16).to_le_bytes());
    hdr[12..14].copy_from_slice(&(fps as u16).to_le_bytes());
    hdr[14..16].copy_from_slice(&0u16.to_le_bytes());
    hdr[16..20].copy_from_slice(&(frames as u32).to_le_bytes());
    hdr[20..24].copy_from_slice(&frame_bytes.to_le_bytes());
    file.write_all(&hdr).map_err(|e| format!("write header: {e}"))?;

    let mut rgb: Vec<u8> = Vec::new();
    let mut cur565: Vec<u8> = Vec::new();
    let mut last565: Vec<u8> = Vec::new();
    let mut produced = 0usize;
    let mut passes = 0usize;

    while produced < frames && passes < 64 {
        passes += 1;
        if passes > 1 {
            if dec.seek_us(0).is_err() {
                break;
            }
        }
        let mut got = false;
        let mut base_pts: i64 = 0;
        let mut next_target: i64 = 0;
        let mut pass_emitted = 0usize;
        loop {
            match dec.next()? {
                PacketOut::Video(f) => {
                    let pts = f.pts_us;
                    if !got {
                        base_pts = if pts > 0 { pts } else { 0 };
                    }
                    let rel = if pts < 0 { 0 } else { (pts - base_pts).max(0) };
                    let emit = !got || rel >= next_target;
                    if emit {
                        frame_rgb(&f, tw, th, &mut rgb);
                        rgb_to_565(&rgb, &mut cur565);
                        file.write_all(&cur565)
                            .map_err(|e| format!("write frame: {e}"))?;
                        last565.clear();
                        last565.extend_from_slice(&cur565);
                        produced += 1;
                        pass_emitted += 1;
                        got = true;
                        // Native timestamp of the next target frame in this pass.
                        next_target = (pass_emitted as i64) * 1_000_000 / (fps as i64);
                        if produced >= frames {
                            break;
                        }
                    }
                }
                PacketOut::Audio(_) => {}
                PacketOut::Eof => break,
            }
        }
        if !got {
            break;
        }
    }
    if produced == 0 {
        let _ = std::fs::remove_file(output);
        return Err(format!("no video frames decoded from {input}"));
    }
    while produced < frames {
        file.write_all(&last565).map_err(|e| format!("write repeat frame: {e}"))?;
        produced += 1;
    }
    file.flush().map_err(|e| format!("flush pack: {e}"))?;
    // The shell only requires the file to be at least 64 + frames*frame_bytes.
    let _ = file.seek(SeekFrom::Start(0));
    println!("PACK-OK {output} {tw}x{th} fps={fps} frames={frames}");
    dec.close();
    Ok(())
}

fn cmd_still(args: &[String]) -> Result<(), String> {
    if args.len() < 2 || args.len() > 5 {
        usage();
    }
    let input = &args[0];
    let output = &args[1];
    let tw = if args.len() > 2 { parse_u(&args[2], "width") as i32 } else { 1080 };
    let th = if args.len() > 3 { parse_u(&args[3], "height") as i32 } else { 2340 };
    let at_ms = if args.len() > 4 { parse_u(&args[4], "at_ms") as i64 } else { 0 };
    if tw <= 0 || th <= 0 || tw > 4096 || th > 4096 {
        return Err("invalid target size".into());
    }
    let mut dec = Decoder::open(input)?;
    let mut rgb: Vec<u8> = Vec::new();
    let mut have = false;
    let mut base_pts: Option<i64> = None;
    let target_us = at_ms * 1000;
    loop {
        match dec.next()? {
            PacketOut::Video(f) => {
                let pts = f.pts_us;
                if base_pts.is_none() {
                    base_pts = Some(if pts > 0 { pts } else { 0 });
                }
                frame_rgb(&f, tw, th, &mut rgb);
                have = true;
                let rel = if pts < 0 { 0 } else { pts - base_pts.unwrap_or(0) };
                if at_ms == 0 || rel >= target_us {
                    break;
                }
            }
            PacketOut::Audio(_) => {}
            PacketOut::Eof => break,
        }
    }
    if !have {
        return Err(format!("no video frame decoded from {input}"));
    }
    write_bmp(output, &rgb, tw, th)?;
    dec.close();
    println!("STILL-OK {output} {tw}x{th}");
    Ok(())
}

fn main() {
    let args: Vec<String> = env::args().collect();
    if args.len() < 2 {
        usage();
    }
    let r = match args[1].as_str() {
        "pack" => cmd_pack(&args[2..]),
        "still" => cmd_still(&args[2..]),
        "-h" | "--help" | "help" => usage(),
        other => Err(format!("unknown mode: {other}")),
    };
    if let Err(e) = r {
        eprintln!("{SIG}: {e}");
        exit(1);
    }
}
