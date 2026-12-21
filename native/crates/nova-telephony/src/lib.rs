//! Telephony skeleton for the Nova Native userspace.
//!
//! Talks to the Qualcomm modem over QRTR and speaks QMI for SIM/network
//! status. No SIM is required to query status: the modem is already ONLINE
//! (`modem ONLINE` in the boot log), and an absent SIM is reported as such.

pub mod qmi;
pub mod qrtr;
pub mod services;
