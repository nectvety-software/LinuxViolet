/* ai_json.c - see ai_json.h */
#include "ai_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- buffer ---------- */

void aj_b_init(struct aj_buf *b)
{
	b->s = NULL;
	b->len = b->cap = 0;
	b->oom = 0;
}

void aj_b_free(struct aj_buf *b)
{
	free(b->s);
	b->s = NULL;
	b->len = b->cap = 0;
}

void aj_b_clear(struct aj_buf *b)
{
	b->len = 0;
	if (b->s)
		b->s[0] = 0;
}

void aj_b_reserve(struct aj_buf *b, size_t extra)
{
	if (b->oom)
		return;
	size_t need = b->len + extra + 1;
	if (need <= b->cap)
		return;
	size_t nc = b->cap ? b->cap : 64;
	while (nc < need)
		nc += nc / 2 + 64;
	char *p = (char *)realloc(b->s, nc);
	if (!p) {
		b->oom = 1;
		return;
	}
	b->s = p;
	b->cap = nc;
	if (!b->len)
		b->s[0] = 0;
}

void aj_b_putc(struct aj_buf *b, char c)
{
	aj_b_reserve(b, 1);
	if (b->oom)
		return;
	b->s[b->len++] = c;
	b->s[b->len] = 0;
}

void aj_b_putn(struct aj_buf *b, const char *s, size_t n)
{
	if (!n)
		return;
	aj_b_reserve(b, n);
	if (b->oom)
		return;
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

void aj_b_puts(struct aj_buf *b, const char *s)
{
	if (!s)
		s = "";
	aj_b_putn(b, s, strlen(s));
}

void aj_b_putll(struct aj_buf *b, long long v)
{
	char t[32];
	snprintf(t, sizeof(t), "%lld", v);
	aj_b_puts(b, t);
}

void aj_b_esc(struct aj_buf *b, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		switch (c) {
		case '"': aj_b_puts(b, "\\\""); break;
		case '\\': aj_b_puts(b, "\\\\"); break;
		case '\n': aj_b_puts(b, "\\n"); break;
		case '\r': aj_b_puts(b, "\\r"); break;
		case '\t': aj_b_puts(b, "\\t"); break;
		case '\b': aj_b_puts(b, "\\b"); break;
		case '\f': aj_b_puts(b, "\\f"); break;
		default:
			if (c < 0x20) {
				char t[8];
				snprintf(t, sizeof(t), "\\u%04x", c);
				aj_b_puts(b, t);
			} else {
				aj_b_putc(b, (char)c);
			}
		}
	}
}

void aj_b_jstrn(struct aj_buf *b, const char *s, size_t n)
{
	aj_b_putc(b, '"');
	aj_b_esc(b, s ? s : "", s ? n : 0);
	aj_b_putc(b, '"');
}

void aj_b_jstr(struct aj_buf *b, const char *s)
{
	if (!s)
		s = "";
	aj_b_jstrn(b, s, strlen(s));
}

void aj_b_printf(struct aj_buf *b, const char *fmt, ...)
{
	char tmp[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n < sizeof(tmp)) {
		aj_b_putn(b, tmp, (size_t)n);
		return;
	}
	char *big = (char *)malloc((size_t)n + 1);
	if (!big) {
		b->oom = 1;
		return;
	}
	va_start(ap, fmt);
	vsnprintf(big, (size_t)n + 1, fmt, ap);
	va_end(ap);
	aj_b_putn(b, big, (size_t)n);
	free(big);
}

/* ---------- arena ---------- */

void aj_arena_init(struct aj_arena *a)
{
	a->head = NULL;
	a->oom = 0;
}

void aj_arena_free(struct aj_arena *a)
{
	struct aj_blk *p = a->head;
	while (p) {
		struct aj_blk *nx = p->next;
		free(p);
		p = nx;
	}
	a->head = NULL;
}

static void *aalloc(struct aj_arena *a, size_t n)
{
	if (a->oom)
		return NULL;
	struct aj_blk *b = (struct aj_blk *)calloc(1, sizeof(*b) + n);
	if (!b) {
		a->oom = 1;
		return NULL;
	}
	b->next = a->head;
	a->head = b;
	return (void *)(b + 1);
}

/* ---------- parser ---------- */

struct jp {
	struct aj_arena *a;
	const char *s;
	size_t n, i;
	int depth;
	char *err;
	size_t errcap;
	int failed;
};

static void jp_err(struct jp *p, const char *msg)
{
	if (!p->failed) {
		p->failed = 1;
		if (p->err && p->errcap)
			snprintf(p->err, p->errcap, "%s at %lu", msg,
				 (unsigned long)p->i);
	}
}

static void jp_ws(struct jp *p)
{
	while (p->i < p->n) {
		char c = p->s[p->i];
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
			p->i++;
		else
			break;
	}
}

static struct aj_val *jp_val(struct jp *p);

static int hexv(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int jp_hex4(struct jp *p, unsigned *out)
{
	if (p->i + 4 > p->n)
		return -1;
	unsigned v = 0;
	for (int k = 0; k < 4; k++) {
		int h = hexv(p->s[p->i + (size_t)k]);
		if (h < 0)
			return -1;
		v = (v << 4) | (unsigned)h;
	}
	p->i += 4;
	*out = v;
	return 0;
}

static void utf8_put(struct aj_buf *b, unsigned cp)
{
	if (cp < 0x80) {
		aj_b_putc(b, (char)cp);
	} else if (cp < 0x800) {
		aj_b_putc(b, (char)(0xC0 | (cp >> 6)));
		aj_b_putc(b, (char)(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
		aj_b_putc(b, (char)(0xE0 | (cp >> 12)));
		aj_b_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		aj_b_putc(b, (char)(0x80 | (cp & 0x3F)));
	} else {
		aj_b_putc(b, (char)(0xF0 | (cp >> 18)));
		aj_b_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
		aj_b_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		aj_b_putc(b, (char)(0x80 | (cp & 0x3F)));
	}
}

/* Parse a JSON string at p->i (which points at '"'). Returns malloc'd
 * buffer via arena?  Strings need NUL termination; allocate as len+1 in
 * arena once length known, so decode into a temporary aj_buf. */
static struct aj_val *jp_str(struct jp *p)
{
	if (p->s[p->i] != '"') {
		jp_err(p, "expected string");
		return NULL;
	}
	p->i++;
	struct aj_buf b;
	aj_b_init(&b);
	for (;;) {
		if (p->i >= p->n) {
			aj_b_free(&b);
			jp_err(p, "unterminated string");
			return NULL;
		}
		unsigned char c = (unsigned char)p->s[p->i++];
		if (c == '"')
			break;
		if (c == '\\') {
			if (p->i >= p->n) {
				aj_b_free(&b);
				jp_err(p, "bad escape");
				return NULL;
			}
			char e = p->s[p->i++];
			switch (e) {
			case '"': aj_b_putc(&b, '"'); break;
			case '\\': aj_b_putc(&b, '\\'); break;
			case '/': aj_b_putc(&b, '/'); break;
			case 'b': aj_b_putc(&b, '\b'); break;
			case 'f': aj_b_putc(&b, '\f'); break;
			case 'n': aj_b_putc(&b, '\n'); break;
			case 'r': aj_b_putc(&b, '\r'); break;
			case 't': aj_b_putc(&b, '\t'); break;
			case 'u': {
				unsigned cp = 0;
				if (jp_hex4(p, &cp) != 0) {
					aj_b_free(&b);
					jp_err(p, "bad \\u");
					return NULL;
				}
				if (cp >= 0xD800 && cp <= 0xDBFF &&
				    p->i + 2 <= p->n && p->s[p->i] == '\\' &&
				    p->s[p->i + 1] == 'u') {
					size_t save = p->i;
					p->i += 2;
					unsigned lo = 0;
					if (jp_hex4(p, &lo) == 0 && lo >= 0xDC00 &&
					    lo <= 0xDFFF)
						cp = 0x10000 + ((cp - 0xD800) << 10) +
						     (lo - 0xDC00);
					else
						p->i = save;
				}
				utf8_put(&b, cp);
				break;
			}
			default:
				aj_b_free(&b);
				jp_err(p, "bad escape");
				return NULL;
			}
		} else {
			aj_b_putc(&b, (char)c);
		}
		if (b.oom) {
			aj_b_free(&b);
			p->a->oom = 1;
			jp_err(p, "oom");
			return NULL;
		}
	}
	struct aj_val *v = (struct aj_val *)aalloc(p->a, sizeof(*v));
	if (!v) {
		aj_b_free(&b);
		jp_err(p, "oom");
		return NULL;
	}
	char *s = (char *)aalloc(p->a, b.len + 1);
	if (!s) {
		aj_b_free(&b);
		jp_err(p, "oom");
		return NULL;
	}
	if (b.len)
		memcpy(s, b.s, b.len);
	s[b.len] = 0;
	v->type = AJ_STR;
	v->str = s;
	v->slen = b.len;
	aj_b_free(&b);
	return v;
}

static struct aj_val *jp_num(struct jp *p)
{
	size_t st = p->i;
	int is_int = 1;
	if (p->i < p->n && (p->s[p->i] == '-' || p->s[p->i] == '+'))
		p->i++;
	while (p->i < p->n) {
		char c = p->s[p->i];
		if (c >= '0' && c <= '9')
			p->i++;
		else if (c == '.' || c == 'e' || c == 'E') {
			is_int = 0;
			p->i++;
			if (c != '.' && p->i < p->n &&
			    (p->s[p->i] == '+' || p->s[p->i] == '-'))
				p->i++;
		} else
			break;
	}
	if (p->i == st) {
		jp_err(p, "bad number");
		return NULL;
	}
	char tmp[64];
	size_t ln = p->i - st;
	if (ln >= sizeof(tmp))
		ln = sizeof(tmp) - 1;
	memcpy(tmp, p->s + st, ln);
	tmp[ln] = 0;
	struct aj_val *v = (struct aj_val *)aalloc(p->a, sizeof(*v));
	if (!v) {
		jp_err(p, "oom");
		return NULL;
	}
	v->type = AJ_NUM;
	v->num = strtod(tmp, NULL);
	if (is_int) {
		v->is_int = 1;
		v->inum = strtoll(tmp, NULL, 10);
	}
	return v;
}

static struct aj_val *jp_val(struct jp *p)
{
	jp_ws(p);
	if (p->i >= p->n) {
		jp_err(p, "unexpected end");
		return NULL;
	}
	if (++p->depth > 64) {
		jp_err(p, "too deep");
		return NULL;
	}
	char c = p->s[p->i];
	struct aj_val *v = NULL;
	if (c == '"') {
		v = jp_str(p);
	} else if (c == '{') {
		p->i++;
		v = (struct aj_val *)aalloc(p->a, sizeof(*v));
		if (!v) {
			jp_err(p, "oom");
			p->depth--;
			return NULL;
		}
		v->type = AJ_OBJ;
		jp_ws(p);
		if (p->i < p->n && p->s[p->i] == '}') {
			p->i++;
			p->depth--;
			return v;
		}
		for (;;) {
			jp_ws(p);
			if (p->i >= p->n || p->s[p->i] != '"') {
				jp_err(p, "expected key");
				p->depth--;
				return NULL;
			}
			struct aj_val *k = jp_str(p);
			if (!k) {
				p->depth--;
				return NULL;
			}
			jp_ws(p);
			if (p->i >= p->n || p->s[p->i] != ':') {
				jp_err(p, "expected :");
				p->depth--;
				return NULL;
			}
			p->i++;
			struct aj_val *val = jp_val(p);
			if (!val) {
				p->depth--;
				return NULL;
			}
			/* grow items/keys by one (small objects: realloc in arena
			 * via new arrays) */
			struct aj_val **ni = (struct aj_val **)aalloc(
				p->a, sizeof(void *) * (size_t)(v->n + 1));
			char **nk = (char **)aalloc(
				p->a, sizeof(char *) * (size_t)(v->n + 1));
			if (!ni || !nk) {
				jp_err(p, "oom");
				p->depth--;
				return NULL;
			}
			if (v->n) {
				memcpy(ni, v->items, sizeof(void *) * (size_t)v->n);
				memcpy(nk, v->keys, sizeof(char *) * (size_t)v->n);
			}
			ni[v->n] = val;
			nk[v->n] = k->str;
			v->items = ni;
			v->keys = nk;
			v->n++;
			jp_ws(p);
			if (p->i < p->n && p->s[p->i] == ',') {
				p->i++;
				continue;
			}
			if (p->i < p->n && p->s[p->i] == '}') {
				p->i++;
				break;
			}
			jp_err(p, "expected , or }");
			p->depth--;
			return NULL;
		}
	} else if (c == '[') {
		p->i++;
		v = (struct aj_val *)aalloc(p->a, sizeof(*v));
		if (!v) {
			jp_err(p, "oom");
			p->depth--;
			return NULL;
		}
		v->type = AJ_ARR;
		jp_ws(p);
		if (p->i < p->n && p->s[p->i] == ']') {
			p->i++;
			p->depth--;
			return v;
		}
		for (;;) {
			struct aj_val *it = jp_val(p);
			if (!it) {
				p->depth--;
				return NULL;
			}
			struct aj_val **ni = (struct aj_val **)aalloc(
				p->a, sizeof(void *) * (size_t)(v->n + 1));
			if (!ni) {
				jp_err(p, "oom");
				p->depth--;
				return NULL;
			}
			if (v->n)
				memcpy(ni, v->items, sizeof(void *) * (size_t)v->n);
			ni[v->n] = it;
			v->items = ni;
			v->n++;
			jp_ws(p);
			if (p->i < p->n && p->s[p->i] == ',') {
				p->i++;
				continue;
			}
			if (p->i < p->n && p->s[p->i] == ']') {
				p->i++;
				break;
			}
			jp_err(p, "expected , or ]");
			p->depth--;
			return NULL;
		}
	} else if (c == 't' && p->n - p->i >= 4 && !memcmp(p->s + p->i, "true", 4)) {
		p->i += 4;
		v = (struct aj_val *)aalloc(p->a, sizeof(*v));
		if (v) {
			v->type = AJ_BOOL;
			v->b = 1;
		}
	} else if (c == 'f' && p->n - p->i >= 5 && !memcmp(p->s + p->i, "false", 5)) {
		p->i += 5;
		v = (struct aj_val *)aalloc(p->a, sizeof(*v));
		if (v) {
			v->type = AJ_BOOL;
			v->b = 0;
		}
	} else if (c == 'n' && p->n - p->i >= 4 && !memcmp(p->s + p->i, "null", 4)) {
		p->i += 4;
		v = (struct aj_val *)aalloc(p->a, sizeof(*v));
		if (v)
			v->type = AJ_NULL;
	} else if (c == '-' || (c >= '0' && c <= '9')) {
		v = jp_num(p);
	} else {
		jp_err(p, "unexpected character");
	}
	p->depth--;
	if (!v && !p->failed)
		jp_err(p, "oom");
	return v;
}

struct aj_val *aj_parse(struct aj_arena *a, const char *text, size_t len,
			char *err, size_t errcap)
{
	struct jp p;
	memset(&p, 0, sizeof(p));
	p.a = a;
	p.s = text;
	p.n = len;
	p.err = err;
	p.errcap = errcap;
	struct aj_val *v = jp_val(&p);
	if (!v) {
		if (!p.failed)
			jp_err(&p, "parse error");
		return NULL;
	}
	jp_ws(&p);
	if (p.i != p.n) {
		jp_err(&p, "trailing data");
		return NULL;
	}
	return v;
}

/* ---------- accessors ---------- */

struct aj_val *aj_obj_get(const struct aj_val *o, const char *key)
{
	if (!o || o->type != AJ_OBJ || !key)
		return NULL;
	for (int i = 0; i < o->n; i++)
		if (!strcmp(o->keys[i], key))
			return o->items[i];
	return NULL;
}

const char *aj_str(const struct aj_val *v)
{
	if (!v || v->type != AJ_STR)
		return NULL;
	return v->str;
}

long long aj_int(const struct aj_val *v, long long def)
{
	if (!v)
		return def;
	if (v->type == AJ_NUM)
		return v->is_int ? v->inum : (long long)v->num;
	if (v->type == AJ_BOOL)
		return v->b;
	if (v->type == AJ_STR)
		return strtoll(v->str, NULL, 10);
	return def;
}

double aj_num(const struct aj_val *v, double def)
{
	if (!v)
		return def;
	if (v->type == AJ_NUM)
		return v->num;
	if (v->type == AJ_STR)
		return strtod(v->str, NULL);
	return def;
}

int aj_bool(const struct aj_val *v, int def)
{
	if (!v)
		return def;
	if (v->type == AJ_BOOL)
		return v->b;
	if (v->type == AJ_NUM)
		return v->num != 0;
	if (v->type == AJ_STR)
		return (!strcmp(v->str, "true") || !strcmp(v->str, "1"));
	return def;
}

int aj_len(const struct aj_val *v)
{
	if (!v || (v->type != AJ_ARR && v->type != AJ_OBJ))
		return 0;
	return v->n;
}

struct aj_val *aj_at(const struct aj_val *v, int i)
{
	if (!v || (v->type != AJ_ARR && v->type != AJ_OBJ))
		return NULL;
	if (i < 0 || i >= v->n)
		return NULL;
	return v->items[i];
}

void aj_ser(struct aj_buf *b, const struct aj_val *v)
{
	if (!v) {
		aj_b_puts(b, "null");
		return;
	}
	switch (v->type) {
	case AJ_NULL:
		aj_b_puts(b, "null");
		break;
	case AJ_BOOL:
		aj_b_puts(b, v->b ? "true" : "false");
		break;
	case AJ_NUM:
		if (v->is_int)
			aj_b_putll(b, v->inum);
		else
			aj_b_printf(b, "%.17g", v->num);
		break;
	case AJ_STR:
		aj_b_jstrn(b, v->str, v->slen);
		break;
	case AJ_ARR:
		aj_b_putc(b, '[');
		for (int i = 0; i < v->n; i++) {
			if (i)
				aj_b_putc(b, ',');
			aj_ser(b, v->items[i]);
		}
		aj_b_putc(b, ']');
		break;
	case AJ_OBJ:
		aj_b_putc(b, '{');
		for (int i = 0; i < v->n; i++) {
			if (i)
				aj_b_putc(b, ',');
			aj_b_jstr(b, v->keys[i]);
			aj_b_putc(b, ':');
			aj_ser(b, v->items[i]);
		}
		aj_b_putc(b, '}');
		break;
	}
}
