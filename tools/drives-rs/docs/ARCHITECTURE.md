# Architecture

```
                 +-------------------------------------------+
  applications   |            drv-hal (registry)             |
                 +-------------------------------------------+
                     |        |        |        |        |
                 drv-display drv-power drv-audio drv-wireless ...  (18 driver crates)
                     |        |        |        |        |
                 +-------------------------------------------+
  foundation     |   drv-soc (platform data)  drv-fw (images)  |
                 +-------------------------------------------+
                 |              drv-core                     |
                 |  MMIO - fields - bus traits - QMI - locks  |
                 +-------------------------------------------+
```

## Rules

1. **No OS, no libc.** Every crate is `#![cfg_attr(not(any(test, feature =
   "std")), no_std)]` and uses only `core`. There are no external crates: the
   workspace builds fully offline.
2. **Drivers talk through traits, not registers of a specific controller.**
   A driver takes `&mut impl I2c`, `&mut impl Spmi`, `impl Delay`, ... The
   platform wires a real controller in; the tests wire a fake.
3. **Everything is host-testable.** `cargo test --workspace` runs on the
   development machine; `cargo build --target aarch64-unknown-none` proves the
   same sources are bare-metal clean.
4. **No hidden allocation.** Buffers are caller-provided slices or fixed-size
   arrays (`TouchReport`, `IncomingSms::text`, the HAL registry). The only
   `Vec`/`String` uses are inside `#[cfg(test)]` code.
5. **One place per hardware fact.** Addresses live in `drv-soc`; register maps
   live in a `regs`/`regs::*` module per driver so a wrong offset is a
   one-line fix, not a hunt.

## Driver anatomy

Every driver follows the same shape:

```rust
pub struct Foo<'a, B: Spmi, D: Delay> { bus: &'a mut B, delay: D, state: State }

impl<B: Spmi, D: Delay> Foo<'_, B, D> {
    pub fn new(bus: &'a mut B, delay: D) -> Self { ... }
    pub fn init(&mut self) -> Result<()> { ... }   // hardware sequence
}
```

* Registers are constants plus `drv_core::Field` bitfields, never magic
  numbers in the logic.
* Hardware sequences are explicit and ordered; waits poll with a bounded
  timeout and return `Error::Timeout`.
* State machines (`Gadget`, `WlfwHandshake`, `Mbhc`, `Wled5`, `SleepManager`,
  ...) are plain enums/structs with `handle(&mut self, event) -> Result<State>`
  methods that reject illegal transitions with `Error::Protocol`.

## Data flow of an interrupt (target model)

1. GIC delivers the SPI.
2. The platform dispatcher looks the line up in an `IrqRouter`.
3. The device handler acknowledges its status register and returns an
   `IrqAction`.
4. `WakeThread` wakes the deferred-work thread that owns the blocking part.

## Testing strategy

| Layer | How it is tested |
|---|---|
| Pure logic (PDU codec, NMEA, OPP selection, ring indices, policy) | unit tests with real reference vectors |
| Register sequences | fake `Reg32`/`Spmi`/`I2c` memories that model the documented behaviour |
| Platform constants | compile-time/unit checks (sorted OPP tables, unique ids, overlapping windows) |
| Integration | `drv-hal` registry tests: every feature has exactly one driver and a boot stage |
