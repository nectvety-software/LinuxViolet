/* Shared clipboard history sheet (nova-clip-history) — the Win+V of NovaLinux.
 *
 * One overlay component for every app that has a text field, built on the
 * same clipboard/selection library the browser uses (nova-copypaste →
 * nova-selection): the sheet lists the shared `clipboard.d` history, a tap
 * promotes that entry to the front and asks the focused field to paste it,
 * a long press deletes it.
 *
 *   struct nv_cliph sh;
 *   ... open with nv_cliph_open(&sh, W(), H());
 *   in the tap handler:  int idx; int what = nv_cliph_tap(&sh, x, y, &idx);
 *                        if (what == NV_CLIPH_PICK) app_paste_requested();
 *   last in draw():      nv_cliph_draw(&sh, 2);
 *
 * The model functions (plan/hit/tap/row_label) link without nova-ui, so the
 * layout is unit-testable on the host; only nv_cliph_draw() needs libnova-ui.
 */
#ifndef NOVA_CLIP_HISTORY_H
#define NOVA_CLIP_HISTORY_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_CLIP_HISTORY_COMPONENT_VERSION "0.1.0"

enum {
	NV_CLIPH_NONE = 0,
	NV_CLIPH_CLOSE = 1,  /* tap outside the sheet */
	NV_CLIPH_PICK = 2,   /* entry `idx` promoted, paste requested */
	NV_CLIPH_DELETE = 3  /* entry `idx` removed */
};

struct nv_cliph {
	int open;
	int x, y, w, h;    /* sheet rect in screen pixels */
	int row_h;
	int first;         /* index of the top visible entry */
	int rows;          /* visible rows */
	int count;         /* entries loaded when opened */
	int last_idx;      /* entry the last tap acted on */
};

/* Reset to closed (safe on a zero-initialised struct). */
void nv_cliph_hide(struct nv_cliph *s);

/* Open near the bottom of a `screen_w` x `screen_h` screen. Returns the
 * number of entries, or 0 when the clipboard is empty (sheet stays closed). */
int nv_cliph_open(struct nv_cliph *s, int screen_w, int screen_h);

/* Recompute geometry/scrolling against the live clipboard count. */
void nv_cliph_plan(struct nv_cliph *s, int screen_w, int screen_h);

/* Entry index at (x, y), or -1 for the sheet background/outside. */
int nv_cliph_hit(const struct nv_cliph *s, int x, int y);

/* Apply a press at (x, y). Returns NV_CLIPH_* and sets *idx when relevant.
 * PICK promotes the entry and queues a PASTE for the focused field. */
int nv_cliph_tap(struct nv_cliph *s, int x, int y, int *idx);

/* "tệp: a.txt" style line for a visible row, or "" past the end. */
int nv_cliph_row_label(const struct nv_cliph *s, int row, char *out, size_t cap);

/* Screen-space rect of a row (0 = not visible). */
int nv_cliph_row_rect(const struct nv_cliph *s, int row, int *rx, int *ry);

/* Draw the sheet (nova-clip-history-ui.c, links libnova-ui). */
void nv_cliph_draw(const struct nv_cliph *s, int scale);

#ifdef __cplusplus
}
#endif

#endif
