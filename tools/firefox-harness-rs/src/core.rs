//! Logic thuần (không phụ thuộc unix) của harness — test được trên host.

use std::fmt::Write as FmtWrite;

/// Kiểm tra `/proc/self/mountinfo` có mount point `target` hay không.
/// mountinfo có field thứ 5 là mount point (escape `\040` cho dấu cách).
pub fn mountinfo_has(text: &str, target: &str) -> bool {
    for line in text.lines() {
        let mut it = line.split(' ');
        let _ = (it.next(), it.next(), it.next(), it.next());
        if let Some(mp) = it.next() {
            if mp == target || mp.replace("\\040", " ") == target {
                return true;
            }
        }
    }
    false
}

/// Tách "current W x H" trong `xrandr --query` → "WxH".
pub fn parse_screen_q(out: &str) -> Option<String> {
    let idx = out.find("current ")?;
    let rest = &out[idx + "current ".len()..];
    let mut it = rest.split_whitespace();
    let w = it.next()?;
    let x = it.next()?;
    let h = it.next()?;
    if x != "x" {
        return None;
    }
    let w: u32 = w.trim_end_matches(',').parse().ok()?;
    let h: u32 = h.trim_end_matches(',').parse().ok()?;
    Some(format!("{}x{}", w, h))
}

/// Sinh nội dung `xorg.conf` giống hệt `write_xorg_conf` của harness.sh.
pub fn xorg_conf(
    accel: &str,
    shadow: &str,
    swcursor: &str,
    touch: &str,
    kb: &str,
    ms: &str,
    ut: &str,
) -> String {
    let mut s = String::new();
    let _ = write!(
        s,
        "Section \"ServerFlags\"\n    Option \"AutoAddDevices\" \"false\"\nEndSection\n\
         Section \"Device\"\n    Identifier \"ms\"\n    Driver \"modesetting\"\n\
         \x20   Option \"AccelMethod\" \"{}\"\n    Option \"ShadowFB\" \"{}\"\n\
         \x20   Option \"SWcursor\" \"{}\"\n    Option \"PageFlip\" \"false\"\nEndSection\n\
         Section \"Monitor\"\n    Identifier \"mon\"\n    Option \"Primary\" \"true\"\nEndSection\n\
         Section \"Screen\"\n    Identifier \"screen\"\n    Device \"ms\"\n    Monitor \"mon\"\n\
         \x20   DefaultDepth 24\n    SubSection \"Display\"\n        Depth 24\n\
         \x20       Modes \"1080x2340\"\n    EndSubSection\nEndSection\n\
         Section \"InputDevice\"\n    Identifier \"touch\"\n    Driver \"evdev\"\n\
         \x20   Option \"Device\" \"{}\"\n    Option \"CorePointer\" \"true\"\nEndSection\n",
        accel, shadow, swcursor, touch
    );
    if !kb.is_empty() {
        let _ = write!(
            s,
            "Section \"InputDevice\"\n    Identifier \"oskbd\"\n    Driver \"evdev\"\n\
             \x20   Option \"Device\" \"{}\"\n    Option \"CoreKeyboard\" \"true\"\nEndSection\n",
            kb
        );
    }
    if !ms.is_empty() {
        let _ = write!(
            s,
            "Section \"InputDevice\"\n    Identifier \"osmouse\"\n    Driver \"evdev\"\n\
             \x20   Option \"Device\" \"{}\"\nEndSection\n",
            ms
        );
    }
    if !ut.is_empty() {
        let _ = write!(
            s,
            "Section \"InputDevice\"\n    Identifier \"utouch\"\n    Driver \"evdev\"\n\
             \x20   Option \"Device\" \"{}\"\n    Option \"SendCoreEvents\" \"true\"\nEndSection\n",
            ut
        );
    }
    s.push_str(
        "Section \"ServerLayout\"\n    Identifier \"layout\"\n    Screen \"screen\"\n\
         \x20   InputDevice \"touch\" \"CorePointer\"\n",
    );
    if !kb.is_empty() {
        s.push_str("    InputDevice \"oskbd\" \"CoreKeyboard\"\n");
    }
    if !ms.is_empty() {
        s.push_str("    InputDevice \"osmouse\" \"SendCoreEvents\"\n");
    }
    if !ut.is_empty() {
        s.push_str("    InputDevice \"utouch\" \"SendCoreEvents\"\n");
    }
    s.push_str("EndSection\n");
    s
}

/// `/proc/<pid>/cmdline` (NUL → dấu cách).
pub fn cmdline_from_bytes(bytes: &[u8]) -> String {
    let mut s = String::new();
    for &c in bytes {
        s.push(if c == 0 { ' ' } else { c as char });
    }
    s
}

/// Đọc `KB=...` / `MOUSE=...` từ `$BASE/osk.fifo.nodes` (nb_helper daemon).
pub fn parse_helper_nodes(text: &str) -> (String, String) {
    let mut kb = String::new();
    let mut ms = String::new();
    for tok in text.split_whitespace() {
        if let Some(v) = tok.strip_prefix("KB=") {
            kb = v.to_string();
        } else if let Some(v) = tok.strip_prefix("MOUSE=") {
            ms = v.to_string();
        }
    }
    (kb, ms)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn screen_q_parses_standard_line() {
        let out = "Screen 0: minimum 320 x 200, current 1080 x 2340, maximum 4096 x 4096\n";
        assert_eq!(parse_screen_q(out).as_deref(), Some("1080x2340"));
    }

    #[test]
    fn screen_q_handles_comma_and_bad_input() {
        assert_eq!(
            parse_screen_q("current 1792 x 2340, maximum 4096 x 4096").as_deref(),
            Some("1792x2340")
        );
        assert_eq!(parse_screen_q("no screen here"), None);
        assert_eq!(parse_screen_q("current 1080 y 2340"), None);
        assert_eq!(parse_screen_q("current 1080 x abc"), None);
    }

    #[test]
    fn mountinfo_detects_mountpoints() {
        let mi = "36 35 98:0 /mnt1 /mnt2 rw,noatime master:1 - ext3 /dev/root rw\n\
                  40 30 0:50 / /opt/geckoroot/proc rw,relatime - proc proc rw\n\
                  41 30 0:51 / /opt/gecko\\040root/x rw - tmpfs x rw\n";
        assert!(mountinfo_has(mi, "/opt/geckoroot/proc"));
        assert!(!mountinfo_has(mi, "/opt/geckoroot/sys"));
        assert!(mountinfo_has(mi, "/opt/gecko root/x"));
        assert!(!mountinfo_has("", "/anything"));
    }

    #[test]
    fn xorg_conf_matches_original_layout() {
        let c = xorg_conf("none", "true", "true", "/dev/input/event1", "", "", "");
        assert!(c.contains("Section \"ServerFlags\"\n    Option \"AutoAddDevices\" \"false\"\nEndSection\n"));
        assert!(c.contains("    Option \"AccelMethod\" \"none\"\n"));
        assert!(c.contains("    Option \"ShadowFB\" \"true\"\n"));
        assert!(c.contains("    Option \"SWcursor\" \"true\"\n"));
        assert!(c.contains("    Option \"PageFlip\" \"false\"\n"));
        assert!(c.contains("    Option \"Device\" \"/dev/input/event1\"\n"));
        assert!(c.contains("        Depth 24\n        Modes \"1080x2340\"\n"));
        assert_eq!(c.matches("Section \"InputDevice\"").count(), 1);
        assert!(c.ends_with("Section \"ServerLayout\"\n    Identifier \"layout\"\n    Screen \"screen\"\n    InputDevice \"touch\" \"CorePointer\"\nEndSection\n"));
        // Không có dòng nào bị mất thụt lề 4 dấu cách do nối chuỗi.
        assert!(!c.contains("\n   Option") && !c.contains("\n  Option") && !c.contains("\n Option"));
    }

    #[test]
    fn xorg_conf_includes_optional_devices() {
        let c = xorg_conf(
            "glamor",
            "true",
            "true",
            "/dev/input/event1",
            "/dev/input/event2",
            "/dev/input/event3",
            "/dev/input/event6",
        );
        assert!(c.contains("Identifier \"oskbd\""));
        assert!(c.contains("Option \"CoreKeyboard\" \"true\""));
        assert!(c.contains("Identifier \"osmouse\""));
        assert!(c.contains("Identifier \"utouch\""));
        assert!(c.contains("Option \"SendCoreEvents\" \"true\""));
        assert_eq!(c.matches("Section \"InputDevice\"").count(), 4);
        assert!(c.contains("    InputDevice \"oskbd\" \"CoreKeyboard\"\n"));
        assert!(c.contains("    InputDevice \"osmouse\" \"SendCoreEvents\"\n"));
        assert!(c.contains("    InputDevice \"utouch\" \"SendCoreEvents\"\n"));
        assert!(c.contains("    Option \"AccelMethod\" \"glamor\"\n"));
    }

    #[test]
    fn cmdline_conversion() {
        assert_eq!(
            cmdline_from_bytes(b"/usr/bin/firefox-esr\0--no-remote\0"),
            "/usr/bin/firefox-esr --no-remote "
        );
        assert_eq!(cmdline_from_bytes(b""), "");
    }

    #[test]
    fn helper_nodes_parse() {
        let (kb, ms) = parse_helper_nodes("KB=event2 MOUSE=event3 TOUCH=event1\n");
        assert_eq!(kb, "event2");
        assert_eq!(ms, "event3");
        let (kb, ms) = parse_helper_nodes("");
        assert!(kb.is_empty() && ms.is_empty());
        let (kb, ms) = parse_helper_nodes("MOUSE=event9");
        assert!(kb.is_empty());
        assert_eq!(ms, "event9");
    }
}
