/* ai_parse.c - see ai_parse.h */
#include "ai_parse.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_json.h"

static int is_ws(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static void trim_span(const char **s, const char **e)
{
	while (*s < *e && is_ws(**s))
		(*s)++;
	while (*e > *s && is_ws((*e)[-1]))
		(*e)--;
}

static void norm_name(const char *s, const char *e, char *out, size_t cap)
{
	trim_span(&s, &e);
	size_t n = 0;
	for (; s < e && n + 1 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '-' || c == ' ')
			c = '_';
		out[n++] = (char)tolower(c);
	}
	out[n] = 0;
}

static const char *find_mem(const char *s, const char *end, const char *needle)
{
	size_t nl = strlen(needle);
	if (nl == 0)
		return s;
	for (const char *p = s; p + nl <= end; p++)
		if (!memcmp(p, needle, nl))
			return p;
	return NULL;
}

/* Encode a parameter value: use it as raw JSON when it already is valid
 * JSON (number / bool / object / array / quoted string), else quote it. */
static void put_param_value(struct aj_buf *b, const char *v, const char *e)
{
	trim_span(&v, &e);
	size_t n = (size_t)(e - v);
	if (n == 0) {
		aj_b_puts(b, "\"\"");
		return;
	}
	if (n < 1500) {
		char tmp[1504];
		memcpy(tmp, v, n);
		tmp[n] = 0;
		struct aj_arena a;
		aj_arena_init(&a);
		struct aj_val *pv = aj_parse(&a, tmp, n, NULL, 0);
		if (pv && (pv->type == AJ_NUM || pv->type == AJ_BOOL ||
			   pv->type == AJ_OBJ || pv->type == AJ_ARR ||
			   pv->type == AJ_STR)) {
			aj_ser(b, pv);
			aj_arena_free(&a);
			return;
		}
		aj_arena_free(&a);
	}
	aj_b_jstrn(b, v, n);
}

/* Parse <function=NAME>...<parameter=K>V</parameter>...</function> or the
 * degenerate <function>NAME</function> into a call.  p points at
 * "<function".  Returns end offset, or 0 when malformed. */
static size_t parse_function_tag(const char *text, size_t n, size_t p,
				 struct ap_call *c, int *ok)
{
	size_t e = p + 9; /* after "<function" */
	const char *name_b = NULL, *name_e = NULL;
	size_t body_b = 0, body_e = 0, end = 0;
	if (e < n && text[e] == '=') {
		const char *gt = memchr(text + e, '>', n - e);
		if (!gt)
			return 0;
		name_b = text + e + 1;
		name_e = gt;
		body_b = (size_t)(gt - text) + 1;
		const char *cl = find_mem(text + body_b, text + n, "</function>");
		body_e = cl ? (size_t)(cl - text) : n;
		end = cl ? body_e + 11 : n;
	} else if (e < n && text[e] == '>') {
		const char *cl = find_mem(text + e, text + n, "</function>");
		name_b = text + e + 1;
		name_e = cl ? cl : text + n;
		body_b = body_e = cl ? (size_t)(cl - text) : n;
		end = cl ? body_e + 11 : n;
	} else {
		return 0;
	}
	char nm[AP_NAME_MAX];
	norm_name(name_b, name_e, nm, sizeof(nm));
	if (!nm[0])
		return 0;
	struct aj_buf b;
	aj_b_init(&b);
	aj_b_putc(&b, '{');
	int first = 1;
	/* parameters inside body */
	const char *q = text + body_b;
	const char *be = text + body_e;
	while (q < be) {
		const char *st = find_mem(q, be, "<parameter=");
		if (!st)
			break;
		const char *kb = st + 11;
		const char *gt = memchr(kb, '>', (size_t)(be - kb));
		if (!gt)
			break;
		const char *vb = gt + 1;
		const char *ve = vb;
		const char *cl = find_mem(vb, be, "</parameter>");
		if (cl) {
			ve = cl;
			q = cl + 12;
		} else {
			ve = be;
			q = be;
		}
		const char *ks = kb, *ke = gt;
		trim_span(&ks, &ke);
		if (ks == ke)
			continue;
		if (!first)
			aj_b_putc(&b, ',');
		first = 0;
		aj_b_jstrn(&b, ks, (size_t)(ke - ks));
		aj_b_putc(&b, ':');
		put_param_value(&b, vb, ve);
	}
	aj_b_putc(&b, '}');
	snprintf(c->name, sizeof(c->name), "%s", nm);
	snprintf(c->args, sizeof(c->args), "%s", b.s ? b.s : "{}");
	aj_b_free(&b);
	*ok = 1;
	return end;
}

static size_t parse_bracket_call(const char *text, size_t n, size_t p,
				 struct ap_call *c, int *ok)
{
	size_t e = p + 6; /* after "[CALL " */
	while (e < n && is_ws(text[e]))
		e++;
	size_t nb = e;
	while (e < n && !is_ws(text[e]) && text[e] != ']' && text[e] != '{')
		e++;
	char nm[AP_NAME_MAX];
	norm_name(text + nb, text + e, nm, sizeof(nm));
	if (!nm[0])
		return 0;
	while (e < n && is_ws(text[e]))
		e++;
	size_t ab = 0, ae = 0;
	if (e < n && text[e] == '{') {
		int depth = 0, instr = 0;
		ab = e;
		for (; e < n; e++) {
			char ch = text[e];
			if (instr) {
				if (ch == '\\' && e + 1 < n)
					e++;
				else if (ch == '"')
					instr = 0;
				continue;
			}
			if (ch == '"') {
				instr = 1;
			} else if (ch == '{') {
				depth++;
			} else if (ch == '}') {
				depth--;
				if (depth == 0) {
					e++;
					break;
				}
			}
		}
		ae = e;
	} else if (e < n && text[e] == ']') {
		ab = ae = e;
	}
	size_t end = e;
	while (end < n && is_ws(text[end]))
		end++;
	if (end < n && text[end] == ']')
		end++;
	snprintf(c->name, sizeof(c->name), "%s", nm);
	if (ae > ab)
		snprintf(c->args, sizeof(c->args), "%.*s",
			 (int)(ae - ab > AP_ARGS_MAX - 1 ? AP_ARGS_MAX - 1 :
			       (int)(ae - ab)),
			 text + ab);
	else
		snprintf(c->args, sizeof(c->args), "{}");
	*ok = 1;
	return end;
}

static size_t parse_tool_call_tag(const char *text, size_t n, size_t p,
				  struct ap_call *c, int *ok)
{
	size_t inner_b = p + 11;
	const char *cl = find_mem(text + inner_b, text + n, "</tool_call>");
	size_t inner_e = cl ? (size_t)(cl - text) : n;
	size_t end = cl ? inner_e + 12 : n;
	const char *s = text + inner_b, *e = text + inner_e;
	trim_span(&s, &e);
	if (s >= e)
		return 0;
	struct aj_arena a;
	aj_arena_init(&a);
	struct aj_val *v = (*s == '{')
		? aj_parse(&a, s, (size_t)(e - s), NULL, 0) : NULL;
	if (v && v->type == AJ_OBJ) {
		const char *nm = aj_str(aj_obj_get(v, "name"));
		struct aj_val *args = aj_obj_get(v, "arguments");
		if (!nm) {
			struct aj_val *f = aj_obj_get(v, "function");
			if (f && f->type == AJ_OBJ) {
				nm = aj_str(aj_obj_get(f, "name"));
				args = aj_obj_get(f, "arguments");
			}
		}
		if (nm && nm[0]) {
			norm_name(nm, nm + strlen(nm), c->name, sizeof(c->name));
			if (!args) {
				snprintf(c->args, sizeof(c->args), "{}");
			} else if (args->type == AJ_STR) {
				const char *as = args->str;
				const char *p2 = as;
				while (*p2 && is_ws(*p2))
					p2++;
				if (*p2 == '{' || *p2 == '[') {
					snprintf(c->args, sizeof(c->args), "%s", p2);
				} else if (!*p2) {
					snprintf(c->args, sizeof(c->args), "{}");
				} else {
					/* string holding key=value pairs? treat as raw */
					snprintf(c->args, sizeof(c->args), "%s", p2);
				}
			} else {
				struct aj_buf b;
				aj_b_init(&b);
				aj_ser(&b, args);
				snprintf(c->args, sizeof(c->args), "%s",
					 b.s ? b.s : "{}");
				aj_b_free(&b);
			}
			aj_arena_free(&a);
			*ok = 1;
			return end;
		}
	}
	aj_arena_free(&a);
	/* XML-ish inside the wrapper */
	const char *fn = find_mem(s, e, "<function");
	if (fn) {
		int ok2 = 0;
		size_t e2 = parse_function_tag(text, n,
					       (size_t)(fn - text), c, &ok2);
		if (ok2)
			return e2 > end ? e2 : end;
	}
	/* textual CALL inside the wrapper */
	const char *bc = find_mem(s, e, "[CALL ");
	if (bc) {
		int ok3 = 0;
		size_t e3 = parse_bracket_call(text, n,
					       (size_t)(bc - text), c, &ok3);
		if (ok3)
			return e3 > end ? e3 : end;
	}
	return 0;
}

static size_t parse_legacy(const char *text, size_t n, size_t p,
			   struct ap_call *c, int *ok)
{
	/* p at '[' */
	const char *cl = memchr(text + p, ']', n - p);
	if (!cl)
		return 0;
	const char *cb = text + p + 1, *ce = cl;
	const char *vb = NULL, *ve = NULL;
	const char *kw = NULL;
	if (cb + 5 <= ce && !memcmp(cb, "EXEC ", 5)) {
		kw = "exec";
		vb = cb + 5;
		ve = ce;
	} else if (cb + 5 <= ce && !memcmp(cb, "READ ", 5)) {
		kw = "read_file";
		vb = cb + 5;
		ve = ce;
	} else if (cb + 6 <= ce && !memcmp(cb, "WRITE ", 6)) {
		kw = "write_file";
		vb = cb + 6;
		ve = ce;
	} else {
		return 0;
	}
	trim_span(&vb, &ve);
	if (vb >= ve)
		return 0;
	if (!strcmp(kw, "exec")) {
		snprintf(c->name, sizeof(c->name), "exec");
		snprintf(c->args, sizeof(c->args), "{\"command\":\"");
		/* manual escape to keep printf simple */
		struct aj_buf b;
		aj_b_init(&b);
		aj_b_puts(&b, "{\"command\":");
		aj_b_jstrn(&b, vb, (size_t)(ve - vb));
		aj_b_putc(&b, '}');
		snprintf(c->args, sizeof(c->args), "%s", b.s);
		aj_b_free(&b);
		*ok = 1;
		return (size_t)(cl - text) + 1;
	}
	if (!strcmp(kw, "read_file")) {
		snprintf(c->name, sizeof(c->name), "read_file");
		struct aj_buf b;
		aj_b_init(&b);
		aj_b_puts(&b, "{\"path\":");
		aj_b_jstrn(&b, vb, (size_t)(ve - vb));
		aj_b_putc(&b, '}');
		snprintf(c->args, sizeof(c->args), "%s", b.s);
		aj_b_free(&b);
		*ok = 1;
		return (size_t)(cl - text) + 1;
	}
	/* WRITE path] content [END] */
	const char *body_b = (const char *)(cl + 1);
	const char *endm = find_mem(body_b, text + n, "[END]");
	const char *body_e = endm ? endm : text + n;
	size_t end = endm ? (size_t)(endm - text) + 5 : n;
	struct aj_buf b;
	aj_b_init(&b);
	aj_b_puts(&b, "{\"path\":");
	aj_b_jstrn(&b, vb, (size_t)(ve - vb));
	aj_b_puts(&b, ",\"content\":");
	aj_b_jstrn(&b, body_b, (size_t)(body_e - body_b));
	aj_b_putc(&b, '}');
	snprintf(c->name, sizeof(c->name), "write_file");
	snprintf(c->args, sizeof(c->args), "%s", b.s);
	aj_b_free(&b);
	*ok = 1;
	return end;
}

/* Try to parse one call at p.  Returns end offset (0 = nothing here). */
static size_t parse_at(const char *text, size_t n, size_t p,
		       struct ap_call *c, int *ok)
{
	*ok = 0;
	if (p + 11 <= n && !memcmp(text + p, "<tool_call>", 11))
		return parse_tool_call_tag(text, n, p, c, ok);
	if (p + 9 <= n && !memcmp(text + p, "<function", 9))
		return parse_function_tag(text, n, p, c, ok);
	if (p + 6 <= n && !memcmp(text + p, "[CALL ", 6))
		return parse_bracket_call(text, n, p, c, ok);
	if (p + 6 <= n && (!memcmp(text + p, "[EXEC ", 6) ||
			   !memcmp(text + p, "[READ ", 6) ||
			   !memcmp(text + p, "[WRITE ", 7)))
		return parse_legacy(text, n, p, c, ok);
	return 0;
}

int ap_parse_calls(const char *text, struct ap_call *out, int max)
{
	if (!text)
		return 0;
	if (max > AP_MAX_CALLS)
		max = AP_MAX_CALLS;
	size_t n = strlen(text);
	int cnt = 0;
	size_t i = 0;
	while (i < n && cnt < max) {
		char ch = text[i];
		if (ch != '<' && ch != '[') {
			i++;
			continue;
		}
		int ok = 0;
		size_t e = parse_at(text, n, i, &out[cnt], &ok);
		if (ok && e > i) {
			cnt++;
			i = e;
		} else {
			i++;
		}
	}
	return cnt;
}

void ap_strip_calls(const char *text, char *out, size_t cap)
{
	if (!cap)
		return;
	if (!text) {
		out[0] = 0;
		return;
	}
	size_t n = strlen(text);
	size_t o = 0;
	size_t i = 0;
	while (i < n) {
		if (text[i] == '<' || text[i] == '[') {
			struct ap_call tmp;
			int ok = 0;
			size_t e = parse_at(text, n, i, &tmp, &ok);
			if (ok && e > i) {
				i = e;
				continue;
			}
		}
		if (o + 1 < cap)
			out[o++] = text[i];
		i++;
	}
	out[o] = 0;
	/* trim */
	size_t a = 0, b = o;
	while (a < b && is_ws(out[a]))
		a++;
	while (b > a && is_ws(out[b - 1]))
		b--;
	if (a > 0)
		memmove(out, out + a, b - a);
	out[b - a] = 0;
}

int ap_has_call_marker(const char *text)
{
	if (!text)
		return 0;
	return strstr(text, "<tool_call") || strstr(text, "<function") ||
	       strstr(text, "[CALL ") || strstr(text, "[EXEC ") ||
	       strstr(text, "[READ ") || strstr(text, "[WRITE ");
}
