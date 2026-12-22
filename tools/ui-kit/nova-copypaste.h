/* NovaLinux shared copy/paste selection library.
 *
 * One reusable text-selection + Copy/Cut/Paste/Select-All implementation for
 * native apps (Files editor/inputs, Nova AI chatbox, future text fields),
 * built on the OS clipboard (`nova-clipboard.h`) and Nova UI drawing.
 * The browser keeps its richer DOM selection engine in tools/selection-rs;
 * this C component gives ordinary apps the same long-press selection model
 * and floating toolbar against a plain UTF-8 buffer.
 *
 * Offsets are UTF-8 byte indexes into the caller-owned buffer.  The library
 * never allocates or stores the text buffer: callers keep owning it and pass
 * buffer + length + capacity on every edit.  `nv_cp_sel` only stores the
 * anchor/focus pair; a collapsed selection (anchor == focus) is a caret.
 */
#ifndef NOVA_COPYPASTE_H
#define NOVA_COPYPASTE_H

#define NOVA_COPYPASTE_COMPONENT_VERSION "0.1.0"

#include <stddef.h>

/* Toolbar actions. */
enum {
	NV_CP_ACTION_NONE = 0,
	NV_CP_ACTION_COPY = 1,
	NV_CP_ACTION_CUT = 2,
	NV_CP_ACTION_PASTE = 3,
	NV_CP_ACTION_SELECT_ALL = 4
};

/* Selection over a UTF-8 buffer.  `dragging` is set by the app while the
 * finger is still extending the range (toolbar stays hidden). */
struct nv_cp_sel {
	size_t anchor;
	size_t focus;
	int active;		/* anchor != focus */
	int dragging;
};

/* Computed floating toolbar in screen pixels. */
struct nv_cp_toolbar {
	int visible;
	int x, y, w, h;
	int item_w;
	int pad_x;
	int count;
	int actions[4];
};

struct nv_cp_toolbar_spec {
	int item_w;
	int height;
	int pad_x;
	int gap;
	int margin;
};

void nv_cp_toolbar_spec_default(struct nv_cp_toolbar_spec *spec);

/* ---- selection model ---- */
void nv_cp_reset(struct nv_cp_sel *sel);	/* clear + caret at 0 */
void nv_cp_clear(struct nv_cp_sel *sel);	/* clear selection/drag */
void nv_cp_collapse(struct nv_cp_sel *sel, size_t offset); /* caret */
int  nv_cp_has_selection(const struct nv_cp_sel *sel);
void nv_cp_range(const struct nv_cp_sel *sel, size_t *start, size_t *end);
int  nv_cp_select_range(struct nv_cp_sel *sel, size_t a, size_t b, size_t len);
int  nv_cp_select_all(struct nv_cp_sel *sel, size_t len);
int  nv_cp_select_word(struct nv_cp_sel *sel, const char *text, size_t len,
		       size_t offset);
int  nv_cp_select_line(struct nv_cp_sel *sel, const char *text, size_t len,
		       size_t offset);
/* Word under the finger, or the whole line when the press lands on
 * whitespace/punctuation (e.g. empty or short input fields). */
int  nv_cp_select_word_or_line(struct nv_cp_sel *sel, const char *text,
			       size_t len, size_t offset);
int  nv_cp_extend(struct nv_cp_sel *sel, size_t offset, size_t len);

size_t nv_cp_utf8_prev(const char *text, size_t len, size_t offset);
size_t nv_cp_utf8_next(const char *text, size_t len, size_t offset);
void nv_cp_line_bounds(const char *text, size_t len, size_t offset,
		       size_t *start, size_t *end);

/* ---- clipboard + UTF-8 buffer edits ---- */
int  nv_cp_has_text(void);
int  nv_cp_selected_text(const struct nv_cp_sel *sel, const char *text,
			 size_t len, char *out, size_t cap);
int  nv_cp_copy_text(const char *text, size_t len);
int  nv_cp_copy(const struct nv_cp_sel *sel, const char *text, size_t len);
int  nv_cp_delete(struct nv_cp_sel *sel, char *buf, size_t *len);
/* Newest clipboard text sanitised for insertion (CRLF/CR -> LF, tabs to
 * spaces, controls/zero-width dropped; single-line collapses breaks to
 * spaces and trims).  Returns written bytes or -1 when empty. */
int  nv_cp_paste_text(char *out, size_t cap, int multiline);
int  nv_cp_paste(struct nv_cp_sel *sel, char *buf, size_t *len, size_t cap,
		 int multiline);
int  nv_cp_cut(struct nv_cp_sel *sel, char *buf, size_t *len);
int  nv_cp_replace(struct nv_cp_sel *sel, char *buf, size_t *len, size_t cap,
		   const char *text, size_t text_len, int multiline);
/* Dispatch COPY/CUT/PASTE/SELECT_ALL.  Returns action-specific bytes on
 * success (0 for SELECT_ALL on empty buffer) or -1 on failure. */
int  nv_cp_apply(struct nv_cp_sel *sel, int action, char *buf, size_t *len,
		 size_t cap, int multiline);
int  nv_cp_sanitize(const char *in, size_t in_len, char *out, size_t cap,
		    int multiline);

/* ---- floating toolbar ---- */
void nv_cp_toolbar_hide(struct nv_cp_toolbar *tb);
/* Plan the toolbar for a selection/field bbox.  Prefers above the bbox,
 * falls back below, clamps inside [margin, screen_w-margin] and
 * [top_limit, bottom_limit].  Returns 1 when visible, 0 when hidden. */
int  nv_cp_toolbar_plan(struct nv_cp_toolbar *tb,
			const struct nv_cp_toolbar_spec *spec,
			int bx, int by, int bw, int bh,
			int screen_w, int screen_h,
			int top_limit, int bottom_limit,
			int has_selection, int editable, int has_clipboard);
int  nv_cp_toolbar_hit(const struct nv_cp_toolbar *tb, int x, int y);
const char *nv_cp_action_label(int action);

/* ---- UI-dependent helpers (nova-copypaste-ui.c, links libnova-ui) ---- */
/* Draw the floating toolbar using the current Nova UI theme/font. `scale`
 * is the nv_text() scale (typically 2). */
void nv_cp_toolbar_draw(const struct nv_cp_toolbar *tb, int scale);
/* Width of the first `len` bytes of `text` in nv_text units. */
int  nv_cp_text_width(const char *text, size_t len, int scale);
/* Byte offset nearest to screen x (relative to text origin) at `scale`. */
int  nv_cp_hit_offset(const char *text, size_t len, int x, int scale);

#endif
