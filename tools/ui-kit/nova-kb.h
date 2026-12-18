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
int kb_tool_hit(const struct kb_geo *g, int x, int y);   /* 0..6, -1 */

/* Shared clipboard history panel opened from the toolbar clipboard button
 * (tool index 5). It draws over the whole keyboard area (g->y..g->h).
 * kb_clip_tap returns a clipboard entry index (0 = newest) or one of the
 * negative KB_CLIP_* actions. */
#define KB_CLIP_CLOSE (-1)
#define KB_CLIP_PREV  (-2)
#define KB_CLIP_NEXT  (-3)
#define KB_CLIP_NONE  (-4)
int  kb_clip_total(void);
int  kb_clip_index(int visible);
int  kb_clip_rows(const struct kb_geo *g);
void kb_clip_draw(const struct kb_geo *g, int offset);
int  kb_clip_tap(const struct kb_geo *g, int offset, int x, int y);
/* Insertable text of a clipboard entry: TEXT/URI payload or the first path
 * of a FILE/IMAGE entry. 0 ok, -1 unavailable. */
int  kb_clip_payload(int idx, char *out, size_t cap);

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
