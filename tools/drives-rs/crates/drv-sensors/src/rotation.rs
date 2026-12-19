//! Screen rotation policy.
//!
//! Direct port of `bsp/violet/display_orientation.c`: a phone lying flat
//! (small gravity on both axes) keeps its orientation instead of flipping on
//! noise, a dominant axis has to beat the other by 1.30x, and a diagonal hold
//! changes nothing.

/// Display orientation, matching the four rotations of the panel.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Orientation {
    #[default]
    Portrait,
    Landscape,
    PortraitRev,
    LandscapeRev,
}

/// Below this absolute gravity (milli-g) the device is flat: hold.
pub const FLAT_MG: i32 = 250;
/// A dominant axis must beat the other by this factor (1.30 in Q8).
pub const DOMINANCE_Q8: i32 = 332;

impl Orientation {
    /// Rotation in degrees, as applied to the compositor.
    pub const fn degrees(self) -> u16 {
        match self {
            Orientation::Portrait => 0,
            Orientation::Landscape => 90,
            Orientation::PortraitRev => 180,
            Orientation::LandscapeRev => 270,
        }
    }

    pub const fn name(self) -> &'static str {
        match self {
            Orientation::Portrait => "portrait",
            Orientation::Landscape => "landscape",
            Orientation::PortraitRev => "portrait-rev",
            Orientation::LandscapeRev => "landscape-rev",
        }
    }

    /// Parse the CLI form used by the existing shell: "0", "90", "180",
    /// "270" (and "auto", handled by the caller).
    pub fn parse(text: &str) -> Option<Self> {
        match text {
            "0" => Some(Orientation::Portrait),
            "90" => Some(Orientation::Landscape),
            "180" => Some(Orientation::PortraitRev),
            "270" => Some(Orientation::LandscapeRev),
            _ => None,
        }
    }
}

/// The orientation state machine.
#[derive(Debug, Clone, Copy, Default)]
pub struct OrientationPolicy {
    orientation: Orientation,
    auto_rotate: bool,
    gx: i32,
    gy: i32,
}

impl OrientationPolicy {
    pub const fn new() -> Self {
        Self { orientation: Orientation::Portrait, auto_rotate: false, gx: 0, gy: 0 }
    }

    pub fn set_auto_rotate(&mut self, on: bool) {
        self.auto_rotate = on;
    }

    pub fn auto_rotate(&self) -> bool {
        self.auto_rotate
    }

    pub fn orientation(&self) -> Orientation {
        self.orientation
    }

    /// Force an orientation (user setting); returns the effective one.
    pub fn set_orientation(&mut self, o: Orientation) -> Orientation {
        self.orientation = o;
        o
    }

    /// Feed gravity from the accelerometer, in milli-g.
    pub fn feed(&mut self, gx: i32, gy: i32) {
        self.gx = gx;
        self.gy = gy;
    }

    /// Evaluate the policy.  Returns the new orientation when it changed.
    pub fn poll(&mut self) -> Option<Orientation> {
        if !self.auto_rotate {
            return None;
        }
        let ax = self.gx.abs();
        let ay = self.gy.abs();
        if ax + ay < FLAT_MG {
            return None; // lying flat: hold
        }
        let next = if ay * 256 >= ax * DOMINANCE_Q8 {
            if self.gy >= 0 { Orientation::Portrait } else { Orientation::PortraitRev }
        } else if ax * 256 >= ay * DOMINANCE_Q8 {
            if self.gx >= 0 { Orientation::Landscape } else { Orientation::LandscapeRev }
        } else {
            return None; // diagonal: hold
        };
        if next != self.orientation {
            self.orientation = next;
            Some(next)
        } else {
            None
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn degrees_and_names() {
        assert_eq!(Orientation::Portrait.degrees(), 0);
        assert_eq!(Orientation::Landscape.degrees(), 90);
        assert_eq!(Orientation::PortraitRev.degrees(), 180);
        assert_eq!(Orientation::LandscapeRev.degrees(), 270);
        assert_eq!(Orientation::Landscape.name(), "landscape");
        assert_eq!(Orientation::parse("90"), Some(Orientation::Landscape));
        assert_eq!(Orientation::parse("auto"), None);
        assert_eq!(Orientation::parse("45"), None);
    }

    #[test]
    fn no_auto_rotate_means_no_change() {
        let mut p = OrientationPolicy::new();
        p.feed(0, -900);
        assert_eq!(p.poll(), None);
        assert_eq!(p.orientation(), Orientation::Portrait);
        p.set_auto_rotate(true);
        assert_eq!(p.poll(), Some(Orientation::PortraitRev));
    }

    #[test]
    fn flat_phone_holds() {
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        p.feed(100, 100); // 200 mg < 250
        assert_eq!(p.poll(), None);
        assert_eq!(p.orientation(), Orientation::Portrait);
    }

    #[test]
    fn dominant_axis_wins() {
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        // Gravity mostly on Y: portrait by sign (matches the C policy).
        p.feed(0, -900);
        assert_eq!(p.poll(), Some(Orientation::PortraitRev));
        p.feed(0, 900);
        assert_eq!(p.poll(), Some(Orientation::Portrait));
        // Gravity mostly on X: landscape.
        p.feed(900, 0);
        assert_eq!(p.poll(), Some(Orientation::Landscape));
        p.feed(-900, 0);
        assert_eq!(p.poll(), Some(Orientation::LandscapeRev));
    }

    #[test]
    fn diagonal_holds() {
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        p.feed(500, 500); // equal axes: neither dominates
        assert_eq!(p.poll(), None);
    }

    #[test]
    fn dominance_ratio_is_exactly_1_30() {
        // 1300/1000 = 1.30: the Y axis wins by exactly the threshold.
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        p.set_orientation(Orientation::Landscape);
        p.feed(1000, 1300);
        assert_eq!(p.poll(), Some(Orientation::Portrait));
        // 1290/1000 is below the threshold: hold.
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        p.set_orientation(Orientation::Landscape);
        p.feed(1000, 1290);
        assert_eq!(p.poll(), None);
    }

    #[test]
    fn same_orientation_is_not_reported_twice() {
        let mut p = OrientationPolicy::new();
        p.set_auto_rotate(true);
        p.feed(0, -900);
        assert!(p.poll().is_some());
        assert_eq!(p.poll(), None);
    }

    #[test]
    fn manual_override_is_kept() {
        let mut p = OrientationPolicy::new();
        assert_eq!(p.set_orientation(Orientation::Landscape), Orientation::Landscape);
        assert_eq!(p.orientation(), Orientation::Landscape);
        // Without auto-rotate the sensor cannot change it back.
        p.feed(0, 900);
        assert_eq!(p.poll(), None);
        assert_eq!(p.orientation(), Orientation::Landscape);
    }
}
