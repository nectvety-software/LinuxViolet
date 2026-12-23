/* nova-clip: OS-wide clipboard trigger (Windows-like Ctrl+C/V entry point).
 *
 * Any component that cannot link the UI can drive the shared clipboard with
 * this small CLI: the on-screen keyboard, the shell, a hardware-key daemon,
 * a script.  Edit actions go through the request channel that every Nova app
 * with a text field consumes (clipboard.d/cmd), so "copy" acts on whatever
 * app currently owns focus instead of a fixed one.
 *
 *   nova-clip copy | cut | paste | select-all   ask the focused app
 *   nova-clip list                              print the history
 *   nova-clip text <n>                          print entry n's text
 *   nova-clip pick <n>                          make entry n the newest
 *   nova-clip pick <n> --paste                  pick, then ask to paste
 *   nova-clip add-text <text> | add-path <path> | add-uri <uri>
 *   nova-clip take                              consume a pending request
 *   nova-clip clear
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ui-kit/nova-clipboard.h"

static const char *kind_name(int k)
{
	switch (k) {
	case NV_CLIP_TEXT:
		return "text";
	case NV_CLIP_FILE:
		return "file";
	case NV_CLIP_IMAGE:
		return "image";
	case NV_CLIP_URI:
		return "uri";
	default:
		return "?";
	}
}

static int usage(void)
{
	fprintf(stderr,
		"usage: nova-clip copy|cut|paste|select-all\n"
		"       nova-clip list\n"
		"       nova-clip text <n>\n"
		"       nova-clip pick <n> [--paste]\n"
		"       nova-clip add-text <text> | add-path <path> | add-uri <uri>\n"
		"       nova-clip clear\n");
	return 2;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return usage();
	const char *c = argv[1];

	if (!strcmp(c, "copy") || !strcmp(c, "cut") || !strcmp(c, "paste") ||
	    !strcmp(c, "select-all") || !strcmp(c, "select_all")) {
		int act = !strcmp(c, "copy") ? NV_CLIP_ACT_COPY
		       : !strcmp(c, "cut") ? NV_CLIP_ACT_CUT
		       : !strcmp(c, "paste") ? NV_CLIP_ACT_PASTE
		       : NV_CLIP_ACT_SELECT_ALL;
		if (nv_clip_request(act) != 0) {
			fprintf(stderr, "nova-clip: cannot queue %s\n", c);
			return 1;
		}
		return 0;
	}
	if (!strcmp(c, "take")) {
		/* what a focused app would consume right now (0 = nothing) */
		printf("%d\n", nv_clip_take_request());
		return 0;
	}
	if (!strcmp(c, "list")) {
		int n = nv_clip_count();
		for (int i = 0; i < n; i++) {
			char label[NV_CLIP_LABEL_CAP];
			if (nv_clip_label(i, label, sizeof(label)) != 0)
				label[0] = 0;
			printf("%d\t%s\t%s%s\n", i, kind_name(nv_clip_kind(i)),
			       label, nv_clip_mode(i) == NV_CLIP_MODE_CUT ? "\tcut" : "");
		}
		return 0;
	}
	if (!strcmp(c, "text") && argc >= 3) {
		char buf[65536];
		if (nv_clip_text(atoi(argv[2]), buf, sizeof(buf)) < 0) {
			fprintf(stderr, "nova-clip: no such entry\n");
			return 1;
		}
		fputs(buf, stdout);
		return 0;
	}
	if (!strcmp(c, "pick") && argc >= 3) {
		if (nv_clip_promote(atoi(argv[2])) != 0) {
			fprintf(stderr, "nova-clip: cannot pick entry %s\n", argv[2]);
			return 1;
		}
		if (argc >= 4 && !strcmp(argv[3], "--paste"))
			return nv_clip_request(NV_CLIP_ACT_PASTE) == 0 ? 0 : 1;
		return 0;
	}
	if (!strcmp(c, "add-text") && argc >= 3)
		return nv_clip_add_text(argv[2]) == 0 ? 0 : 1;
	if (!strcmp(c, "add-path") && argc >= 3)
		return nv_clip_add_file(argv[2]) == 0 ? 0 : 1;
	if (!strcmp(c, "add-uri") && argc >= 3)
		return nv_clip_add_uri(argv[2]) == 0 ? 0 : 1;
	if (!strcmp(c, "clear")) {
		nv_clip_clear();
		return 0;
	}
	return usage();
}
