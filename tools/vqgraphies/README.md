# VQGraphies

A drawing library with its own vocabulary. Application code talks about
**sheets, nodes, roles, tones and skins** instead of objects, styles, parts and
themes.

VQGraphies runs on **VQE**, the UI engine in `engine/`. There is no other
third-party UI engine. The only third-party files are the single-header
TrueType rasteriser and the Montserrat font.

```c
#include "vqg/vqg.h"

vqg_begin();
vqg_node_t * page = vqg_sheet_current();
vqg_node_pad(page, vqg_gap(VQG_GAP_LG));
vqg_node_column(page, vqg_gap(VQG_GAP_LG));

vqg_card_view_t card = vqg_card_new(page, "Throughput", "+12.4%",
                                    VQG_TONE_POSITIVE);
vqg_node_text(card.body, "1,284 nodes online", VQG_TYPE_BODY);
vqg_meter_view_t disk = vqg_meter_new(card.body, "DISK", 0, 100, 64,
                                      VQG_TONE_CAUTION);

vqg_skin_wear("ember");   /* the live tree repaints, nothing is rebuilt */
```

## What it does

- **Five built-in skins**, all driven from one layout: `aurora` (light, cool
  indigo), `ember` (dark, warm amber), `graphite` (dark neutral, flat),
  `paper` (warm off-white, editorial) and `terminal` (black, phosphor, squared).
- **Runtime re-skinning.** Every painter records *intent* on the node, not
  colours. Wearing a skin replays that intent. The tree is never rebuilt and no
  application code re-runs.
- **Semantic colours only.** Code names a role (`VQG_ROLE_INK_SOFT`) or a tone
  (`VQG_TONE_NEGATIVE`), never a hex value. A tone resolves to a fill *and* a
  legible ink.
- **Structure and paint are separate layers.** `vqg_node.h` arranges, never
  colours. `vqg_paint.h` colours, never arranges.
- **Components on top**: card, list, button, text box, picker, toggle, check,
  slider, meter, dialog, avatar, badge, divider and spacer.
- **QEAFIVELS component library**: 18 reusable components with a light and a
  dark theme, three sizes, five states and overlay motion. See
  [`docs/QEAF.md`](docs/QEAF.md).
- **Vector paths**: SVG-style `M/L/H/V/C/Q/Z` paths with anti-aliased fill,
  stroke and gradient, plus a safe Rust wrapper over the C library.

## Documentation

| Document | Contents |
|----------|----------|
| [`docs/NAMING.md`](docs/NAMING.md) | The naming contract: prefixes, verbs, nouns, enums |
| [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) | Layers, paint records, re-skin walk, invariants |
| [`docs/GUIDE.md`](docs/GUIDE.md) | Task guide: build, display, layout, components, skins |
| [`docs/API.md`](docs/API.md) | Function reference by header |
| [`docs/ENGINE.md`](docs/ENGINE.md) | The VQE engine: nodes, layout, draw, fonts, widgets, input |
| [`docs/QEAF.md`](docs/QEAF.md) | QEAFIVELS: 18 components, themes, sizes, states, usage |


## Layout

```
include/vqg/     public headers (types, skin, paint, node, kit, view)
include/qeaf/    QEAFIVELS component + Rust ABI headers
rust/qeaf/       safe Rust wrapper crate and example
src/             VQGraphies + QEAF implementation on VQE
engine/          VQE: nodes, styles, flex layout, software renderer
  vqe.h          public engine API
  vqe*.c         tree, draw, font, display, timers, input
  fonts/         Montserrat TTF and its notice
  vendor/        stb_truetype.h (font rasteriser)
tools/shot.c     headless renderer: dashboard + catalogue, one PNG per skin
tools/widgets.c  regression test: 317 component checks, every skin
tools/qeaf_showcase.c  QEAF library scenes, light and dark
tools/qeaf_check.c     QEAF behaviour checks
tools/contrast.c contrast audit: 75 ink/background pairs
examples/        a small build function
docs/            naming, architecture, guide, API, engine, removal
build.sh         gcc + ar, no CMake
```

## Build

`build.sh` uses `gcc` and `ar` directly. The PNG tools need `zlib` (`-lz`).

```bash
./build.sh lib         # build/libvqg.a (library + engine)
./build.sh shot        # build/shot
./build.sh check       # build and run contrast + widget tests
./build.sh gallery     # render out/*.png and out/gallery.html
./build.sh engine-demo # engine alone: out/vqe-light.png, out/vqe-dark.png

# Windows (MSYS2 / UCRT64)
PATH=/c/msys64/ucrt64/bin:$PATH ./build.sh gallery
```

`FORCE=1` is accepted; the script recompiles the archive on every run.

## Verification

- `build/contrast`: 75 checks. Every ink, tone and hairline pair in every skin
  meets its contrast target.
- `build/widgets`: 240 checks. Builds every component for every skin on a real
  framebuffer, checks styles, values, layout, pointer input and re-skinning.
- `build/shot`: writes `out/<skin>.png`, `out/components-<skin>.png`,
  `out/before_switch.png` and `out/after_switch.png`. Open `out/gallery.html`
  for a side-by-side sheet.

## Display model

The host owns the display and feeds it:

```c
static uint32_t fb[720 * 1280];
vqe_display_t * d = vqe_display_create(720, 1280, fb);

vqg_begin();                                  /* creates the first sheet   */
vqe_display_set_root(d, vqg_sheet_current());
vqe_display_set_flush(d, flush_cb, user);     /* whole-frame callback      */

vqe_display_refresh(d);                       /* layout + draw + flush     */
```

Pointer input goes to `vqe_input_pointer`, keys to `vqe_input_key`. See
[`docs/GUIDE.md`](docs/GUIDE.md).

## Limits

- Text is ASCII only. The engine rasterises the Montserrat TTF at runtime.
- A picker opens a popup list in the display root. The list closes on an
  outside tap. Long lists get a height cap, a scrollbar and drag scrolling.
- The text box is single-line or three-line multiline. Typing needs
  `vqe_input_key`; there is no on-screen keyboard.
- Focus moves with `vqe_input_focus_next` (Tab); Enter activates. The host
  sends those calls.
- Fade and scroll animations exist (`vqe_anim_fade`, `vqe_anim_scroll`) and
  advance on `vqe_tick`. Dialogs use a gradient and nodes clip children to
  rounded corners. A frame is still drawn in full: no partial redraw.
- The icons in the examples are plain text glyphs, not an icon font.
- Rendering is verified through the headless framebuffer tools, not on a
  physical panel.
