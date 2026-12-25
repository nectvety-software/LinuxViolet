//! Photon Gallery cho NovaLinux (binary thay `nova-gallery`).

fn main() {
    let code = nova_gallery::app::run();
    if code != 0 {
        std::process::exit(code);
    }
}
