//! `nova-sh-utils` - tiny POSIX helpers used by app `run.sh` scripts.
//!
//! Installed as symlinks named `dirname` and `basename`; the program
//! dispatches on argv[0]. This replaces the BusyBox applets without pulling
//! in a whole coreutils.

fn dirname(path: &str) -> String {
    if path.is_empty() {
        return ".".into();
    }
    let trimmed = path.trim_end_matches('/');
    if trimmed.is_empty() {
        return "/".into();
    }
    match trimmed.rfind('/') {
        None => ".".into(),
        Some(0) => "/".into(),
        Some(i) => {
            let d = trimmed[..i].trim_end_matches('/');
            if d.is_empty() {
                "/".into()
            } else {
                d.to_string()
            }
        }
    }
}

fn basename(path: &str) -> String {
    if path.is_empty() {
        return String::new();
    }
    let trimmed = path.trim_end_matches('/');
    if trimmed.is_empty() {
        return "/".into();
    }
    trimmed.rsplit('/').next().unwrap_or(trimmed).to_string()
}

fn main() {
    let argv0 = std::env::args().next().unwrap_or_default();
    let name = argv0.rsplit('/').next().unwrap_or("");
    let arg = std::env::args().nth(1).unwrap_or_default();
    match name {
        "dirname" => println!("{}", dirname(&arg)),
        "basename" => println!("{}", basename(&arg)),
        _ => {
            eprintln!("nova-sh-utils: invoke as dirname or basename");
            std::process::exit(2);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dirname_posix_cases() {
        assert_eq!(dirname("/a/b"), "/a");
        assert_eq!(dirname("/a/b/"), "/a");
        assert_eq!(dirname("a"), ".");
        assert_eq!(dirname("/a"), "/");
        assert_eq!(dirname("/"), "/");
        assert_eq!(dirname(""), ".");
        assert_eq!(dirname("a/b//c"), "a/b");
    }

    #[test]
    fn basename_posix_cases() {
        assert_eq!(basename("/a/b"), "b");
        assert_eq!(basename("/a/b/"), "b");
        assert_eq!(basename("/"), "/");
        assert_eq!(basename("a"), "a");
        assert_eq!(basename(""), "");
    }
}
