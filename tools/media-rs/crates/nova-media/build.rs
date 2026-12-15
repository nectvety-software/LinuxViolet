use std::path::PathBuf;
use std::{env, process};

fn main() {
    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest
        .parent()
        .unwrap()
        .parent()
        .unwrap()
        .to_path_buf();
    let ff = root.join("third_party/ffmpeg/include");
    let wrapper = manifest.join("wrapper.h");

    println!("cargo:rerun-if-changed={}", wrapper.display());
    println!("cargo:rerun-if-changed={}", ff.display());

    // Only the musl build dlopens FFmpeg; the gnu/music build compiles
    // this crate without the video module. Still generate bindings when
    // the target can use them; on host builds bindgen may be absent, so
    // fall back to an empty stub file (video module is cfg-gated out).
    let target = env::var("TARGET").unwrap_or_default();
    let out = PathBuf::from(env::var("OUT_DIR").unwrap()).join("ffmpeg_bindings.rs");
    if !target.contains("musl") && env::var("NOVA_MEDIA_GEN_FFMPEG").is_err() {
        std::fs::write(&out, "// ffmpeg bindings not generated for this target\n")
            .expect("write stub bindings");
        return;
    }

    let clang_args = [
        format!("-I{}", ff.display()),
        // Parse as aarch64-linux-gnu: LP64 layouts are identical to the
        // musl target, and the host has the gnu cross headers installed
        // (it has no musl sysroot for libclang to pick up).
        "--target=aarch64-linux-gnu".to_string(),
        "-DLIBAVFORMAT_BUILD".to_string(),
    ];
    let bindings = bindgen::Builder::default()
        .header(wrapper.to_string_lossy())
        .clang_args(&clang_args)
        .derive_default(true)
        .allowlist_type("AVFormatContext")
        .allowlist_type("AVStream")
        .allowlist_type("AVCodecParameters")
        .allowlist_type("AVCodecContext")
        .allowlist_type("AVCodec")
        .allowlist_type("AVPacket")
        .allowlist_type("AVFrame")
        .allowlist_type("AVRational")
        .allowlist_type("AVChannelLayout")
        .allowlist_type("SwrContext")
        .allowlist_type("AVDictionary")
        .allowlist_type("AVBufferRef")
        .allowlist_function("avformat_open_input")
        .allowlist_function("avformat_find_stream_info")
        .allowlist_function("avformat_find_best_stream")
        .allowlist_function("av_read_frame")
        .allowlist_function("avformat_seek_file")
        .allowlist_function("avformat_close_input")
        .allowlist_function("avcodec_find_decoder")
        .allowlist_function("avcodec_alloc_context3")
        .allowlist_function("avcodec_parameters_to_context")
        .allowlist_function("avcodec_open2")
        .allowlist_function("avcodec_send_packet")
        .allowlist_function("avcodec_receive_frame")
        .allowlist_function("avcodec_free_context")
        .allowlist_function("av_packet_alloc")
        .allowlist_function("av_packet_free")
        .allowlist_function("av_packet_unref")
        .allowlist_function("av_frame_alloc")
        .allowlist_function("av_frame_free")
        .allowlist_function("av_frame_unref")
        .allowlist_function("av_frame_clone")
        .allowlist_function("av_strerror")
        .allowlist_function("av_rescale_q")
        .allowlist_function("av_get_pix_fmt_name")
        .allowlist_function("swr_alloc_set_opts2")
        .allowlist_function("swr_init")
        .allowlist_function("swr_convert")
        .allowlist_function("swr_free")
        .allowlist_function("swr_is_initialized")
        .allowlist_var("AVMEDIA_TYPE_VIDEO")
        .allowlist_var("AVMEDIA_TYPE_AUDIO")
        .allowlist_var("AV_PIX_FMT_.*")
        .allowlist_var("AVSEEK_FLAG_BACKWARD")
        .allowlist_var("AVCOL_SPC_.*")
        .allowlist_var("AVERROR_EOF")
        .allowlist_var("AVERROR_EAGAIN")
        .generate();
    match bindings {
        Ok(b) => {
            b.write_to_file(&out).expect("write bindings");
        }
        Err(e) => {
            eprintln!("bindgen failed: {e}");
            process::exit(1);
        }
    }
}
