/* C ABI of the shared selection + clipboard engine (`nova-selection`).
 *
 * This is the engine the browser layer uses (see docs/BROWSER_SELECTION.md):
 * Firefox-style anchor/focus selection, word and paragraph expansion, and
 * copy/cut/paste against the OS clipboard (`/opt/state/clipboard.d`, honouring
 * `NOVA_STATE_DIR`).  C applications normally go through the small runtime
 * bridge in `tools/ui-kit/nova-sel.h`, which falls back to the plain C path
 * when the shared library is absent; link against this header only when the
 * library is guaranteed to be present.
 *
 * All offsets are UTF-8 byte indexes and are clamped onto character
 * boundaries.  Every function is `extern "C"` and never panics across the
 * boundary.
 */
#ifndef NOVA_SELECTION_FFI_H
#define NOVA_SELECTION_FFI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NvSel NvSel;

/* Lifecycle. */
NvSel *nvsel_new(void);
void nvsel_free(NvSel *sel);

/* Selection state. */
int nvsel_select(NvSel *sel, const char *text, size_t len, size_t anchor,
		 size_t focus);
int nvsel_set_caret(NvSel *sel, const char *text, size_t len, size_t pos);
int nvsel_select_all(NvSel *sel, const char *text, size_t len);
int nvsel_select_word(NvSel *sel, const char *text, size_t len, size_t pos);
int nvsel_select_paragraph(NvSel *sel, const char *text, size_t len, size_t pos);
int nvsel_has_selection(const NvSel *sel);
int nvsel_range(const NvSel *sel, size_t *start, size_t *end);
int nvsel_word_bounds(const char *text, size_t len, size_t pos, size_t *start,
		      size_t *end);
int nvsel_move_caret(const char *text, size_t len, size_t pos, int delta);

/* Clipboard. */
int nvsel_copy(const NvSel *sel, const char *text, size_t len);
int nvsel_cut(const NvSel *sel, const char *text, size_t len, size_t *del_start,
	      size_t *del_end);
int nvsel_clip_has_text(void);
int nvsel_paste(char *out, size_t cap, int multiline);

#ifdef __cplusplus
}
#endif

#endif /* NOVA_SELECTION_FFI_H */
