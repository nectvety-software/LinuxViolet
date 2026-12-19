//! Interrupt-line abstractions.

use crate::Result;

/// GIC SPI/PPI number as delivered by the platform.
pub type IrqNumber = u32;

/// What a handler did with an interrupt.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum IrqAction {
    /// Not mine - pass it on.
    None,
    /// Handled, no further work needed.
    Handled,
    /// Handled, and a thread should be woken.
    WakeThread,
}

/// A device interrupt handler.  Must be cheap and non-blocking.
pub trait IrqHandler {
    fn handle(&mut self) -> IrqAction;
}

/// A line registered with the platform interrupt controller.
pub struct IrqLine<H: IrqHandler> {
    pub irq: IrqNumber,
    pub handler: H,
}

impl<H: IrqHandler> IrqLine<H> {
    pub const fn new(irq: IrqNumber, handler: H) -> Self {
        Self { irq, handler }
    }

    /// Dispatch one interrupt; returns the handler's verdict.
    pub fn dispatch(&mut self) -> IrqAction {
        self.handler.handle()
    }
}

/// Simple dispatch table for drivers that own several lines.
pub struct IrqRouter<const N: usize> {
    lines: [IrqNumber; N],
}

impl<const N: usize> IrqRouter<N> {
    pub const fn new(lines: [IrqNumber; N]) -> Self {
        Self { lines }
    }

    pub fn contains(&self, irq: IrqNumber) -> bool {
        self.lines.iter().any(|l| *l == irq)
    }

    pub fn index_of(&self, irq: IrqNumber) -> Option<usize> {
        self.lines.iter().position(|l| *l == irq)
    }

    pub fn lines(&self) -> &[IrqNumber; N] {
        &self.lines
    }
}

/// Helper used by handlers that only need to acknowledge a status register.
pub fn ack_register<F: FnOnce() -> Result<()>>(ack: F) -> IrqAction {
    match ack() {
        Ok(()) => IrqAction::Handled,
        Err(_) => IrqAction::None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::Error;

    struct Counter(usize);
    impl IrqHandler for Counter {
        fn handle(&mut self) -> IrqAction {
            self.0 += 1;
            IrqAction::Handled
        }
    }

    #[test]
    fn router_finds_lines() {
        let r = IrqRouter::new([51, 52, 53]);
        assert!(r.contains(52));
        assert!(!r.contains(99));
        assert_eq!(r.index_of(53), Some(2));
        assert_eq!(r.index_of(1), None);
    }

    #[test]
    fn line_dispatches() {
        let mut line = IrqLine::new(51, Counter(0));
        assert_eq!(line.dispatch(), IrqAction::Handled);
        assert_eq!(line.handler.0, 1);
    }

    #[test]
    fn ack_maps_errors_to_none() {
        assert_eq!(ack_register(|| Ok(())), IrqAction::Handled);
        assert_eq!(ack_register(|| Err(Error::Io)), IrqAction::None);
    }
}
