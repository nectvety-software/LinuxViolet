/* Shared on-screen keyboard layout + Vietnamese Telex engine.
 *
 * Launcher and browser draw the same keys and compose text the same way;
 * the app only handles what the keys mean (filter, URL, field, ...). */
#ifndef NOVA_KB_H
#define NOVA_KB_H

#define NOVA_KB_COMPONENT_VERSION "0.1.0"

#include <stdint.h>
#include <stddef.h>

enum { K_CHAR, K_SHIFT, K_BACK, K_PAGE, K_GLOBE, K_SPACE, K_ENTER, K_EMOJI, K_LANG };

struct kb_key {
	const char *label;
	int halves;          /* width in half-key units (2 = one key) */
	int code;
	const char *shift;   /* symbol printed above a letter key */
};

struct kb_row {
	const struct kb_key *keys;
	int n;
	int indent;          /* half units */
};

struct kb_geo {
	int y, h;
	int tool_y, tool_h;
	int row_y0, key_h, row_gap;
	int gap, kbm, half;
};

const struct kb_row *kb_rows(int page);
void kb_layout(int page, int bottom, int toolbar, struct kb_geo *g);
void kb_key_box(const struct kb_geo *g, int page, int row, int idx,
		 int *x, int *y, int *w, int *h);

/* Draw with the atlas when the app has one; return 0 to fall back to text. */
typedef int (*kb_icon_fn)(int x, int y, int w, int h, const char *name,
			  uint32_t fg, uint32_t bg);
void kb_draw(const struct kb_geo *g, int page, int shift, int vi,
	     kb_icon_fn icon);
void kb_draw_toolbar(const struct kb_geo *g, kb_icon_fn icon);
const struct kb_key *kb_hit(const struct kb_geo *g, int page, int x, int y);
/* Row/column of a key returned by kb_hit() (for per-key feedback). */
int kb_key_index(int page, const struct kb_key *k, int *row, int *idx);
int kb_tool_hit(const struct kb_geo *g, int x, int y);   /* 0..6, -1 */

/* Shared clipboard history panel opened from the toolbar clipboard button
 * (tool index 5). It draws over the whole keyboard area (g->y..g->h).
 * kb_clip_tap returns a clipboard entry index (0 = newest) or one of the
 * negative KB_CLIP_* actions. */
#define KB_CLIP_CLOSE (-1)
#define KB_CLIP_PREV  (-2)
#define KB_CLIP_NEXT  (-3)
#define KB_CLIP_NONE  (-4)
/* Edit-action row buttons inside the clipboard panel (Firefox-style
 * Select All / Copy / Cut / Paste for every text field in the OS).
 * Returned by kb_clip_tap(); applied to the app's buffer via
 * kb_edit_apply(). */
#define KB_CLIP_SELALL (-5)
#define KB_CLIP_COPY   (-6)
#define KB_CLIP_CUT    (-7)
#define KB_CLIP_PASTE  (-8)
int  kb_clip_total(void);
int  kb_clip_index(int visible);
int  kb_clip_rows(const struct kb_geo *g);
void kb_clip_draw(const struct kb_geo *g, int offset);
int  kb_clip_tap(const struct kb_geo *g, int offset, int x, int y);
/* Insertable text of a clipboard entry: TEXT/URI payload or the first path
 * of a FILE/IMAGE entry. 0 ok, -1 unavailable. */
int  kb_clip_payload(int idx, char *out, size_t cap);

/* One-shot edit action on a plain text field, backed by the shared OS
 * clipboard (Firefox-style, works identically in every app):
 *   KB_CLIP_SELALL  marks the whole field selected (caller keeps *sel_all
 *                   and should re-render its own selection feedback);
 *   KB_CLIP_COPY    pushes the whole field to the shared OS clipboard;
 *   KB_CLIP_CUT     pushes the whole field and clears it;
 *   KB_CLIP_PASTE   inserts the newest clipboard text at *caret, replacing
 *                   the whole field when *sel_all is set.
 * `buf` is a NUL-terminated UTF-8 field of `cap` bytes with current length
 * *len and caret *caret (byte offset). Both COPY and CUT reset *sel_all.
 * Returns 0 ok, -1 nothing to copy/cut or bad args. */
int  kb_edit_apply(int code, char *buf, int *len, int cap, int *caret,
		   int *sel_all);

/* ---------- Material You Expressive theme & persistent preferences ----------
 * Preferences live in NOVA_STATE_DIR (default /opt/state) so keyboard panels
 * and Settings > Ban phim share the exact same files. */
struct kb_palette {
	uint32_t bg;          /* pastel keyboard / settings page background */
	uint32_t key;         /* white keycap / card surface                  */
	uint32_t special;     /* lavender special keycap                      */
	uint32_t active;      /* pressed/active special keycap                */
	uint32_t text;        /* dark ink                                    */
	uint32_t sub;         /* secondary superscript ink                    */
	uint32_t accent;      /* olive accent ink                            */
	uint32_t header;      /* olive section header text                   */
	uint32_t desc;        /* grey-olive description text                  */
	uint32_t olive_bg;    /* dark olive badge / switch track              */
	uint32_t off_bg;      /* inactive switch track                        */
	uint32_t card;        /* settings group card surface                  */
};

void kb_theme_palette(int theme, struct kb_palette *out);
int  kb_theme_current(void);
int  kb_expressive_enabled(void);
int  kb_hints_enabled(void);

const char *kb_state_dir(void);
int  kb_pref_get(const char *name, int def);
int  kb_pref_set(const char *name, int val);   /* atomic write; 0 on success */
void kb_prefs_reset_defaults(void);            /* resets UI/tool prefs */

/* ---------- keyboard menu & settings panels ----------
 * Drawn on top of the keys inside [g->y, g->y + g->h] by kb_draw() whenever a
 * panel is open.  kb_panel_tap() returns 1 when it consumed the tap (or queued
 * insert text for kb_panel_take_text).  Clipboard (tool 5) and mic (tool 6)
 * taps close any open panel and return 0 so the caller handles them natively. */
enum {
	KB_PANEL_NONE = 0,
	KB_PANEL_MENU = 1,
	KB_PANEL_WRITE = 2,
	KB_PANEL_SYMBOLS = 3,
	KB_PANEL_THEME = 4,
	KB_PANEL_ONEHAND = 5,
	KB_PANEL_SETTINGS = 6,
	KB_PANEL_UPDATES = 7
};
int  kb_panel_open(void);
void kb_panel_set(int panel);        /* KB_PANEL_NONE closes */
int  kb_panel_tap(const struct kb_geo *g, int x, int y);
int  kb_panel_take_text(char *out, size_t cap);
void kb_panel_draw(const struct kb_geo *g);

/* Telex state for one text field. */
struct kb_telex {
	int active;
	int start;
	char raw[48];
};

void kb_telex_key(struct kb_telex *t, char *text, int *len, int cap, char c);
void kb_telex_backspace(struct kb_telex *t, char *text, int *len, int cap);
void kb_telex_end(struct kb_telex *t);

#endif
