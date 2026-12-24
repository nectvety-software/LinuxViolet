//! Photon Gallery design tokens (ported from styles.css).
//!
//! Mọi kích thước đi qua `dp()` theo contract `1 dp = min(W,H)/360` của
//! NovaLinux. Bảng màu lấy trực tiếp từ `Photon_Gallery/styles.css`.

pub const BG: u32 = 0x1410_0e;
pub const BG_DEEP: u32 = 0x0c0a_09;
pub const SURFACE: u32 = 0x251f_1c;
pub const SURFACE_SOFT: u32 = 0x1c17_14;
pub const INK: u32 = 0xf5f1_ec;
pub const INK_TITLE: u32 = 0xf7f2_ec;
pub const MUTED: u32 = 0xb6ac_a3;
pub const MUTED_DIM: u32 = 0xa99f_97;
pub const ACCENT: u32 = 0xa8d8_ea;
pub const ACCENT_INK: u32 = 0x0b2a_33;
pub const DOCK_ACTIVE: u32 = 0xa36b_3a;
pub const DOCK_ACTIVE_TEAL: u32 = 0x1962_71;
pub const DANGER: u32 = 0x5b2f_2c;
pub const DANGER_INK: u32 = 0xf5d3_cd;

/// Onboarding palette (xanh đậm, khác với chủ đề ấm của thư viện).
pub const ONB_BG: u32 = 0x061a_20;
pub const ONB_ACCENT: u32 = 0xa8d8_ea;
pub const ONB_CARD: u32 = 0x0b3d_49;

pub const DOCK_TABS: [&str; 4] = ["Photos", "Albums", "Collections", "Search"];

/// Đơn vị pixel trên 1 dp, theo min(W,H)/360 (tối thiểu 1).
pub const fn unit(w: u32, h: u32) -> u32 {
    let m = if w < h { w } else { h };
    let u = m / 360;
    if u > 0 { u } else { 1 }
}

pub const fn dp(v: i32, u: i32) -> i32 {
    v * u
}

/// Chiều cao thanh trạng thái OS (theo contract NovaLinux: 150 px ở 1080×2340).
/// Không vẽ đè lên vùng cử chỉ đáy (171 px) hay cạnh Back.
pub const SAFE_STATUS_PX: i32 = 150;
pub const SAFE_GESTURE_PX: i32 = 171;
pub const SAFE_SIDE_PX: i32 = 90;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dp_matches_novalinux_grid() {
        assert_eq!(unit(1080, 2340), 3);
        assert_eq!(dp(16, unit(1080, 2340) as i32), 48);
        assert_eq!(unit(2340, 1080), 3);
        assert_eq!(unit(100, 100), 1);
    }

    #[test]
    fn palette_matches_styles_css() {
        assert_eq!(BG, 0x1410_0e);
        assert_eq!(INK, 0xf5f1_ec);
        assert_eq!(ACCENT, 0xa8d8_ea);
        assert_eq!(DOCK_TABS.len(), 4);
    }
}
