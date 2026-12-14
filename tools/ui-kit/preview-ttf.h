/* Host-side TTF text for the preview harnesses.
 *
 * The device build renders Roboto through nova-ui's stb_truetype path, but
 * the preview harnesses mocks the surface and used the 8x16 bitmap font,
 * mapping Vietnamese to ASCII because the bitmap has no glyphs for it. That
 * makes the preview useless for exactly the things a design review cares
 * about: text width, line height, and whether a Vietnamese label fits.
 *
 * This header gives the mocks the same font the device uses, at the same
 * scale (16 * s px, the nova-ui rule), so a preview measures like the device.
 * The caller supplies pv_blend() over its own canvas.
 *
 * Not part of the OS: host previews only.
 */
#ifndef PV_TTF_H
#define PV_TTF_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../vqg/engine/vendor/stb_truetype.h"

#ifndef PV_FONT_PATH
#define PV_FONT_PATH "tools/ui-kit/fonts/Roboto-wd75.ttf"
#endif

/* Provided by the preview translation unit. */
void pv_blend(int x, int y, uint32_t rgb, int a);

static stbtt_fontinfo pv_font;
static unsigned char *pv_data;
static int pv_state;          /* 0 untried, 1 ok, -1 failed */

static int pv_load(void)
{
	if (pv_state)
		return pv_state > 0;

	pv_state = -1;

	/* Previews run from different working directories (repo root, or the
	 * app's own folder), so try the likely spots instead of trusting one. */
	static const char *cand[] = {
		PV_FONT_PATH,
		"../ui-kit/fonts/Roboto-wd75.ttf",
		"../../tools/ui-kit/fonts/Roboto-wd75.ttf",
		"/usr/share/fonts/Roboto.ttf",
	};
	const char *path = getenv("NOVA_FONT_FILE");
	if (path && !*path)
		path = NULL;

	FILE *f = NULL;
	if (path) {
		f = fopen(path, "rb");
	} else {
		for (int i = 0; i < (int)(sizeof(cand) / sizeof(cand[0])) && !f; i++)
			f = fopen(cand[i], "rb");
	}
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > 8 * 1024 * 1024) {
		fclose(f);
		return 0;
	}
	pv_data = (unsigned char *)malloc((size_t)len);
	if (!pv_data) {
		fclose(f);
		return 0;
	}
	if (fread(pv_data, 1, (size_t)len, f) != (size_t)len ||
	    !stbtt_InitFont(&pv_font, pv_data, 0)) {
		free(pv_data);
		pv_data = NULL;
		fclose(f);
		return 0;
	}
	fclose(f);
	pv_state = 1;
	return 1;
}

static unsigned pv_utf8(const char **pp)
{
	const unsigned char *p = (const unsigned char *)*pp;
	unsigned cp;
	int n;
	if (p[0] < 0x80) { cp = p[0]; n = 1; }
	else if ((p[0] & 0xE0) == 0xC0) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu); n = 2; }
	else if ((p[0] & 0xF0) == 0xE0) { cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); n = 3; }
	else { cp = ((p[0] & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu); n = 4; }
	*pp += n;
	return cp;
}

static int pv_advance(unsigned cp, float scale)
{
	int gi = stbtt_FindGlyphIndex(&pv_font, (int)cp);
	if (!gi)
		gi = stbtt_FindGlyphIndex(&pv_font, '?');
	int adv, lsb;
	stbtt_GetGlyphHMetrics(&pv_font, gi, &adv, &lsb);
	return (int)(adv * scale + 0.5f);
}

int nv_textw(int s, const char *str)
{
	if (s < 1) s = 1;
	if (!pv_load()) {
		/* No font: fall back to the 8 px cell so layout still works. */
		int n = 0;
		while (*str) { pv_utf8(&str); n++; }
		return n * 8 * s;
	}
	float scale = stbtt_ScaleForPixelHeight(&pv_font, (float)(16 * s));
	int w = 0;
	while (*str)
		w += pv_advance(pv_utf8(&str), scale);
	return w;
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	if (s < 1) s = 1;
	if (!pv_load())
		return;

	float scale = stbtt_ScaleForPixelHeight(&pv_font, (float)(16 * s));
	int asc, desc, gap;
	stbtt_GetFontVMetrics(&pv_font, &asc, &desc, &gap);
	int baseline = y + (int)(asc * scale + 0.5f);

	int pen = x;
	while (*str) {
		unsigned cp = pv_utf8(&str);
		int gi = stbtt_FindGlyphIndex(&pv_font, (int)cp);
		if (!gi && cp != ' ')
			gi = stbtt_FindGlyphIndex(&pv_font, '?');

		int adv, lsb;
		stbtt_GetGlyphHMetrics(&pv_font, gi, &adv, &lsb);

		int gw = 0, gh = 0, xo = 0, yo = 0;
		unsigned char *bm = stbtt_GetGlyphBitmap(&pv_font, 0, scale, gi,
						       &gw, &gh, &xo, &yo);
		if (bm) {
			for (int j = 0; j < gh; j++)
				for (int i = 0; i < gw; i++) {
					int a = bm[j * gw + i];
					if (a)
						pv_blend(pen + xo + i,
							 baseline + yo + j, rgb, a);
				}
			stbtt_FreeBitmap(bm, NULL);
		}
		pen += (int)(adv * scale + 0.5f);
	}
}

#endif /* PV_TTF_H */
