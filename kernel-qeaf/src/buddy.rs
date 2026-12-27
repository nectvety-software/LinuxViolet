//! Intrusive power-of-two buddy allocator over an external block memory.
//!
//! Pure `no_std` and host-testable: free-list `next` links are stored as byte
//! offsets relative to the arena base inside each free block (`u64` slot 0),
//! so no pointer-width casts or side metadata arrays are needed.

pub const NULL_LINK: u64 = u64::MAX;
pub const MAX_ORDERS: usize = 32;
pub const MIN_BLOCK_ORDER: u32 = 4; // 16-byte minimum allocation block

pub trait BlockMem {
    fn read_link(&self, offset: u64) -> u64;
    fn write_link(&mut self, offset: u64, val: u64);
}

#[derive(Clone, Copy)]
pub struct Buddy {
    pub total_bytes: u64,
    pub max_order: u32,
    pub free_head: [u64; MAX_ORDERS],
    pub initialized: bool,
    pub alloc_count: u64,
    pub free_count: u64,
}

impl Buddy {
    pub const fn new() -> Self {
        Self {
            total_bytes: 0,
            max_order: 0,
            free_head: [NULL_LINK; MAX_ORDERS],
            initialized: false,
            alloc_count: 0,
            free_count: 0,
        }
    }

    pub fn init(&mut self, mem: &mut impl BlockMem, total_bytes: u64) {
        // Round arena size down to a power of two >= 2*MIN_BLOCK.
        // Smallest power-of-two order that holds `total_bytes` (for 65536: order 16).
        let p = 64 - (total_bytes.max(32) - 1).leading_zeros();
        let pow2 = p.max(MIN_BLOCK_ORDER + 1).min(30);
        self.total_bytes = 1u64 << pow2;
        self.max_order = pow2;
        self.free_head = [NULL_LINK; MAX_ORDERS];
        self.free_head[pow2 as usize] = 0;
        mem.write_link(0, NULL_LINK);
        self.initialized = true;
        self.alloc_count = 0;
        self.free_count = 0;
    }

    pub fn order_for(&self, size: u64, align: u64) -> Option<u32> {
        if !self.initialized { return None; }
        let need = size.max(align).max(1u64 << MIN_BLOCK_ORDER);
        for o in MIN_BLOCK_ORDER..=self.max_order {
            if (1u64 << o) >= need {
                return Some(o);
            }
        }
        None
    }

    pub fn alloc(&mut self, mem: &mut impl BlockMem, size: u64, align: u64) -> Option<u64> {
        let o = self.order_for(size, align)?;
        let mut k = o;
        while k <= self.max_order && self.free_head[k as usize] == NULL_LINK {
            k += 1;
        }
        if k > self.max_order {
            return None; // out of memory
        }
        let blk = self.free_head[k as usize];
        self.free_head[k as usize] = mem.read_link(blk);

        let mut s = k;
        while s > o {
            let half = 1u64 << (s - 1);
            let upper = blk + half;
            mem.write_link(upper, self.free_head[(s - 1) as usize]);
            self.free_head[(s - 1) as usize] = upper;
            s -= 1;
        }
        self.alloc_count += 1;
        Some(blk)
    }

    pub fn free(&mut self, mem: &mut impl BlockMem, mut offset: u64, size: u64, align: u64) {
        if !self.initialized || offset >= self.total_bytes {
            return;
        }
        let mut o = match self.order_for(size, align) {
            Some(o) => o,
            None => return,
        };
        while o < self.max_order {
            let buddy = offset ^ (1u64 << o);
            // Search buddy in free list for this order and unlink it.
            let mut prev = NULL_LINK;
            let mut cur = self.free_head[o as usize];
            let mut found = false;
            while cur != NULL_LINK {
                if cur == buddy {
                    let nxt = mem.read_link(cur);
                    if prev == NULL_LINK {
                        self.free_head[o as usize] = nxt;
                    } else {
                        mem.write_link(prev, nxt);
                    }
                    found = true;
                    break;
                }
                prev = cur;
                cur = mem.read_link(cur);
            }
            if !found {
                break;
            }
            if buddy < offset {
                offset = buddy;
            }
            o += 1;
        }
        mem.write_link(offset, self.free_head[o as usize]);
        self.free_head[o as usize] = offset;
        self.free_count += 1;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    extern crate std;
    use std::vec::Vec;

    struct VecMem { bytes: Vec<u64> }
    impl BlockMem for VecMem {
        fn read_link(&self, offset: u64) -> u64 {
            self.bytes[(offset / 8) as usize]
        }
        fn write_link(&mut self, offset: u64, val: u64) {
            self.bytes[(offset / 8) as usize] = val;
        }
    }

    #[test]
    fn buddy_alloc_free_coalesces_back_to_whole_arena() {
        let mut mem = VecMem { bytes: std::vec![0u64; 65536] };
        let mut b = Buddy::new();
        b.init(&mut mem, 65536); // 64 KiB -> order 12 (4096) .. order 16
        assert_eq!(b.max_order, 16);

        let p0 = b.alloc(&mut mem, 100, 16).unwrap();
        let p1 = b.alloc(&mut mem, 4096, 4096).unwrap();
        let p2 = b.alloc(&mut mem, 65536, 16); // too large after other allocs? still check size
        let _ = p2;
        assert_ne!(p0, p1);
        assert_eq!(p1 % 4096, 0);

        // Over-allocate until OOM, then free everything and verify full recovery.
        let mut ptrs = std::vec![(p0, 100u64, 16u64), (p1, 4096, 4096)];
        while let Some(p) = b.alloc(&mut mem, 300, 16) {
            ptrs.push((p, 300, 16));
        }
        assert!(b.alloc(&mut mem, 300, 16).is_none());
        for (off, sz, al) in ptrs {
            b.free(&mut mem, off, sz, al);
        }
        // Whole arena must coalesce back into one max-order block.
        assert_eq!(b.free_head[16], 0);
        assert_eq!(b.free_head[15], NULL_LINK);
        assert_eq!(b.alloc(&mut mem, 60000, 64), Some(0));
    }
}
