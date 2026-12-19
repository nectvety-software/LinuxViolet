//! Bus, resource and firmware traits that drivers are written against.
//!
//! Drivers never touch an OS directly: they take these traits as generic
//! bound parameters.  The real implementations live in the platform crate,
//! and the tests provide small in-memory fakes - the same driver code runs in
//! both.

use crate::reg::Field;
use crate::Result;

/// 32-bit register file, implemented by [`crate::Mmio`] and by test memories.
pub trait Reg32 {
    fn read32(&self, offset: u32) -> u32;
    fn write32(&self, offset: u32, value: u32);

    /// Read-modify-write: replace the bits of `field` with `value`.
    fn update32(&self, offset: u32, field: Field, value: u32) -> u32 {
        let old = self.read32(offset);
        let new = field.set(old, value);
        self.write32(offset, new);
        new
    }
}

/// I2C controller (7-bit addresses).
pub trait I2c {
    fn write(&mut self, address: u8, bytes: &[u8]) -> Result<()>;
    fn read(&mut self, address: u8, out: &mut [u8]) -> Result<()>;

    /// Write a register selector then read back in one repeated-start frame.
    fn write_read(&mut self, address: u8, write: &[u8], read: &mut [u8]) -> Result<()> {
        // Fallback for controllers without combined transfers: rely on the
        // device remembering the last write target.
        self.write(address, write)?;
        self.read(address, read)
    }
}

/// SPI controller.
pub trait Spi {
    /// Full-duplex transfer: `tx.len()` bytes are clocked out, `rx.len()`
    /// bytes are clocked in.  The shorter side is padded by the driver.
    fn transfer(&mut self, tx: &[u8], rx: &mut [u8]) -> Result<()>;
    fn set_speed(&mut self, hz: u32) -> Result<()>;
}

/// Byte-oriented UART.
pub trait Uart {
    fn write(&mut self, bytes: &[u8]) -> Result<()>;
    fn read(&mut self, out: &mut [u8]) -> Result<usize>;
    fn set_baud(&mut self, baud: u32) -> Result<()>;
    /// Number of bytes waiting to be read.
    fn rx_ready(&mut self) -> usize;
}

/// SPMI bus: 4-bit slave id, 16-bit peripheral address, 8-bit register.
pub trait Spmi {
    fn read(&mut self, slave: u8, address: u16, register: u8, out: &mut [u8]) -> Result<()>;
    fn write(&mut self, slave: u8, address: u16, register: u8, bytes: &[u8]) -> Result<()>;

    fn read_u8(&mut self, slave: u8, address: u16, register: u8) -> Result<u8> {
        let mut b = [0u8; 1];
        self.read(slave, address, register, &mut b)?;
        Ok(b[0])
    }

    fn write_u8(&mut self, slave: u8, address: u16, register: u8, value: u8) -> Result<()> {
        self.write(slave, address, register, &[value])
    }

    fn update_u8(&mut self, slave: u8, address: u16, register: u8, mask: u8, value: u8) -> Result<u8> {
        let old = self.read_u8(slave, address, register)?;
        let new = (old & !mask) | (value & mask);
        self.write_u8(slave, address, register, new)?;
        Ok(new)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Direction {
    In,
    Out,
}

/// A single GPIO line.  `pin` is the controller-local number.
pub trait Gpio {
    fn set_direction(&mut self, pin: u16, direction: Direction) -> Result<()>;
    fn set(&mut self, pin: u16, high: bool) -> Result<()>;
    fn get(&mut self, pin: u16) -> Result<bool>;
    /// Configure pulls and drive strength where the controller supports it.
    fn configure(&mut self, pin: u16, _cfg: GpioConfig) -> Result<()> {
        let _ = pin;
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct GpioConfig {
    pub pull_up: bool,
    pub pull_down: bool,
    pub drive_strength_ma: u8,
}

/// Clock controller: ids are platform specific.
pub trait Clock {
    fn enable(&mut self, id: u32) -> Result<()>;
    fn disable(&mut self, id: u32) -> Result<()>;
    fn set_rate(&mut self, id: u32, hz: u64) -> Result<u64>;
    fn rate(&mut self, id: u32) -> Result<u64>;
    fn is_enabled(&mut self, id: u32) -> Result<bool>;
}

/// Regulator (PMIC rail): ids are platform specific.
pub trait Regulator {
    fn enable(&mut self, id: u32) -> Result<()>;
    fn disable(&mut self, id: u32) -> Result<()>;
    fn set_voltage(&mut self, id: u32, microvolts: u32) -> Result<()>;
    fn voltage(&mut self, id: u32) -> Result<u32>;
    fn is_enabled(&mut self, id: u32) -> Result<bool>;
}

/// Reset lines (peripheral reset bits).
pub trait Reset {
    fn assert(&mut self, id: u32) -> Result<()>;
    fn deassert(&mut self, id: u32) -> Result<()>;
    fn reset(&mut self, id: u32) -> Result<()> {
        self.assert(id)?;
        self.deassert(id)
    }
}

/// Firmware image lookup (the platform supplies files from the boot image).
pub trait Firmware {
    fn get(&self, name: &str) -> Option<&[u8]>;
}

/// Maskable interrupt lines as seen by the CPU.
pub trait IrqController {
    fn enable(&mut self, irq: u32) -> Result<()>;
    fn disable(&mut self, irq: u32) -> Result<()>;
    fn ack(&mut self, irq: u32) -> Result<()>;
    fn is_pending(&mut self, irq: u32) -> Result<bool>;
}

/// Time source and busy-wait delays.
pub trait Delay {
    fn delay_us(&mut self, us: u32);
    fn delay_ms(&mut self, ms: u32) {
        for _ in 0..ms {
            self.delay_us(1000);
        }
    }
    /// Monotonic microseconds, when the platform has a counter.
    fn now_us(&mut self) -> u64 {
        0
    }
}

/// A DMA-capable buffer.
#[derive(Debug, Clone, Copy)]
pub struct DmaRegion {
    pub phys: u64,
    pub len: usize,
    /// # Safety
    /// Valid for the lifetime of the allocation; the field is hidden behind an
    /// accessor so callers cannot conjure one.
    virt: *mut u8,
}

impl DmaRegion {
    /// # Safety
    /// `virt` must point to `len` bytes of CPU-accessible DMA memory whose
    /// device view is `phys`.
    pub unsafe fn new(phys: u64, virt: *mut u8, len: usize) -> Self {
        Self { phys, virt, len }
    }

    pub fn virt(&self) -> *mut u8 {
        self.virt
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }
}

/// Allocator for DMA-coherent memory.
pub trait DmaAllocator {
    fn alloc(&mut self, len: usize, align: usize) -> Result<DmaRegion>;
    fn free(&mut self, region: DmaRegion) -> Result<()>;
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Error;

    struct MemReg(std::cell::RefCell<[u32; 2]>);

    impl Reg32 for MemReg {
        fn read32(&self, offset: u32) -> u32 {
            self.0.borrow()[(offset / 4) as usize]
        }
        fn write32(&self, offset: u32, value: u32) {
            self.0.borrow_mut()[(offset / 4) as usize] = value;
        }
    }

    #[test]
    fn reg32_update_merges_mask() {
        let reg = MemReg(std::cell::RefCell::new([0xffff_0000, 0]));
        reg.update32(0, crate::reg::Field::new(0, 8), 0x78);
        reg.update32(0, crate::reg::Field::new(16, 8), 0x34);
        assert_eq!(reg.read32(0), 0xff34_0078);
    }

    #[test]
    fn spmi_default_helpers() {
        struct FakeSpmi([u8; 4]);
        impl Spmi for FakeSpmi {
            fn read(&mut self, _s: u8, _a: u16, r: u8, out: &mut [u8]) -> Result<()> {
                out.copy_from_slice(&self.0[r as usize..r as usize + out.len()]);
                Ok(())
            }
            fn write(&mut self, _s: u8, _a: u16, r: u8, b: &[u8]) -> Result<()> {
                self.0[r as usize..r as usize + b.len()].copy_from_slice(b);
                Ok(())
            }
        }
        let mut bus = FakeSpmi([0x0f, 0, 0, 0]);
        assert_eq!(bus.read_u8(0, 0, 0), Ok(0x0f));
        bus.write_u8(0, 0, 1, 0xaa).unwrap();
        assert_eq!(bus.update_u8(0, 0, 1, 0xf0, 0x55), Ok(0x5a));
        assert_eq!(bus.read_u8(0, 0, 1), Ok(0x5a));
    }

    #[test]
    fn default_gpio_config_is_accepted() {
        struct G;
        impl Gpio for G {
            fn set_direction(&mut self, _: u16, _: Direction) -> Result<()> {
                Ok(())
            }
            fn set(&mut self, _: u16, _: bool) -> Result<()> {
                Ok(())
            }
            fn get(&mut self, _: u16) -> Result<bool> {
                Err(Error::Unsupported)
            }
        }
        let mut g = G;
        assert!(g.configure(3, GpioConfig::default()).is_ok());
        assert_eq!(g.get(3), Err(Error::Unsupported));
    }

    #[test]
    fn dma_region_accessors() {
        let mut mem = [0u8; 16];
        let r = unsafe { DmaRegion::new(0x1000, mem.as_mut_ptr(), 16) };
        assert_eq!(r.phys, 0x1000);
        assert_eq!(r.len, 16);
        assert_eq!(r.virt(), mem.as_mut_ptr());
        assert!(!r.is_empty());
    }
}
