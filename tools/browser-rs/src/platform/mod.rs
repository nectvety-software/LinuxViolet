//! LinuxViolet platform glue: DRM/KMS display via the existing nova-ui
//! layers, evdev touch input, and the QEAF runtime hooks. The first cut
//! exposes the display geometry and a stub present() so the core can run
//! headless (tests, CLI) with the same code path.
