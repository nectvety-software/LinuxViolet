#undef main
#include <sys/stat.h>
#include <unistd.h>

static int fails;
#define OK(cond, msg) do { if (cond) printf("ok   %s\n", msg); else { printf("FAIL %s\n", msg); fails++; } } while (0)

int main(void)
{
	char root[] = "/tmp/nfpasteXXXXXX";
	if (!mkdtemp(root)) { perror("mkdtemp"); return 1; }
	setenv("NOVA_STATE_DIR", root, 1);

	char src[320], dstdir[320], dstfile[400], incopy[400];
	snprintf(src, sizeof(src), "%s/photo.jpg", root);
	snprintf(dstdir, sizeof(dstdir), "%s/dest", root);
	mkdir(dstdir, 0755);
	FILE *f = fopen(src, "w");
	if (f) { fputs("pixels", f); fclose(f); }

	/* cut + paste into another folder: copy lands, source is gone, entry spent */
	OK(nv_clip_add_files_mode((const char *[]){ src }, 1, 1) == 0, "cut photo.jpg");
	int n = paste_clipboard_to(dstdir);
	snprintf(dstfile, sizeof(dstfile), "%s/photo.jpg", dstdir);
	OK(n == 1, "paste moved one item");
	OK(access(dstfile, F_OK) == 0, "destination file exists");
	OK(access(src, F_OK) != 0, "source removed after move");
	OK(nv_clip_latest_file_idx() < 0, "clipboard entry consumed by move");

	/* copy semantics keep the source and the entry */
	f = fopen(src, "w");
	if (f) { fputs("again", f); fclose(f); }
	OK(nv_clip_add_file(src) == 0, "copy photo.jpg");
	n = paste_clipboard_to(dstdir);
	snprintf(incopy, sizeof(incopy), "%s/photo (1).jpg", dstdir);
	OK(n == 1, "paste copied one item");
	OK(access(src, F_OK) == 0, "source kept after copy");
	OK(access(incopy, F_OK) == 0, "collision resolved to numbered name");
	OK(nv_clip_latest_file_idx() >= 0, "clipboard keeps copy entry");

	/* cut then paste into the same folder is a no-op, entry stays */
	OK(nv_clip_add_files_mode((const char *[]){ src }, 1, 1) == 0, "cut again");
	n = paste_clipboard_to(root);
	OK(n == 0, "same-folder move pastes nothing");
	OK(access(src, F_OK) == 0, "source untouched");
	OK(nv_clip_latest_file_idx() >= 0, "entry not consumed on no-op");

	if (fails)
		printf("PASTETEST FAILED %d\n", fails);
	else
		printf("PASTETEST OK\n");
	return fails ? 1 : 0;
}
