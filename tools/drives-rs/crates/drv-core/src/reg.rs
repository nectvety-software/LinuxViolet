//! Bitfield arithmetic for 32-bit memory-mapped registers.
//!
//! A [`Field`] describes one contiguous bit range inside a register.  It is a
//! plain `const` value, so register maps can be written as associated constants
//! and checked at compile time.

/// One contiguous bit range inside a 32-bit register.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Field {
    shift: u8,
    width: u8,
}

impl Field {
    /// Create a field covering `width` bits starting at `shift`.
    ///
    /// # Panics
    /// Panics at compile time when the field does not fit in 32 bits.
    pub const fn new(shift: u8, width: u8) -> Self {
        assert!(width >= 1 && width <= 32, "field width must be 1..=32");
        assert!((shift as u32) + (width as u32) <= 32, "field exceeds 32 bits");
        Self { shift, width }
    }

    pub const fn shift(&self) -> u8 {
        self.shift
    }

    pub const fn width(&self) -> u8 {
        self.width
    }

    /// Mask of the field, already shifted into place.
    pub const fn mask(&self) -> u32 {
        if self.width == 32 {
            u32::MAX
        } else {
            (((1u64 << self.width) - 1) as u32) << self.shift
        }
    }

    /// Extract the field from a register value.
    pub const fn get(&self, value: u32) -> u32 {
        (value & self.mask()) >> self.shift
    }

    /// Extract the field as a sign-extended integer.
    pub const fn get_signed(&self, value: u32) -> i32 {
        let raw = self.get(value) as i32;
        let sign = 1i32 << (self.width - 1);
        if raw & sign != 0 {
            raw - (1i32 << self.width)
        } else {
            raw
        }
    }

    /// Return `value` with the field replaced by `bits` (extra bits dropped).
    pub const fn set(&self, value: u32, bits: u32) -> u32 {
        (value & !self.mask()) | ((bits << self.shift) & self.mask())
    }

    /// Return `value` with the field cleared.
    pub const fn clear(&self, value: u32) -> u32 {
        value & !self.mask()
    }

    /// Return `value` with the field set to all ones.
    pub const fn fill(&self, value: u32) -> u32 {
        value | self.mask()
    }

    /// True when the field is set to a non-zero value.
    pub const fn is_set(&self, value: u32) -> bool {
        value & self.mask() != 0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const F: Field = Field::new(4, 3);

    #[test]
    fn mask_is_shifted() {
        assert_eq!(F.mask(), 0b111 << 4);
    }

    #[test]
    fn get_extracts() {
        assert_eq!(F.get(0b101_0000), 0b101);
        assert_eq!(F.get(u32::MAX), 0b111);
        assert_eq!(F.get(0), 0);
    }

    #[test]
    fn set_replaces_only_the_field() {
        let v = 0xffff_ffff;
        assert_eq!(F.set(v, 0b010), 0xffff_ffaf);
        assert_eq!(F.set(0, 0b010), 0b010 << 4);
    }

    #[test]
    fn full_width_field() {
        let f = Field::new(0, 32);
        assert_eq!(f.mask(), u32::MAX);
        assert_eq!(f.get(0xdead_beef), 0xdead_beef);
        assert_eq!(f.set(0, 0xdead_beef), 0xdead_beef);
    }

    #[test]
    fn signed_extraction() {
        let f = Field::new(0, 4);
        assert_eq!(f.get_signed(0x7), 7);
        assert_eq!(f.get_signed(0x8), -8);
        assert_eq!(f.get_signed(0xf), -1);
    }

    #[test]
    fn clear_and_fill() {
        let v = 0x1234_5678;
        assert_eq!(F.clear(v), v & !(0b111 << 4));
        assert_eq!(F.fill(0), 0b111 << 4);
        assert!(F.is_set(0x10));
        assert!(!F.is_set(0x0f));
    }
}
