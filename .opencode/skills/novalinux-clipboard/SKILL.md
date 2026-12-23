---
name: NovaLinux clipboard
description: Use the OS clipboard/selection that NovaLinux ships (nova-clipboard, nova-copypaste, nova-selection, nova-clip-history, nova-clip-os) in a new or existing app instead of writing copy/paste again, plus the OS-wide trigger channel and the `nova-clip` CLI.
---

# NovaLinux clipboard skill

NovaLinux ships one clipboard for the whole OS. Apps do **not** implement
copy/cut/paste themselves; they link the OS components and add four calls.
Follow `.agents/prompts/clipboard-integration.md` (the rule summary) and
`docs/clipboard.md` (the full contract) before changing anything here.

## What the OS already provides

| Component | File(s) | Role |
|---|---|---|
| `nova-clipboard` | `tools/ui-kit/nova-clipboard.{h,c}` | shared state in `/opt/state/clipboard.d` (contract v2), history, CUT marker, request channel |
| `nova-copypaste` | `nova-copypaste.{h,c}`, `nova-copypaste-ui.c` | selection model, floating toolbar, paste sanitising, routes to the engine |
| `nova-selection` | `tools/selection-rs` (`staticlib`/`cdylib` + `include/nova_selection_ffi.h`) | the browser's Rust selection/clipboard engine, C ABI |
| `nova-sel` | `nova-sel.{h,c}` | bridge: loads the engine (`dlopen`, `NOVA_SEL_LIB`) or links it statically (`-DNOVA_SEL_STATIC`) with C fallbacks |
| `nova-clip-history` | `nova-clip-history.{h,c}`, `nova-clip-history-ui.c` | the Win+V style history sheet (model + painting) |
| `nova-clip-os` | `nova-clip-os.{h,c}`, `nova-clip-os-ui.c` | the 4-call glue an app adds; wraps the sheet, toolbar long-press and request channel |
| `nova-clip` CLI | `tools/clipctl/clipctl.c` → `/usr/bin/nova-clip` | drive the clipboard from anything that cannot link the UI |

## Adding it to a new app

```c
#include "nova-clip-os.h"

static struct nv_clip_os cos;
static struct nv_cp_sel sel;
static struct nv_cp_toolbar tb;

/* loop */
int act = nv_clip_os_tick(&cos);
if (act && apply_edit(act)) redraw();   /* NV_CP_ACTION_COPY/CUT/PASTE/SELECT_ALL */

/* tap handler, first */
if (nv_clip_os_tap(&cos, x, y)) { redraw(); return; }

/* long-press handler */
if (nv_clip_os_long(&cos, &tb, x, y, W(), H())) { redraw(); return; }

/* draw(), last */
nv_clip_os_draw(&cos, 2);
```

`apply_edit()` is app-specific: it calls `nv_cp_apply(&sel, action, buf, &len,
cap, multiline)` (or `nv_cp_copy/cut/paste`) on the focused buffer. The
selection model, toolbar planning (`nv_cp_toolbar_plan/hit/draw`) and paste
sanitising come from the OS.

## Build

```sh
bash build/build_native_clip_apps.sh            # files ai browser iot shell clip
bash build/build_native_clip_apps.sh browser    # one target
```

The script rebuilds `libnova-clip-os.a` first and links, for static glibc
apps: `libnova-{clipboard,copypaste,clip-history,clip-os}.a` +
`tools/selection-rs/target/aarch64-unknown-linux-gnu/release/libnova_selection.a`,
with `-DNOVA_SEL_STATIC -I tools/ui-kit -I tools/selection-rs/include`.
`build/make_rootfs.sh` carries the same archive list in `VQE_UI_LIBS`.

## OS-wide triggering

`clipboard.d/cmd` holds one pending `<id>\t<action>` line (1 copy, 2 cut,
3 paste, 4 select-all); apps consume it with `nv_clip_os_tick()` /
`nv_clip_take_request()`. Requests older than 5 s are dropped so a stray tap
cannot fire later. Anything can queue one: the shell's clipboard sheet (which
also promotes the picked entry), an on-screen-keyboard key, a hardware key
daemon, or the CLI:

```sh
nova-clip copy|cut|paste|select-all|list|text <n>|pick <n> [--paste]|take|clear
nova-clip add-text "…" ; nova-clip add-path /sdcard/a.txt ; nova-clip add-uri https://…
```

## Tests

```sh
bash tools/ui-kit/test-sel-host.sh        # engine=1 and engine=0 paths
bash tools/ui-kit/test-cliph-host.sh      # history sheet model
bash tools/ui-kit/test-clipos-host.sh     # the 4-call glue
bash tools/clipctl/test-clipctl-host.sh   # request channel + CLI
bash tools/files/test-paste-host.sh       # NovaFiles cut/move/paste
cd tools/selection-rs && cargo test --release
```

## Gotchas

- `tools/files/main.c` and `tools/nova-ai/main.c` are **CRLF**: patch
  binary-safe or the anchors slip.
- `/root/build/vqe-osui/include` is a **copy** of `tools/ui-kit/*.h`; refresh it
  after header changes or apps built with `VQE_UI_INC` miss new enums.
- Never `ar r` onto an existing `.a` (duplicate symbols): delete then create.
- `build_native_initramfs.sh` stages apps from `NATIVE_LEGACY_ROOTFS`
  (`/root/build/rootfs`): `install` the new binaries there, then extract the
  built initramfs and check sizes/strings before flashing.
- The browser engine (`tools/selection-rs`) is the same code the web pages use;
  keep its C ABI in `src/ffi.rs` and `include/nova_selection_ffi.h` in sync.
