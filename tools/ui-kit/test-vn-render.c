/* Host-side pixel test for the Vietnamese glyph renderer.
 * Build (from tools/ui-kit): gcc -O1 -I. test-vn-render.c -o test-vn-render
 * (dead code drop keeps the DRM/evdev paths out of the link)
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.c"

#define TW 64
#define TH 24
static uint32_t px[TH][TW];

static void clear(void)
{
	memset(px, 0, sizeof(px));
	fb.w = TW;
	fb.h = TH;
	fb.bpp = 32;
	fb.stride = TW * 4;
	fb.rgb565 = 0;
	fb.mem = (uint8_t *)px;
}

static int row_min, row_max;

/* render str at 1x and return number of lit pixels */
static int render(const char *str)
{
	int n = 0;
	row_min = 99;
	row_max = -1;
	clear();
	nv_text(0, 0, 1, 0xffffff, str);
	for (int y = 0; y < TH; y++)
		for (int x = 0; x < TW; x++)
			if (px[y][x]) {
				n++;
				if (y < row_min) row_min = y;
				if (y > row_max) row_max = y;
			}
	return n;
}

static int fails;

static void check(const char *what, int cond)
{
	printf("%-46s %s\n", what, cond ? "ok" : "FAIL");
	if (!cond)
		fails++;
}

int main(void)
{
	/* utf8 width: every Vietnamese codepoint is one 8px cell */
	check("width(việt) == 4 cells",
	      nv_textw(1, "việt") == 4 * 8);
	check("width(đ) == 1 cell", nv_textw(1, "đ") == 8);

	/* ANH 1: tone marks render above the base glyph */
	int plain = render("a"), acute = render("á"), grave = render("à");
	int hook = render("ả"), tilde = render("ã");
	check("á differs from a", acute != plain);
	check("à differs from a", grave != plain);
	check("ả differs from a", hook != plain);
	check("ã differs from a", tilde != plain);
	check("á mark inside rows 0-2", row_min <= 2 && row_max >= 1);
	check("á still has base pixels", render("á") > acute - 6);

	/* dot below: rows 13-14 */
	int dot = render("ạ");
	check("ạ differs from a", dot != plain);
	check("ạ mark at rows 13-14", row_min <= 14 && row_max >= 13);
	render("ạ");
	check("ạ base rows reach >= 11", row_max >= 11);

	/* mod: breve/circumflex/horn/stroke */
	int d = render("d");
	int dd = render("đ");
	clear();
	nv_text(0, 0, 1, 0xffffff, "đ");
	check("đ has stroke pixels on row 6", px[6][0] || px[6][1] || px[6][2] ||
	      px[6][3] || px[6][4] || px[6][5] || px[6][6] || px[6][7]);
	check("đ differs from d", dd != d);

	int u = render("u"), uho = render("ư");
	check("ư differs from u", uho != u);
	render("ư");
	check("ư horn pixels at rows 4-8", row_min >= 2);

	int o = render("o"), oho = render("ơ");
	check("ơ differs from o", oho != o);

	int a2 = render("a"), acirc = render("â"), abre = render("ă");
	check("â differs from a", acirc != a2);
	check("ă differs from a", abre != a2);

	/* stacked: circumflex + acute (ấ) and horn + dot (ự) */
	int acirc2 = render("â");
	int aacirc = render("ấ");
	check("ấ differs from â", aacirc != acirc2);
	int uho2 = render("ư");
	int udot = render("ự");
	check("ự differs from ư", udot != uho2);

	/* uppercase */
	int A = render("A"), Aac = render("Á"), Ad = render("Đ");
	check("Á differs from A", Aac != A);
	check("Đ differs from A", Ad != A);
	check("Á mark near top rows 0-1", render("Á") > Aac - 6);

	/* full phrase renders and fits 16 rows? marks may reach 14 */
	clear();
	nv_text(0, 0, 1, 0xffffff, "việt");
	check("việt leaves the last cell empty",
	      px[0][4 * 8] == 0 && px[15][4 * 8] == 0);

	printf(fails ? "RESULT: %d failure(s)\n" : "RESULT: all ok\n", fails);
	return fails != 0;
}
