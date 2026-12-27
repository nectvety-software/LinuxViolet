//! Pure touch-report decoders (Novatek NT36672A / Focaltech) and Linux input
//! Multi-Touch Protocol B event-stream emitter for `nova-shell`.
//!
//! All protocols are grounded in the vendor sources under
//! `drivers/input/touchscreen/{nvt_touch_f7b,focaltech_touch}` on violet:
//! * Novatek (`nt36xxx.c` `nvt_ts_read` / `CTP_I2C_READ`):
//!   - slave address on wire `I2C_FW_Address = 0x01` (7-bit);
//!   - `point_data[66]` with `point_data[0] = 0x00` written as a 1-byte write
//!     with `STOP_STRETCH` (repeated start), then 65 bytes read from `0x01`;
//!   - per-finger record at `raw65[6*i .. 6*i+6]`:
//!     `b0 = raw65[6*i]`, `input_id = b0 >> 3` (valid 1..=10), event = `b0 & 7`
//!     (1 = down/enter, 2 = moving/contact; other = not pressed);
//!     `x = (b1 << 4) | (b3 >> 4)`, `y = (b2 << 4) | (b3 & 0x0f)`,
//!     `w = b4` (0 -> 1), `p = b5` (0 -> 1). Slot index = `input_id - 1`.
//! * Focaltech (`focaltech_core.c` `fts_read_touchdata` / parse):
//!   - slave `0x38` (7-bit), command byte `0x01` written with `STOP_STRETCH`,
//!     then `pnt_buf_size - 1 = 62` bytes read into `buf63[1..63]`
//!     (`buf63[0] = 0x01`, `pnt_buf_size = 10*6 + 3 = 63`);
//!   - `point_num = buf63[2] & 0x0f` (reject `> 10`);
//!   - loop `base = 6*i` for `i < point_num`:
//!     `id = buf63[base+5] >> 4` (break if `>= 0x0a`), `flag = buf63[base+3] >> 6`
//!     (0 = DOWN, 1 = UP, 2 = CONTACT/moving — down is flag 0 or 2);
//!     `x = ((buf63[base+3] & 0x0f) << 8) | buf63[base+4]`,
//!     `y = ((buf63[base+5] & 0x0f) << 8) | buf63[base+6]`.

pub const EV_SYN: u16 = 0;
pub const EV_KEY: u16 = 1;
pub const EV_ABS: u16 = 3;
pub const SYN_REPORT: u16 = 0;
pub const BTN_TOUCH: u16 = 0x14a;
pub const ABS_MT_SLOT: u16 = 0x2f;
pub const ABS_MT_POSITION_X: u16 = 0x35;
pub const ABS_MT_POSITION_Y: u16 = 0x36;
pub const ABS_MT_TRACKING_ID: u16 = 0x39;
pub const ABS_MT_TOUCH_MAJOR: u16 = 0x3a;
pub const ABS_MT_PRESSURE: u16 = 0x3b;

pub const KEY_VOLUMEDOWN: u16 = 114;
pub const KEY_VOLUMEUP: u16 = 115;
pub const KEY_POWER: u16 = 116;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Contact {
    pub id: u8,
    pub x: u16,
    pub y: u16,
    pub w: u8,
    pub p: u8,
}

pub type ContactSet = [Option<Contact>; 10];

/// Compute `se_config_packing(base, bpw, pack_words, msb_to_lsb)` registers.
/// For I2C GENI FIFO mode: `se_config_packing(base, 8, 4, true)` yields
/// `cfg0 = 0x7f8fe`, `cfg1 = 0xffefe` and `SE_GENI_BYTE_GRAN = 0`.
pub fn packing_config(bpw: u32, pack_words: u32, msb_to_lsb: bool) -> (u32, u32) {
    let mut cfg = [0u32; 4];
    let mut temp_bpw = bpw as i32;
    let idx_start = if msb_to_lsb { bpw as i32 - 1 } else { 0 };
    let mut idx = idx_start;
    let idx_delta = if msb_to_lsb { -8 } else { 8 };
    // Vendor se_get_packing_config: ceil to next multiple of 8 only if bpw % 8 != 0.
    let ceil_bpw = if bpw & 7 != 0 { (bpw & !7) + 8 } else { bpw } as i32;
    let it = (ceil_bpw * pack_words as i32) >> 3;
    if it <= 0 || it > 4 {
        return (0, 0);
    }
    let iter = it as usize;
    let m = msb_to_lsb as i32;
    for (i, slot) in cfg.iter_mut().enumerate().take(iter) {
        let len: i32 = if temp_bpw < 8 { temp_bpw - 1 } else { 7 };
        *slot = ((idx << 5) | (m << 4) | (len << 1)) as u32;
        if temp_bpw - 8 <= 0 {
            idx = (i as i32 + 1) * 8 + idx_start;
            temp_bpw = bpw as i32;
        } else {
            idx += idx_delta;
            temp_bpw -= 8;
        }
    }
    cfg[iter - 1] |= 1;
    (cfg[0] | (cfg[1] << 10), cfg[2] | (cfg[3] << 10))
}

pub fn decode_novatek(raw65: &[u8; 65], max_x: u32, max_y: u32) -> ContactSet {
    let mut out: ContactSet = [None; 10];
    for i in 0..10 {
        let pos = 6 * i;
        let b0 = raw65[pos];
        let id = b0 >> 3;
        if id == 0 || id > 10 {
            continue;
        }
        let ev = b0 & 7;
        if ev != 1 && ev != 2 {
            continue;
        }
        let x = ((raw65[pos + 1] as u32) << 4) | ((raw65[pos + 3] >> 4) as u32);
        let y = ((raw65[pos + 2] as u32) << 4) | ((raw65[pos + 3] & 0x0f) as u32);
        if x >= max_x || y >= max_y {
            continue;
        }
        let w = raw65[pos + 4].max(1);
        let p = raw65[pos + 5].max(1);
        out[(id - 1) as usize] = Some(Contact { id, x: x as u16, y: y as u16, w, p });
    }
    out
}

pub fn decode_focaltech(buf63: &[u8; 63], max_x: u32, max_y: u32) -> ContactSet {
    let mut out: ContactSet = [None; 10];
    let pn = (buf63[2] & 0x0f) as usize;
    if pn == 0 || pn > 10 {
        return out;
    }
    for i in 0..pn {
        let base = 6 * i;
        let id = buf63[base + 5] >> 4;
        if id >= 0x0a {
            break;
        }
        let flag = buf63[base + 3] >> 6;
        if flag != 0 && flag != 2 {
            continue; // EVENT_UP (1) or reserved
        }
        let x = (((buf63[base + 3] & 0x0f) as u32) << 8) | buf63[base + 4] as u32;
        let y = (((buf63[base + 5] & 0x0f) as u32) << 8) | buf63[base + 6] as u32;
        if x >= max_x || y >= max_y {
            continue;
        }
        out[id as usize] = Some(Contact { id, x: x as u16, y: y as u16, w: 6, p: 20 });
    }
    out
}

/// Stateful Multi-Touch Protocol B emitter producing exact event tuples
/// `(type, code, value)` consumed by `nova-ui`'s `nv_poll_raw`.
pub struct TouchEmitter {
    pub prev_down: [bool; 10],
    pub prev_x: [u16; 10],
    pub prev_y: [u16; 10],
    pub prev_w: [u8; 10],
    pub prev_p: [u8; 10],
    pub track_id: [u32; 10],
    pub next_tid: u32,
    pub btn_down: bool,
}

impl Default for TouchEmitter {
    fn default() -> Self { Self::new() }
}

impl TouchEmitter {
    pub const fn new() -> Self {
        Self {
            prev_down: [false; 10],
            prev_x: [0; 10],
            prev_y: [0; 10],
            prev_w: [0; 10],
            prev_p: [0; 10],
            track_id: [0; 10],
            next_tid: 1,
            btn_down: false,
        }
    }

    pub fn reset<F: FnMut(u16, u16, i32)>(&mut self, push: &mut F) {
        let cur: ContactSet = [None; 10];
        self.emit(&cur, push);
    }

    pub fn emit<F: FnMut(u16, u16, i32)>(&mut self, cur: &ContactSet, push: &mut F) {
        let mut changed_any = false;
        for s in 0..10 {
            let was = self.prev_down[s];
            let now = cur[s].is_some();
            let mut touched = now != was;
            if let Some(c) = cur[s] {
                if now && was
                    && (c.x != self.prev_x[s] || c.y != self.prev_y[s] || c.w != self.prev_w[s] || c.p != self.prev_p[s])
                {
                    touched = true;
                }
            }
            if !touched {
                continue;
            }
            push(EV_ABS, ABS_MT_SLOT, s as i32);
            if let Some(c) = cur[s] {
                if !was {
                    let mut tid = self.next_tid & 0xffff;
                    if tid == 0 { tid = 1; }
                    self.next_tid = (tid + 1) & 0xffff;
                    self.track_id[s] = tid;
                    push(EV_ABS, ABS_MT_TRACKING_ID, tid as i32);
                }
                push(EV_ABS, ABS_MT_POSITION_X, c.x as i32);
                push(EV_ABS, ABS_MT_POSITION_Y, c.y as i32);
                if !was || c.w != self.prev_w[s] {
                    push(EV_ABS, ABS_MT_TOUCH_MAJOR, c.w.max(1) as i32);
                }
                if !was || c.p != self.prev_p[s] {
                    push(EV_ABS, ABS_MT_PRESSURE, c.p.max(1) as i32);
                }
                self.prev_x[s] = c.x;
                self.prev_y[s] = c.y;
                self.prev_w[s] = c.w;
                self.prev_p[s] = c.p;
            } else {
                push(EV_ABS, ABS_MT_TRACKING_ID, -1);
            }
            self.prev_down[s] = now;
            changed_any = true;
        }

        let any_now = self.prev_down.iter().any(|&d| d);
        let btn_changed = any_now != self.btn_down;
        if changed_any || btn_changed {
            if btn_changed {
                push(EV_KEY, BTN_TOUCH, if any_now { 1 } else { 0 });
            }
            push(EV_SYN, SYN_REPORT, 0);
            self.btn_down = any_now;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    extern crate std;
    use std::vec::Vec;

    #[test]
    fn packing_config_matches_vendor_se_config_packing() {
        assert_eq!(packing_config(8, 4, true), (0x7f8fe, 0xffefe));
    }

    #[test]
    fn novatek_frame_decodes_down_and_lift() {
        let mut raw = [0u8; 65];
        // Finger id 1 (b0>>3 = 1 -> b0 = 8 | 1 = 9 for down), x = 0x123, y = 0x456.
        // x_hi = x>>4 = 0x12, y_hi = y>>4 = 0x45, b3 = ((x&0xf)<<4)|(y&0xf) = 0x36.
        raw[0] = (1 << 3) | 1;
        raw[1] = 0x12;
        raw[2] = 0x45;
        raw[3] = 0x36;
        raw[4] = 0;
        raw[5] = 10;
        // Finger id 2 lift (event 3 or 0): b0 = (2<<3) | 0 = 16.
        raw[6] = 2 << 3;
        let set = decode_novatek(&raw, 1080, 2340);
        assert_eq!(set[0], Some(Contact { id: 1, x: 0x123, y: 0x456, w: 1, p: 10 }));
        assert!(set[1].is_none());
    }

    #[test]
    fn focaltech_frame_handles_down_contact_up_and_full_release() {
        let mut buf = [0xffu8; 63];
        buf[0] = 0x01;
        buf[2] = 2; // 2 points
        // i=0: id=0 at byte 5 high nibble; flag=0 (DOWN), x=500, y=1200
        buf[3] = (0 << 6) | ((500u16 >> 8) as u8 & 0xf);
        buf[4] = 500u16 as u8;
        buf[5] = (0 << 4) | (((1200u16 >> 8) as u8) & 0xf);
        buf[6] = 1200u16 as u8;
        // i=1: id=3 at byte 11 high nibble; flag=2 (CONTACT), x=20, y=30
        let b = 6;
        buf[b + 3] = (2 << 6) | ((20u16 >> 8) as u8 & 0xf);
        buf[b + 4] = 20;
        buf[b + 5] = (3 << 4) | ((30u16 >> 8) as u8 & 0xf);
        buf[b + 6] = 30;
        let set = decode_focaltech(&buf, 1080, 2340);
        assert_eq!(set[0].map(|c| (c.x, c.y)), Some((500, 1200)));
        assert_eq!(set[3].map(|c| (c.x, c.y)), Some((20, 30)));
        // UP flag on point 0 must not be treated as contact.
        buf[3] = 1 << 6;
        buf[2] = 1;
        let up_set = decode_focaltech(&buf, 1080, 2340);
        assert!(up_set[0].is_none());
        // Garbage 0xFF (no touch) -> empty set.
        assert_eq!(decode_focaltech(&[0xffu8; 63], 1080, 2340), [None; 10]);
    }

    #[test]
    fn protocol_b_gesture_matches_nova_ui_parser_contract() {
        let mut em = TouchEmitter::new();
        let mut ev: Vec<(u16, u16, i32)> = Vec::new();

        let mut s1: ContactSet = [None; 10];
        s1[2] = Some(Contact { id: 1, x: 100, y: 200, w: 5, p: 10 });
        em.emit(&s1, &mut |t, c, v| ev.push((t, c, v)));
        assert_eq!(ev, std::vec![
            (EV_ABS, ABS_MT_SLOT, 2),
            (EV_ABS, ABS_MT_TRACKING_ID, 1),
            (EV_ABS, ABS_MT_POSITION_X, 100),
            (EV_ABS, ABS_MT_POSITION_Y, 200),
            (EV_ABS, ABS_MT_TOUCH_MAJOR, 5),
            (EV_ABS, ABS_MT_PRESSURE, 10),
            (EV_KEY, BTN_TOUCH, 1),
            (EV_SYN, SYN_REPORT, 0),
        ]);

        // Unchanged poll emits nothing.
        ev.clear();
        em.emit(&s1, &mut |t, c, v| ev.push((t, c, v)));
        assert!(ev.is_empty());

        // Move: same tracking id, no new TRACKING_ID, BTN_TOUCH not repeated.
        ev.clear();
        s1[2] = Some(Contact { id: 1, x: 150, y: 240, w: 5, p: 10 });
        em.emit(&s1, &mut |t, c, v| ev.push((t, c, v)));
        assert_eq!(ev, std::vec![
            (EV_ABS, ABS_MT_SLOT, 2),
            (EV_ABS, ABS_MT_POSITION_X, 150),
            (EV_ABS, ABS_MT_POSITION_Y, 240),
            (EV_SYN, SYN_REPORT, 0),
        ]);

        // Lift: TRACKING_ID = -1, BTN_TOUCH = 0.
        ev.clear();
        let empty: ContactSet = [None; 10];
        em.emit(&empty, &mut |t, c, v| ev.push((t, c, v)));
        assert_eq!(ev, std::vec![
            (EV_ABS, ABS_MT_SLOT, 2),
            (EV_ABS, ABS_MT_TRACKING_ID, -1),
            (EV_KEY, BTN_TOUCH, 0),
            (EV_SYN, SYN_REPORT, 0),
        ]);
    }
}
