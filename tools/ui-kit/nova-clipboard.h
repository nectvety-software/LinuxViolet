/* Shared OS clipboard for NovaLinux (used by Files, the browsers, the
 * launcher keyboard and future QEAF host bindings).
 *
 * One persistent history for the whole OS: text, files/folders, images and
 * URIs can all be copied from any app and pasted in any other. Entries are
 * stored under /opt/state/clipboard.d (index + payload files) so the
 * history survives reboots and app switches. Newest first; the newest
 * NV_CLIP_MAX entries are kept, older ones are pruned. Copying identical
 * content again moves that entry back to the front instead of duplicating
 * it.
 *
 * Storage layout (also the interop contract for non-C callers such as the
 * Rust browser):
 *   /opt/state/clipboard.d/index     lines: "<seq>\t<kind>\t<label>\n"
 *   /opt/state/clipboard.d/<seq>.txt text/URI payload
 *   /opt/state/clipboard.d/<seq>.paths  one absolute path per line
 *   /opt/state/clipboard             legacy newest-item file (first line
 *                                    is the newest text/path/URI); kept in
 *                                    sync so older readers keep working.
 *
 * The state directory can be overridden with NOVA_STATE_DIR (host tests).
 */
#ifndef NOVA_CLIPBOARD_H
#define NOVA_CLIPBOARD_H

#define NOVA_CLIPBOARD_COMPONENT_VERSION "0.1.0"

#include <stddef.h>

enum {
	NV_CLIP_TEXT = 1,   /* plain text payload                     */
	NV_CLIP_FILE = 2,   /* one or more filesystem paths (any type) */
	NV_CLIP_IMAGE = 3,  /* single image file path                  */
	NV_CLIP_URI = 4     /* URI payload (link or image URL)         */
};

#define NV_CLIP_MAX       24          /* history entries kept          */
#define NV_CLIP_LABEL_CAP 160         /* display label buffer          */
#define NV_CLIP_TEXT_MAX  (256 * 1024) /* stored text payload cap     */

/* Number of clipboard entries now (0 = empty). */
int nv_clip_count(void);
/* Entry kind for idx (0 = newest), or -1 when out of range. */
int nv_clip_kind(int idx);
/* Display label for idx (basename / first text line / URI). 0 ok, -1 bad idx. */
int nv_clip_label(int idx, char *out, size_t cap);
/* TEXT/URI payload for idx, copied truncated to cap-1. Returns bytes
 * stored (may exceed cap-1) or -1 when the entry is not TEXT/URI. */
int nv_clip_text(int idx, char *out, size_t cap);
/* Number of paths in a FILE/IMAGE entry, or -1 for other kinds. */
int nv_clip_path_count(int idx);
/* Newline-separated absolute paths of a FILE/IMAGE entry. 0 ok, -1 bad. */
int nv_clip_paths(int idx, char *out, size_t cap);
/* Newest TEXT entry payload. 1 = copied, 0 = no text on the clipboard. */
int nv_clip_latest_text(char *out, size_t cap);
/* Index of the newest FILE/IMAGE entry (for Files-style paste), -1 none. */
int nv_clip_latest_file_idx(void);

/* Add an entry. Each returns 0 on success, -1 on failure. */
int nv_clip_add_text(const char *text);
int nv_clip_add_file(const char *path);                     /* image ext -> IMAGE */
int nv_clip_add_files(const char *const *paths, int n);     /* any types */
int nv_clip_add_uri(const char *uri);
/* Remove entry idx (0 = newest) or clear the whole history. */
int nv_clip_remove(int idx);
void nv_clip_clear(void);

/* 1 when the path ends in a known image extension. */
int nv_clip_is_image_path(const char *path);

/* ---- UTF-8 text selection & edit actions (shared by all text UI) ----
 * Ranges are byte offsets [a,b) into a NUL-terminated UTF-8 buffer. These
 * helpers keep Cut/Copy/Paste/Select All consistent with the one OS clipboard
 * across Files, browsers and input fields. */

enum {
	NV_CLIP_SEL_CUT = 1,
	NV_CLIP_SEL_COPY,
	NV_CLIP_SEL_PASTE,
	NV_CLIP_SEL_ALL
};

/* Next / previous UTF-8 codepoint boundary. */
int nv_clip_utf8_next(const char *buf, size_t len, int pos);
int nv_clip_utf8_prev(const char *buf, int pos);
/* Word (or single codepoint) surrounding pos. 0 ok, -1 invalid args. */
int nv_clip_word_range(const char *buf, size_t len, int pos, int *a, int *b);
/* Whole line (or whole single-line buffer) containing pos. */
int nv_clip_line_range(const char *buf, size_t len, int pos, int *a, int *b);
/* Copy [a,b) into the shared OS clipboard. 0 ok, -1 empty/invalid. */
int nv_clip_sel_copy(const char *buf, int a, int b);
/* Replace [a,b) with `ins` (NULL = delete) in buf (cap bytes, *len used).
 * On success *a = *b = caret after the replacement. -1 on bad range. */
int nv_clip_sel_replace(char *buf, int *len, int cap, int a, int b,
			const char *ins);
/* Perform one selection action on buf. NV_CLIP_SEL_COPY also works on
 * read-only buffers (pass *len = strlen(buf)). Returns 0 ok, -1 failure. */
int nv_clip_sel_action(int action, char *buf, int *len, int cap,
		       int *a, int *b);

#endif
