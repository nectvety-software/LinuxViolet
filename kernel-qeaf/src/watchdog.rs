//! Qualcomm APSS watchdog (`qcom,wdt@17c10000`) failsafe for QEAF bare-metal.
//!
//! Ground truth: `drivers/soc/qcom/watchdog_v2.c` and `sm6150.dtsi` in the
//! SM6150 vendor tree:
//!  * DT node `wdog: qcom,wdt@17c10000`, `compatible = "qcom,msm-watchdog"`,
//!    `reg = <0x17c10000 0x1000>`, `qcom,bark-time = <11000>`,
//!    `qcom,wakeup-enable`.
//!  * Register offsets from `watchdog_v2.c`:
//!    `WDT0_RST = 0x04`, `WDT0_EN = 0x08`, `WDT0_STS = 0x0c`,
//!    `WDT0_BARK_TIME = 0x10`, `WDT0_BITE_TIME = 0x14`.
//!  * Clock is 32765 Hz (`WDT_HZ` module default, 32 kHz sleep domain). The
//!    driver writes `BARK_TIME`, `BITE_TIME`, `WDT0_EN` then `WDT0_RST` directly
//!    with `__raw_writel` — no clock enable or SCM prerequisite for operation.
//!
//! Use in `main.rs`: pre-arm PMIC `SOFT_RB_SPARE`/warm-reset + IMEM recovery
//! cookie BEFORE `arm()`, pet `pet()` every main-loop iteration, and `disarm()`
//! before the normal SPMI window-end reset. If the CPU wedges on MMIO or in a
//! spin loop, the counter keeps counting in hardware and warm-resets the SoC
//! into recovery with DDR ramoops (`0xa1600000`) preserved.

pub const WDT_BASE: usize = 0x17c1_0000;
pub const WDT0_RST: usize = 0x04;
pub const WDT0_EN: usize = 0x08;
pub const WDT0_STS: usize = 0x0c;
pub const WDT0_BARK_TIME: usize = 0x10;
pub const WDT0_BITE_TIME: usize = 0x14;

pub const WDT_HZ: u32 = 32_765;
pub const EN: u32 = 1 << 0;
pub const UNMASKED_INT_EN: u32 = 1 << 1;

/// Bark threshold in 32.765 kHz ticks (vendor: `(bark_ms * WDT_HZ) / 1000`).
pub const fn bark_ticks(timeout_ms: u32) -> u32 {
    ((timeout_ms as u64) * (WDT_HZ as u64) / 1000) as u32
}

/// Bite threshold in ticks: 50 ms after bark (we do not run a bark IRQ handler,
/// so hardware bite must follow shortly after the bark point on its own).
pub const fn bite_ticks(timeout_ms: u32) -> u32 {
    bark_ticks(timeout_ms).saturating_add(WDT_HZ / 20)
}

#[cfg(target_os = "none")]
pub fn arm(timeout_ms: u32) {
    unsafe {
        crate::arch::w32(WDT_BASE + WDT0_BARK_TIME, bark_ticks(timeout_ms));
        crate::arch::w32(WDT_BASE + WDT0_BITE_TIME, bite_ticks(timeout_ms));
        // Enable counting + interrupt assertion (bark IRQ stays masked in GIC/DAIF).
        crate::arch::w32(WDT_BASE + WDT0_EN, EN | UNMASKED_INT_EN);
        crate::arch::dsb_sy();
        crate::arch::w32(WDT_BASE + WDT0_RST, 1);
        crate::arch::dsb_sy();
    }
}

#[cfg(target_os = "none")]
#[inline(always)]
pub fn pet() {
    unsafe {
        crate::arch::w32(WDT_BASE + WDT0_RST, 1);
        crate::arch::dsb_sy();
    }
}

#[cfg(target_os = "none")]
pub fn disarm() {
    unsafe {
        crate::arch::w32(WDT_BASE + WDT0_EN, 0);
        crate::arch::dsb_sy();
        crate::arch::w32(WDT_BASE + WDT0_RST, 1);
        crate::arch::dsb_sy();
    }
}

#[cfg(target_os = "none")]
pub fn status() -> u32 {
    unsafe { crate::arch::r32(WDT_BASE + WDT0_STS) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn watchdog_tick_math_matches_vendor_formula() {
        assert_eq!(bark_ticks(1000), 32_765);
        assert_eq!(bark_ticks(8000), 262_120);
        // Bite follows bark by 50 ms (1638 ticks), so hardware resets even with IRQs masked.
        assert_eq!(bite_ticks(8000), 262_120 + 1_638);
        assert!(bite_ticks(8000) > bark_ticks(8000));
    }
}
