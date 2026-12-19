/* Cầu nối nova-ui (OS NovaLinux) -> bộ đệm pixel trong tiến trình X11.
 *
 * nova-kb.c, nova-status.c, nova-home-indicator.c của OS được biên dịch
 * nguyên bản; chỉ các hàm vẽ của nova-ui.c (nv_fill/nv_rrect/nv_text/
 * nv_icon/nv_theme/nv_read_*) được cài lại ở đây để vẽ vào vùng nhớ
 * 1080x2340 thay vì DRM framebuffer. Hằng số theme, cỡ chữ Roboto,
 * Material Icons và thang font_scale giống hệt nova-ui.c. */
#ifndef NOVA_UI_X11_H
#define NOVA_UI_X11_H

#include <stdint.h>
#include "nova-ui.h"

void nvx_init(int w, int h);
uint32_t *nvx_pixels(void);

#endif
