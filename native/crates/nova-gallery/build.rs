use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let root = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap())
        .join("../../..")
        .canonicalize()
        .unwrap();
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let arch = env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_default();
    let host = arch == "x86_64";

    let cc = if host {
        "gcc".to_string()
    } else {
        env::var("CC").unwrap_or_else(|_| "aarch64-linux-gnu-gcc-12".into())
    };
    let ar = if host {
        "ar"
    } else {
        "aarch64-linux-gnu-ar"
    };

    let ui = root.join("tools/ui-kit");
    let vqe = root.join("tools/vqgraphies/engine");
    let vqg = root.join("tools/vqgraphies/src");
    let bridge = root.join("native/crates/nova-gallery/bridge");

    let mut srcs: Vec<PathBuf> = vec![bridge.join("gallery_bridge.c")];
    for f in ["vqe.c", "vqe_draw.c", "vqe_font.c", "vqe_display.c", "vqe_path.c"] {
        srcs.push(vqe.join(f));
    }
    srcs.push(vqg.join("vqg_gles.c"));
    if host {
        srcs.push(root.join("tools/shell/host_shim.c"));
        srcs.push(ui.join("nova-status.c"));
        srcs.push(ui.join("nova-gesture.c"));
        srcs.push(ui.join("nova-home-indicator.c"));
        srcs.push(ui.join("nova-status.c"));
        srcs.push(ui.join("nova-kb.c"));
        srcs.push(ui.join("nova-clipboard.c"));
    } else {
        for f in [
            "nova-ui.c",
            "nova-volume.c",
            "nova-gesture.c",
            "nova-home-indicator.c",
            "nova-status.c",
            "nova-kb.c",
            "nova-clipboard.c",
            "nova-copypaste.c",
            "nova-copypaste-ui.c",
        ] {
            srcs.push(ui.join(f));
        }
    }

    let font_file = if host {
        ui.join("fonts/Roboto-wd75.ttf")
    } else {
        PathBuf::from("/usr/share/fonts/Roboto.ttf")
    };
    let icon_file = if host {
        ui.join("fonts/MaterialIcons-Regular.ttf")
    } else {
        PathBuf::from("/usr/share/fonts/MaterialIcons.ttf")
    };

    let mut objs = Vec::new();
    for src in &srcs {
        println!("cargo:rerun-if-changed={}", src.display());
        let obj = out.join(format!("{}.o", src.file_stem().unwrap().to_string_lossy()));
        let mut cmd = Command::new(&cc);
        cmd.args(["-O2", "-std=gnu99", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0", "-c"])
            .arg("-I").arg(&ui)
            .arg("-I").arg(root.join("tools/camera"))
            .arg("-I").arg(&vqe)
            .arg("-I").arg(&vqg)
            .arg("-I").arg(&bridge)
            .arg("-I").arg(root.join("tools/shell"))
            .arg("-I").arg(root.join("tools"))
            .arg(format!("-DNOVA_FONT_FILE=\"{}\"", font_file.display()))
            .arg(format!("-DNOVA_ICON_FONT_FILE=\"{}\"", icon_file.display()))
            .arg(src)
            .arg("-o").arg(&obj);
        if host {
            cmd.arg("-DNOVA_SHELL_HOST").arg("-DGALLERY_HOST");
        }
        // Device build keeps nova-ui.c TTF + Material Icons enabled so kb_draw
        // labels and key icons (backspace/shift/enter) render as outline glyphs
        // and icons, never pixel bitmaps or blank keys. Font files are staged at
        // /usr/share/fonts/Roboto.ttf and MaterialIcons.ttf.
        let status = cmd.status().expect("spawn C compiler");
        assert!(status.success(), "C compile failed: {}", src.display());
        objs.push(obj);
    }

    let lib = out.join("libgallery_bridge.a");
    let _ = std::fs::remove_file(&lib);
    let mut cmd = Command::new(ar);
    cmd.arg("rcs").arg(&lib).args(&objs);
    let status = cmd.status().expect("spawn ar");
    assert!(status.success(), "ar failed");

    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=gallery_bridge");
    if host {
        println!("cargo:rustc-link-lib=m");
    } else {
        // Rust's self-contained aarch64-musl sysroot ships libc but no libm.a.
        let musl = "/root/build/musl-dyn/root/usr/lib";
        if Path::new(musl).join("libm.a").exists() {
            println!("cargo:rustc-link-search=native={}", musl);
            println!("cargo:rustc-link-lib=static=m");
        }
    }
    let _ = Path::new(&root);
}
