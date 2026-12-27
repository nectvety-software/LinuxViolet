//! Read-only SPMI PMIC Arbiter v5 probe (no PMIC register writes).

#![cfg(target_os = "none")]

use crate::arch::{delay_us, r32, uart_hex32, uart_puts, w32};
use qeaf_kernel::spmi_fmt as fmt;

pub struct SpmiProbe {
    pub version: u32,
    pub pmic_revids: [(u8, u16); 4],
    pub found: usize,
}

pub fn probe() -> SpmiProbe {
    let mut out = SpmiProbe { version: 0, pmic_revids: [(0, 0); 4], found: 0 };
    unsafe {
        out.version = r32(fmt::CORE_BASE);
        if out.version >> 24 != 5 {
            uart_puts(b"SPMI: arbiter version != v5, skipping read-only probe (ver=");
            uart_hex32(out.version);
            uart_puts(b")\r\n");
            return out;
        }
        uart_puts(b"SPMI: PMIC arbiter v5 detected\r\n");

        let read_core = |off: u32| r32(fmt::CORE_BASE + off as usize);
        let read_cnfg = |off: u32| r32(fmt::CNFG_BASE + off as usize);

        for (sid, periph) in [(0u8, 0x100u16), (1, 0x100), (4, 0x100), (5, 0x100)] {
            let ppid = fmt::ppid(sid, periph);
            let Some(apid) = fmt::apid_for_ppid_v5(read_core, read_cnfg, ppid, fmt::EE) else {
                continue;
            };
            let ch = fmt::OBSRVR_BASE + fmt::channel_offset_v5(apid, fmt::EE, true) as usize;
            let cmd = fmt::fmt_cmd_v2(fmt::OP_EXT_READL, periph, 0); // 1 byte, revid[0]
            w32(ch + fmt::CMD as usize, cmd);
            for _ in 0..1000 {
                let st = r32(ch + fmt::STATUS as usize);
                if st & fmt::STATUS_DONE != 0 {
                    if fmt::status_error(st).is_none() {
                        let rev = (r32(ch + fmt::RDATA0 as usize) & 0xff) as u16;
                        out.pmic_revids[out.found] = (sid, rev);
                        out.found += 1;
                        uart_puts(b"SPMI: PMIC sid=");
                        uart_hex32(sid as u32);
                        uart_puts(b" apid=");
                        uart_hex32(apid as u32);
                        uart_puts(b" revid=");
                        uart_hex32(rev as u32);
                        uart_puts(b"\r\n");
                    }
                    break;
                }
                delay_us(10);
            }
        }
    }
    out
}
