//! Graphics backends. Software rendering (tiny-skia into an RGBA buffer) is
//! always available; a GPU backend can be added later behind this trait
//! without touching the engine.

pub mod software;
pub mod text;

pub trait Backend {
    fn name(&self) -> &'static str;
    fn submit(&mut self, frame: &crate::engine::rendering::Frame);
}
