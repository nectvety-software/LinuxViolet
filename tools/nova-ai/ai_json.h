/* ai_json.h - tiny JSON builder + arena-backed DOM parser for Nova AI.
 *
 * Shared by the app, the agent loop and the MCP server.  No libc JSON
 * dependency: the NovaLinux rootfs has none and the CMake-free build only
 * links libc + libm.
 */
#ifndef AI_JSON_H
#define AI_JSON_H

#include <stddef.h>

/* ---------- growable string buffer (always NUL terminated) ---------- */
struct aj_buf {
	char *s;
	size_t len, cap;
	int oom;
};

void aj_b_init(struct aj_buf *b);
void aj_b_free(struct aj_buf *b);
void aj_b_clear(struct aj_buf *b);
void aj_b_reserve(struct aj_buf *b, size_t extra);
void aj_b_putc(struct aj_buf *b, char c);
void aj_b_putn(struct aj_buf *b, const char *s, size_t n);
void aj_b_puts(struct aj_buf *b, const char *s);
void aj_b_putll(struct aj_buf *b, long long v);
/* JSON-escape s (no quotes added) */
void aj_b_esc(struct aj_buf *b, const char *s, size_t n);
/* append "..." with escapes */
void aj_b_jstrn(struct aj_buf *b, const char *s, size_t n);
void aj_b_jstr(struct aj_buf *b, const char *s);
void aj_b_printf(struct aj_buf *b, const char *fmt, ...);

/* ---------- DOM ---------- */
enum { AJ_NULL, AJ_BOOL, AJ_NUM, AJ_STR, AJ_ARR, AJ_OBJ };

struct aj_val {
	int type;
	int b;              /* AJ_BOOL */
	double num;         /* AJ_NUM */
	int is_int;
	long long inum;
	char *str;          /* AJ_STR: decoded, NUL terminated */
	size_t slen;
	struct aj_val **items;
	int n;              /* array / object item count */
	char **keys;        /* AJ_OBJ keys, parallel to items */
};

struct aj_blk {
	struct aj_blk *next;
};

struct aj_arena {
	struct aj_blk *head;
	int oom;
};

void aj_arena_init(struct aj_arena *a);
void aj_arena_free(struct aj_arena *a);

/* Parse text[0..len). Returns NULL on error; err gets a short reason. */
struct aj_val *aj_parse(struct aj_arena *a, const char *text, size_t len,
			char *err, size_t errcap);

struct aj_val *aj_obj_get(const struct aj_val *o, const char *key);
const char *aj_str(const struct aj_val *v);
long long aj_int(const struct aj_val *v, long long def);
double aj_num(const struct aj_val *v, double def);
int aj_bool(const struct aj_val *v, int def);
int aj_len(const struct aj_val *v);
struct aj_val *aj_at(const struct aj_val *v, int i);
/* Serialize a parsed value back to compact JSON. */
void aj_ser(struct aj_buf *b, const struct aj_val *v);

#endif
