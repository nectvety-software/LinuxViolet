/* Clipboard + selection, built into the OS (nova-clip-os) — the umbrella a
 * new app calls to get the whole shared clipboard story with four lines.
 *
 * An app never reimplements copy/paste: it links the OS components
 * (`libnova-copypaste`, `libnova-clipboard`, `libnova-clip-history`,
 * `libnova_selection`) and adds this glue to the event loop:
 *
 *   static struct nv_clip_os cos;
 *
 *   // once per loop, before handling input:
 *   int act = nv_clip_os_tick(&cos);            // a Ctrl+C/V from anywhere
 *   if (act) { app_cp_apply(act); draw(); }
 *
 *   // in the tap handler, first thing:
 *   if (nv_clip_os_tap(&cos, x, y)) { draw(); return; }
 *
 *   // in the long-press handler:
 *   if (nv_clip_os_long(&cos, &cp_tb, x, y, W(), H())) { draw(); return; }
 *
 *   // last thing in draw():
 *   nv_clip_os_draw(&cos, 2);
 *
 * `cp_tb` is the app's `struct nv_cp_toolbar`; keeping its Dán (paste) button
 * opens the shared history sheet, which promotes the chosen entry and asks
 * the focused field to paste it.  The app's own copy/cut/paste then goes
 * through nova-copypaste → nova-selection, the same engine the browser uses.
 */
#ifndef NOVA_CLIP_OS_H
#define NOVA_CLIP_OS_H

#include "nova-clip-history.h"
#include "nova-copypaste.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_CLIP_OS_COMPONENT_VERSION "0.1.0"

struct nv_clip_os {
	struct nv_cliph sheet;
	int picked;      /* entry the last tap acted on (-1 = none) */
	int last_close;  /* last tap closed the sheet without picking */
};

void nv_clip_os_init(struct nv_clip_os *os);

/* Consume a copy/cut/paste request queued by any part of the OS (shell, the
 * clipboard sheet, a hardware key, `nova-clip`).  Returns NV_CP_ACTION_* or 0
 * when there is nothing to do; safe to call every loop iteration. */
int nv_clip_os_tick(struct nv_clip_os *os);

/* Open the history sheet; returns the number of entries (0 when the
 * clipboard is empty and the sheet stays closed). */
int nv_clip_os_open(struct nv_clip_os *os, int screen_w, int screen_h);

/* Long press: when it lands on the toolbar's Dán button, open the sheet and
 * return 1.  Returns 0 when the press belongs to the app. */
int nv_clip_os_long(struct nv_clip_os *os, const struct nv_cp_toolbar *tb,
		    int x, int y, int screen_w, int screen_h);

/* Tap: returns 1 when the open sheet consumed it (caller just redraws). */
int nv_clip_os_tap(struct nv_clip_os *os, int x, int y);

/* Draw the sheet, last in the frame (nova-clip-os-ui.c). */
void nv_clip_os_draw(struct nv_clip_os *os, int scale);

#ifdef __cplusplus
}
#endif

#endif
