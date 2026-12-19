# drives-rs — Rust driver/firmware stack for NovaLinux (violet)

Vendored copy of `D:\os-system\REDMI-NOTE-7-PRO\drives` (19 `no_std` driver and
firmware crates, MIT) plus `drv-os`, the Linux user-space bridge used by
NovaLinux.

## Layout

```
crates/drv-core .. drv-hal   upstream bare-metal crates (unmodified)
crates/drv-os                 Linux HAL probe, firmware/protocol/model APIs,
                              C FFI + qeaf_drives_api(), nova-drives CLI
include/nova_drives.h         stable C ABI for C/C++/language runtimes
include/qeaf_drives_api.h     VQEAF SDK read-only driver census header
docs/                         upstream driver docs (PORTING.md, HARDWARE.md, ...)
tests/ffi_smoke.c             host C ABI smoke test
build.sh                      cross-build aarch64 static binary + staticlib
test-host.sh                  full tests + FFI/CLI/serve smoke
```

## Build and test

```sh
bash test-host.sh
bash build.sh     # aarch64-unknown-linux-musl static; rust-lld in .cargo/config.toml
```

Outputs:

- `target/release/nova-drives` (host CLI) and `target/release/libnova_drives.a`
- `target/aarch64-unknown-linux-musl/release/nova-drives` (installed on the OS)
- `target/aarch64-unknown-linux-musl/release/libnova_drives.a`

## CLI overview

```sh
nova-drives hal
nova-drives --json fw manifest
nova-drives fw inspect <firmware>
nova-drives fw verify <adsp.mdt>
nova-drives --json gnss '$GNGGA,...'
nova-drives --json sms decode <pdu-hex>
nova-drives --json sms encode +84912345678 "hello"
nova-drives --json ir nec 4 8
nova-drives --json qmi <hex>
nova-drives --json battery 4000 -300 1000 4000
nova-drives --json charger 25 dcp
nova-drives --json rotation 900 0 1
nova-drives --json cpufreq big 1500000
nova-drives storage
nova-drives serve     # line-oriented JSON request/response on stdin/stdout
```

`NOVA_DRIVES_ROOT` overrides the `/` root for sysfs/proc probes.  Full
architecture and limits are documented in `docs/drives.md` at the OS root.

## Integration notes

- Linux kernel 4.14 remains the hardware owner; the upstream `drv-*` crates
  supply protocol/model/firmware logic and remain `no_std` for future kernel
  bring-up.  `drv-os` never touches raw registers from user space.
- `qeaf_drives_api()` implements the VQEAFEngine `qeaf_drives_api_v1` census
  (`count` = 27 features, `info`, `report`) for language runtimes and tools.
- No firmware blobs are redistributed; `drv-fw` parses caller-provided images.
