/* JavaScript layer for nova-browser (QuickJS-ng + mini DOM).
 *
 * Flow: page HTML -> tolerant tokenizer -> DOM tree -> inline scripts run
 * in a fresh JS context -> DOM serialized back to HTML for the line
 * renderer. Scripts may mutate the DOM, register click/timer handlers,
 * use alert() and assign location.href; every mutation marks the DOM
 * dirty so the host can re-render on the next tick.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <time.h>
#include <ctype.h>

#include "js.h"
#include "quickjs.h"

#define MAX_NODES      40000
#define MAX_DEPTH         64
#define MAX_DOM_TEXT  (8 * 1024 * 1024)
#define MAX_SCRIPTS       48
#define MAX_TIMERS        32
#define MAX_LISTENERS      8
#define MAX_ORPHANS     4096
#define JS_RUN_LIMIT_MS 2000
#define JS_MEM_LIMIT  (24 * 1024 * 1024)
#define JS_STACK_SIZE (512 * 1024)

/* ---------------- time ---------------- */

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------------- DOM nodes ---------------- */

enum { N_DOC, N_ELEM, N_TEXT };

typedef struct { char *name, *val; } Attr;

typedef struct Handler {
	char type[24];
	JSValue fn;
} Handler;

typedef struct Node Node;
struct Node {
	uint8_t type;
	char *tag;              /* element tag, lower case */
	char *text;             /* text node payload */
	Attr *attr;
	int nattr;
	Node *parent, *first, *last, *next, *prev;
	Handler h[MAX_LISTENERS];
	int nh;
	int has_wrap;
	JSValue wrap;
	int orphan_idx;
};

static JSRuntime *rt;
static JSContext *ctx;
static JSClassID node_class;
static JSValue proto_node;

static Node *dom_root;          /* document */
static Node *dom_html, *dom_head, *dom_body;
static int node_count;
static int text_bytes;
static int dom_dirty;
static int page_ok;

static char page_url[192];
static char nav_pending[192];
static int nav_set;
static int host_redraw;
static char cookie_jar[512];
static int64_t page_t0;

static Node *orphans[MAX_ORPHANS];
static int norphans;

/* host hooks */
void js_host_alert(const char *msg);
void js_host_log(const char *msg);

/* ---------------- node helpers ---------------- */

static Node *mk_node(int type, const char *tag)
{
	if (node_count >= MAX_NODES)
		return NULL;
	Node *n = calloc(1, sizeof(*n));
	if (!n)
		return NULL;
	n->type = (uint8_t)type;
	if (tag) {
		n->tag = strdup(tag);
		if (!n->tag) {
			free(n);
			return NULL;
		}
	}
	n->wrap = JS_UNDEFINED;
	n->orphan_idx = -1;
	node_count++;
	return n;
}

static const char *attr_get(Node *n, const char *name)
{
	if (!n || n->type != N_ELEM)
		return NULL;
	for (int i = 0; i < n->nattr; i++)
		if (!strcasecmp(n->attr[i].name, name))
			return n->attr[i].val;
	return NULL;
}

static void attr_set(Node *n, const char *name, const char *val)
{
	if (!n || n->type != N_ELEM)
		return;
	for (int i = 0; i < n->nattr; i++) {
		if (strcasecmp(n->attr[i].name, name))
			continue;
		if (!val) {
			free(n->attr[i].name);
			free(n->attr[i].val);
			memmove(&n->attr[i], &n->attr[i + 1],
				(n->nattr - i - 1) * sizeof(Attr));
			n->nattr--;
			dom_dirty = 1;
			return;
		}
		char *nv = strdup(val);
		if (!nv)
			return;
		free(n->attr[i].val);
		n->attr[i].val = nv;
		dom_dirty = 1;
		return;
	}
	if (!val)
		return;
	char *nn = strdup(name), *nv = strdup(val);
	if (!nn || !nv) {
		free(nn);
		free(nv);
		return;
	}
	Attr *na = realloc(n->attr, (n->nattr + 1) * sizeof(Attr));
	if (!na) {
		free(nn);
		free(nv);
		return;
	}
	n->attr = na;
	n->attr[n->nattr].name = nn;
	n->attr[n->nattr].val = nv;
	n->nattr++;
	dom_dirty = 1;
}

static void orphan_add(Node *n)
{
	if (!n || n->orphan_idx >= 0 || norphans >= MAX_ORPHANS)
		return;
	n->orphan_idx = norphans;
	orphans[norphans++] = n;
}

static void orphan_del(Node *n)
{
	if (!n || n->orphan_idx < 0)
		return;
	int i = n->orphan_idx;
	orphans[i] = orphans[--norphans];
	if (orphans[i])
		orphans[i]->orphan_idx = i;
	n->orphan_idx = -1;
}

static void detach(Node *c)
{
	if (!c || !c->parent)
		return;
	Node *p = c->parent;
	if (p->first == c)
		p->first = c->next;
	if (p->last == c)
		p->last = c->prev;
	if (c->prev)
		c->prev->next = c->next;
	if (c->next)
		c->next->prev = c->prev;
	c->parent = c->next = c->prev = NULL;
}

static void free_tree(Node *n)
{
	if (!n)
		return;
	Node *c = n->first;
	while (c) {
		Node *nx = c->next;
		free_tree(c);
		c = nx;
	}
	orphan_del(n);
	if (ctx) {
		for (int i = 0; i < n->nh; i++)
			JS_FreeValue(ctx, n->h[i].fn);
		if (n->has_wrap)
			JS_FreeValue(ctx, n->wrap);
	}
	for (int i = 0; i < n->nattr; i++) {
		free(n->attr[i].name);
		free(n->attr[i].val);
	}
	free(n->attr);
	free(n->tag);
	free(n->text);
	free(n);
	node_count--;
}

static void append(Node *p, Node *c)
{
	if (!p || !c || p == c)
		return;
	if (c->type == N_ELEM && c->tag && c->tag[0] == '#') {
		/* document fragment: splice children in place */
		Node *x = c->first;
		while (x) {
			Node *nx = x->next;
			detach(x);
			append(p, x);
			x = nx;
		}
		free_tree(c);
		return;
	}
	for (Node *a = p; a; a = a->parent)
		if (a == c)
			return;
	detach(c);
	c->parent = p;
	orphan_del(c);
	if (p->last) {
		p->last->next = c;
		c->prev = p->last;
		p->last = c;
	} else {
		p->first = p->last = c;
	}
	dom_dirty = 1;
}

static void insert_before(Node *p, Node *c, Node *ref)
{
	if (!p || !c)
		return;
	if (!ref || ref->parent != p) {
		append(p, c);
		return;
	}
	for (Node *a = p; a; a = a->parent)
		if (a == c)
			return;
	detach(c);
	c->parent = p;
	orphan_del(c);
	c->next = ref;
	c->prev = ref->prev;
	if (ref->prev)
		ref->prev->next = c;
	else
		p->first = c;
	ref->prev = c;
	dom_dirty = 1;
}

static int ci_find(const char *h, size_t n, const char *needle)
{
	size_t z = strlen(needle);
	if (z == 0 || n < z)
		return -1;
	for (size_t i = 0; i + z <= n; i++)
		if (!strncasecmp(h + i, needle, z))
			return (int)i;
	return -1;
}

static void add_text(Node *parent, const char *s, size_t n)
{
	if (n == 0 || parent == NULL)
		return;
	if (text_bytes + (int)n > MAX_DOM_TEXT)
		n = MAX_DOM_TEXT - text_bytes;
	if ((int)n <= 0)
		return;
	text_bytes += (int)n;
	if (parent->last && parent->last->type == N_TEXT) {
		Node *l = parent->last;
		size_t on = strlen(l->text);
		char *nt = realloc(l->text, on + n + 1);
		if (nt) {
			memcpy(nt + on, s, n);
			nt[on + n] = 0;
			l->text = nt;
			return;
		}
	}
	char *t = malloc(n + 1);
	if (!t)
		return;
	memcpy(t, s, n);
	t[n] = 0;
	Node *tn = mk_node(N_TEXT, NULL);
	if (!tn) {
		free(t);
		return;
	}
	tn->text = t;
	append(parent, tn);
}

/* ---------------- HTML tokenizer ---------------- */

struct script_ref {
	Node *node;
	int has_src;
};

struct parser {
	Node *st[MAX_DEPTH];
	int sp;
	struct script_ref *scripts;
	int nscripts;
	int full;
};

static int is_void_tag(const char *t)
{
	static const char *V[] = { "br", "img", "input", "meta", "link", "hr",
				   "wbr", "area", "base", "col", "embed",
				   "source", "track", "param", NULL };
	for (int i = 0; V[i]; i++)
		if (!strcmp(V[i], t))
			return 1;
	return 0;
}

static int is_name_char(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '_' ||
	       c == '.';
}

static Node *cur_container(struct parser *ps, Node *root)
{
	return ps->sp ? ps->st[ps->sp - 1] : root;
}

static void free_attrs(Attr *attrs, int n)
{
	for (int i = 0; i < n; i++) {
		free(attrs[i].name);
		free(attrs[i].val);
	}
	free(attrs);
}

static Node *parse_html(Node *root, const char *s, size_t n, struct parser *ps)
{
	size_t i = 0;
	while (i < n) {
		const char *lt = memchr(s + i, '<', n - i);
		if (!lt) {
			add_text(cur_container(ps, root), s + i, n - i);
			break;
		}
		size_t pos = (size_t)(lt - s);
		if (pos > i)
			add_text(cur_container(ps, root), s + i, pos - i);
		i = pos;
		if (i + 3 < n && !memcmp(s + i, "<!--", 4)) {
			int e = ci_find(s + i + 4, n - i - 4, "-->");
			if (e < 0)
				break;
			i += 4 + (size_t)e + 3;
			continue;
		}
		if (i + 1 < n && s[i + 1] == '!') {
			size_t e = i + 2;
			while (e < n && s[e] != '>')
				e++;
			i = e < n ? e + 1 : n;
			continue;
		}
		if (i + 1 < n && s[i + 1] == '/') {
			size_t j = i + 2;
			char name[32];
			int k = 0;
			while (j < n && is_name_char((unsigned char)s[j]) &&
			       k < (int)sizeof(name) - 1)
				name[k++] = (char)tolower((unsigned char)s[j++]);
			name[k] = 0;
			while (j < n && s[j] != '>')
				j++;
			i = j < n ? j + 1 : n;
			if (!k)
				continue;
			for (int d = ps->sp - 1; d >= 0; d--)
				if (!strcmp(ps->st[d]->tag, name)) {
					ps->sp = d;
					break;
				}
			continue;
		}
		/* open tag */
		size_t j = i + 1;
		char name[32];
		int k = 0;
		while (j < n && is_name_char((unsigned char)s[j]) &&
		       k < (int)sizeof(name) - 1)
			name[k++] = (char)tolower((unsigned char)s[j++]);
		name[k] = 0;
		if (!k) {
			i++;
			add_text(cur_container(ps, root), "<", 1);
			continue;
		}
		Attr *attrs = NULL;
		int nattr = 0;
		int self_close = 0;
		while (j < n) {
			while (j < n && isspace((unsigned char)s[j]))
				j++;
			if (j >= n)
				break;
			if (s[j] == '>') {
				j++;
				break;
			}
			if (s[j] == '/') {
				if (j + 1 < n && s[j + 1] == '>') {
					self_close = 1;
					j += 2;
					break;
				}
				j++;
				continue;
			}
			char an[32];
			int ak = 0;
			while (j < n && !isspace((unsigned char)s[j]) &&
			       s[j] != '=' && s[j] != '>' && s[j] != '/' &&
			       ak < (int)sizeof(an) - 1)
				an[ak++] = (char)tolower((unsigned char)s[j++]);
			an[ak] = 0;
			char av[512];
			av[0] = 0;
			while (j < n && isspace((unsigned char)s[j]))
				j++;
			if (j < n && s[j] == '=') {
				j++;
				while (j < n && isspace((unsigned char)s[j]))
					j++;
				if (j < n && (s[j] == '"' || s[j] == '\'')) {
					char q = s[j++];
					int vk = 0;
					while (j < n && s[j] != q &&
					       vk < (int)sizeof(av) - 1)
						av[vk++] = s[j++];
					av[vk] = 0;
					if (j < n)
						j++;
				} else {
					int vk = 0;
					while (j < n && !isspace((unsigned char)s[j]) &&
					       s[j] != '>' && vk < (int)sizeof(av) - 1)
						av[vk++] = s[j++];
					av[vk] = 0;
				}
			}
			if (!ak)
				continue;
			Attr *na = realloc(attrs, (nattr + 1) * sizeof(Attr));
			if (!na)
				continue;
			attrs = na;
			attrs[nattr].name = strdup(an);
			attrs[nattr].val = strdup(av);
			if (!attrs[nattr].name || !attrs[nattr].val) {
				free(attrs[nattr].name);
				free(attrs[nattr].val);
				continue;
			}
			nattr++;
		}
		i = j;

		if (!strcmp(name, "script") || !strcmp(name, "style")) {
			char close[40];
			snprintf(close, sizeof(close), "</%s", name);
			int e = ci_find(s + i, n - i, close);
			size_t te = e < 0 ? n : i + (size_t)e;
			if (!strcmp(name, "script")) {
				Node *sn = mk_node(N_ELEM, "script");
				if (sn) {
					sn->attr = attrs;
					sn->nattr = nattr;
					attrs = NULL;
					nattr = 0;
					if (te > i)
						add_text(sn, s + i, te - i);
					append(cur_container(ps, root), sn);
					if (ps->full && ps->nscripts < MAX_SCRIPTS) {
						ps->scripts[ps->nscripts].node = sn;
						ps->scripts[ps->nscripts].has_src =
							attr_get(sn, "src") != NULL;
						ps->nscripts++;
					}
				}
			}
			free_attrs(attrs, nattr);
			i = te;
			if (e >= 0) {
				int e2 = ci_find(s + i, n - i, ">");
				i = e2 < 0 ? n : i + (size_t)e2 + 1;
			}
			continue;
		}

		if (!strcmp(name, "html") || !strcmp(name, "head") ||
		    !strcmp(name, "body")) {
			free_attrs(attrs, nattr);
			continue;
		}

		Node *el = mk_node(N_ELEM, name);
		if (!el) {
			free_attrs(attrs, nattr);
			break;
		}
		el->attr = attrs;
		el->nattr = nattr;
		el->orphan_idx = -1;
		append(cur_container(ps, root), el);
		if (!self_close && !is_void_tag(name) && ps->sp < MAX_DEPTH)
			ps->st[ps->sp++] = el;
	}
	return root;
}

/* ---------------- serialization ---------------- */

struct sbuf {
	char *p;
	int n;       /* bytes required */
	int cap;     /* writable bytes */
};

static void s_put(struct sbuf *b, const char *s, int l)
{
	if (l <= 0)
		return;
	if (b->p && b->n < b->cap) {
		int room = b->cap - b->n;
		int k = l < room ? l : room;
		if (k > 0)
			memcpy(b->p + b->n, s, k);
	}
	b->n += l;
}

static void s_puts(struct sbuf *b, const char *s) { s_put(b, s, (int)strlen(s)); }

static void s_text(struct sbuf *b, const char *t)
{
	while (*t) {
		char c = *t++;
		if (c == '<' || c == '>')
			c = ' ';
		s_put(b, &c, 1);
	}
}

static void s_attr(struct sbuf *b, const char *v)
{
	while (*v) {
		char c = *v++;
		if (c == '"')
			s_puts(b, "&quot;");
		else if (c == '<' || c == '>')
			s_put(b, " ", 1);
		else
			s_put(b, &c, 1);
	}
}

static int is_skipped_tag(const char *t)
{
	static const char *S[] = { "script", "style", "template", "noscript",
				   "svg", "canvas", "iframe", "object", NULL };
	for (int i = 0; S[i]; i++)
		if (!strcmp(S[i], t))
			return 1;
	return 0;
}

static int style_has(Node *n, const char *key, const char *val)
{
	const char *st = attr_get(n, "style");
	if (!st)
		return 0;
	int kl = (int)strlen(key), vl = (int)strlen(val);
	while (*st) {
		while (*st == ';' || isspace((unsigned char)*st))
			st++;
		const char *ks = st;
		while (*st && *st != ':' && *st != ';')
			st++;
		int kn = (int)(st - ks);
		while (kn > 0 && isspace((unsigned char)ks[kn - 1]))
			kn--;
		if (*st == ':') {
			st++;
			while (*st && isspace((unsigned char)*st))
				st++;
			const char *vs = st;
			while (*st && *st != ';')
				st++;
			int vn = (int)(st - vs);
			while (vn > 0 && isspace((unsigned char)vs[vn - 1]))
				vn--;
			if (kn == kl && !strncasecmp(ks, key, kl) &&
			    vn == vl && !strncasecmp(vs, val, vl))
				return 1;
		}
	}
	return 0;
}

static int node_hidden(Node *n)
{
	const char *h = attr_get(n, "hidden");
	if (h && strcasecmp(h, "false"))
		return 1;
	return style_has(n, "display", "none");
}

static void ser_node(Node *n, struct sbuf *b, int depth)
{
	if (!n || depth > MAX_DEPTH)
		return;
	if (n->type == N_TEXT) {
		s_text(b, n->text);
		return;
	}
	if (n->type == N_DOC || (n->tag && n->tag[0] == '#')) {
		for (Node *c = n->first; c; c = c->next)
			ser_node(c, b, depth + 1);
		return;
	}
	if (is_skipped_tag(n->tag) || node_hidden(n))
		return;
	s_puts(b, "<");
	s_puts(b, n->tag);
	for (int i = 0; i < n->nattr; i++) {
		const char *an = n->attr[i].name;
		if (!strcmp(an, "style") || !strncmp(an, "on", 2))
			continue;
		s_put(b, " ", 1);
		s_puts(b, an);
		s_puts(b, "=\"");
		s_attr(b, n->attr[i].val);
		s_put(b, "\"", 1);
	}
	s_puts(b, ">");
	if (is_void_tag(n->tag))
		return;
	for (Node *c = n->first; c; c = c->next)
		ser_node(c, b, depth + 1);
	s_puts(b, "</");
	s_puts(b, n->tag);
	s_puts(b, ">");
}

/* ---------------- JS wrappers ---------------- */

static Node *this_node(JSContext *c, JSValueConst v)
{
	return JS_GetOpaque2(c, v, node_class);
}

static JSValue wrap_node(JSContext *c, Node *n)
{
	if (!n)
		return JS_NULL;
	if (n->has_wrap)
		return JS_DupValue(c, n->wrap);
	JSValue o = JS_NewObjectProtoClass(c, proto_node, node_class);
	if (JS_IsException(o))
		return JS_NULL;
	if (JS_SetOpaque(o, n) < 0) {
		JS_FreeValue(c, o);
		return JS_NULL;
	}
	n->has_wrap = 1;
	n->wrap = JS_DupValue(c, o);
	return o;
}

static void text_dump(Node *n, struct sbuf *b)
{
	if (n->type == N_TEXT) {
		s_put(b, n->text, (int)strlen(n->text));
		return;
	}
	for (Node *c = n->first; c; c = c->next)
		text_dump(c, b);
}

static JSValue node_text_value(Node *n)
{
	struct sbuf b = { NULL, 0, 0 };
	text_dump(n, &b);
	char *p = malloc(b.n + 1);
	if (!p)
		return JS_NewString(ctx, "");
	struct sbuf w = { p, 0, b.n };
	text_dump(n, &w);
	if (b.n)
		p[b.n < b.cap ? b.n : b.cap] = 0;
	p[b.n] = 0;
	JSValue v = JS_NewStringLen(ctx, p, b.n);
	free(p);
	return v;
}

static JSValue html_value(Node *n, int with_self)
{
	struct sbuf b = { NULL, 0, 0 };
	if (with_self)
		ser_node(n, &b, 0);
	else
		for (Node *c = n->first; c; c = c->next)
			ser_node(c, &b, 0);
	char *p = malloc(b.n + 1);
	JSValue v;
	if (!p)
		return JS_NewString(ctx, "");
	struct sbuf w = { p, 0, b.n };
	if (with_self)
		ser_node(n, &w, 0);
	else
		for (Node *c = n->first; c; c = c->next)
			ser_node(c, &w, 0);
	p[b.n < b.cap ? b.n : b.cap] = 0;
	v = JS_NewStringLen(ctx, p, b.n);
	free(p);
	return v;
}

/* ---------------- DOM mutation helpers ---------------- */

static void orphan_add(Node *n);
static void orphan_del(Node *n);
static void append(Node *p, Node *c);

static void detach_keep(Node *n)
{
	if (!n)
		return;
	detach(n);
	orphan_add(n);
}

static void clear_children(Node *n)
{
	while (n && n->first) {
		Node *c = n->first;
		detach_keep(c);
	}
}

static void parse_into(Node *parent, const char *html, int len)
{
	struct parser ps;
	memset(&ps, 0, sizeof(ps));
	parse_html(parent, html, (size_t)len, &ps);
}

/* ---------------- selectors ---------------- */

struct sel {
	char tag[24];
	char id[48];
	char cls[48];
};

static void sel_parse(const char *s, struct sel *sel)
{
	memset(sel, 0, sizeof(*sel));
	if (!s)
		return;
	const char *p = s;
	int t = 0;
	while (*p && *p != '#' && *p != '.') {
		if (t < (int)sizeof(sel->tag) - 1)
			sel->tag[t++] = (char)tolower((unsigned char)*p);
		p++;
	}
	while (*p) {
		char kind = *p++;
		const char *st = p;
		while (*p && *p != '#' && *p != '.')
			p++;
		int l = (int)(p - st);
		if (kind == '#') {
			if (l > (int)sizeof(sel->id) - 1)
				l = (int)sizeof(sel->id) - 1;
			memcpy(sel->id, st, l);
		} else if (kind == '.') {
			if (l > (int)sizeof(sel->cls) - 1)
				l = (int)sizeof(sel->cls) - 1;
			memcpy(sel->cls, st, l);
		}
	}
}

static int class_has_token(const char *list, const char *tok, int toklen)
{
	if (!list || toklen <= 0)
		return 0;
	const char *p = list;
	while (*p) {
		while (*p && isspace((unsigned char)*p))
			p++;
		const char *st = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		if ((int)(p - st) == toklen && !strncmp(st, tok, toklen))
			return 1;
	}
	return 0;
}

static int match_sel(Node *n, const struct sel *sel)
{
	if (!n || n->type != N_ELEM)
		return 0;
	if (sel->tag[0] && sel->tag[0] != '*' && strcmp(n->tag, sel->tag))
		return 0;
	if (sel->id[0]) {
		const char *id = attr_get(n, "id");
		if (!id || strcmp(id, sel->id))
			return 0;
	}
	if (sel->cls[0]) {
		const char *cl = attr_get(n, "class");
		if (!class_has_token(cl, sel->cls, (int)strlen(sel->cls)))
			return 0;
	}
	return 1;
}

static Node *query_first(Node *n, const struct sel *sel)
{
	for (Node *c = n->first; c; c = c->next) {
		if (match_sel(c, sel))
			return c;
		Node *r = query_first(c, sel);
		if (r)
			return r;
	}
	return NULL;
}

static void query_collect(Node *n, const struct sel *sel, Node **out, int *cnt, int cap)
{
	for (Node *c = n->first; c; c = c->next) {
		if (*cnt >= cap)
			return;
		if (match_sel(c, sel))
			out[(*cnt)++] = c;
		query_collect(c, sel, out, cnt, cap);
	}
}

static Node *find_by_id(Node *n, const char *id)
{
	for (Node *c = n->first; c; c = c->next) {
		if (c->type == N_ELEM) {
			const char *v = attr_get(c, "id");
			if (v && !strcmp(v, id))
				return c;
		}
		Node *r = find_by_id(c, id);
		if (r)
			return r;
	}
	return NULL;
}

static Node *find_by_tag(Node *n, const char *tag)
{
	for (Node *c = n->first; c; c = c->next) {
		if (c->type == N_ELEM && !strcmp(c->tag, tag))
			return c;
		Node *r = find_by_tag(c, tag);
		if (r)
			return r;
	}
	return NULL;
}

static void collect_by_tag(Node *n, const char *tag, Node **out, int *cnt, int cap)
{
	for (Node *c = n->first; c; c = c->next) {
		if (*cnt >= cap)
			return;
		if (c->type == N_ELEM && !strcmp(c->tag, tag))
			out[(*cnt)++] = c;
		collect_by_tag(c, tag, out, cnt, cap);
	}
}

static void collect_by_class(Node *n, const char *cls, Node **out, int *cnt, int cap)
{
	int cl = (int)strlen(cls);
	for (Node *c = n->first; c; c = c->next) {
		if (*cnt >= cap)
			return;
		if (c->type == N_ELEM) {
			const char *v = attr_get(c, "class");
			if (class_has_token(v, cls, cl))
				out[(*cnt)++] = c;
		}
		collect_by_class(c, cls, out, cnt, cap);
	}
}

static JSValue nodes_to_array(Node **list, int n)
{
	JSValue arr = JS_NewArray(ctx);
	if (JS_IsException(arr))
		return JS_NULL;
	for (int i = 0; i < n; i++)
		JS_SetPropertyUint32(ctx, arr, (uint32_t)i, wrap_node(ctx, list[i]));
	return arr;
}

/* ---------------- element property getters ---------------- */

static const char *ev_prop_names[];
static JSValue ev_get(Node *n, const char *type);

enum {
	P_PARENT, P_FIRST, P_LAST, P_NEXT, P_PREV,
	P_FIRSTEL, P_LASTEL, P_NEXTEL, P_PREVEL,
	P_NODETYPE, P_NODENAME, P_TAGNAME, P_TEXTCONTENT, P_INNERHTML,
	P_OUTERHTML, P_ID, P_CLASSNAME, P_CLASSLIST, P_STYLE, P_VALUE, P_CHECKED,
	P_HREF, P_SRC, P_ALT, P_TITLE, P_HIDDEN, P_NAME,
	P_CHILDNODES, P_CHILDREN, P_CHILDCOUNT,
	P_DOCBODY, P_DOCHEAD, P_DOCEL, P_DOCTITLE, P_READYSTATE,
	P_COOKIE, P_URL,
	P_EV_BASE = 100
};

static JSValue make_classlist(Node *n);
static JSValue make_style(Node *n);

static Node *sib_elem(Node *n, int dir, int first)
{
	if (!n)
		return NULL;
	Node *c;
	if (first) {
		Node *p = n->parent;
		if (!p)
			return NULL;
		c = dir > 0 ? p->first : p->last;
	} else {
		c = dir > 0 ? n->next : n->prev;
	}
	while (c && c->type != N_ELEM)
		c = dir > 0 ? c->next : c->prev;
	return c;
}

static JSValue get_attr_value(Node *n, const char *name)
{
	const char *v = attr_get(n, name);
	return v ? JS_NewString(ctx, v) : JS_NULL;
}

static char *title_text(Node *n, char *buf, int cap)
{
	Node *t = find_by_tag(n, "title");
	if (!t || !cap)
		return NULL;
	struct sbuf b = { buf, 0, cap };
	text_dump(t, &b);
	buf[b.n < cap ? b.n : cap - 1] = 0;
	return buf;
}

static JSValue node_getter(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv, int magic)
{
	(void)argc; (void)argv;
	Node *n = this_node(c, this_val);
	if (!n) {
		if (magic >= P_EV_BASE)
			n = dom_root;    /* window event handler */
		else
			return JS_UNDEFINED;
	}
	if (magic >= P_EV_BASE)
		return n ? ev_get(n, ev_prop_names[magic - P_EV_BASE]) : JS_NULL;
	switch (magic) {
	case P_PARENT:
		return wrap_node(c, n->parent);
	case P_FIRST: case P_LAST: case P_NEXT: case P_PREV:
		return wrap_node(c, magic == P_FIRST ? n->first :
				    magic == P_LAST ? n->last :
				    magic == P_NEXT ? n->next : n->prev);
	case P_FIRSTEL: case P_LASTEL: case P_NEXTEL: case P_PREVEL:
		return wrap_node(c, magic == P_FIRSTEL ? sib_elem(n, 1, 1) :
				    magic == P_LASTEL ? sib_elem(n, -1, 1) :
				    magic == P_NEXTEL ? sib_elem(n, 1, 0) :
							sib_elem(n, -1, 0));
	case P_NODETYPE:
		return JS_NewInt32(c, n->type == N_ELEM ? 1 :
				      n->type == N_TEXT ? 3 : 9);
	case P_NODENAME:
		return JS_NewString(c, n->type == N_ELEM ? n->tag :
				       n->type == N_TEXT ? "#text" : "#document");
	case P_TAGNAME:
		return n->type == N_ELEM ? JS_NewString(c, n->tag) : JS_UNDEFINED;
	case P_TEXTCONTENT:
		return node_text_value(n);
	case P_INNERHTML:
		return html_value(n, 0);
	case P_OUTERHTML:
		return html_value(n, 1);
	case P_ID:
		return n->type == N_ELEM ? get_attr_value(n, "id") : JS_NULL;
	case P_CLASSNAME: {
		const char *v = n->type == N_ELEM ? attr_get(n, "class") : NULL;
		return JS_NewString(c, v ? v : "");
	}
	case P_CLASSLIST:
		return n->type == N_ELEM ? make_classlist(n) : JS_NULL;
	case P_STYLE:
		return n->type == N_ELEM ? make_style(n) : JS_NULL;
	case P_VALUE:
		return n->type == N_ELEM ? get_attr_value(n, "value") : JS_UNDEFINED;
	case P_CHECKED:
		return n->type == N_ELEM ? JS_NewBool(c, attr_get(n, "checked") != NULL)
					 : JS_FALSE;
	case P_HREF: return n->type == N_ELEM ? get_attr_value(n, "href") : JS_NULL;
	case P_SRC: return n->type == N_ELEM ? get_attr_value(n, "src") : JS_NULL;
	case P_ALT: return n->type == N_ELEM ? get_attr_value(n, "alt") : JS_NULL;
	case P_TITLE:
		if (n->type == N_DOC) {
			char buf[256];
			if (title_text(n, buf, sizeof(buf)))
				return JS_NewString(c, buf);
			return JS_NewString(c, "");
		}
		return n->type == N_ELEM ? get_attr_value(n, "title") : JS_NULL;
	case P_NAME: return n->type == N_ELEM ? get_attr_value(n, "name") : JS_NULL;
	case P_HIDDEN:
		return n->type == N_ELEM ? JS_NewBool(c, node_hidden(n)) : JS_FALSE;
	case P_CHILDNODES: {
		Node *list[512];
		int k = 0;
		for (Node *x = n->first; x && k < 512; x = x->next)
			list[k++] = x;
		return nodes_to_array(list, k);
	}
	case P_CHILDREN: {
		Node *list[512];
		int k = 0;
		for (Node *x = n->first; x && k < 512; x = x->next)
			if (x->type == N_ELEM)
				list[k++] = x;
		return nodes_to_array(list, k);
	}
	case P_CHILDCOUNT: {
		int k = 0;
		for (Node *x = n->first; x; x = x->next)
			if (x->type == N_ELEM)
				k++;
		return JS_NewInt32(c, k);
	}
	case P_DOCBODY: return wrap_node(c, dom_body);
	case P_DOCHEAD: return wrap_node(c, dom_head);
	case P_DOCEL: return wrap_node(c, dom_html);
	case P_DOCTITLE: {
		char buf[256];
		if (title_text(n, buf, sizeof(buf)))
			return JS_NewString(c, buf);
		return JS_NewString(c, "");
	}
	case P_READYSTATE: return JS_NewString(c, "complete");
	case P_COOKIE: return JS_NewString(c, cookie_jar);
	case P_URL: return JS_NewString(c, page_url);
	}
	return JS_UNDEFINED;
}
/* ---------------- element property setters ---------------- */

static const char *ev_prop_names[] = {
	"click", "load", "error", "change", "input", "submit",
	"keydown", "keyup", "keypress", "scroll", "mousedown",
	"mouseup", "mouseover", "mouseout", "focus", "blur",
	"touchstart", "touchend", "resize", "DOMContentLoaded",
};

static int ev_add(Node *n, const char *type, JSValueConst fn)
{
	if (!n || n->nh >= MAX_LISTENERS || !JS_IsFunction(ctx, fn))
		return 0;
	snprintf(n->h[n->nh].type, sizeof(n->h[n->nh].type), "%s", type);
	n->h[n->nh].fn = JS_DupValue(ctx, fn);
	n->nh++;
	return 1;
}

static void ev_remove_last(Node *n, const char *type)
{
	for (int i = n->nh - 1; i >= 0; i--) {
		if (strcmp(n->h[i].type, type))
			continue;
		JS_FreeValue(ctx, n->h[i].fn);
		memmove(&n->h[i], &n->h[i + 1],
			(n->nh - i - 1) * sizeof(Handler));
		n->nh--;
		return;
	}
}

static JSValue ev_get(Node *n, const char *type)
{
	JSValue v = JS_NULL;
	for (int i = 0; i < n->nh; i++)
		if (!strcmp(n->h[i].type, type)) {
			JS_FreeValue(ctx, v);
			v = JS_DupValue(ctx, n->h[i].fn);
		}
	return v;
}

static void set_doc_title(const char *s)
{
	Node *t = find_by_tag(dom_html, "title");
	if (!t) {
		t = mk_node(N_ELEM, "title");
		if (t)
			append(dom_head, t);
	}
	if (!t)
		return;
	clear_children(t);
	add_text(t, s, strlen(s));
}

static JSValue node_setter(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv, int magic)
{
	Node *n = this_node(c, this_val);
	if (!n && magic >= P_EV_BASE)
		n = dom_root;    /* window event handler */
	if (!n || argc < 1)
		return JS_UNDEFINED;
	if (magic >= P_EV_BASE) {
		const char *type = ev_prop_names[magic - P_EV_BASE];
		if (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]))
			ev_remove_last(n, type);
		else
			ev_add(n, type, argv[0]);
		return JS_UNDEFINED;
	}
	if (magic == P_HIDDEN) {
		if (JS_ToBool(c, argv[0]))
			attr_set(n, "hidden", "");
		else
			attr_set(n, "hidden", NULL);
		return JS_UNDEFINED;
	}
	if (magic == P_CHECKED) {
		if (JS_ToBool(c, argv[0]))
			attr_set(n, "checked", "");
		else
			attr_set(n, "checked", NULL);
		return JS_UNDEFINED;
	}
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_UNDEFINED;
	switch (magic) {
	case P_TEXTCONTENT:
		if (n->type == N_TEXT) {
			char *nt = strdup(s);
			if (nt) {
				free(n->text);
				n->text = nt;
				dom_dirty = 1;
			}
		} else {
			clear_children(n);
			add_text(n, s, strlen(s));
		}
		break;
	case P_INNERHTML:
		clear_children(n);
		parse_into(n, s, (int)strlen(s));
		dom_dirty = 1;
		break;
	case P_ID: attr_set(n, "id", s); break;
	case P_CLASSNAME: attr_set(n, "class", s); break;
	case P_NAME: attr_set(n, "name", s); break;
	case P_TITLE:
		if (n->type == N_DOC)
			set_doc_title(s);
		else
			attr_set(n, "title", s);
		break;
	case P_ALT: attr_set(n, "alt", s); break;
	case P_SRC: attr_set(n, "src", s); break;
	case P_HREF: attr_set(n, "href", s); break;
	case P_VALUE: attr_set(n, "value", s); break;
	case P_STYLE: attr_set(n, "style", s); break;
	case P_DOCTITLE: set_doc_title(s); break;
	case P_COOKIE:
		snprintf(cookie_jar, sizeof(cookie_jar), "%s", s);
		break;
	default:
		break;
	}
	JS_FreeCString(c, s);
	return JS_UNDEFINED;
}
/* ---------------- events ---------------- */

static JSValue proto_style, proto_classlist;

static void log_js_error(const char *what)
{
	JSValue e = JS_GetException(ctx);
	const char *s = JS_ToCString(ctx, e);
	char buf[256];
	snprintf(buf, sizeof(buf), "%s: %s", what, s ? s : "(exception)");
	js_host_log(buf);
	if (s)
		JS_FreeCString(ctx, s);
	JS_FreeValue(ctx, e);
}

static JSValue ev_prevent(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	(void)argc; (void)argv;
	JS_SetPropertyStr(c, this_val, "__pd", JS_TRUE);
	return JS_UNDEFINED;
}

static JSValue ev_stop(JSContext *c, JSValueConst this_val, int argc,
		       JSValueConst *argv)
{
	(void)argc; (void)argv;
	JS_SetPropertyStr(c, this_val, "__sp", JS_TRUE);
	return JS_UNDEFINED;
}

static JSValue mk_event(const char *type, Node *target)
{
	JSValue ev = JS_NewObject(ctx);
	if (JS_IsException(ev))
		return JS_UNDEFINED;
	JS_SetPropertyStr(ctx, ev, "type", JS_NewString(ctx, type));
	JS_SetPropertyStr(ctx, ev, "target", wrap_node(ctx, target));
	JS_SetPropertyStr(ctx, ev, "srcElement", wrap_node(ctx, target));
	JS_SetPropertyStr(ctx, ev, "preventDefault",
			  JS_NewCFunction(ctx, ev_prevent, "preventDefault", 0));
	JS_SetPropertyStr(ctx, ev, "stopPropagation",
			  JS_NewCFunction(ctx, ev_stop, "stopPropagation", 0));
	JS_SetPropertyStr(ctx, ev, "returnValue", JS_TRUE);
	JS_SetPropertyStr(ctx, ev, "__pd", JS_FALSE);
	JS_SetPropertyStr(ctx, ev, "__sp", JS_FALSE);
	return ev;
}

static int dispatch_event(Node *target, const char *type, JSValueConst ev_ext)
{
	JSValue ev = JS_IsUndefined(ev_ext) ? mk_event(type, target)
					    : JS_DupValue(ctx, ev_ext);
	int pd = 0, stop = 0;
	for (Node *n = target; n && !stop; n = n->parent) {
		JSValue cw = wrap_node(ctx, n);
		JS_SetPropertyStr(ctx, ev, "currentTarget", JS_DupValue(ctx, cw));
		JSValue fns[MAX_LISTENERS];
		int nf = 0;
		for (int i = 0; i < n->nh && i < MAX_LISTENERS; i++)
			if (!strcmp(n->h[i].type, type))
				fns[nf++] = JS_DupValue(ctx, n->h[i].fn);
		for (int i = 0; i < nf; i++) {
			JSValue r = JS_Call(ctx, fns[i], cw, 1, &ev);
			JS_FreeValue(ctx, fns[i]);
			if (JS_IsException(r)) {
				log_js_error("script");
			} else if (JS_IsBool(r) && !JS_ToBool(ctx, r)) {
				pd = 1;
			}
			JS_FreeValue(ctx, r);
			JSValue v = JS_GetPropertyStr(ctx, ev, "__pd");
			if (JS_ToBool(ctx, v) > 0)
				pd = 1;
			JS_FreeValue(ctx, v);
			v = JS_GetPropertyStr(ctx, ev, "__sp");
			if (JS_ToBool(ctx, v) > 0)
				stop = 1;
			JS_FreeValue(ctx, v);
		}
		JS_FreeValue(ctx, cw);
	}
	JS_FreeValue(ctx, ev);
	return pd;
}

/* ---------------- style object ---------------- */

static const char *style_css[] = {
	"display", "visibility", "color", "background", "background-color",
	"font-size", "font-weight", "font-style", "text-align",
	"text-decoration", "opacity", "width", "height", "margin", "padding",
	"border", "border-radius", "left", "top", "position",
};
#define N_STYLE ((int)(sizeof(style_css) / sizeof(style_css[0])))

static Node *style_el(JSContext *c, JSValueConst this_val)
{
	JSValue e = JS_GetPropertyStr(c, this_val, "_el");
	Node *n = this_node(c, e);
	JS_FreeValue(c, e);
	return n;
}

static int style_lookup(Node *n, const char *key, char *out, int cap)
{
	const char *st = attr_get(n, "style");
	if (!st || cap < 2)
		return 0;
	int kl = (int)strlen(key);
	while (*st) {
		while (*st == ';' || isspace((unsigned char)*st))
			st++;
		const char *ks = st;
		while (*st && *st != ':' && *st != ';')
			st++;
		int kn = (int)(st - ks);
		while (kn > 0 && isspace((unsigned char)ks[kn - 1]))
			kn--;
		if (*st == ':') {
			st++;
			while (*st && isspace((unsigned char)*st))
				st++;
			const char *vs = st;
			while (*st && *st != ';')
				st++;
			int vn = (int)(st - vs);
			while (vn > 0 && isspace((unsigned char)vs[vn - 1]))
				vn--;
			if (kn == kl && !strncasecmp(ks, key, kl)) {
				if (vn > cap - 1)
					vn = cap - 1;
				memcpy(out, vs, vn);
				out[vn] = 0;
				return 1;
			}
		}
	}
	return 0;
}

static void style_set_field(Node *n, const char *key, const char *val)
{
	const char *st = attr_get(n, "style");
	char out[512];
	int o = 0;
	int kl = (int)strlen(key);
	while (st && *st && o < (int)sizeof(out) - 64) {
		while (*st == ';' || isspace((unsigned char)*st))
			st++;
		const char *ks = st;
		while (*st && *st != ':' && *st != ';')
			st++;
		int kn = (int)(st - ks);
		while (kn > 0 && isspace((unsigned char)ks[kn - 1]))
			kn--;
		const char *vs = "";
		int vn = 0;
		if (*st == ':') {
			st++;
			while (*st && isspace((unsigned char)*st))
				st++;
			vs = st;
			while (*st && *st != ';')
				st++;
			vn = (int)(st - vs);
			while (vn > 0 && isspace((unsigned char)vs[vn - 1]))
				vn--;
		}
		if (*st == ';')
			st++;
		if (kn == kl && !strncasecmp(ks, key, kl))
			continue;
		if (!kn)
			continue;
		if (o && o < (int)sizeof(out) - 1)
			out[o++] = ';';
		if (o + kn < (int)sizeof(out) - 2) {
			memcpy(out + o, ks, kn);
			o += kn;
			out[o++] = ':';
			if (o + vn < (int)sizeof(out) - 2) {
				memcpy(out + o, vs, vn);
				o += vn;
			}
		}
	}
	if (val && val[0]) {
		if (o && o < (int)sizeof(out) - 1)
			out[o++] = ';';
		int vn = (int)strlen(val);
		if (o + kl + vn < (int)sizeof(out) - 3) {
			memcpy(out + o, key, kl);
			o += kl;
			out[o++] = ':';
			memcpy(out + o, val, vn);
			o += vn;
		}
	}
	out[o] = 0;
	attr_set(n, "style", out);
}

static JSValue style_get(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv, int magic)
{
	(void)argc; (void)argv;
	Node *n = style_el(c, this_val);
	char buf[160];
	buf[0] = 0;
	if (n && magic >= 0 && magic < N_STYLE)
		style_lookup(n, style_css[magic], buf, sizeof(buf));
	return JS_NewString(c, buf);
}

static JSValue style_set(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv, int magic)
{
	Node *n = style_el(c, this_val);
	if (!n || magic < 0 || magic >= N_STYLE)
		return JS_UNDEFINED;
	const char *v = argc > 0 ? JS_ToCString(c, argv[0]) : NULL;
	char buf[128];
	snprintf(buf, sizeof(buf), "%s", v ? v : "");
	if (v)
		JS_FreeCString(c, v);
	style_set_field(n, style_css[magic], buf);
	return JS_UNDEFINED;
}

static JSValue make_style(Node *n)
{
	JSValue o = JS_NewObjectProto(ctx, proto_style);
	if (JS_IsException(o))
		return JS_NULL;
	JS_SetPropertyStr(ctx, o, "_el", wrap_node(ctx, n));
	return o;
}

/* ---------------- classList ---------------- */

static void class_add_tok(Node *n, const char *tok)
{
	if (!n || !tok || !tok[0])
		return;
	const char *cl = attr_get(n, "class");
	if (class_has_token(cl, tok, (int)strlen(tok)))
		return;
	char buf[256];
	snprintf(buf, sizeof(buf), "%s%s%s", cl && cl[0] ? cl : "",
		 cl && cl[0] ? " " : "", tok);
	attr_set(n, "class", buf);
}

static void class_remove_tok(Node *n, const char *tok)
{
	const char *cl = attr_get(n, "class");
	if (!cl || !tok || !tok[0])
		return;
	int tl = (int)strlen(tok);
	char out[256];
	int o = 0;
	const char *p = cl;
	while (*p) {
		while (*p && isspace((unsigned char)*p))
			p++;
		const char *st = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		int l = (int)(p - st);
		if (l == tl && !strncmp(st, tok, tl))
			continue;
		if (o + l + 2 < (int)sizeof(out)) {
			if (o)
				out[o++] = ' ';
			memcpy(out + o, st, l);
			o += l;
		}
	}
	out[o] = 0;
	attr_set(n, "class", out);
}

static JSValue cl_add(JSContext *c, JSValueConst this_val, int argc,
		      JSValueConst *argv)
{
	(void)c;
	Node *n = style_el(ctx, this_val);
	for (int i = 0; i < argc; i++) {
		const char *s = JS_ToCString(ctx, argv[i]);
		if (s) {
			class_add_tok(n, s);
			JS_FreeCString(ctx, s);
		}
	}
	return JS_UNDEFINED;
}

static JSValue cl_remove(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	(void)c;
	Node *n = style_el(ctx, this_val);
	for (int i = 0; i < argc; i++) {
		const char *s = JS_ToCString(ctx, argv[i]);
		if (s) {
			class_remove_tok(n, s);
			JS_FreeCString(ctx, s);
		}
	}
	return JS_UNDEFINED;
}

static JSValue cl_contains(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv)
{
	(void)c;
	Node *n = style_el(ctx, this_val);
	if (!n || argc < 1)
		return JS_FALSE;
	const char *s = JS_ToCString(ctx, argv[0]);
	if (!s)
		return JS_FALSE;
	int r = class_has_token(attr_get(n, "class"), s, (int)strlen(s));
	JS_FreeCString(ctx, s);
	return JS_NewBool(ctx, r);
}

static JSValue cl_toggle(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	(void)c;
	Node *n = style_el(ctx, this_val);
	if (!n || argc < 1)
		return JS_FALSE;
	const char *s = JS_ToCString(ctx, argv[0]);
	if (!s)
		return JS_FALSE;
	int has = class_has_token(attr_get(n, "class"), s, (int)strlen(s));
	if (has)
		class_remove_tok(n, s);
	else
		class_add_tok(n, s);
	JS_FreeCString(ctx, s);
	return JS_NewBool(ctx, !has);
}

static JSValue make_classlist(Node *n)
{
	JSValue o = JS_NewObjectProto(ctx, proto_classlist);
	if (JS_IsException(o))
		return JS_NULL;
	JS_SetPropertyStr(ctx, o, "_el", wrap_node(ctx, n));
	return o;
}
/* ---------------- element / document methods ---------------- */

static void queue_nav(const char *u)
{
	if (!u || !u[0])
		return;
	snprintf(nav_pending, sizeof(nav_pending), "%s", u);
	nav_set = 1;
}

static Node *arg_node(JSValueConst v)
{
	return JS_GetOpaque2(ctx, v, node_class);
}

static JSValue m_append_child(JSContext *c, JSValueConst this_val, int argc,
			      JSValueConst *argv)
{
	Node *p = this_node(c, this_val);
	Node *ch = argc > 0 ? arg_node(argv[0]) : NULL;
	if (!p || !ch)
		return JS_NULL;
	append(p, ch);
	return wrap_node(c, ch);
}

static JSValue m_insert_before(JSContext *c, JSValueConst this_val, int argc,
			       JSValueConst *argv)
{
	Node *p = this_node(c, this_val);
	Node *ch = argc > 0 ? arg_node(argv[0]) : NULL;
	Node *ref = argc > 1 ? arg_node(argv[1]) : NULL;
	if (!p || !ch)
		return JS_NULL;
	insert_before(p, ch, ref);
	return wrap_node(c, ch);
}

static JSValue m_remove_child(JSContext *c, JSValueConst this_val, int argc,
			      JSValueConst *argv)
{
	Node *p = this_node(c, this_val);
	Node *ch = argc > 0 ? arg_node(argv[0]) : NULL;
	if (!p || !ch || ch->parent != p)
		return JS_NULL;
	detach_keep(ch);
	return wrap_node(c, ch);
}

static JSValue m_replace_child(JSContext *c, JSValueConst this_val, int argc,
			       JSValueConst *argv)
{
	Node *p = this_node(c, this_val);
	Node *nw = argc > 0 ? arg_node(argv[0]) : NULL;
	Node *old = argc > 1 ? arg_node(argv[1]) : NULL;
	if (!p || !nw || !old || old->parent != p)
		return JS_NULL;
	insert_before(p, nw, old);
	detach_keep(old);
	return wrap_node(c, old);
}

static JSValue m_remove(JSContext *c, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	(void)argc; (void)argv;
	Node *n = this_node(c, this_val);
	if (n)
		detach_keep(n);
	return JS_UNDEFINED;
}

static JSValue m_contains(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	Node *o = argc > 0 ? arg_node(argv[0]) : NULL;
	if (!n)
		return JS_FALSE;
	for (Node *a = o; a; a = a->parent)
		if (a == n)
			return JS_TRUE;
	return JS_FALSE;
}

static JSValue m_has_child_nodes(JSContext *c, JSValueConst this_val, int argc,
				 JSValueConst *argv)
{
	(void)argc; (void)argv;
	Node *n = this_node(c, this_val);
	return JS_NewBool(c, n && n->first != NULL);
}

static JSValue m_get_attribute(JSContext *c, JSValueConst this_val, int argc,
			       JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_NULL;
	const char *name = JS_ToCString(c, argv[0]);
	if (!name)
		return JS_NULL;
	const char *v = attr_get(n, name);
	JSValue r = v ? JS_NewString(c, v) : JS_NULL;
	JS_FreeCString(c, name);
	return r;
}

static JSValue m_set_attribute(JSContext *c, JSValueConst this_val, int argc,
			       JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 2)
		return JS_UNDEFINED;
	const char *name = JS_ToCString(c, argv[0]);
	if (!name)
		return JS_UNDEFINED;
	if (JS_IsNull(argv[1]) || JS_IsUndefined(argv[1])) {
		attr_set(n, name, NULL);
	} else {
		const char *v = JS_ToCString(c, argv[1]);
		if (v) {
			attr_set(n, name, v);
			JS_FreeCString(c, v);
		}
	}
	JS_FreeCString(c, name);
	return JS_UNDEFINED;
}

static JSValue m_remove_attribute(JSContext *c, JSValueConst this_val, int argc,
				  JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_UNDEFINED;
	const char *name = JS_ToCString(c, argv[0]);
	if (name) {
		attr_set(n, name, NULL);
		JS_FreeCString(c, name);
	}
	return JS_UNDEFINED;
}

static JSValue m_has_attribute(JSContext *c, JSValueConst this_val, int argc,
			       JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_FALSE;
	const char *name = JS_ToCString(c, argv[0]);
	int r = name && attr_get(n, name) != NULL;
	if (name)
		JS_FreeCString(c, name);
	return JS_NewBool(c, r);
}

static JSValue m_get_by_tag(JSContext *c, JSValueConst this_val, int argc,
			    JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_NULL;
	char tag[32];
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	int k = 0;
	for (; s[k] && k < (int)sizeof(tag) - 1; k++)
		tag[k] = (char)tolower((unsigned char)s[k]);
	tag[k] = 0;
	JS_FreeCString(c, s);
	Node *list[512];
	int cnt = 0;
	collect_by_tag(n, tag, list, &cnt, 512);
	return nodes_to_array(list, cnt);
}

static JSValue m_get_by_class(JSContext *c, JSValueConst this_val, int argc,
			      JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_NULL;
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	Node *list[512];
	int cnt = 0;
	collect_by_class(n, s, list, &cnt, 512);
	JS_FreeCString(c, s);
	return nodes_to_array(list, cnt);
}

static JSValue m_query_sel(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_NULL;
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	struct sel sl;
	sel_parse(s, &sl);
	JS_FreeCString(c, s);
	Node *r = match_sel(n, &sl) ? n : query_first(n, &sl);
	return wrap_node(c, r);
}

static JSValue m_query_all(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_NULL;
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	struct sel sl;
	sel_parse(s, &sl);
	JS_FreeCString(c, s);
	Node *list[256];
	int cnt = 0;
	query_collect(n, &sl, list, &cnt, 256);
	return nodes_to_array(list, cnt);
}

static JSValue m_add_listener(JSContext *c, JSValueConst this_val, int argc,
			      JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n)
		n = dom_root;
	if (!n || argc < 2)
		return JS_UNDEFINED;
	const char *type = JS_ToCString(c, argv[0]);
	if (type) {
		ev_add(n, type, argv[1]);
		JS_FreeCString(c, type);
	}
	return JS_UNDEFINED;
}

static JSValue m_remove_listener(JSContext *c, JSValueConst this_val, int argc,
				 JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n)
		n = dom_root;
	if (!n || argc < 2)
		return JS_UNDEFINED;
	const char *type = JS_ToCString(c, argv[0]);
	if (!type)
		return JS_UNDEFINED;
	for (int i = 0; i < n->nh; i++) {
		if (strcmp(n->h[i].type, type))
			continue;
		if (JS_VALUE_GET_PTR(n->h[i].fn) != JS_VALUE_GET_PTR(argv[1]))
			continue;
		JS_FreeValue(c, n->h[i].fn);
		memmove(&n->h[i], &n->h[i + 1],
			(n->nh - i - 1) * sizeof(Handler));
		n->nh--;
		break;
	}
	JS_FreeCString(c, type);
	return JS_UNDEFINED;
}

static JSValue m_dispatch(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n || argc < 1)
		return JS_FALSE;
	JSValue tv = JS_GetPropertyStr(c, argv[0], "type");
	const char *type = JS_ToCString(c, tv);
	JS_FreeValue(c, tv);
	if (!type)
		return JS_FALSE;
	int pd = dispatch_event(n, type, argv[0]);
	JS_FreeCString(c, type);
	return JS_NewBool(c, !pd);
}

static JSValue m_click(JSContext *c, JSValueConst this_val, int argc,
		       JSValueConst *argv)
{
	(void)argc; (void)argv;
	Node *n = this_node(c, this_val);
	if (!n)
		return JS_UNDEFINED;
	int pd = dispatch_event(n, "click", JS_UNDEFINED);
	if (!pd && n->type == N_ELEM) {
		const char *href = attr_get(n, "href");
		if (href && href[0])
			queue_nav(href);
	}
	return JS_UNDEFINED;
}

static JSValue m_noop(JSContext *c, JSValueConst this_val, int argc,
		      JSValueConst *argv)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	return JS_UNDEFINED;
}

static JSValue m_rect(JSContext *c, JSValueConst this_val, int argc,
		      JSValueConst *argv)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	JSValue o = JS_NewObject(c);
	JS_SetPropertyStr(c, o, "left", JS_NewInt32(c, 0));
	JS_SetPropertyStr(c, o, "top", JS_NewInt32(c, 0));
	JS_SetPropertyStr(c, o, "width", JS_NewInt32(c, 0));
	JS_SetPropertyStr(c, o, "height", JS_NewInt32(c, 0));
	return o;
}

static void append_items(Node *n, int argc, JSValueConst *argv, int prepend)
{
	Node *anchor = prepend ? n->first : NULL;
	for (int i = 0; i < argc; i++) {
		Node *ch = arg_node(argv[i]);
		if (!ch) {
			if (!JS_IsString(argv[i]))
				continue;
			const char *s = JS_ToCString(ctx, argv[i]);
			if (!s)
				continue;
			ch = mk_node(N_TEXT, NULL);
			if (ch) {
				ch->text = strdup(s);
				orphan_add(ch);
			}
			JS_FreeCString(ctx, s);
		}
		if (!ch)
			continue;
		if (prepend)
			insert_before(n, ch, anchor);
		else
			append(n, ch);
	}
}

static JSValue m_append(JSContext *c, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (n)
		append_items(n, argc, argv, 0);
	return JS_UNDEFINED;
}

static JSValue m_prepend(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (n)
		append_items(n, argc, argv, 1);
	return JS_UNDEFINED;
}

static JSValue m_get_by_id(JSContext *c, JSValueConst this_val, int argc,
			   JSValueConst *argv)
{
	Node *n = this_node(c, this_val);
	if (!n)
		n = dom_root;
	if (!n || argc < 1)
		return JS_NULL;
	const char *id = JS_ToCString(c, argv[0]);
	if (!id)
		return JS_NULL;
	Node *r = find_by_id(n, id);
	JS_FreeCString(c, id);
	return wrap_node(c, r);
}

static JSValue m_create_element(JSContext *c, JSValueConst this_val, int argc,
				JSValueConst *argv)
{
	(void)this_val;
	if (argc < 1)
		return JS_NULL;
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	char tag[32];
	int k = 0;
	for (; s[k] && k < (int)sizeof(tag) - 1; k++)
		tag[k] = (char)tolower((unsigned char)s[k]);
	tag[k] = 0;
	JS_FreeCString(c, s);
	Node *n = mk_node(N_ELEM, tag);
	if (!n)
		return JS_NULL;
	orphan_add(n);
	return wrap_node(c, n);
}

static JSValue m_create_text(JSContext *c, JSValueConst this_val, int argc,
			     JSValueConst *argv)
{
	(void)this_val;
	if (argc < 1)
		return JS_NULL;
	const char *s = JS_ToCString(c, argv[0]);
	if (!s)
		return JS_NULL;
	Node *n = mk_node(N_TEXT, NULL);
	if (!n) {
		JS_FreeCString(c, s);
		return JS_NULL;
	}
	n->text = strdup(s);
	JS_FreeCString(c, s);
	orphan_add(n);
	return wrap_node(c, n);
}

static JSValue m_create_fragment(JSContext *c, JSValueConst this_val, int argc,
				 JSValueConst *argv)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	Node *n = mk_node(N_ELEM, "#frag");
	if (!n)
		return JS_NULL;
	orphan_add(n);
	return wrap_node(c, n);
}

static JSValue m_write(JSContext *c, JSValueConst this_val, int argc,
		       JSValueConst *argv)
{
	(void)this_val;
	for (int i = 0; i < argc; i++) {
		const char *s = JS_ToCString(c, argv[i]);
		if (!s)
			continue;
		parse_into(dom_body, s, (int)strlen(s));
		JS_FreeCString(c, s);
	}
	return JS_UNDEFINED;
}
/* ---------------- timers, dialogs, console ---------------- */

static JSValue proto_ls;

struct timer {
	int used;
	int id;
	int interval;
	int period;
	int64_t due;
	JSValue fn;
};

static struct timer timers[MAX_TIMERS];
static int next_timer_id = 1;

static JSValue js_timer_add(JSContext *c, JSValueConst this_val, int argc,
			    JSValueConst *argv, int magic)
{
	(void)this_val;
	if (argc < 1 || !JS_IsFunction(c, argv[0]))
		return JS_NewInt32(c, 0);
	int32_t ms = 0;
	if (argc > 1)
		JS_ToInt32(c, &ms, argv[1]);
	if (ms < 0)
		ms = 0;
	if (ms > 600000)
		ms = 600000;
	for (int i = 0; i < MAX_TIMERS; i++) {
		if (timers[i].used)
			continue;
		timers[i].used = 1;
		timers[i].id = next_timer_id++;
		timers[i].interval = magic ? 1 : 0;
		timers[i].period = ms;
		timers[i].due = now_ms() + ms;
		timers[i].fn = JS_DupValue(c, argv[0]);
		return JS_NewInt32(c, timers[i].id);
	}
	return JS_NewInt32(c, 0);
}

static JSValue js_timer_clear(JSContext *c, JSValueConst this_val, int argc,
			      JSValueConst *argv)
{
	(void)this_val;
	int32_t id = 0;
	if (argc > 0)
		JS_ToInt32(c, &id, argv[0]);
	for (int i = 0; i < MAX_TIMERS; i++)
		if (timers[i].used && timers[i].id == id) {
			JS_FreeValue(c, timers[i].fn);
			timers[i].used = 0;
			break;
		}
	return JS_UNDEFINED;
}

static JSValue js_alert(JSContext *c, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	(void)this_val;
	const char *s = argc > 0 ? JS_ToCString(c, argv[0]) : NULL;
	js_host_alert(s && s[0] ? s : " ");
	host_redraw = 1;
	if (s)
		JS_FreeCString(c, s);
	return JS_UNDEFINED;
}

static JSValue js_confirm(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	(void)this_val;
	const char *s = argc > 0 ? JS_ToCString(c, argv[0]) : NULL;
	js_host_alert(s && s[0] ? s : "confirm?");
	host_redraw = 1;
	if (s)
		JS_FreeCString(c, s);
	return JS_TRUE;
}

static JSValue js_prompt(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	(void)this_val;
	const char *s = argc > 0 ? JS_ToCString(c, argv[0]) : NULL;
	js_host_alert(s && s[0] ? s : "prompt");
	host_redraw = 1;
	if (s)
		JS_FreeCString(c, s);
	return JS_NULL;
}

static JSValue js_console(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv, int magic)
{
	(void)this_val;
	(void)magic;
	char buf[512];
	int o = 0;
	for (int i = 0; i < argc; i++) {
		const char *s = JS_ToCString(c, argv[i]);
		if (!s)
			continue;
		if (o && o < (int)sizeof(buf) - 1)
			buf[o++] = ' ';
		int l = (int)strlen(s);
		if (o + l > (int)sizeof(buf) - 1)
			l = (int)sizeof(buf) - 1 - o;
		if (l > 0) {
			memcpy(buf + o, s, l);
			o += l;
		}
		JS_FreeCString(c, s);
	}
	buf[o] = 0;
	js_host_log(buf);
	return JS_UNDEFINED;
}

/* ---------------- location object ---------------- */

struct uparts {
	char scheme[16], host[128], path[160], query[160], frag[96];
};

static void url_parts(const char *u, struct uparts *p)
{
	memset(p, 0, sizeof(*p));
	if (!u)
		u = "";
	const char *s = u;
	const char *ss = strstr(u, "://");
	if (ss) {
		int l = (int)(ss - u);
		if (l > (int)sizeof(p->scheme) - 1)
			l = (int)sizeof(p->scheme) - 1;
		memcpy(p->scheme, u, l);
		s = ss + 3;
	} else if (!strncmp(u, "about:", 6)) {
		snprintf(p->scheme, sizeof(p->scheme), "about");
		s = u + 6;
	} else if (!strncmp(u, "file://", 7)) {
		snprintf(p->scheme, sizeof(p->scheme), "file");
		s = u + 7;
	}
	const char *h = s;
	while (*s && *s != '/' && *s != '?' && *s != '#')
		s++;
	snprintf(p->host, sizeof(p->host), "%.*s", (int)(s - h), h);
	const char *pa = s;
	while (*s && *s != '?' && *s != '#')
		s++;
	if (pa == s)
		snprintf(p->path, sizeof(p->path), "/");
	else
		snprintf(p->path, sizeof(p->path), "%.*s", (int)(s - pa), pa);
	if (*s == '?') {
		const char *q = ++s;
		while (*s && *s != '#')
			s++;
		snprintf(p->query, sizeof(p->query), "?%.*s", (int)(s - q), q);
	}
	if (*s == '#')
		snprintf(p->frag, sizeof(p->frag), "%s", s + 1);
}

static JSValue loc_get(JSContext *c, JSValueConst this_val, int argc,
		       JSValueConst *argv, int magic)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	struct uparts p;
	url_parts(page_url, &p);
	switch (magic) {
	case 0: return JS_NewString(c, page_url);
	case 1: return JS_NewString(c, p.host);
	case 2: {
		char h[128];
		snprintf(h, sizeof(h), "%s", p.host);
		char *colon = strchr(h, ':');
		if (colon)
			*colon = 0;
		return JS_NewString(c, h);
	}
	case 3: return JS_NewString(c, p.path);
	case 4: {
		char s[24];
		snprintf(s, sizeof(s), "%s:", p.scheme);
		return JS_NewString(c, s);
	}
	case 5: return JS_NewString(c, p.query);
	case 6: return JS_NewString(c, p.frag);
	default: return JS_NewString(c, page_url);
	}
}

static JSValue loc_set(JSContext *c, JSValueConst this_val, int argc,
		       JSValueConst *argv, int magic)
{
	(void)this_val;
	if (magic == 0 && argc > 0) {
		const char *s = JS_ToCString(c, argv[0]);
		if (s) {
			queue_nav(s);
			JS_FreeCString(c, s);
		}
	}
	return JS_UNDEFINED;
}

static JSValue loc_assign(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	return loc_set(c, this_val, argc, argv, 0);
}

static JSValue loc_reload(JSContext *c, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	queue_nav(page_url);
	return JS_UNDEFINED;
}

/* ---------------- web storage ---------------- */

static JSValue ls_get(JSContext *c, JSValueConst this_val, int argc,
		      JSValueConst *argv)
{
	if (argc < 1)
		return JS_NULL;
	const char *k = JS_ToCString(c, argv[0]);
	if (!k)
		return JS_NULL;
	JSValue v = JS_GetPropertyStr(c, this_val, k);
	JS_FreeCString(c, k);
	if (JS_IsUndefined(v) || JS_IsNull(v)) {
		JS_FreeValue(c, v);
		return JS_NULL;
	}
	return v;
}

static JSValue ls_set(JSContext *c, JSValueConst this_val, int argc,
		      JSValueConst *argv)
{
	if (argc < 2)
		return JS_UNDEFINED;
	const char *k = JS_ToCString(c, argv[0]);
	if (!k)
		return JS_UNDEFINED;
	JS_SetPropertyStr(c, this_val, k, JS_DupValue(c, argv[1]));
	JS_FreeCString(c, k);
	return JS_UNDEFINED;
}

static JSValue ls_remove(JSContext *c, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	if (argc < 1)
		return JS_UNDEFINED;
	const char *k = JS_ToCString(c, argv[0]);
	if (!k)
		return JS_UNDEFINED;
	JS_SetPropertyStr(c, this_val, k, JS_UNDEFINED);
	JS_FreeCString(c, k);
	return JS_UNDEFINED;
}

static JSValue ls_clear(JSContext *c, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	(void)argc; (void)argv;
	JSPropertyEnum *tab = NULL;
	uint32_t len = 0;
	if (JS_GetOwnPropertyNames(c, &tab, &len, this_val,
				   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
		for (uint32_t i = 0; i < len; i++)
			JS_DeleteProperty(c, this_val, tab[i].atom, 0);
		JS_FreePropertyEnum(c, tab, len);
	}
	return JS_UNDEFINED;
}

static JSValue make_storage(void)
{
	return JS_NewObjectProto(ctx, proto_ls);
}
/* ---------------- prototype and global setup ---------------- */

struct propdef {
	const char *name;
	int gmagic;
	int smagic;
};

static const struct propdef node_props[] = {
	{ "parentNode", P_PARENT, -1 },
	{ "parentElement", P_PARENT, -1 },
	{ "firstChild", P_FIRST, -1 },
	{ "lastChild", P_LAST, -1 },
	{ "nextSibling", P_NEXT, -1 },
	{ "previousSibling", P_PREV, -1 },
	{ "firstElementChild", P_FIRSTEL, -1 },
	{ "lastElementChild", P_LASTEL, -1 },
	{ "nextElementSibling", P_NEXTEL, -1 },
	{ "previousElementSibling", P_PREVEL, -1 },
	{ "nodeType", P_NODETYPE, -1 },
	{ "nodeName", P_NODENAME, -1 },
	{ "tagName", P_TAGNAME, -1 },
	{ "localName", P_TAGNAME, -1 },
	{ "textContent", P_TEXTCONTENT, P_TEXTCONTENT },
	{ "innerText", P_TEXTCONTENT, P_TEXTCONTENT },
	{ "innerHTML", P_INNERHTML, P_INNERHTML },
	{ "outerHTML", P_OUTERHTML, -1 },
	{ "id", P_ID, P_ID },
	{ "className", P_CLASSNAME, P_CLASSNAME },
	{ "classList", P_CLASSLIST, -1 },
	{ "style", P_STYLE, P_STYLE },
	{ "value", P_VALUE, P_VALUE },
	{ "checked", P_CHECKED, P_CHECKED },
	{ "href", P_HREF, P_HREF },
	{ "src", P_SRC, P_SRC },
	{ "alt", P_ALT, P_ALT },
	{ "title", P_TITLE, P_TITLE },
	{ "name", P_NAME, P_NAME },
	{ "hidden", P_HIDDEN, P_HIDDEN },
	{ "childNodes", P_CHILDNODES, -1 },
	{ "children", P_CHILDREN, -1 },
	{ "childElementCount", P_CHILDCOUNT, -1 },
	{ "body", P_DOCBODY, -1 },
	{ "head", P_DOCHEAD, -1 },
	{ "documentElement", P_DOCEL, -1 },
	{ "cookie", P_COOKIE, P_COOKIE },
	{ "URL", P_URL, -1 },
	{ "readyState", P_READYSTATE, -1 },
	{ "onclick", P_EV_BASE + 0, P_EV_BASE + 0 },
	{ "onload", P_EV_BASE + 1, P_EV_BASE + 1 },
	{ "onerror", P_EV_BASE + 2, P_EV_BASE + 2 },
	{ "onchange", P_EV_BASE + 3, P_EV_BASE + 3 },
	{ "oninput", P_EV_BASE + 4, P_EV_BASE + 4 },
	{ "onsubmit", P_EV_BASE + 5, P_EV_BASE + 5 },
	{ "onkeydown", P_EV_BASE + 6, P_EV_BASE + 6 },
	{ "onkeyup", P_EV_BASE + 7, P_EV_BASE + 7 },
	{ "onscroll", P_EV_BASE + 9, P_EV_BASE + 9 },
	{ "onmousedown", P_EV_BASE + 10, P_EV_BASE + 10 },
	{ "onmouseup", P_EV_BASE + 11, P_EV_BASE + 11 },
	{ "onmouseover", P_EV_BASE + 12, P_EV_BASE + 12 },
	{ "onmouseout", P_EV_BASE + 13, P_EV_BASE + 13 },
	{ "onfocus", P_EV_BASE + 14, P_EV_BASE + 14 },
	{ "onblur", P_EV_BASE + 15, P_EV_BASE + 15 },
};

struct mdef {
	const char *name;
	JSCFunction *fn;
	int len;
};

static const struct mdef node_methods[] = {
	{ "appendChild", m_append_child, 1 },
	{ "insertBefore", m_insert_before, 2 },
	{ "removeChild", m_remove_child, 1 },
	{ "replaceChild", m_replace_child, 2 },
	{ "remove", m_remove, 0 },
	{ "contains", m_contains, 1 },
	{ "hasChildNodes", m_has_child_nodes, 0 },
	{ "getAttribute", m_get_attribute, 1 },
	{ "setAttribute", m_set_attribute, 2 },
	{ "removeAttribute", m_remove_attribute, 1 },
	{ "hasAttribute", m_has_attribute, 1 },
	{ "getElementsByTagName", m_get_by_tag, 1 },
	{ "getElementsByClassName", m_get_by_class, 1 },
	{ "querySelector", m_query_sel, 1 },
	{ "querySelectorAll", m_query_all, 1 },
	{ "addEventListener", m_add_listener, 2 },
	{ "removeEventListener", m_remove_listener, 2 },
	{ "dispatchEvent", m_dispatch, 1 },
	{ "click", m_click, 0 },
	{ "append", m_append, 1 },
	{ "prepend", m_prepend, 1 },
	{ "getElementById", m_get_by_id, 1 },
	{ "createElement", m_create_element, 1 },
	{ "createTextNode", m_create_text, 1 },
	{ "createDocumentFragment", m_create_fragment, 0 },
	{ "write", m_write, 1 },
	{ "writeln", m_write, 1 },
	{ "focus", m_noop, 0 },
	{ "blur", m_noop, 0 },
	{ "scrollIntoView", m_noop, 0 },
	{ "getBoundingClientRect", m_rect, 0 },
};

static void def_accessor(JSContext *c, JSValue proto, const char *name,
			 int gmagic, int smagic)
{
	JSAtom a = JS_NewAtom(c, name);
	if (a == JS_ATOM_NULL)
		return;
	JSValue g = JS_NewCFunctionMagic(c, node_getter, name, 0,
					 JS_CFUNC_generic_magic, gmagic);
	JSValue s = smagic >= 0 ?
		    JS_NewCFunctionMagic(c, node_setter, name, 1,
					 JS_CFUNC_generic_magic, smagic) :
		    JS_UNDEFINED;
	JS_DefinePropertyGetSet(c, proto, a, g, s, JS_PROP_C_W_E);
	JS_FreeAtom(c, a);
}

static int bind_protos(void)
{
	proto_node = JS_NewObject(ctx);
	if (JS_IsException(proto_node))
		return 0;
	for (size_t i = 0; i < sizeof(node_methods) / sizeof(node_methods[0]); i++)
		JS_SetPropertyStr(ctx, proto_node, node_methods[i].name,
				  JS_NewCFunction(ctx, node_methods[i].fn,
						  node_methods[i].name,
						  node_methods[i].len));
	for (size_t i = 0; i < sizeof(node_props) / sizeof(node_props[0]); i++)
		def_accessor(ctx, proto_node, node_props[i].name,
			     node_props[i].gmagic, node_props[i].smagic);

	proto_style = JS_NewObject(ctx);
	if (JS_IsException(proto_style))
		return 0;
	for (int i = 0; i < N_STYLE; i++) {
		JSAtom a = JS_NewAtom(ctx, style_css[i]);
		if (a == JS_ATOM_NULL)
			continue;
		JSValue g = JS_NewCFunctionMagic(ctx, style_get, style_css[i], 0,
						 JS_CFUNC_generic_magic, i);
		JSValue s = JS_NewCFunctionMagic(ctx, style_set, style_css[i], 1,
						 JS_CFUNC_generic_magic, i);
		JS_DefinePropertyGetSet(ctx, proto_style, a, g, s, JS_PROP_C_W_E);
		JS_FreeAtom(ctx, a);
	}

	proto_classlist = JS_NewObject(ctx);
	if (JS_IsException(proto_classlist))
		return 0;
	JS_SetPropertyStr(ctx, proto_classlist, "add",
			  JS_NewCFunction(ctx, cl_add, "add", 1));
	JS_SetPropertyStr(ctx, proto_classlist, "remove",
			  JS_NewCFunction(ctx, cl_remove, "remove", 1));
	JS_SetPropertyStr(ctx, proto_classlist, "contains",
			  JS_NewCFunction(ctx, cl_contains, "contains", 1));
	JS_SetPropertyStr(ctx, proto_classlist, "toggle",
			  JS_NewCFunction(ctx, cl_toggle, "toggle", 1));

	proto_ls = JS_NewObject(ctx);
	if (JS_IsException(proto_ls))
		return 0;
	JS_SetPropertyStr(ctx, proto_ls, "getItem",
			  JS_NewCFunction(ctx, ls_get, "getItem", 1));
	JS_SetPropertyStr(ctx, proto_ls, "setItem",
			  JS_NewCFunction(ctx, ls_set, "setItem", 2));
	JS_SetPropertyStr(ctx, proto_ls, "removeItem",
			  JS_NewCFunction(ctx, ls_remove, "removeItem", 1));
	JS_SetPropertyStr(ctx, proto_ls, "clear",
			  JS_NewCFunction(ctx, ls_clear, "clear", 0));
	return 1;
}

static JSValue perf_now(JSContext *c, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	(void)c; (void)this_val; (void)argc; (void)argv;
	return JS_NewFloat64(c, (double)(now_ms() - page_t0));
}

static int bind_globals(void)
{
	JSValue g = JS_GetGlobalObject(ctx);
	if (JS_IsException(g))
		return 0;
	JS_SetPropertyStr(ctx, g, "window", JS_DupValue(ctx, g));
	JS_SetPropertyStr(ctx, g, "self", JS_DupValue(ctx, g));
	JS_SetPropertyStr(ctx, g, "top", JS_DupValue(ctx, g));
	JS_SetPropertyStr(ctx, g, "parent", JS_DupValue(ctx, g));

	JSValue loc = JS_NewObject(ctx);
	static const char *loc_names[7] = { "href", "host", "hostname",
					    "pathname", "protocol", "search",
					    "hash" };
	for (int i = 0; i < 7; i++) {
		JSAtom a = JS_NewAtom(ctx, loc_names[i]);
		if (a == JS_ATOM_NULL)
			continue;
		JSValue gg = JS_NewCFunctionMagic(ctx, loc_get, loc_names[i], 0,
						  JS_CFUNC_generic_magic, i);
		JSValue ss = i == 0 ?
			     JS_NewCFunctionMagic(ctx, loc_set, loc_names[i], 1,
						  JS_CFUNC_generic_magic, i) :
			     JS_UNDEFINED;
		JS_DefinePropertyGetSet(ctx, loc, a, gg, ss, JS_PROP_C_W_E);
		JS_FreeAtom(ctx, a);
	}
	JS_SetPropertyStr(ctx, loc, "assign",
			  JS_NewCFunction(ctx, loc_assign, "assign", 1));
	JS_SetPropertyStr(ctx, loc, "replace",
			  JS_NewCFunction(ctx, loc_assign, "replace", 1));
	JS_SetPropertyStr(ctx, loc, "reload",
			  JS_NewCFunction(ctx, loc_reload, "reload", 0));
	JS_SetPropertyStr(ctx, g, "location", JS_DupValue(ctx, loc));

	JSValue doc = wrap_node(ctx, dom_root);
	JS_SetPropertyStr(ctx, doc, "location", JS_DupValue(ctx, loc));
	JS_SetPropertyStr(ctx, doc, "defaultView", JS_DupValue(ctx, g));
	JS_SetPropertyStr(ctx, g, "document", doc);
	JS_FreeValue(ctx, loc);

	JSValue nav = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, nav, "userAgent",
			  JS_NewString(ctx, "Mozilla/5.0 (Linux; NovaLinux) "
					      "NovaBrowser/1.8 (QuickJS)"));
	JS_SetPropertyStr(ctx, nav, "platform", JS_NewString(ctx, "Linux arm64"));
	JS_SetPropertyStr(ctx, nav, "language", JS_NewString(ctx, "en-US"));
	JS_SetPropertyStr(ctx, nav, "onLine", JS_TRUE);
	JS_SetPropertyStr(ctx, nav, "maxTouchPoints", JS_NewInt32(ctx, 5));
	JS_SetPropertyStr(ctx, g, "navigator", nav);

	JSValue scr = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, scr, "width", JS_NewInt32(ctx, 360));
	JS_SetPropertyStr(ctx, scr, "height", JS_NewInt32(ctx, 780));
	JS_SetPropertyStr(ctx, g, "screen", scr);

	JSValue con = JS_NewObject(ctx);
	static const char *con_names[5] = { "log", "info", "warn", "error", "debug" };
	for (int i = 0; i < 5; i++)
		JS_SetPropertyStr(ctx, con, con_names[i],
				  JS_NewCFunctionMagic(ctx, js_console,
						       con_names[i], 1,
						       JS_CFUNC_generic_magic, i));
	JS_SetPropertyStr(ctx, g, "console", con);

	JSValue hist = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, hist, "length", JS_NewInt32(ctx, 0));
	JS_SetPropertyStr(ctx, hist, "back",
			  JS_NewCFunction(ctx, m_noop, "back", 0));
	JS_SetPropertyStr(ctx, hist, "forward",
			  JS_NewCFunction(ctx, m_noop, "forward", 0));
	JS_SetPropertyStr(ctx, hist, "pushState",
			  JS_NewCFunction(ctx, m_noop, "pushState", 3));
	JS_SetPropertyStr(ctx, hist, "replaceState",
			  JS_NewCFunction(ctx, m_noop, "replaceState", 3));
	JS_SetPropertyStr(ctx, g, "history", hist);

	JSValue perf = JS_NewObject(ctx);
	JS_SetPropertyStr(ctx, perf, "now",
			  JS_NewCFunction(ctx, perf_now, "now", 0));
	JS_SetPropertyStr(ctx, g, "performance", perf);

	JS_SetPropertyStr(ctx, g, "localStorage", make_storage());
	JS_SetPropertyStr(ctx, g, "sessionStorage", make_storage());

	JS_SetPropertyStr(ctx, g, "addEventListener",
			  JS_NewCFunction(ctx, m_add_listener, "addEventListener", 2));
	JS_SetPropertyStr(ctx, g, "removeEventListener",
			  JS_NewCFunction(ctx, m_remove_listener, "removeEventListener", 2));
	JS_SetPropertyStr(ctx, g, "dispatchEvent",
			  JS_NewCFunction(ctx, m_dispatch, "dispatchEvent", 1));
	JS_SetPropertyStr(ctx, g, "alert",
			  JS_NewCFunction(ctx, js_alert, "alert", 1));
	JS_SetPropertyStr(ctx, g, "confirm",
			  JS_NewCFunction(ctx, js_confirm, "confirm", 1));
	JS_SetPropertyStr(ctx, g, "prompt",
			  JS_NewCFunction(ctx, js_prompt, "prompt", 2));
	JS_SetPropertyStr(ctx, g, "setTimeout",			  JS_NewCFunctionMagic(ctx, js_timer_add, "setTimeout",
					       1, JS_CFUNC_generic_magic, 0));
	JS_SetPropertyStr(ctx, g, "setInterval",
			  JS_NewCFunctionMagic(ctx, js_timer_add, "setInterval",
					       1, JS_CFUNC_generic_magic, 1));
	JS_SetPropertyStr(ctx, g, "clearTimeout",
			  JS_NewCFunction(ctx, js_timer_clear, "clearTimeout", 1));
	JS_SetPropertyStr(ctx, g, "clearInterval",
			  JS_NewCFunction(ctx, js_timer_clear, "clearInterval", 1));
	JS_SetPropertyStr(ctx, g, "requestAnimationFrame",
			  JS_NewCFunctionMagic(ctx, js_timer_add, "requestAnimationFrame",
					       1, JS_CFUNC_generic_magic, 0));
	JS_SetPropertyStr(ctx, g, "cancelAnimationFrame",
			  JS_NewCFunction(ctx, js_timer_clear, "cancelAnimationFrame", 1));

	JS_SetPropertyStr(ctx, g, "innerWidth", JS_NewInt32(ctx, 360));
	JS_SetPropertyStr(ctx, g, "innerHeight", JS_NewInt32(ctx, 780));
	JS_SetPropertyStr(ctx, g, "outerWidth", JS_NewInt32(ctx, 360));
	JS_SetPropertyStr(ctx, g, "outerHeight", JS_NewInt32(ctx, 780));
	JS_SetPropertyStr(ctx, g, "devicePixelRatio", JS_NewInt32(ctx, 3));
	JS_SetPropertyStr(ctx, g, "pageXOffset", JS_NewInt32(ctx, 0));
	JS_SetPropertyStr(ctx, g, "pageYOffset", JS_NewInt32(ctx, 0));

	for (size_t i = 0; i < sizeof(node_props) / sizeof(node_props[0]); i++)
		if (node_props[i].gmagic >= P_EV_BASE)
			def_accessor(ctx, g, node_props[i].name,
				     node_props[i].gmagic, node_props[i].smagic);

	JS_FreeValue(ctx, g);
	return 1;
}
/* ---------------- page lifecycle ---------------- */

static int64_t js_deadline;
static int protos_bound;

static int js_interrupt(JSContext *c, void *opaque)
{
	(void)c; (void)opaque;
	return now_ms() > js_deadline;
}

static int build_dom(const char *html, int len, struct script_ref *scripts,
		     int *nscripts)
{
	dom_root = mk_node(N_DOC, NULL);
	dom_html = mk_node(N_ELEM, "html");
	dom_head = mk_node(N_ELEM, "head");
	dom_body = mk_node(N_ELEM, "body");
	if (!dom_root || !dom_html || !dom_head || !dom_body)
		return 0;
	append(dom_root, dom_html);
	append(dom_html, dom_head);
	append(dom_html, dom_body);
	struct parser ps;
	memset(&ps, 0, sizeof(ps));
	ps.full = 1;
	ps.scripts = scripts;
	parse_html(dom_body, html, (size_t)len, &ps);
	*nscripts = ps.nscripts;
	return 1;
}

static Node *find_anchor(Node *n, int *cnt, int idx)
{
	for (Node *c = n->first; c; c = c->next) {
		if (c->type == N_ELEM && !strcmp(c->tag, "a")) {
			const char *h = attr_get(c, "href");
			if (h && h[0] && (*cnt)++ == idx)
				return c;
		}
		Node *r = find_anchor(c, cnt, idx);
		if (r)
			return r;
	}
	return NULL;
}

static void run_scripts(struct script_ref *scripts, int n)
{
	int logged_src = 0;
	for (int i = 0; i < n; i++) {
		Node *sn = scripts[i].node;
		if (!sn)
			continue;
		if (scripts[i].has_src) {
			if (!logged_src) {
				js_host_log("[js] external <script src> is not supported");
				logged_src = 1;
			}
			continue;
		}
		const char *type = attr_get(sn, "type");
		if (type && strstr(type, "json"))
			continue;
		struct sbuf b = { NULL, 0, 0 };
		text_dump(sn, &b);
		if (b.n <= 0)
			continue;
		char *src = malloc(b.n + 1);
		if (!src)
			continue;
		struct sbuf w = { src, 0, b.n };
		text_dump(sn, &w);
		src[b.n] = 0;
		int flags = (type && strstr(type, "module")) ?
			    JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL;
		js_deadline = now_ms() + JS_RUN_LIMIT_MS;
		JSValue v = JS_Eval(ctx, src, (size_t)b.n, "<inline>", flags);
		if (JS_IsException(v))
			log_js_error("script");
		JS_FreeValue(ctx, v);
		free(src);
	}
}

int js_page_load(const char *html, int len, const char *url)
{
	js_page_close();
	if (!html || len <= 0)
		return 0;
	snprintf(page_url, sizeof(page_url), "%s", url ? url : "");
	nav_set = 0;
	cookie_jar[0] = 0;
	page_t0 = now_ms();
	if (!rt) {
		rt = JS_NewRuntime();
		if (!rt)
			return 0;
		JS_SetMemoryLimit(rt, JS_MEM_LIMIT);
		JS_SetMaxStackSize(rt, JS_STACK_SIZE);
		JS_SetInterruptHandler(rt, js_interrupt, NULL);
		node_class = JS_NewClassID(rt, &node_class);
		JSClassDef def;
		memset(&def, 0, sizeof(def));
		def.class_name = "Node";
		if (JS_NewClass(rt, node_class, &def) < 0) {
			JS_FreeRuntime(rt);
			rt = NULL;
			return 0;
		}
	}
	struct script_ref scripts[MAX_SCRIPTS];
	int nscripts = 0;
	text_bytes = 0;
	dom_dirty = 0;
	if (!build_dom(html, len, scripts, &nscripts)) {
		js_page_close();
		return 0;
	}
	ctx = JS_NewContext(rt);
	if (!ctx) {
		js_page_close();
		return 0;
	}
	if (!bind_protos() || !bind_globals()) {
		js_page_close();
		return 0;
	}
	protos_bound = 1;
	run_scripts(scripts, nscripts);
	if (dom_root->nh > 0) {
		js_deadline = now_ms() + JS_RUN_LIMIT_MS;
		dispatch_event(dom_root, "DOMContentLoaded", JS_UNDEFINED);
		dispatch_event(dom_root, "load", JS_UNDEFINED);
	}
	page_ok = 1;
	dom_dirty = 0;
	return 1;
}

int js_page_serialize(char *out, int cap)
{
	if (!out || cap <= 1)
		return 0;
	out[0] = 0;
	if (!dom_root)
		return 0;
	struct sbuf b = { out, 0, cap - 1 };
	ser_node(dom_root, &b, 0);
	int n = b.n < cap - 1 ? b.n : cap - 1;
	out[n] = 0;
	return n;
}

void js_page_close(void)
{
	page_ok = 0;
	dom_dirty = 0;
	if (dom_root) {
		/* detached nodes (orphans) first */
		Node *snap[MAX_ORPHANS];
		int ns = norphans;
		if (ns > MAX_ORPHANS)
			ns = MAX_ORPHANS;
		memcpy(snap, orphans, ns * sizeof(Node *));
		for (int i = 0; i < ns; i++)
			if (snap[i])
				snap[i]->orphan_idx = -1;
		norphans = 0;
		for (int i = 0; i < ns; i++)
			if (snap[i] && !snap[i]->parent)
				free_tree(snap[i]);
		free_tree(dom_root);
		dom_root = NULL;
		dom_html = dom_head = dom_body = NULL;
	}
	norphans = 0;
	for (int i = 0; i < MAX_TIMERS; i++)
		if (timers[i].used) {
			if (ctx)
				JS_FreeValue(ctx, timers[i].fn);
			timers[i].used = 0;
		}
	if (ctx) {
		if (protos_bound) {
			JS_FreeValue(ctx, proto_node);
			JS_FreeValue(ctx, proto_style);
			JS_FreeValue(ctx, proto_classlist);
			JS_FreeValue(ctx, proto_ls);
			protos_bound = 0;
		}
		JS_FreeContext(ctx);
		ctx = NULL;
	}
	nav_set = 0;
	host_redraw = 0;
}

/* ---------------- main loop / navigation ---------------- */

int js_tick(void)
{
	if (!ctx || !page_ok)
		return 0;
	int64_t t = now_ms();
	for (int i = 0; i < MAX_TIMERS; i++) {
		if (!timers[i].used || timers[i].due > t)
			continue;
		JSValue fn = JS_DupValue(ctx, timers[i].fn);
		if (timers[i].interval) {
			timers[i].due = t + timers[i].period;
		} else {
			JS_FreeValue(ctx, timers[i].fn);
			timers[i].used = 0;
		}
		js_deadline = t + JS_RUN_LIMIT_MS;
		JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
		JS_FreeValue(ctx, fn);
		if (JS_IsException(r))
			log_js_error("timer");
		JS_FreeValue(ctx, r);
	}
	int changed = 0;
	if (dom_dirty) {
		dom_dirty = 0;
		changed = 1;
	}
	if (host_redraw) {
		host_redraw = 0;
		changed |= 2;
	}
	return changed;
}

int js_click_link(int idx, const char *url)
{
	(void)url;
	if (!ctx || !page_ok || !dom_body)
		return 0;
	int cnt = 0;
	Node *a = find_anchor(dom_body, &cnt, idx);
	if (!a)
		return 0;
	js_deadline = now_ms() + JS_RUN_LIMIT_MS;
	return dispatch_event(a, "click", JS_UNDEFINED);
}

const char *js_take_nav(void)
{
	if (!nav_set)
		return NULL;
	nav_set = 0;
	return nav_pending;
}

