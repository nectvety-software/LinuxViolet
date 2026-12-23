#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "nova-sel.h"

static int fails;
#define OK(cond, msg) do { if (cond) printf("ok   %s\n", msg); else { printf("FAIL %s\n", msg); fails++; } } while (0)

int main(void)
{
	char root[] = "/tmp/nvselXXXXXX";
	if (!mkdtemp(root)) { perror("mkdtemp"); return 1; }
	setenv("NOVA_STATE_DIR", root, 1);

	/* Word/paragraph bounds work with or without the engine. */
	const char *text = "alpha beta\ngamma delta";
	size_t a = 0, b = 0;
	OK(nvs_word_bounds(text, strlen(text), 7, &a, &b) == 1 && a == 6 && b == 10,
	   "word bounds around 'beta'");
	OK(nvs_para_bounds(text, strlen(text), 13, &a, &b) == 1 && a == 11 &&
	   b == (size_t)strlen(text), "paragraph bounds on second line");

	/* Copy a range, then paste it back through the shared clipboard. */
	OK(nvs_copy_range(text, 0, 5) == 1, "copy range alpha");
	OK(nvs_clip_has_text() == 1, "clipboard reports text");
	char out[64];
	memset(out, 0, sizeof(out));
	int n = nvs_paste(out, sizeof(out), 0);
	OK(n == 5 && !strcmp(out, "alpha"), "single-line paste returns 'alpha'");

	/* Multi-line payload: newlines collapse for single-line fields only. */
	OK(nvs_copy_range(text, 0, strlen(text)) == 1, "copy multi-line range");
	memset(out, 0, sizeof(out));
	n = nvs_paste(out, sizeof(out), 0);
	OK(n > 0 && !strchr(out, '\n'), "single-line paste has no newline");
	memset(out, 0, sizeof(out));
	n = nvs_paste(out, sizeof(out), 1);
	OK(n > 0 && strchr(out, '\n') != NULL, "multiline paste keeps newline");

	printf("engine=%d\n", nvs_engine_available());
	if (fails)
		printf("SELTEST FAILED %d\n", fails);
	else
		printf("SELTEST OK\n");
	return fails ? 1 : 0;
}
