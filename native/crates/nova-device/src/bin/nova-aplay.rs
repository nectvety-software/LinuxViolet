//! `nova-aplay` - play/record audio through the raw ALSA uAPI.
//!
//!   nova-aplay file.wav
//!   nova-aplay tone <Hz> <ms>
//!   nova-aplay record <out.wav> [seconds]

use nova_device::audio;

fn usage() -> &'static str {
    "nova-aplay 0.1.0\n\
     usage: nova-aplay <file.wav> | tone <Hz> <ms> | record <out.wav> [seconds]\n\
            nova-aplay mixer list\n\
            nova-aplay mixer get <NAME>\n\
            nova-aplay mixer set <NAME> <VALUE[,VALUE...]>\n"
}

fn mixer_cmd(args: &[String]) -> std::io::Result<()> {
    let to_io = |e: String| std::io::Error::new(std::io::ErrorKind::Other, e);
    match args.get(1).map(String::as_str) {
        Some("list") => {
            let m = audio::Mixer::open_default()?;
            for c in m.controls()? {
                println!(
                    "{:<32} type={} count={} range={}..{}",
                    c.name, c.type_, c.count, c.min, c.max
                );
            }
        }
        Some("get") => {
            let name = args.get(2).ok_or_else(|| to_io("mixer get NAME".into()))?;
            let m = audio::Mixer::open_default()?;
            println!("{name} = {:?}", m.get(name)?);
        }
        Some("set") => {
            let name = args
                .get(2)
                .ok_or_else(|| to_io("mixer set NAME VALUE[,VALUE]".into()))?;
            let raw = args
                .get(3)
                .ok_or_else(|| to_io("mixer set NAME VALUE[,VALUE]".into()))?;
            let values: Vec<i32> = raw
                .split(',')
                .map(|s| s.trim().parse::<i32>())
                .collect::<Result<_, _>>()
                .map_err(|_| to_io("mixer values must be integers".into()))?;
            let m = audio::Mixer::open_default()?;
            m.set(name, &values)?;
            println!("set {name} = {values:?}");
        }
        _ => {
            eprintln!("usage: nova-aplay mixer list | get NAME | set NAME VALUE[,VALUE]");
        }
    }
    Ok(())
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
        Some("mixer") => mixer_cmd(&args),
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
