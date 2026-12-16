use std::env;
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
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-kb.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-kb.h").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-clipboard.c").display());
    println!("cargo:rerun-if-changed={}", ui_kit.join("nova-clipboard.h").display());

    if !target.starts_with("aarch64") {
        return;
    }
    let cc = "aarch64-linux-gnu-gcc-12";
    let mut objs = Vec::new();
    for (src, extra) in [
        (native.join("vui.c"), Vec::<String>::new()),
        (ui_kit.join("nova-ui.c"), Vec::<String>::new()),
        (ui_kit.join("nova-gesture.c"), Vec::<String>::new()),
        (ui_kit.join("nova-kb.c"), Vec::<String>::new()),
        (ui_kit.join("nova-clipboard.c"), Vec::<String>::new()),
        (ui_kit.join("nova-status.c"), Vec::<String>::new()),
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
