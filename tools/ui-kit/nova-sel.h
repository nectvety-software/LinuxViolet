/* Native apps share the browser's selection + clipboard engine.
 *
 * The Firefox-style engine lives in `tools/selection-rs` (`nova-selection`):
 * anchor/focus selection, word and paragraph expansion, sanitized paste and
 * single-use paste grants, writing the same `/opt/state/clipboard.d` layout as
 * `nova-clipboard.c`. C apps link it at runtime instead of at build time so a
 * tree without the Rust staticlib still works: every call falls back to the
 * plain C path (nova-clipboard + ASCII word rules).
 */
#ifndef NOVA_SEL_H
#define NOVA_SEL_H

#include <stddef.h>

/* 1 when libnova_selection.so was found and its entry points resolved. */
int nvs_engine_available(void);

/* Word bounds at `pos` (double-tap). Returns 1 when a word was found. */
int nvs_word_bounds(const char *text, size_t len, size_t pos, size_t *start,
		    size_t *end);

/* Line (paragraph) bounds at `pos` (triple-tap). Always returns 1. */
int nvs_para_bounds(const char *text, size_t len, size_t pos, size_t *start,
		    size_t *end);

/* Copy bytes [start, end) of `text` to the OS clipboard. 1 = copied. */
int nvs_copy_range(const char *text, size_t start, size_t end);

/* 1 when the clipboard holds text. */
int nvs_clip_has_text(void);

/* Read the clipboard sanitized for a single-line (`multiline == 0`) or
 * multi-line field. Returns the byte count written into `out` (0 = nothing). */
int nvs_paste(char *out, size_t cap, int multiline);

#endif /* NOVA_SEL_H */
