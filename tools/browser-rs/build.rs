//! Compiles the vendored QuickJS-ng and the legacy `js.c` mini-DOM (already
//! used by `nova-browser-c`) into a static library so the Rust engine can run
//! page scripts through the same sandbox.

use std::path::PathBuf;

fn main() {
    let crate_dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let browser = crate_dir.join("..").join("browser");
    let vendor = browser.join("vendor");

    for f in [
        "js.c",
        "vendor/quickjs.c",
        "vendor/dtoa.c",
        "vendor/libregexp.c",
        "vendor/libunicode.c",
    ] {
        println!("cargo:rerun-if-changed={}", browser.join(f).display());
    }

    cc::Build::new()
        .files([
            browser.join("js.c"),
            vendor.join("quickjs.c"),
            vendor.join("dtoa.c"),
            vendor.join("libregexp.c"),
            vendor.join("libunicode.c"),
        ])
        .include(&browser)
        .include(&vendor)
        .opt_level(2)
        .warnings(false)
        .define("_GNU_SOURCE", None)
        .compile("novaquickjs");
}
