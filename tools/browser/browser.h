/* Qeafbrowser engine interface, ported for NovaLinux.
 * Based on Qeafbrowser v1.7 (D:/Program/arduino/legacy-32-classic-E524546/
 * projects/Qeafbrowser_v1.7, include/browser.h), trimmed to the parts the
 * portable WML/HTML parser needs: no Arduino, no WString, no SD store.
 */
#ifndef NOVA_BROWSER_H
#define NOVA_BROWSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdlib.h>

/* Content width in pixels (1080 - 2*48 margin); the parser wraps at
 * SCR_W - 6 using gfx_textWidth(), which must match the drawing scale. */
#define SCR_W 984
#define SCR_H 2200

#define MAX_LINES 8192
#define MAX_LINKS 512
#define MAX_TITLE 96
#define MAX_IMAGES 128

typedef struct Link Link;
typedef struct ImageRef ImageRef;
typedef struct Doc Doc;

struct Link {
	char url[192];
	int16_t line0, line1;        /* vung dong chua link */
};

struct ImageRef {
	char url[512];
	char alt[96];
	int16_t line0, line1;
};

struct Line {
	uint32_t off;
	uint16_t n;
	int16_t link;
	int16_t image;
	uint16_t block;
	uint8_t style;
};

struct Doc {
	char *buf;                  /* toan bo text sau parse */
	size_t len, cap;
	struct Line lines[MAX_LINES];
	int nlines;
	struct Link links[MAX_LINKS];
	int nlinks;
	struct ImageRef images[MAX_IMAGES];
	int nimages;
	char title[MAX_TITLE];
	/* head metadata: favicon + Open Graph / Twitter cards / theme colour */
	char favicon[512];        /* absolute-ready URL from <link rel=icon> */
	int fav_score;            /* best candidate so far (Chrome-like ranking) */
	char description[256];
	char og_title[256];
	char og_image[512];
	char theme_color[16];     /* "#RRGGBB" when the site declares one */
	bool is_wml;
};

bool doc_parse(struct Doc *d, const char *html, size_t len);   /* wml.c */
bool doc_line_is_separator(struct Doc *d, int line);           /* wml.c */
void doc_free(struct Doc *d);

#endif
