# Nova Native Userspace

Rust userspace for LinuxViolet on the Redmi Note 7 Pro (`violet`, SM6150,
aarch64, kernel 4.14). This tree is developed in parallel with the working
Alpine-based rootfs; nothing here replaces `/init` until the migration
phases in `docs/ALPINE_INDEPENDENCE_AUDIT.md` are verified.

- Target: `aarch64-unknown-linux-musl` (static, no Alpine SDK).
- Host tests: `cargo test` on x86_64 WSL/Ubuntu.
- Cross build: `bash ../build/build_native_userspace.sh`.
- Architecture: `docs/NOVA_NATIVE_ARCHITECTURE.md`.
- Build guide: `docs/NATIVE_BUILD_GUIDE.md`.

Phase B only scaffolds the workspace: crates expose small, tested pieces
(config parser, logging, mount table, IPC framing, ...) and the binaries
print version/usage or run a read-only `--check`. `nova-init` refuses to
supervise as PID 1 until Phase C wires the real init.
