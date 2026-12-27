//! Coalescing buddy kernel heap over reserved DDR `[0xb000_0000, 0xc000_0000)`
//! (256 MiB). All physical addresses are identity-mapped EL1 RW by the UI MMU
//! (`[0x8000_0000, 0x1_0000_0000)` 2 MiB blocks). Lazy-initialized with IRQs
//! masked so early pre-MMU allocations and post-MMU SVC allocations are safe.

#![cfg(target_os = "none")]

use core::alloc::{GlobalAlloc, Layout};
use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicBool, Ordering};
use qeaf_kernel::buddy::{BlockMem, Buddy};

pub const ARENA_BASE: usize = 0xb000_0000;
pub const ARENA_SIZE: usize = 0x1000_0000; // 256 MiB

struct PhysMem;

impl BlockMem for PhysMem {
    fn read_link(&self, offset: u64) -> u64 {
        unsafe { core::ptr::read_volatile((ARENA_BASE as u64 + offset) as *const u64) }
    }
    fn write_link(&mut self, offset: u64, val: u64) {
        unsafe { core::ptr::write_volatile((ARENA_BASE as u64 + offset) as *mut u64, val) }
    }
}

struct SyncBuddy(UnsafeCell<Buddy>);
unsafe impl Sync for SyncBuddy {}

static BUDDY: SyncBuddy = SyncBuddy(UnsafeCell::new(Buddy::new()));
static INIT_DONE: AtomicBool = AtomicBool::new(false);

#[inline]
fn irq_save() -> u64 {
    let daif: u64;
    unsafe {
        core::arch::asm!("mrs {0}, daif", "msr daifset, #0xf", out(reg) daif, options(nostack, preserves_flags));
    }
    daif
}

#[inline]
fn irq_restore(daif: u64) {
    unsafe { core::arch::asm!("msr daif, {0}", in(reg) daif, options(nostack, preserves_flags)) };
}

fn ensure_init(mem: &mut PhysMem) -> &'static mut Buddy {
    unsafe {
        if !INIT_DONE.load(Ordering::Acquire) {
            let mut b = Buddy::new();
            b.init(mem, ARENA_SIZE as u64);
            *BUDDY.0.get() = b;
            INIT_DONE.store(true, Ordering::Release);
        }
        &mut *BUDDY.0.get()
    }
}

pub struct KernelAlloc;

unsafe impl GlobalAlloc for KernelAlloc {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        let flags = irq_save();
        let mut mem = PhysMem;
        let b = ensure_init(&mut mem);
        let off = b.alloc(&mut mem, layout.size().max(1) as u64, layout.align().max(1) as u64);
        irq_restore(flags);
        match off {
            Some(o) => (ARENA_BASE as u64 + o) as *mut u8,
            None => core::ptr::null_mut(),
        }
    }

    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        let addr = ptr as usize;
        if addr < ARENA_BASE || addr >= ARENA_BASE + ARENA_SIZE {
            return;
        }
        let flags = irq_save();
        if INIT_DONE.load(Ordering::Acquire) {
            let mut mem = PhysMem;
            let b = &mut *BUDDY.0.get();
            b.free(&mut mem, (addr - ARENA_BASE) as u64, layout.size().max(1) as u64, layout.align().max(1) as u64);
        }
        irq_restore(flags);
    }
}

#[global_allocator]
static ALLOCATOR: KernelAlloc = KernelAlloc;
