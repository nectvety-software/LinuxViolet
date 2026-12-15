/* Host test for nova-video-player page generation (does not launch Chromium). */
#define _GNU_SOURCE
#include "nova-video-player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
#define CHECK(c, m) do { if(!(c)){fprintf(stderr,"FAIL: %s\n",m);failures++;} else printf("ok: %s\n",m); } while(0)

int main(void)
{
	char dir[] = "/tmp/nova-video-test-XXXXXX";
	if (mkdtemp(dir) == NULL) { perror("mkdtemp"); return 2; }
	char media[512], page[512];
	snprintf(media, sizeof(media), "%s/clip #1.mp4", dir);
	snprintf(page, sizeof(page), "%s/page.html", dir);
	FILE *f = fopen(media, "wb");
	if (f == NULL) { perror(media); return 2; }
	fwrite("not real video", 1, 14, f);
	fclose(f);

	nv_video_options opt = { .loop = 1, .start_ms = 2500,
				 .controls = 1, .title = "A <clip> & more" };
	char err[256] = "";
	CHECK(nv_video_page_write(media, page, &opt, err, sizeof(err)) == 0,
	      "page write");
	CHECK(err[0] == 0, "no error");
	FILE *p = fopen(page, "rb");
	CHECK(p != NULL, "page exists");
	if (p != NULL) {
		char buf[8192];
		size_t n = fread(buf, 1, sizeof(buf) - 1, p);
		buf[n] = 0;
		fclose(p);
		CHECK(strstr(buf, "file://") != NULL, "file URL");
		CHECK(strstr(buf, "%20") != NULL, "space encoded");
		CHECK(strstr(buf, "%23") != NULL, "hash encoded");
		CHECK(strstr(buf, "A &lt;clip&gt; &amp; more") != NULL,
		      "title escaped");
		CHECK(strstr(buf, "currentTime") != NULL, "start position JS");
		CHECK(strstr(buf, "loop=true") != NULL, "loop JS");
	}

	nv_video_options bad = { .controls = 1 };
	CHECK(nv_video_page_write("/no/such/file.mp4",
				  page, &bad, err, sizeof(err)) != 0,
	      "missing file rejected");
	CHECK(err[0] != 0, "missing file error set");
	CHECK(nv_video_page_write("relative.mp4", page, &bad, err,
				  sizeof(err)) != 0,
	      "relative path rejected");

	unlink(media);
	unlink(page);
	rmdir(dir);
	printf("%s\n", failures ? "TESTS FAILED" : "ALL TESTS PASSED");
	return failures ? 1 : 0;
}
