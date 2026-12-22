/* Host unit tests for nova-copypaste (no device/DRM needed):
 *   gcc -O1 -I tools/ui-kit tools/ui-kit/test_copypaste.c
 *       tools/ui-kit/nova-copypaste.c tools/ui-kit/nova-copypaste-ui.c
 *       tools/ui-kit/nova-clipboard.c -o /tmp/test_copypaste
 *   /tmp/test_copypaste
 */
#include "nova-copypaste.h"
#include "nova-clipboard.h"
#include "nova-ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Minimal UI stubs so the toolbar geometry/draw + hit-test helpers can be
 * exercised on the host without DRM/fonts. */
int nv_textw(int s, const char *str)
{
	(void)s;
	return (int)strlen(str) * 10;
}
void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	(void)x; (void)y; (void)s; (void)rgb; (void)str;
}
void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
	(void)x; (void)y; (void)w; (void)h; (void)r; (void)rgb;
}
void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
	(void)x; (void)y; (void)w; (void)h; (void)r; (void)t; (void)rgb;
}
void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	(void)x; (void)y; (void)w; (void)h; (void)rgb;
}

static int fails, checks;
#define CHECK(cond, msg) do { \
	checks++; \
	if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); fails++; } \
	else printf("ok:   %s\n", msg); \
} while (0)

static void set_text(char *buf, size_t *len, size_t cap, const char *s)
{
	snprintf(buf, cap, "%s", s);
	*len = strlen(buf);
}

int main(void)
{
	char dir[128];
	struct nv_cp_sel sel;
	struct nv_cp_toolbar tb;
	struct nv_cp_toolbar_spec spec;
	const char *vi = "Xin chào thế giới";
	char buf[256], out[256];
	size_t len;
	size_t off_chao = (size_t)(strstr(vi, "chào") - vi);
	size_t off_the = (size_t)(strstr(vi, "thế") - vi);

	snprintf(dir, sizeof(dir), "/tmp/nova-cp-test-%ld", (long)getpid());
	mkdir(dir, 0700);
	setenv("NOVA_STATE_DIR", dir, 1);
	nv_clip_clear();

	/* UTF-8 boundaries and word/line selection. */
	CHECK(nv_cp_utf8_next(vi, strlen(vi), 0) == 1, "utf8 next ascii");
	CHECK(nv_cp_utf8_prev(vi, strlen(vi), off_chao + 1) == off_chao,
	      "utf8 prev lands on start of 'chào'");
	nv_cp_reset(&sel);
	CHECK(nv_cp_select_word(&sel, vi, strlen(vi), off_chao + 1) == 1 &&
	      nv_cp_has_selection(&sel), "select word in Vietnamese text");
	{
		size_t s, e;
		nv_cp_range(&sel, &s, &e);
		CHECK(s == off_chao && e == off_chao + strlen("chào"),
		      "word bounds exactly cover 'chào'");
	}
	CHECK(nv_cp_select_word(&sel, vi, strlen(vi), 3) == 0 &&
	      !nv_cp_has_selection(&sel), "whitespace does not select a word");
	CHECK(nv_cp_select_word_or_line(&sel, vi, strlen(vi), 3) == 1,
	      "word_or_line falls back to line");
	{
		size_t s, e;
		nv_cp_range(&sel, &s, &e);
		CHECK(s == 0 && e == strlen(vi), "line fallback selects whole single line");
	}
	CHECK(nv_cp_select_all(&sel, strlen(vi)) == 1, "select all");
	CHECK(nv_cp_extend(&sel, off_the, strlen(vi)) == 1, "extend keeps anchor");
	nv_cp_collapse(&sel, off_the);
	CHECK(!nv_cp_has_selection(&sel) && sel.focus == off_the, "collapse sets caret");

	/* Multi-line line bounds. */
	{
		const char *multi = "alpha\nbeta gamma\nomega";
		size_t s, e;
		nv_cp_line_bounds(multi, strlen(multi),
				  (size_t)(strstr(multi, "gamma") - multi), &s, &e);
		CHECK(s == 6 && e == 16, "line bounds for middle line");
		nv_cp_select_line(&sel, multi, strlen(multi), 12);
		nv_cp_range(&sel, &s, &e);
		CHECK(s == 6 && e == 16, "select_line selects middle line");
	}

	/* Copy / cut / paste through the shared OS clipboard. */
	set_text(buf, &len, sizeof(buf), vi);
	nv_cp_select_word(&sel, buf, len, off_chao);
	CHECK(nv_cp_copy(&sel, buf, len) == 5, "copy selected 'chào'");
	CHECK(nv_cp_has_text(), "clipboard reports text after copy");
	CHECK(nv_cp_selected_text(&sel, buf, len, out, sizeof(out)) == 5 &&
	      strcmp(out, "chào") == 0, "selected_text returns UTF-8 word");
	CHECK(nv_cp_cut(&sel, buf, &len) == 5, "cut selected word");
	CHECK(strcmp(buf, "Xin  thế giới") == 0 && len == strlen(buf),
	      "cut removes range and collapses caret");
	nv_cp_collapse(&sel, 0);
	CHECK(nv_cp_paste(&sel, buf, &len, sizeof(buf), 0) == 5, "paste at caret starts");
	CHECK(strcmp(buf, "chàoXin  thế giới") == 0 && sel.focus == 5,
	      "paste inserts at caret and moves caret");
	/* Replace a selection with the clipboard. */
	nv_cp_select_range(&sel, 5, 8, len); /* Xin */
	CHECK(nv_cp_apply(&sel, NV_CP_ACTION_PASTE, buf, &len, sizeof(buf), 0) == 5 &&
	      strcmp(buf, "chàochào  thế giới") == 0,
	      "paste replaces active selection");
	/* Copy whole line fallback + apply select all + copy. */
	nv_cp_select_all(&sel, len);
	CHECK(nv_cp_apply(&sel, NV_CP_ACTION_SELECT_ALL, buf, &len, sizeof(buf), 0) == (int)len,
	      "apply select all returns length");
	CHECK(nv_clip_latest_text(out, sizeof(out)) && strcmp(out, "chào") == 0,
	      "clipboard still holds latest copied/selected word");

	/* Sanitisation: CRLF, tabs, controls, zero-width, single-line trim. */
	{
		const char *dirty = "  Xin\r\nchào\tthế\u200b giới\x01  ";
		int n = nv_cp_sanitize(dirty, strlen(dirty), out, sizeof(out), 1);
		CHECK(n > 0 && strcmp(out, "  Xin\nchào thế giới  ") == 0,
		      "multiline sanitize keeps LF, tabs->spaces, drops controls/ZWSP");
		n = nv_cp_sanitize(dirty, strlen(dirty), out, sizeof(out), 0);
		CHECK(n > 0 && strcmp(out, "Xin chào thế giới") == 0,
		      "single-line sanitize collapses breaks and trims");
		/* Truncation never emits a split UTF-8 sequence. */
		n = nv_cp_sanitize("chào", 5, out, 4, 0);
		CHECK(n == 2 && strcmp(out, "ch") == 0,
		      "sanitize truncates before incomplete UTF-8 char");
	}

	/* paste_text sanitizes newest clipboard text. */
	set_text(buf, &len, sizeof(buf), "Xin chào thế giới");
	CHECK(nv_cp_copy_text(buf, len) == (int)len, "copy_text wrapper");
	CHECK(nv_cp_paste_text(out, sizeof(out), 1) == (int)len &&
	      strcmp(out, "Xin chào thế giới") == 0, "paste_text round trip");

	/* Buffer capacity and deletion. */
	set_text(buf, &len, sizeof(buf), "abcdef");
	nv_cp_select_range(&sel, 1, 3, len);
	CHECK(nv_cp_delete(&sel, buf, &len) == 2 && strcmp(buf, "adef") == 0 &&
	      sel.focus == 1, "delete removes range");
	nv_cp_collapse(&sel, len);
	{
		char small[6];
		size_t slen;
		set_text(small, &slen, sizeof(small), "abc");
		nv_cp_select_all(&sel, slen);
		int r = nv_cp_replace(&sel, small, &slen, sizeof(small), "123456", 6, 0);
		CHECK(r == 5 && strcmp(small, "12345") == 0 && slen == 5,
		      "replace respects buffer capacity");
	}

	/* Toolbar planning: above/below, clamp, actions, hit-test. */
	nv_cp_toolbar_spec_default(&spec);
	CHECK(nv_cp_toolbar_plan(&tb, &spec, 200, 400, 300, 40, 1080, 2340,
				 100, 1400, 1, 1, 1) == 1 &&
	      tb.visible && tb.count == 4 &&
	      tb.y + tb.h <= 400 - spec.gap && tb.x >= spec.margin &&
	      tb.x + tb.w <= 1080 - spec.margin, "toolbar placed above selection");
	CHECK(nv_cp_toolbar_hit(&tb, tb.x + tb.pad_x + 5, tb.y + 5) == NV_CP_ACTION_COPY,
	      "toolbar hit selects Copy");
	CHECK(nv_cp_toolbar_hit(&tb, tb.x + tb.pad_x + tb.item_w + 5, tb.y + 5) ==
	      NV_CP_ACTION_CUT, "toolbar hit selects Cut");
	nv_cp_toolbar_draw(&tb, 2);
	nv_cp_toolbar_plan(&tb, &spec, 200, 420, 300, 40, 1080, 2340,
			   100, 1400, 1, 0, 0);
	CHECK(tb.count == 2 && tb.actions[0] == NV_CP_ACTION_COPY &&
	      tb.actions[1] == NV_CP_ACTION_SELECT_ALL,
	      "read-only selection offers Copy + Select All only");
	nv_cp_toolbar_plan(&tb, &spec, 10, 110, 100, 20, 1080, 2340,
			   100, 300, 0, 1, 1);
	CHECK(tb.visible && tb.actions[0] == NV_CP_ACTION_PASTE &&
	      tb.actions[1] == NV_CP_ACTION_SELECT_ALL,
	      "empty editable field offers Paste + Select All");
	CHECK(nv_cp_toolbar_plan(&tb, &spec, 10, 10, 20, 10, 320, 200,
				 0, 60, 1, 1, 1) == 0 &&
	      !tb.visible, "toolbar hidden when no vertical room");

	/* UI hit-test helper with fake 10px-per-byte font. */
	CHECK(nv_cp_hit_offset("abcd", 4, 16, 2) == 2, "hit_offset picks nearest column");
	CHECK(nv_cp_hit_offset("abcd", 4, 0, 2) == 0, "hit_offset at left edge");
	CHECK(nv_cp_hit_offset("abcd", 4, 999, 2) == 4, "hit_offset past right edge");
	CHECK(nv_cp_text_width("chào", 5, 2) == 50, "text_width stub prefix");

	nv_clip_clear();
	rmdir(dir);
	printf(fails ? "%d/%d TEST(S) FAILED\n" : "ALL %d TESTS PASSED\n",
	       fails ? fails : checks, checks);
	return fails ? 1 : 0;
}
