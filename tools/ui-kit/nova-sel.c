/* Runtime bridge to the Rust selection/clipboard engine (see nova-sel.h). */
#include "nova-sel.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "nova-clipboard.h"

/* Linking the engine statically (musl images cannot dlopen a Rust cdylib)
 * defines NOVA_SEL_STATIC and provides the symbols at link time. */
#ifdef NOVA_SEL_STATIC
#include "nova_selection_ffi.h"
#endif

typedef int (*fn_word_bounds)(const char *, size_t, size_t, size_t *, size_t *);
typedef int (*fn_para_bounds)(void *, const char *, size_t, size_t, size_t *,
			      size_t *);
typedef int (*fn_copy_range)(void *, const char *, size_t, size_t *);

/* The engine keeps its selection state in an opaque handle; the wrapper uses
 * one process-wide instance with an explicit range so callers stay simple. */
static void *g_sel;
static fn_word_bounds p_word_bounds;
static fn_para_bounds p_para_bounds;
static void *(*p_new)(void);
static void (*p_free)(void *);
static int (*p_select)(void *, const char *, size_t, size_t, size_t);
static int (*p_copy)(const void *, const char *, size_t);
static int (*p_has_text)(void);
static int (*p_paste)(char *, size_t, int);
static int (*p_range)(const void *, size_t *, size_t *);
static int g_probed;

static void *open_engine(void)
{
	static const char *const names[] = {
		"libnova_selection.so",
		"libnova_selection.so.1",
		NULL,
	};
	const char *env = getenv("NOVA_SEL_LIB");
	if (env && env[0])
		return dlopen(env, RTLD_NOW);
	for (int i = 0; names[i]; i++) {
		void *h = dlopen(names[i], RTLD_NOW);
		if (h)
			return h;
	}
	return NULL;
}

static void probe(void)
{
	if (g_probed)
		return;
	g_probed = 1;
#ifdef NOVA_SEL_STATIC
	p_new = nvsel_new;
	p_free = nvsel_free;
	p_select = nvsel_select;
	p_copy = nvsel_copy;
	p_has_text = nvsel_clip_has_text;
	p_paste = nvsel_paste;
	p_range = nvsel_range;
	p_word_bounds = nvsel_word_bounds;
	p_para_bounds = nvsel_select_paragraph;
	g_sel = p_new();
	return;
#endif
	void *h = open_engine();
	if (!h)
		return;
	p_new = (void *(*)(void))dlsym(h, "nvsel_new");
	p_free = (void (*)(void *))dlsym(h, "nvsel_free");
	p_select = (int (*)(void *, const char *, size_t, size_t, size_t))
		dlsym(h, "nvsel_select");
	p_copy = (int (*)(const void *, const char *, size_t))dlsym(h, "nvsel_copy");
	p_has_text = (int (*)(void))dlsym(h, "nvsel_clip_has_text");
	p_paste = (int (*)(char *, size_t, int))dlsym(h, "nvsel_paste");
	p_range = (int (*)(const void *, size_t *, size_t *))dlsym(h, "nvsel_range");
	p_word_bounds = (fn_word_bounds)dlsym(h, "nvsel_word_bounds");
	p_para_bounds = (fn_para_bounds)dlsym(h, "nvsel_select_paragraph");
	if (!p_new || !p_free || !p_select || !p_copy || !p_has_text || !p_paste) {
		memset(&p_new, 0, sizeof(p_new));
		dlclose(h);
		return;
	}
	g_sel = p_new();
}

int nvs_engine_available(void)
{
	probe();
	return g_sel != NULL;
}

/* ---- word / paragraph bounds ------------------------------------------- */

static int ascii_word_char(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
	       (c >= 'a' && c <= 'z') || c == '_' || c == '\'' || c >= 0x80;
}

int nvs_word_bounds(const char *text, size_t len, size_t pos, size_t *start,
		    size_t *end)
{
	probe();
	if (!text)
		return 0;
	if (pos > len)
		pos = len;
	if (p_word_bounds && p_word_bounds(text, len, pos, start, end) == 1)
		return 1;
	/* Fallback: byte-wise word scan (good enough for ASCII identifiers). */
	size_t a = pos, b = pos;
	while (a > 0 && ascii_word_char((unsigned char)text[a - 1]))
		a--;
	while (b < len && ascii_word_char((unsigned char)text[b]))
		b++;
	if (a == b)
		return 0;
	if (start)
		*start = a;
	if (end)
		*end = b;
	return 1;
}

int nvs_para_bounds(const char *text, size_t len, size_t pos, size_t *start,
		    size_t *end)
{
	probe();
	if (!text)
		return 0;
	if (pos > len)
		pos = len;
	if (p_para_bounds && p_range && g_sel) {
		size_t a = 0, b = 0;
		/* nvsel_select_paragraph() moves the engine selection; nvsel_range()
		 * then reports the normalized byte range. */
		if (p_para_bounds(g_sel, text, len, pos, NULL, NULL) == 1 &&
		    p_range(g_sel, &a, &b) == 1) {
			if (start)
				*start = a;
			if (end)
				*end = b;
			return 1;
		}
	}
	size_t a = pos, b = pos;
	while (a > 0 && text[a - 1] != '\n')
		a--;
	while (b < len && text[b] != '\n')
		b++;
	if (start)
		*start = a;
	if (end)
		*end = b;
	return 1;
}

/* ---- clipboard ---------------------------------------------------------- */

int nvs_copy_range(const char *text, size_t start, size_t end)
{
	if (!text || end <= start)
		return 0;
	probe();
	if (g_sel && p_select && p_copy) {
		if (p_select(g_sel, text, strlen(text), start, end) == 0 &&
		    p_copy(g_sel, text, strlen(text)) == 1)
			return 1;
	}
	char *tmp = malloc((size_t)(end - start) + 1);
	if (!tmp)
		return 0;
	memcpy(tmp, text + start, end - start);
	tmp[end - start] = 0;
	int ok = nv_clip_add_text(tmp) == 0;
	free(tmp);
	return ok ? 1 : 0;
}

int nvs_clip_has_text(void)
{
	probe();
	if (p_has_text && p_has_text() == 1)
		return 1;
	char tmp[512];
	if (!nv_clip_latest_text(tmp, sizeof(tmp)))
		return 0;
	return tmp[0] != 0;
}

int nvs_paste(char *out, size_t cap, int multiline)
{
	if (!out || cap == 0)
		return 0;
	probe();
	if (p_paste) {
		int n = p_paste(out, cap, multiline);
		if (n > 0)
			return n;
	}
	char raw[NV_CLIP_TEXT_MAX + 1];
	if (!nv_clip_latest_text(raw, sizeof(raw)))
		return 0;
	size_t o = 0;
	for (size_t i = 0; raw[i] && o + 1 < cap; i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c == '\r')
			continue;
		if (c == '\n' && !multiline) {
			if (o && out[o - 1] != ' ')
				out[o++] = ' ';
			continue;
		}
		out[o++] = (char)c;
	}
	while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t'))
		o--;
	out[o] = 0;
	return (int)o;
}
