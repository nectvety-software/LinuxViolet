/* Shared clipboard glue for apps — painting half (see nova-clip-os.h). */
#include "nova-clip-os.h"

void nv_clip_os_draw(struct nv_clip_os *os, int scale)
{
	if (!os || !os->sheet.open)
		return;
	nv_cliph_draw(&os->sheet, scale);
}
