//! Software backend: keeps the latest RGBA frame in memory. On the device the
//! platform layer copies it into the nova-ui dumb buffer (DRM/KMS).

use crate::engine::rendering::Frame;

#[derive(Default)]
pub struct SoftwareBackend {
    pub last: Option<(u32, u32, Vec<u8>)>,
}

impl SoftwareBackend {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn present(&mut self, frame: &Frame) {
        self.last = Some((frame.width, frame.height, frame.rgba().to_vec()));
    }
}

impl super::Backend for SoftwareBackend {
    fn name(&self) -> &'static str {
        "software"
    }

    fn submit(&mut self, frame: &Frame) {
        self.present(frame);
    }
}
