/* Shared clipboard glue for apps (see nova-clip-os.h). Model half: no
 * nova-ui, so the behaviour is host-testable. */
#include <string.h>

#include "nova-clip-os.h"
#include "nova-clipboard.h"

void nv_clip_os_init(struct nv_clip_os *os)
{
	if (!os)
		return;
	memset(os, 0, sizeof(*os));
	nv_cliph_hide(&os->sheet);
	os->picked = -1;
}

int nv_clip_os_tick(struct nv_clip_os *os)
{
	if (!os)
		return 0;
	if (os->sheet.open)
		return 0;
	return nv_clip_take_request();
}

int nv_clip_os_open(struct nv_clip_os *os, int screen_w, int screen_h)
{
	if (!os)
		return 0;
	os->picked = -1;
	os->last_close = 0;
	return nv_cliph_open(&os->sheet, screen_w, screen_h);
}

int nv_clip_os_long(struct nv_clip_os *os, const struct nv_cp_toolbar *tb,
		    int x, int y, int screen_w, int screen_h)
{
	if (!os || !tb)
		return 0;
	if (nv_cp_toolbar_hit(tb, x, y) != NV_CP_ACTION_PASTE)
		return 0;
	nv_clip_os_open(os, screen_w, screen_h);
	return os->sheet.open ? 1 : 0;
}

int nv_clip_os_tap(struct nv_clip_os *os, int x, int y)
{
	if (!os || !os->sheet.open)
		return 0;
	os->picked = -1;
	int what = nv_cliph_tap(&os->sheet, x, y, &os->picked);
	os->last_close = (what == NV_CLIPH_CLOSE);
	return 1;
}

void nv_clip_os_draw(struct nv_clip_os *os, int scale);
