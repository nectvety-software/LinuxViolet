//! Unified error type for the driver stack.

/// Errors returned by drivers and bus implementations.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    /// A caller supplied a value the hardware cannot represent.
    InvalidArgument,
    /// The requested resource/device does not exist.
    NotFound,
    /// The device exists but is not ready yet (power, firmware, link).
    NotReady,
    /// The device is busy and the operation can be retried.
    Busy,
    /// A hardware operation did not complete in the allowed time.
    Timeout,
    /// The transport failed (bus error, NAK, framing).
    Io,
    /// The driver does not implement this operation on this board.
    Unsupported,
    /// Access was refused by the secure monitor or an access controller.
    PermissionDenied,
    /// A counter or buffer length did not fit.
    Overflow,
    /// A checksum or hash did not match.
    Crc,
    /// The peer answered with a well-formed but unexpected message.
    Protocol,
    /// No memory could be allocated for the operation.
    NoMemory,
    /// The firmware image is malformed.
    BadImage,
}

/// Convenience alias used throughout the stack.
pub type Result<T> = core::result::Result<T, Error>;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn errors_are_comparable() {
        assert_eq!(Error::Timeout, Error::Timeout);
        assert_ne!(Error::Timeout, Error::Busy);
    }

    #[test]
    fn result_alias_works() {
        let ok: Result<u8> = Ok(3);
        assert_eq!(ok, Ok(3));
        let err: Result<u8> = Err(Error::Io);
        assert_eq!(err, Err(Error::Io));
    }
}
