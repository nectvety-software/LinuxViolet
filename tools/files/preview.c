/* Host-side preview for nova-files.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas and dumps the
 * file UI to PPM, so the layout can be reviewed without the device.
 *
 * Build (from the repo root, on Linux/WSL):
 *   gcc -O1 -I tools/ui-kit -I tools/camera -o out/files-preview tools/files/preview.c -lm
 *   ./out/files-preview
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.h"
#include "nova-status.h"

#define PW 1080
#define PH 2340
#define MAXD 2340

static uint32_t canvas[MAXD][MAXD];
static struct nv_fb mock_fb = { .w = PW, .h = PH, .bpp = 32, .stride = PW * 4 };

const struct nv_fb *nv_fb(void) { return &mock_fb; }
void nv_present(void) {}
void nv_splash_draw(const char *title, const char *subtitle,
                    unsigned icon_cp, int percent)
{
	(void)title; (void)subtitle; (void)icon_cp; (void)percent;
}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > mock_fb.w) w = mock_fb.w - x;
	if (y + h > mock_fb.h) h = mock_fb.h - y;
	if (w <= 0 || h <= 0)
		return;
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++)
			canvas[y + j][x + i] = rgb;
}

static int misqrt(int v)
{
	int r = 0;
	while ((r + 1) * (r + 1) <= v)
		r++;
	return r;
}

/* [x0,x1) covered by row yy of a rounded rect */
static void mr_span(int yy, int x, int y, int w, int h, int r, int *x0, int *x1)
{
	(void)y;
	if (yy < 0 || yy >= h || w <= 0) {
		*x0 = *x1 = 0;
		return;
	}
	int ins = 0;
	if (yy < r) {
		int dy = r - yy - 1;
		ins = r - misqrt(r * r - dy * dy);
	} else if (yy >= h - r) {
		int dy = yy - (h - r);
		ins = r - misqrt(r * r - dy * dy);
	}
	*x0 = x + ins;
	*x1 = x + w - ins;
}

void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
	if (w <= 0 || h <= 0)
		return;
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	for (int yy = 0; yy < h; yy++) {
		int x0, x1;
		mr_span(yy, 0, 0, w, h, r, &x0, &x1);
		nv_fill(x + x0, y + yy, x1 - x0, 1, rgb);
	}
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
	if (w <= 0 || h <= 0 || t <= 0)
		return;
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	int ir = r - t > 0 ? r - t : 0;
	for (int yy = 0; yy < h; yy++) {
		int o0, o1;
		mr_span(yy, 0, 0, w, h, r, &o0, &o1);
		int i0, i1;
		mr_span(yy - t, 0, 0, w - 2 * t, h - 2 * t, ir, &i0, &i1);
		i0 += t;
		i1 += t;
		if (i1 <= i0) {
			nv_fill(x + o0, y + yy, o1 - o0, 1, rgb);
			continue;
		}
		nv_fill(x + o0, y + yy, i0 - o0, 1, rgb);
		nv_fill(x + i1, y + yy, o1 - i1, 1, rgb);
	}
}

#define STB_TRUETYPE_IMPLEMENTATION
#include "../ui-kit/preview-ttf.h"

/* Text is blended over whatever the app already painted, the way the device
 * does it, so a preview shows the same anti-aliased edges. */
void pv_blend(int x, int y, uint32_t rgb, int a)
{
	if (x < 0 || y < 0 || x >= mock_fb.w || y >= mock_fb.h)
		return;
	uint32_t bg = canvas[y][x];
	int r = (bg >> 16) & 255, g = (bg >> 8) & 255, b = bg & 255;
	int fr = (rgb >> 16) & 255, fg = (rgb >> 8) & 255, fb = rgb & 255;
	r += (fr - r) * a / 255;
	g += (fg - g) * a / 255;
	b += (fb - b) * a / 255;
	canvas[y][x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
	int x = (mock_fb.w - nv_textw(s, str)) / 2;
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
	int x = xr - nv_textw(s, str);
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
void nv_drain_input(void) {}
void nv_save_backdrop(void) {}
void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
	(void)cx; (void)cy; (void)size; (void)rgb; (void)cp;
}
uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
	if (t <= 0) return a;
	if (t >= 255) return b;
	int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
	int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
	int r = ar + (br - ar) * t / 255;
	int g = ag + (bg - ag) * t / 255;
	int bl = ab + (bb - ab) * t / 255;
	return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

/* nova-status.c (linked into this preview) reads the theme tokens and the
 * battery/network sysfs. Mock them with plausible host values. */
struct nv_theme_t nv_theme_state;
static const struct nv_theme_t preview_theme_dark = {
	.bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
	.surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
	.text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
	.accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
	.on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
	.success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c, .dark = 1
};
static const struct nv_theme_t preview_theme_light = {
	.bg = 0xf4f6f7, .surface = 0xffffff, .surface_hi = 0xeef2f4,
	.surface_lo = 0xe6ebee, .border = 0xcfd9e0, .divider = 0xdae2e8,
	.text = 0x151f29, .text2 = 0x53626e, .text3 = 0x83919c,
	.accent = 0x128f79, .accent_hi = 0x2bb095, .accent_soft = 0xd8efe9,
	.on_accent = 0xffffff, .danger = 0xd64040, .warn = 0xa87312,
	.success = 0x148a5d, .info = 0x0f7cc7, .scrim = 0xdfe6ea, .dark = 0
};
const struct nv_theme_t *nv_theme(void) { return &nv_theme_state; }
int nv_theme_is_dark(void) { return nv_theme_state.dark; }
void nv_theme_set_dark(int dark)
{
	nv_theme_state = dark ? preview_theme_dark : preview_theme_light;
}

int nv_read_int(const char *path, int def)
{
	if (strstr(path, "capacity")) return 87;
	if (strstr(path, "voltage_now")) return 4100000;
	if (strstr(path, "current_now")) return 500000;
	return def;
}

int nv_read_str(const char *path, char *buf, int len)
{
	if (!len) return -1;
	if (strstr(path, "status")) { snprintf(buf, len, "Discharging"); return 0; }
	if (strstr(path, "operstate")) { snprintf(buf, len, "up"); return 0; }
	buf[0] = 0;
	return -1;
}

/* The app is included into this translation unit so its static draw helpers
 * can be called directly. Its main() is renamed. */
#define main nova_files_main
#include "main.c"
#undef main

static void dump(const char *name)
{
	char path[256];
	snprintf(path, sizeof(path), "out/files-preview/%s", name);
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", PW, PH);
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			uint32_t v = canvas[y][x];
			unsigned char p[3] = { (unsigned char)(v >> 16),
					       (unsigned char)(v >> 8),
					       (unsigned char)v };
			fwrite(p, 1, 3, f);
		}
	fclose(f);
	printf("png-source: %s\n", path);
}

/* Host-only interaction test for the multi-select flow. Works in an isolated
 * /tmp directory so repository files are never modified. */
static int test_checks, test_fails;
#define CHECK(cond, msg) do { \
	test_checks++; \
	if (!(cond)) { \
		fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
		test_fails++; \
	} \
} while (0)

static void test_touch(const char *p)
{
	FILE *f = fopen(p, "wb");
	if (f) {
		fputs("nova-files select test\n", f);
		fclose(f);
	}
}

static int test_row_of(const char *name)
{
	for (int i = 0; i < nvis; i++)
		if (!strcmp(ents[vis[i]].name, name))
			return i;
	return -1;
}

static int test_pick_row(const char *name)
{
	int off = pick_has_up() ? 1 : 0;
	for (int i = 0; i < npick; i++)
		if (!strcmp(pick_list[i].name, name))
			return i + off;
	return -1;
}

static void test_sel_row(int i)
{
	tap(margin + dp(200), list_top() + dp(28) + i * row_pitch());
}

static void test_sel_action(int slot)
{
	tap(slot * (W() / SEL_SLOTS) + W() / (2 * SEL_SLOTS), nav_y() + dp(32));
}

static int test_select_flow(void)
{
	const char *base = "/tmp/nova-files-select-test";
	char cmd[512], p[512];
	snprintf(cmd, sizeof(cmd),
		 "rm -rf %s && mkdir -p %s/dst %s/folder", base, base, base);
	if (system(cmd) != 0)
		return 1;
	snprintf(p, sizeof(p), "%s/a.txt", base); test_touch(p);
	snprintf(p, sizeof(p), "%s/b.txt", base); test_touch(p);
	snprintf(p, sizeof(p), "%s/c.png", base); test_touch(p);
	snprintf(p, sizeof(p), "%s/folder/inside.txt", base); test_touch(p);

	nv_theme_set_dark(1);
	tab = TAB_FILES;
	filter = FILTER_ALL;
	show_hidden = 0;
	nfav = nrec = 0;
	snprintf(cwd, sizeof(cwd), "%s", base);
	sel_exit();
	mode = M_LIST;
	menu_page = 0;
	load_dir();
	CHECK(nvis == 5, "test directory has 5 entries");

	/* 3-dot menu -> "Chọn nhiều" */
	tap(more_btn_x() + dp(20), more_btn_y() + dp(20));
	CHECK(mode == M_MENU, "3-dot button opens menu");
	int mx, my, mw, mh;
	menu_rect(&mx, &my, &mw, &mh);
	tap(mx + dp(80), my + dp(8) + dp(22));
	CHECK(mode == M_LIST && sel_mode == 1, "menu opens multi-select");

	/* Tap files and a folder to select them */
	int ra = test_row_of("a.txt"), rb = test_row_of("b.txt");
	int rf = test_row_of("folder");
	CHECK(ra >= 0 && rb >= 0 && rf >= 0, "rows found by name");
	test_sel_row(ra);
	test_sel_row(rb);
	test_sel_row(rf);
	CHECK(sel_count == 3, "three items selected");
	CHECK(sel_flags[ra] && sel_flags[rb] && sel_flags[rf], "flags set");
	test_sel_row(rb);
	CHECK(sel_count == 2 && !sel_flags[rb], "tap toggles selection off");

	/* Select all / deselect all */
	tap(more_btn_x() + dp(20), more_btn_y() + dp(20));
	CHECK(sel_count == nvis, "select all");
	tap(more_btn_x() + dp(20), more_btn_y() + dp(20));
	CHECK(sel_mode == 0 && sel_count == 0, "deselect all exits mode");

	/* Batch copy into the shared clipboard */
	sel_enter();
	test_sel_row(test_row_of("a.txt"));
	test_sel_row(test_row_of("b.txt"));
	test_sel_action(0);
	static char paths[32768];
	int ci = nv_clip_latest_file_idx();
	CHECK(ci >= 0, "batch copy created clipboard entry");
	if (ci >= 0) {
		CHECK(nv_clip_paths(ci, paths, sizeof(paths)) == 0,
		      "clipboard paths readable");
		CHECK(strstr(paths, "/a.txt") && strstr(paths, "/b.txt"),
		      "clipboard holds both selected files");
	}
	CHECK(sel_mode == 1, "selection kept after copy");

	/* Batch move via the destination picker */
	sel_clear();
	test_sel_row(test_row_of("a.txt"));
	test_sel_action(1);
	CHECK(mode == M_PICK, "move opens destination picker");
	int lt, lb, by, bw, bh;
	pick_layout(&lt, &lb, &by, &bw, &bh);
	int pr = test_pick_row("dst");
	CHECK(pr >= 0, "destination folder listed");
	if (pr >= 0)
		tap(margin + dp(100), lt + dp(28) + pr * row_pitch());
	tap(margin + bw + dp(12) + bw / 2, by + bh / 2);
	snprintf(p, sizeof(p), "%s/dst/a.txt", base);
	CHECK(access(p, F_OK) == 0, "selected file moved to destination");
	snprintf(p, sizeof(p), "%s/a.txt", base);
	CHECK(access(p, F_OK) != 0, "source file removed after move");
	CHECK(sel_mode == 0 && mode == M_LIST, "selection exited after move");

	/* Batch archive of selected files/folder */
	sel_enter();
	test_sel_row(test_row_of("b.txt"));
	test_sel_row(test_row_of("c.png"));
	test_sel_action(2);
	snprintf(p, sizeof(p), "%s/selected.zip", base);
	CHECK(access(p, F_OK) == 0, "batch archive created");
	FILE *zf = popen("unzip -Z1 /tmp/nova-files-select-test/selected.zip", "r");
	char listing[1024] = "";
	if (zf) {
		if (fgets(listing, sizeof(listing), zf))
			while (fgets(p, sizeof(p) - strlen(listing) - 1, zf))
				strcat(listing, p);
		pclose(zf);
	}
	CHECK(strstr(listing, "b.txt") && strstr(listing, "c.png"),
	      "archive holds both selected files");
	CHECK(sel_mode == 0, "selection exited after archive");

	/* Batch delete with confirmation (slot 4: slot 3 is "Mã hoá") */
	sel_enter();
	test_sel_row(test_row_of("folder"));
	test_sel_row(test_row_of("selected.zip"));
	test_sel_action(4);
	CHECK(mode == M_CONFIRM, "delete asks for confirmation");
	int dw = W() - 2 * dp(30), dh = dp(190);
	int dx = dp(30), dy = (H() - dh) / 2;
	int dbw = (dw - dp(52)) / 2, dbh = dp(46);
	int dby = dy + dh - dbh - dp(18);
	tap(dx + dp(34) + dbw + dbw / 2, dby + dbh / 2);
	snprintf(p, sizeof(p), "%s/folder", base);
	CHECK(access(p, F_OK) != 0, "selected folder deleted");
	snprintf(p, sizeof(p), "%s/selected.zip", base);
	CHECK(access(p, F_OK) != 0, "selected archive deleted");
	snprintf(p, sizeof(p), "%s/dst/a.txt", base);
	CHECK(access(p, F_OK) == 0, "unselected file preserved");
	CHECK(sel_mode == 0 && mode == M_LIST, "selection exited after delete");

	/* Back gesture leaves selection mode without exiting the app */
	sel_enter();
	gesture(NV_GESTURE_BACK);
	CHECK(sel_mode == 0 && running == 1, "back exits selection, not app");

	printf("SELECT_TEST: %d/%d passed\n", test_checks - test_fails, test_checks);
	return test_fails ? 1 : 0;
}

/* End-to-end vault flow with the real host nova-vault binary (out/vault/
 * nova-vault): create → lock → tab card → passcode → encrypt → extract →
 * batch encrypt → remove. Everything lives under an isolated /tmp dir. */
static int test_vault_flow(void)
{
	const char *base = "/tmp/nova-files-vault-test";
	char cmd[700], p[700], vbin[600];
	int fails0 = test_fails;

	const char *envb = getenv("NOVA_VAULT_HOST_BIN");
	if (!envb || !*envb)
		envb = "out/vault/nova-vault";
	snprintf(vbin, sizeof(vbin), "%s", envb);
	if (access(vbin, X_OK) != 0) {
		fprintf(stderr, "vault test skipped: %s not built\n", vbin);
		return 0;
	}
	snprintf(cmd, sizeof(cmd),
		 "rm -rf %s && mkdir -p %s/files %s/vault %s/run", base, base, base, base);
	if (system(cmd) != 0)
		return 1;
	snprintf(p, sizeof(p), "%s/files/secret.txt", base); test_touch(p);
	snprintf(p, sizeof(p), "%s/files/keep.txt", base); test_touch(p);
	snprintf(p, sizeof(p), "%s/files/note2.txt", base); test_touch(p);
	setenv("NOVA_VAULT_BIN", vbin, 1);
	snprintf(p, sizeof(p), "%s/vault", base); setenv("NOVA_VAULT_DIR", p, 1);
	snprintf(p, sizeof(p), "%s/run", base); setenv("NOVA_VAULT_RUN", p, 1);
	/* no provider binary in the host test: the fingerprint gate is skipped */
	setenv("NOVA_FINGERPRINT_BIN", "/nonexistent/nova-fingerprint", 1);

	nv_theme_set_dark(1);
	nfav = nrec = 0;
	sel_exit();
	vault_pass = 0;
	vault_list_state = -1;
	vault_fp = 0;
	mode = M_LIST;
	running = 1;

	/* Fresh vault: INIT card */
	vault_status_at = -1000000;
	vault_poll(1);
	CHECK(vault_state == VS_INIT, "fresh vault reports INIT");

	/* `init` through the CLI (the shell Settings does this on device) */
	char *iargv[] = { (char *)vault_bin(), "init", NULL };
	CHECK(vault_run(iargv, "1234\n", NULL) == 0, "nova-vault init");
	vault_status_at = -1000000;
	vault_poll(1);
	CHECK(vault_state == VS_UNLOCKED && vault_n == 0, "vault unlocked after init");
	char *largv[] = { (char *)vault_bin(), "lock", NULL };
	CHECK(vault_run(largv, NULL, NULL) == 0, "nova-vault lock");
	vault_status_at = -1000000;
	vault_poll(1);
	CHECK(vault_state == VS_LOCKED, "vault locked");

	/* Vault tab, locked: state card + "Mở khoá" button → passcode page */
	tab = TAB_VAULT;
	scroll_px = 0;
	vault_gate(0, NULL);
	CHECK(vault_state == VS_LOCKED && mode == M_LIST && !vault_list_visible(),
	      "locked vault tab shows the card, not a prompt");
	int cx, cy, cw, ch, bw, bh;
	vault_card_geo(&cx, &cy, &cw, &ch, &bw, &bh);
	draw_list();
	tap(cx + dp(24) + bw / 2, cy + ch - bh - dp(20) + bh / 2);
	CHECK(mode == M_INPUT && inp_action == CTX_VAULT_PIN,
	      "Mở khoá button asks for the passcode");
	snprintf(inp_text, sizeof(inp_text), "0000");
	input_confirm();
	CHECK(mode == M_INPUT && vault_state == VS_LOCKED, "wrong PIN rejected");
	snprintf(inp_text, sizeof(inp_text), "1234");
	input_confirm();
	CHECK(mode == M_LIST && vault_state == VS_UNLOCKED && vault_list_visible(),
	      "correct PIN opens the list");
	CHECK(vault_pass == 1, "gate remembered for this session");

	/* Encrypt one file from the Files folder (context-menu action) */
	tab = TAB_FILES;
	snprintf(cwd, sizeof(cwd), "%s/files", base);
	load_dir();
	snprintf(p, sizeof(p), "%s/files/secret.txt", base);
	vault_encrypt_one(p);
	CHECK(access(p, F_OK) != 0, "source file removed after encrypt");
	CHECK(vault_n == 1 && nvent == 1 && !strcmp(vents[0].name, "secret.txt"),
	      "vault holds the encrypted file");
	CHECK(vault_state == VS_UNLOCKED, "vault stays unlocked");

	/* Extract back through the vault row menu ("Xuất ra đây" → cwd) */
	tab = TAB_VAULT;
	vault_list_state = -1;
	vault_poll(1);
	CHECK(nvent == 1, "list shows the sealed file");
	vault_row_action(CTX_VAULT_EXTRACT, 0);
	CHECK(access(p, F_OK) == 0, "extracted file is back in the folder");
	CHECK(tab == TAB_FILES, "extract returns to the Files tab");
	/* extract is a non-destructive copy: the sealed item stays in the vault */
	CHECK(vault_n == 1 && nvent == 1, "vault keeps the item after export");
	{
		FILE *sf = fopen(p, "rb");
		char body[64] = "";
		if (sf) {
			size_t n = fread(body, 1, sizeof(body) - 1, sf);
			body[n] = 0;
			fclose(sf);
		}
		CHECK(strstr(body, "nova-files select test") != NULL,
		      "extracted content intact");
	}

	/* Multi-select "Mã hoá": every selected file goes in */
	snprintf(cwd, sizeof(cwd), "%s/files", base);
	load_dir();
	sel_enter();
	int r1 = test_row_of("secret.txt"), r2 = test_row_of("keep.txt");
	CHECK(r1 >= 0 && r2 >= 0, "rows for batch encrypt");
	if (r1 >= 0) test_sel_row(r1);
	if (r2 >= 0) test_sel_row(r2);
	CHECK(sel_count == 2, "two rows selected for encrypt");
	sel_batch_encrypt();
	CHECK(vault_n == 3 && !sel_mode, "batch encrypt sealed two files");
	snprintf(p, sizeof(p), "%s/files/secret.txt", base);
	CHECK(access(p, F_OK) != 0, "batch source removed");

	/* Remove one item from the vault (menu action) */
	tab = TAB_VAULT;
	vault_list_state = -1;
	vault_poll(1);
	CHECK(nvent == 3, "three items listed");
	char gone[33] = "";
	if (nvent == 3)
		snprintf(gone, sizeof(gone), "%s", vents[0].id);
	vault_row_action(CTX_VAULT_REMOVE, 0);
	CHECK(vault_n == 2 && nvent == 2, "one item removed");
	int gone_left = 0;
	for (int i = 0; i < nvent; i++)
		if (gone[0] && !strcmp(vents[i].id, gone))
			gone_left = 1;
	CHECK(gone[0] && !gone_left, "removed item gone, others kept");

	/* Backgrounding forgets the gate; locking empties the list */
	vault_gate_forget();
	CHECK(vault_pass == 0, "background forgets the gate");
	CHECK(vault_run(largv, NULL, NULL) == 0, "lock again");
	vault_status_at = -1000000;
	vault_poll(1);
	CHECK(vault_state == VS_LOCKED && nvent == 0, "locked again");
	int locks_hit = vault_card_tap(0, 0);
	(void)locks_hit;
	CHECK(mode == M_LIST, "taps off the button do nothing");

	printf("VAULT_TEST: %d/%d passed\n", test_checks - fails0,
	       test_checks - fails0 + (test_fails - fails0));
	return test_fails != fails0 ? 1 : 0;
}

int main(void)
{
	nv_theme_state = preview_theme_dark;
	nv_ui_init();
	/* Direct RGBA icon drawing (thumbnails/installer) targets fb->mem. */
	mock_fb.mem = (uint8_t *)canvas;
	mock_fb.stride = MAXD * 4;
	ui_u = (PW < PH ? PW : PH) / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);

	const char *root = getenv("NOVA_PREVIEW_ROOT");
	if (!root || !*root)
		root = "/mnt/d/os-system/LinuxViolet";
	snprintf(cwd, sizeof(cwd), "%s", root);
	load_dir();
	tab = TAB_FILES;
	scroll_px = 0;
	draw_list();
	dump("files.ppm");

	snprintf(cwd, sizeof(cwd), "%s/build", root);
	load_dir();
	scroll_px = 0;
	draw_list();
	dump("files_sub.ppm");

	nfav = 3;
	snprintf(fav_paths[0], 512, "%s/docs", root);
	snprintf(fav_paths[1], 512, "%s/tools", root);
	snprintf(fav_paths[2], 512, "%s/build", root);
	tab = TAB_FAV;
	scroll_px = 0;
	draw_list();
	dump("files_fav.ppm");

	nrec = 4;
	for (int i = 0; i < nrec; i++)
		snprintf(rec_paths[i], 512, "%s", fav_paths[i % 3]);
	tab = TAB_RECENT;
	scroll_px = 0;
	draw_list();
	dump("files_recent.ppm");

	tab = TAB_SETTINGS;
	show_hidden = 1;
	draw_list();
	dump("files_settings.ppm");

	/* Kho bảo mật: state cards, unlocked list, row menu, passcode page.
	 * The data is injected so the screens can be reviewed without the
	 * vault binary (test_vault_flow drives the real CLI below). */
	tab = TAB_VAULT;
	show_hidden = 0;
	scroll_px = 0;
	vault_state = VS_INIT;
	vault_n = 0;
	vault_list_state = -1;
	nvent = 0;
	draw_list();
	dump("files_vault_init.ppm");

	vault_state = VS_LOCKED;
	vault_n = 3;
	draw_list();
	dump("files_vault_locked.ppm");

	vault_state = VS_UNLOCKED;
	vault_list_state = VS_UNLOCKED;
	memset(vents, 0, sizeof(vents));
	nvent = 3;
	snprintf(vents[0].id, 33, "%032x", 0x1a2b3c4du);
	snprintf(vents[0].name, 256, "Ảnh chụp màn hình 2027-01-01.png");
	snprintf(vents[0].mime, 40, "image/png");
	vents[0].size = 1843200;
	vents[0].mtime = time(NULL) - 3600;
	snprintf(vents[1].id, 33, "%032x", 0x5e6f7a8bu);
	snprintf(vents[1].name, 256, "bao-cao.pdf");
	snprintf(vents[1].mime, 40, "application/pdf");
	vents[1].size = 482000;
	vents[1].mtime = time(NULL) - 7200;
	snprintf(vents[2].id, 33, "%032x", 0x9c0d1e2fu);
	snprintf(vents[2].name, 256, "video-ky-niem.mp4");
	snprintf(vents[2].mime, 40, "video/mp4");
	vents[2].size = 24800000;
	vents[2].mtime = time(NULL) - 86400;
	for (int i = 0; i < nvent; i++)
		vents[i].thumb_state = -1;
	vault_list_n = vault_n;
	draw_list();
	dump("files_vault_list.ppm");

	ctx_vault = 1;
	ctx_sel = 0;
	ctx_ax = PW / 2;
	ctx_ay = list_top() + dp(28) + row_pitch();
	mode = M_CTX;
	draw_ctx();
	dump("files_vault_ctx.ppm");
	mode = M_LIST;
	ctx_vault = 0;

	vault_state = VS_LOCKED;
	vault_start_pin(NULL);
	draw_input();
	dump("files_vault_pin.ppm");
	vault_pin_cancel();
	mode = M_LIST;
	nvent = 0;
	vault_list_state = -1;

	/* QEAF installer screens using the real package manifest icon metadata
	 * (assets/icon.rgba, 64x64 BGRA) instead of a letter placeholder. */
	snprintf(inst_name, sizeof(inst_name), "VQEAF Store");
	snprintf(inst_path, sizeof(inst_path), "%s/rootfs-overlay/usr/share/qeaf/"
		 "preload/vqeaf-store.vqg", root);
	snprintf(inst_ver, sizeof(inst_ver), "1.0.0");
	snprintf(inst_type, sizeof(inst_type), "VQG");
	inst_bytes = 1004143;
	inst_state = INST_CONFIRM;
	inst_busy = 0;
	inst_progress = 0;
	inst_step = 0;
	snprintf(inst_id, sizeof(inst_id), "org.vqeaf.store");
	inst_abi = 9;
	snprintf(inst_sig_scheme, sizeof(inst_sig_scheme), "hmac-sha256");
	inst_pub_signed = 1;
	snprintf(inst_pub_name, sizeof(inst_pub_name), "Qeafivels Software");
	inst_pub_trusted = 1;
	inst_perms[0] = 0;
	inst_icon_free();
	draw_install();
	dump("files_install.ppm");
	inst_state = INST_OK;
	inst_done = 1;
	inst_step = 5;
	inst_progress = 100;
	draw_install();
	dump("files_install_ok.ppm");
	inst_state = INST_ERROR;
	inst_busy = 0;
	inst_step = 0;
	inst_progress = 0;
	snprintf(inst_err_code, sizeof(inst_err_code), "SIGNATURE_INVALID");
	snprintf(inst_err_msg, sizeof(inst_err_msg),
		 "Chữ ký số không hợp lệ hoặc gói đã bị thay đổi.");
	draw_install();
	dump("files_install_error.ppm");
	inst_icon_free();
	mode = M_LIST;

	/* Multi-select flow screens: 3-dot menu, selected rows, multi-select
	 * on path rows, delete confirmation, and light theme. */
	nv_theme_set_dark(1);
	show_hidden = 0;
	tab = TAB_FILES;
	snprintf(cwd, sizeof(cwd), "%s", root);
	load_dir();
	mode = M_MENU;
	menu_page = 0;
	draw_menu_more();
	dump("files_menu.ppm");

	mode = M_LIST;
	sel_enter();
	sel_flags[0] = sel_flags[2] = sel_flags[3] = 1;
	sel_count = 3;
	draw_list();
	dump("files_select.ppm");
	sel_exit();

	tab = TAB_FAV;
	sel_enter();
	sel_flags[0] = sel_flags[2] = 1;
	sel_count = 2;
	draw_list();
	dump("files_select_fav.ppm");
	sel_exit();

	tab = TAB_FILES;
	load_dir();
	sel_enter();
	sel_flags[1] = 1;
	sel_count = 1;
	inp_action = CTX_DELETE;
	mode = M_CONFIRM;
	draw_confirm();
	dump("files_select_delete.ppm");
	sel_exit();
	mode = M_LIST;

	/* Same screens in the light theme: the app takes every surface and ink
	 * from nv_theme(), so this must be the only switch needed. */
	nv_theme_set_dark(0);
	show_hidden = 0;
	tab = TAB_FILES;
	snprintf(cwd, sizeof(cwd), "%s", root);
	load_dir();
	draw_list();
	dump("files_light.ppm");
	sel_enter();
	sel_flags[0] = sel_flags[1] = 1;
	sel_count = 2;
	draw_list();
	dump("files_select_light.ppm");
	sel_exit();
	tab = TAB_SETTINGS;
	draw_list();
	dump("files_light_settings.ppm");
	if (getenv("NOVA_PREVIEW_TEST"))
		return test_select_flow() + test_vault_flow() ? 1 : 0;
	return 0;
}
