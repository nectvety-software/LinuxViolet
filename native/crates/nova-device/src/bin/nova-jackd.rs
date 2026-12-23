//! `nova-jackd` - follows the 3.5 mm jack and re-routes audio.
//!
//! Polls the WCD937x MBHC mixer control (`HPH Type`): when a headset is
//! plugged it applies the headphone route, when unplugged the speaker route.
//! Runs as a service under nova-init; the routing tables live in
//! `nova_device::audio`.

use std::time::Duration;

use nova_device::audio::{route_headphone, route_mic, route_speaker, Mixer};

fn hph_type(m: &Mixer) -> i32 {
    m.get("HPH Type")
        .ok()
        .and_then(|v| v.first().copied())
        .unwrap_or(0)
}

fn main() {
    let mut last = -1i32;
    loop {
        if let Ok(m) = Mixer::open_default() {
            let t = hph_type(&m);
            if t != last {
                last = t;
                let warnings = if t != 0 {
                    println!("nova-jackd: headset plugged (HPH Type {t}) -> headphone");
                    route_headphone(&m)
                } else {
                    println!("nova-jackd: no headset -> speaker");
                    let mut w = route_speaker(&m, 0);
                    w.extend(route_mic(&m, 8, 84));
                    w
                };
                for w in warnings {
                    eprintln!("nova-jackd: {w}");
                }
            }
        }
        std::thread::sleep(Duration::from_millis(500));
    }
}
