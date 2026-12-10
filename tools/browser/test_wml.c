/* Host test for the ported Qeafbrowser engine: parse an HTML file and print
 * the wrapped lines, link ids and title.
 *   gcc -I. test_wml.c wml.c -o test_wml && ./test_wml page.html
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser.h"

/* engine layout shim: the app uses style-dependent scales */
int gfx_textWidth(const char *s, int style)
{
	(void)style;
	return (int)strlen(s) * 8;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return 1;
	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 1;
	static char html[1048576];
	int n = (int)fread(html, 1, sizeof(html) - 1, f);
	fclose(f);
	html[n] = 0;
	struct Doc d;
	static char pool[96 * 1024];
	memset(&d, 0, sizeof(d));
	d.buf = pool;
	d.cap = sizeof(pool);
	if (!doc_parse(&d, html, (size_t)n)) {
		printf("parse failed\n");
		return 1;
	}
	printf("title=[%s] wml=%d lines=%d links=%d images=%d\n", d.title,
	       (int)d.is_wml, d.nlines, d.nlinks, d.nimages);
	for (int i = 0; i < d.nlines; i++) {
		char tmp[256];
		int z = d.lines[i].n < 255 ? d.lines[i].n : 255;
		memcpy(tmp, d.buf + d.lines[i].off, z);
		tmp[z] = 0;
		printf("%3d st%d lk%d | %s\n", i, d.lines[i].style, d.lines[i].link, tmp);
	}
	for (int i = 0; i < d.nlinks; i++)
		printf("link %d: %s\n", i, d.links[i].url);
	doc_free(&d);
	return 0;
}
