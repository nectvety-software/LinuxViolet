//! `nova-aplay` - play/record audio through the raw ALSA uAPI.
//!
//!   nova-aplay file.wav
//!   nova-aplay tone <Hz> <ms>
//!   nova-aplay record <out.wav> [seconds]

use nova_device::audio;

fn usage() -> &'static str {
    "nova-aplay 0.1.0\n\
     usage: nova-aplay <file.wav> | tone <Hz> <ms> | record <out.wav> [seconds]\n"
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.iter().any(|a| a == "--version" || a == "-V") {
        println!("nova-aplay {}", env!("CARGO_PKG_VERSION"));
        return;
    }
    let result = match args.first().map(String::as_str) {
        Some("tone") => {
            let hz: u32 = args.get(1).and_then(|s| s.parse().ok()).unwrap_or(440);
            let ms: u32 = args.get(2).and_then(|s| s.parse().ok()).unwrap_or(500);
            println!("tone {hz} Hz {ms} ms");
            audio::play_pcm(&audio::tone(48_000, hz, ms), 48_000, 2)
        }
        Some("record") => match args.get(1) {
            Some(path) => {
                let secs = args.get(2).and_then(|s| s.parse().ok()).unwrap_or(3);
                println!("recording {secs}s -> {path}");
                audio::record_wav(path, secs)
            }
            None => {
                eprint!("{}", usage());
                std::process::exit(2);
            }
        },
        Some(path) if !path.starts_with('-') => {
            println!("playing {path}");
            audio::play_wav(path)
        }
        _ => {
            print!("{}", usage());
            return;
        }
    };
    if let Err(e) = result {
        eprintln!("nova-aplay: {e}");
        std::process::exit(1);
    }
}
