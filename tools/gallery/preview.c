/* Host-side preview and interaction test for nova-gallery.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas, dumps the
 * gallery screens to PPM and, with NOVA_PREVIEW_TEST=1, drives the vault
 * ("Khoá" / "Đã khoá" / "Mở khoá") end to end against the real host
 * nova-vault binary (out/vault/nova-vault).
 *
 * Build (from the repo root, on Linux/WSL): bash tools/gallery/preview.sh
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

void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
	/* A small filled square stands in for a Material glyph. */
	if (size <= 0)
		return;
	int h = size / 2;
	nv_fill(cx - h / 2, cy - h / 2, h, h, rgb);
	(void)cp;
}

int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
void nv_drain_input(void) {}
void nv_save_backdrop(void) {}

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
const struct nv_theme_t *nv_theme(void) { return &nv_theme_state; }
int nv_theme_is_dark(void) { return nv_theme_state.dark; }
void nv_theme_set_dark(int dark)
{
	nv_theme_state = preview_theme_dark;
	(void)dark;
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

/* The app is included into this translation unit so its static helpers can
 * be called directly. Its main() is renamed. */
#define main nova_gallery_main
#include "main.c"
#undef main

static void dump(const char *name)
{
	char path[256];
	snprintf(path, sizeof(path), "out/gallery-preview/%s", name);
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

/* ---- host interaction test: lock a photo, browse "Đã khoá", restore ---- */

static int test_checks, test_fails;
#define CHECK(cond, msg) do { \
	test_checks++; \
	if (!(cond)) { \
		fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
		test_fails++; \
	} \
} while (0)

/* Solid-colour PNG (zlib stored blocks, no library needed). */
static void test_png(const char *path, int w, int h, unsigned rgb)
{
	static unsigned char raw[200 * 200 * 3 + 200];
	unsigned char *z = malloc(64 + sizeof(raw));
	size_t rn = 0;
	for (int y = 0; y < h; y++) {
		raw[rn++] = 0;
		for (int x = 0; x < w; x++) {
			raw[rn++] = (unsigned char)((rgb >> 16) & 255);
			raw[rn++] = (unsigned char)((rgb >> 8) & 255);
			raw[rn++] = (unsigned char)(rgb & 255);
		}
	}
	/* zlib stream: header, stored deflate blocks, adler32 */
	size_t zn = 0;
	z[zn++] = 0x78; z[zn++] = 0x01;
	for (size_t off = 0; off < rn; off += 65535) {
		size_t n = rn - off < 65535 ? rn - off : 65535;
		int last = off + n >= rn;
		z[zn++] = last ? 1 : 0;
		z[zn++] = (unsigned char)(n & 255);
		z[zn++] = (unsigned char)(n >> 8);
		z[zn++] = (unsigned char)(~n & 255);
		z[zn++] = (unsigned char)((~n >> 8) & 255);
		memcpy(z + zn, raw + off, n);
		zn += n;
	}
	unsigned a = 1, b = 0;
	for (size_t i = 0; i < rn; i++) {
		a = (a + raw[i]) % 65521;
		b = (b + a) % 65521;
	}
	unsigned ad = (b << 16) | a;
	unsigned char be[4] = { (unsigned char)(ad >> 24), (unsigned char)(ad >> 16),
				(unsigned char)(ad >> 8), (unsigned char)ad };
	memcpy(z + zn, be, 4);
	zn += 4;
	/* the stream was built at the front of the buffer: move it behind the
	 * PNG chunks */
	FILE *f = fopen(path, "wb");
	if (!f) {
		free(z);
		return;
	}
	static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	fwrite(sig, 1, 8, f);
	unsigned char ch[13];
	ch[0] = (unsigned char)(w >> 24); ch[1] = (unsigned char)(w >> 16);
	ch[2] = (unsigned char)(w >> 8); ch[3] = (unsigned char)w;
	ch[4] = (unsigned char)(h >> 24); ch[5] = (unsigned char)(h >> 16);
	ch[6] = (unsigned char)(h >> 8); ch[7] = (unsigned char)h;
	ch[8] = 8; ch[9] = 2; ch[10] = 0; ch[11] = 0; ch[12] = 0;
	unsigned char type[4] = { 'I', 'H', 'D', 'R' };
	unsigned crc = 0xffffffffu;
	for (int i = 0; i < 4; i++) {
		crc ^= type[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
	}
	for (int i = 0; i < 13; i++) {
		crc ^= ch[i];
		for (int k = 0; k < 8; k++)
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
	}
	unsigned char be4[4] = { 0, 0, 0, 13 };
	fwrite(be4, 1, 4, f);
	fwrite(type, 1, 4, f);
	fwrite(ch, 1, 13, f);
	be4[0] = (unsigned char)(~crc >> 24); be4[1] = (unsigned char)(~crc >> 16);
	be4[2] = (unsigned char)(~crc >> 8); be4[3] = (unsigned char)~crc;
	fwrite(be4, 1, 4, f);
	/* IDAT */
	unsigned idlen = (unsigned)zn, c2 = 0xffffffffu;
	unsigned char it[4] = { 'I', 'D', 'A', 'T' };
	for (int i = 0; i < 4; i++) {
		c2 ^= it[i];
		for (int k = 0; k < 8; k++)
			c2 = (c2 >> 1) ^ (0xedb88320u & (0u - (c2 & 1)));
	}
	unsigned char lb[4] = { (unsigned char)(idlen >> 24), (unsigned char)(idlen >> 16),
				(unsigned char)(idlen >> 8), (unsigned char)idlen };
	fwrite(lb, 1, 4, f);
	fwrite(it, 1, 4, f);
	fwrite(z, 1, zn, f);
	for (size_t i = 0; i < zn; i++) {
		c2 ^= z[i];
		for (int k = 0; k < 8; k++)
			c2 = (c2 >> 1) ^ (0xedb88320u & (0u - (c2 & 1)));
	}
	be4[0] = (unsigned char)(~c2 >> 24); be4[1] = (unsigned char)(~c2 >> 16);
	be4[2] = (unsigned char)(~c2 >> 8); be4[3] = (unsigned char)~c2;
	fwrite(be4, 1, 4, f);
	/* IEND */
	static const unsigned char iend[12] = { 0, 0, 0, 0, 'I', 'E', 'N', 'D',
						0xae, 0x42, 0x60, 0x82 };
	fwrite(iend, 1, 12, f);
	fclose(f);
	free(z);
}

static int test_photo_index(const char *name)
{
	for (int i = 0; i < nphoto; i++)
		if (!strcmp(photos[i].name, name))
			return i;
	return -1;
}

static int test_vault_flow(void)
{
	const char *base = "/tmp/nova-gallery-vault-test";
	const char *dcim = "/opt/state/DCIM";
	char cmd[900], vbin[600];
	int fails0 = test_fails;

	const char *envb = getenv("NOVA_VAULT_HOST_BIN");
	if (!envb || !*envb)
		envb = "out/vault/nova-vault";
	snprintf(vbin, sizeof(vbin), "%s", envb);
	if (access(vbin, X_OK) != 0) {
		fprintf(stderr, "gallery vault test skipped: %s not built\n", vbin);
		return 0;
	}
	snprintf(cmd, sizeof(cmd),
		 "rm -rf %s %s/gv_test %s/gvtest-* && mkdir -p %s %s/vault %s/run %s/gv_test",
		 base, dcim, dcim, base, base, base, dcim);
	if (system(cmd) != 0)
		return 1;
	snprintf(cmd, sizeof(cmd), "%s/gv_test/gvtest-a.png", dcim);
	test_png(cmd, 32, 24, 0x3388cc);
	snprintf(cmd, sizeof(cmd), "%s/gv_test/gvtest-b.png", dcim);
	test_png(cmd, 24, 32, 0xcc5533);
	setenv("NOVA_VAULT_BIN", vbin, 1);
	snprintf(cmd, sizeof(cmd), "%s/vault", base);
	setenv("NOVA_VAULT_DIR", cmd, 1);
	snprintf(cmd, sizeof(cmd), "%s/run", base);
	setenv("NOVA_VAULT_RUN", cmd, 1);
	setenv("NOVA_FINGERPRINT_BIN", "/nonexistent/nova-fingerprint", 1);

	vault_disabled = 0;
	vault_state = VS_NONE;
	vault_dirty = 1;
	tab = 0;
	locked_album = 0;
	viewer = 0;
	viewer_vault = 0;
	vault_gate_ok = 0;

	/* create the vault like Settings does (PIN on stdin) */
	snprintf(cmd, sizeof(cmd), "printf '1234\\n' | %s init", vbin);
	CHECK(system(cmd) == 0, "nova-vault init");
	scan_all();
	CHECK(nphoto == 2, "two test photos scanned");
	vault_refresh();
	CHECK(vault_state == VS_UNLOCKED && nvault == 0, "vault unlocked, empty");

	/* Viewer → "Khoá" seals the photo and deletes the source */
	int ia = test_photo_index("gvtest-a.png"), ib = test_photo_index("gvtest-b.png");
	CHECK(ia >= 0 && ib >= 0, "both test photos listed");
	if (ia < 0 || ib < 0)
		goto out;
	open_viewer(ia);
	CHECK(viewer == 1 && !viewer_vault && full_img != NULL, "viewer opened");
	vault_lock_current();
	snprintf(cmd, sizeof(cmd), "%s/gv_test/gvtest-a.png", dcim);
	CHECK(access(cmd, F_OK) != 0, "source photo removed after lock");
	CHECK(viewer == 0, "viewer closed after lock");
	CHECK(nvault == 1 && !strcmp(vitems[0].ph.name, "gvtest-a.png"),
	      "vault lists the locked photo");
	fprintf(stderr, "DBG has_thumb=%d size=%lld\n", vitems[0].has_thumb,
		vitems[0].ph.size);
	CHECK(nphoto == 1, "library now has one photo");

	/* Library tab → "Đã khoá" album (no fingerprints enrolled on host) */
	tab = 2;
	int ly = lib_album_row_y(2);
	tap(PW / 2, ly + LIB_ROW_H / 2);
	CHECK(locked_album == 1, "Đã khoá row opens the locked album");

	/* thumbnails: the BMP stored with the item decodes for the grid */
	{
		int tw = 0, th = 0;
		draw();		/* a grid pass queues the visible thumbnails */
		(void)vthumb_for(0, &tw, &th);
		int spins = 0;
		while (vthumb_load_one() && spins++ < 20)
			;
		for (int k = 0; k < THUMB_SLOTS; k++)
			if (vthumbs[k].id[0])
				fprintf(stderr, "DBG vt %s rgb=%p w=%d h=%d failed=%d\n",
					vthumbs[k].id, (void *)vthumbs[k].rgb,
					vthumbs[k].w, vthumbs[k].h, vthumbs[k].failed);
		{
			char tp[600];
			struct stat st;
			vthumb_path(vitems[0].id, tp, sizeof(tp));
			fprintf(stderr, "DBG thumb file %s stat=%d size=%lld\n", tp,
				stat(tp, &st), (long long)st.st_size);
		}
		unsigned char *t = vthumb_for(0, &tw, &th);
		CHECK(t != NULL && tw > 0 && th > 0, "locked album thumbnail decodes");
		CHECK(tw <= LOCK_THUMB_PX && th <= LOCK_THUMB_PX,
		      "thumbnail within the vault cap");
	}

	/* Tap the first cell → vault viewer, with "Mở khoá" in slot 0 */
	int cell = grid_cell(), gap = grid_gap();
	(void)gap;
	tap(gap + cell / 2, lock_top_h() + cell / 2);
	CHECK(viewer == 1 && viewer_vault == 1, "cell opens the vault viewer");
	CHECK(full_img != NULL && fw == 32 && fh == 24, "decrypted photo decoded");
	CHECK(view_path[0] != 0 && access(view_path, F_OK) == 0, "RAM copy exists");

	/* "Mở khoá" restores to DCIM and removes the item from the vault */
	viewer_tap(PW / 8, PH - dp(40));
	snprintf(cmd, sizeof(cmd), "%s/gvtest-a.png", dcim);
	CHECK(viewer == 0 && viewer_vault == 0, "restore closes the vault viewer");
	CHECK(nvault == 0, "vault empty after restore");
	CHECK(access(cmd, F_OK) == 0, "photo restored into DCIM");
	CHECK(nphoto == 2, "library lists the restored photo");
	CHECK(view_path[0] == 0, "RAM copy cleaned up");

	/* lock the vault: the album closes and stays closed */
	snprintf(cmd, sizeof(cmd), "%s lock", vbin);
	CHECK(system(cmd) == 0, "nova-vault lock");
	vault_dirty = 1;
	vault_refresh();
	CHECK(vault_state == VS_LOCKED && nvault == 0, "vault locked, list cleared");
	CHECK(locked_album == 0, "locked album closed by the refresh");
	open_locked_album();
	CHECK(locked_album == 0, "locked vault refuses the album");

out:
	snprintf(cmd, sizeof(cmd), "rm -rf %s/gv_test %s/gvtest-*", dcim, dcim);
	(void)system(cmd);
	{
		int total = test_checks - fails0;
		int failed = test_fails - fails0;
		printf("GALLERY_VAULT_TEST: %d/%d passed\n", total - failed, total);
		return failed ? 1 : 0;
	}
}

int main(void)
{
	nv_theme_set_dark(1);
	nv_ui_init();
	mock_fb.mem = (uint8_t *)canvas;
	mock_fb.stride = MAXD * 4;
	ui_u = (PW < PH ? PW : PH) / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);
	for (int i = 0; i < THUMB_SLOTS; i++)
		thumbs[i].idx = -1;

	if (getenv("NOVA_PREVIEW_TEST")) {
		/* Keep the preview blobs out of the way of the test. */
		setenv("NOVA_VAULT_BIN", "/nonexistent/nova-vault", 1);
		vault_disabled = 1;
		return test_vault_flow();
	}

	/* Screens with injected data: the vault CLI is disabled so nothing is
	 * spawned while the canvas is painted. */
	setenv("NOVA_VAULT_BIN", "/nonexistent/nova-vault", 1);
	vault_disabled = 1;
	scan_all();
	nvault = 3;
	for (int i = 0; i < 3; i++) {
		unsigned id = 0xa1b2c3d4u + (unsigned)i * 0x11111111u;
		snprintf(vitems[i].id, sizeof(vitems[i].id), "%032x", id);
		snprintf(vitems[i].ph.name, sizeof(vitems[i].ph.name),
			 "khoa-%d.jpg", i + 1);
		vitems[i].ph.size = 2400000 - i * 300000;
		vitems[i].ph.mtime = time(NULL) - (time_t)i * 86400 - 3600;
		snprintf(vitems[i].mime, sizeof(vitems[i].mime), "image/jpeg");
		vitems[i].has_thumb = 1;
	}
	vault_state = VS_UNLOCKED;

	tab = 0;
	draw();
	dump("gallery_grid.ppm");

	tab = 2;
	draw();
	dump("gallery_library.ppm");

	locked_album = 1;
	lock_scroll = 0;
	lock_info = 0;
	lock_info_until = now_ms() + 60000;
	draw();
	dump("gallery_locked_album.ppm");
	locked_album = 0;

	/* Vault viewer: "Mở khoá" slot and the vault location line. */
	{
		char tmp[128];
		snprintf(tmp, sizeof(tmp), "/tmp/nova-gallery-preview.png");
		test_png(tmp, 48, 36, 0x3388cc);
		load_full_path(tmp);
		unlink(tmp);
		viewer_vault = 1;
		cur_v = 0;
		viewer = 1;
		chrome = 1;
		viewer_info = 1;
		draw();
		dump("gallery_vault_viewer.ppm");
		viewer = 0;
		viewer_vault = 0;
		viewer_info = 0;
	}

	/* Fingerprint prompt shown while the album gate verifies. */
	tab = 2;
	fp_overlay = 1;
	draw();
	dump("gallery_fp_overlay.ppm");
	fp_overlay = 0;
	return 0;
}
