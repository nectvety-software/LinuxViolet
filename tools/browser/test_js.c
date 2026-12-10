/* Host-side smoke test for the browser JS layer.
 *
 * Build (from tools/browser, on Linux/WSL):
 *   gcc -O1 -D_GNU_SOURCE -Ivendor test_js.c js.c vendor/quickjs.c \
 *       vendor/dtoa.c vendor/libregexp.c vendor/libunicode.c -lm -o test_js
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "js.h"

void js_host_alert(const char *msg) { printf("[alert] %s\n", msg); }
void js_host_log(const char *msg) { printf("[log] %s\n", msg); }

static char out[256 * 1024];

static void dump(const char *tag)
{
	int n = js_page_serialize(out, sizeof(out));
	printf("--- %s (%d bytes) ---\n%s\n", tag, n, out);
}

static const char *page =
	"<html><head><title>JS demo</title></head><body>"
	"<h1 id='h'>Hello</h1>"
	"<p id='p'>paragraph</p>"
	"<a id='link' href='/next'>next page</a>"
	"<div id='box' style='display:none'>secret</div>"
	"<ul id='list'></ul>"
	"<script>"
	"  window.__loaded = 0;"
	"  document.getElementById('h').textContent = 'Hello JS';"
	"  var box = document.getElementById('box');"
	"  box.style.display = 'block';"
	"  box.style.color = 'red';"
	"  var li = document.createElement('li');"
	"  li.textContent = 'item one';"
	"  document.getElementById('list').appendChild(li);"
	"  var p = document.querySelector('#p');"
	"  p.className = 'intro';"
	"  document.getElementById('link').addEventListener('click', function(e) {"
	"    e.preventDefault(); alert('link tapped');"
	"  });"
	"  var n = 0;"
	"  var t = setInterval(function() {"
	"    n++; document.getElementById('p').textContent = 'tick ' + n;"
	"    if (n >= 2) clearInterval(t);"
	"  }, 30);"
	"  document.addEventListener('DOMContentLoaded', function() {"
	"    document.getElementById('h').setAttribute('data-ready', '1');"
	"  });"
	"  window.addEventListener('load', function() {"
	"    setTimeout(function() { document.title = 'JS done'; }, 20);"
	"  });"
	"</script>"
	"<script>location.href = 'https://example.test/from-js';</script>"
	"</body></html>";

int main(int argc, char **argv)
{
	const char *html = page;
	if (argc > 1) {
		FILE *f = fopen(argv[1], "r");
		if (f) {
			static char buf[1 << 20];
			size_t n = fread(buf, 1, sizeof(buf) - 1, f);
			buf[n] = 0;
			fclose(f);
			html = buf;
		}
	}
	if (!js_page_load(html, (int)strlen(html), "https://example.test/page")) {
		printf("js_page_load failed\n");
		return 1;
	}
	dump("initial");
	for (int i = 0; i < 8; i++) {
		usleep(25 * 1000);
		if (js_tick())
			dump("after timer");
	}
	const char *nav = js_take_nav();
	if (nav)
		printf("[nav] %s\n", nav);
	int pd = js_click_link(0, "/next");
	printf("[click link] prevented=%d\n", pd);
	nav = js_take_nav();
	printf("[nav] %s\n", nav ? nav : "(none)");
	js_page_close();
	printf("closed ok\n");
	return 0;
}
