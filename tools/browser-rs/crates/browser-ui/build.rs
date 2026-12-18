use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let native = manifest.parent().unwrap().parent().unwrap().join("native");
    let root = manifest.parent().unwrap().parent().unwrap().parent().unwrap().parent().unwrap();
    let ui_kit = root.join("tools/ui-kit");
    let vqg = root.join("tools/vqg/engine");
    let stb = root.join("tools/browser/vendor");
    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let target = env::var("TARGET").unwrap();

    for f in ["vui.c"] {
        println!("cargo:rerun-if-changed={}", native.join(f).display());
    }
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-ui.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-gesture.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-home-indicator.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-home-indicator.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-kb.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-kb.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-clipboard.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-clipboard.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-media-volume.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-media-volume.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-scroll.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-scroll.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-flashlight.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-flashlight.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-volume.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-volume.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-status.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-status.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-ui.h").display());
    println!("cargo:rerun-if-env-changed=NOVA_VQE_UI_ROOT");

    if !target.starts_with("aarch64") {
        return;
    }
    let cc = "aarch64-linux-gnu-gcc-12";

    // Rootfs builds resolve the OS UI components from the installed .vqe
    // packages (statusbar/keyboard/clipboard/gesture/ui).  Link those exact
    // archives into libvui.a so every Rust front-end (browser, music player,
    // video player) uses the same UI components as the shell and the QEAF
    // runtime.  Standalone builds without the resolved tree fall back to
    // compiling the canonical ui-kit sources below.
    if let Ok(root) = env::var("NOVA_VQE_UI_ROOT") {
        let res = PathBuf::from(root);
        if res.join("include").is_dir() && res.join("lib").is_dir() {
            let obj = out.join("vui.o");
            let status = Command::new(cc)
                .args(["-c", "-O2", "-static", "-Wno-unused-parameter"])
                .args(["-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0"])
                .arg("-I").arg(&native)
                .arg("-I").arg(res.join("include"))
                .arg("-I").arg(&vqg)
                .arg("-I").arg(&stb)
                .arg("-o").arg(&obj)
                .arg(native.join("vui.c"))
                .status()
                .expect("gcc failed");
            assert!(status.success(), "compile vui.c");
            let combine = out.join("vqe_objs");
            let _ = fs::remove_dir_all(&combine);
            fs::create_dir_all(&combine).expect("vqe_objs mkdir");
            for name in [
                "libnova-keyboard.a",
                "libnova-status.a",
                "libnova-ui.a",
                "libnova-gesture.a",
                "libnova-home-indicator.a",
                "libnova-clipboard.a",
                "libnova-volume.a",
                "libnova-media-volume.a",
                "libnova-scroll.a",
                "libnova-flashlight.a",
            ] {
                let archive = res.join("lib").join(name);
                println!("cargo:rerun-if-changed={}", archive.display());
                let st = Command::new("aarch64-linux-gnu-ar")
                    .arg("x").arg(&archive)
                    .current_dir(&combine)
                    .status()
                    .expect("ar extract failed");
                assert!(st.success(), "extract {:?}", archive);
            }
            let lib = out.join("libvui.a");
            let _ = fs::remove_file(&lib);
            let mut ar = Command::new("aarch64-linux-gnu-ar");
            ar.arg("rcs").arg(&lib).arg(&obj);
            let mut n = 0;
            for entry in fs::read_dir(&combine).expect("read vqe_objs") {
                let path = entry.expect("vqe_objs entry").path();
                if path.extension().and_then(|e| e.to_str()) == Some("o") {
                    ar.arg(&path);
                    n += 1;
                }
            }
            assert!(n > 0, "no component objects found in {:?}", res);
            let st = ar.status().expect("ar failed");
            assert!(st.success());
            println!("cargo:rustc-link-search=native={}", out.display());
            println!("cargo:rustc-link-lib=static=vui");
            println!("cargo:rustc-link-lib=m");
            return;
        }
    }

    let mut objs = Vec::new();
    for (src, extra) in [
        (native.join("vui.c"), Vec::<String>::new()),
        (ui_kit.join("nova-ui.c"), Vec::<String>::new()),
        (ui_kit.join("nova-gesture.c"), Vec::<String>::new()),
        (ui_kit.join("nova-home-indicator.c"), Vec::<String>::new()),
        (ui_kit.join("nova-kb.c"), Vec::<String>::new()),
        (ui_kit.join("nova-clipboard.c"), Vec::<String>::new()),
        (ui_kit.join("nova-status.c"), Vec::<String>::new()),
        (ui_kit.join("nova-volume.c"), Vec::<String>::new()),
        (ui_kit.join("nova-media-volume.c"), Vec::<String>::new()),
        (ui_kit.join("nova-scroll.c"), Vec::<String>::new()),
        (ui_kit.join("nova-flashlight.c"), Vec::<String>::new()),
    ] {
        let obj = out.join(format!(
            "{}.o",
            src.file_stem().unwrap().to_string_lossy()
        ));
        let status = Command::new(cc)
            .args(["-c", "-O2", "-static", "-Wno-unused-parameter"])
            // No fortify: the same objects are linked into both the
            // glibc-static browser/music binaries and the musl-dynamic
            // video player, and __*_chk symbols exist only in glibc.
            .args(["-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0"])
            .arg("-I").arg(&native)
            .arg("-I").arg(&ui_kit)
            .arg("-I").arg(&vqg)
            .arg("-I").arg(&stb)
            .args(extra)
            .arg("-o").arg(&obj)
            .arg(&src)
            .status()
            .expect("gcc failed");
        assert!(status.success(), "compile {:?}", src);
        objs.push(obj);
    }
    let lib = out.join("libvui.a");
    let _ = std::fs::remove_file(&lib);
    let status = Command::new("aarch64-linux-gnu-ar")
        .arg("rcs").arg(&lib).args(&objs)
        .status().expect("ar failed");
    assert!(status.success());
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=vui");
    println!("cargo:rustc-link-lib=m");
    let _ = stb;
}
