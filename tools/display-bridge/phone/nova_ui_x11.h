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

/* OS volume HUD (nova-volume-hud.h): same geometry/painting as the DRM
 * framebuffer path, drawn at full-screen coordinates in the X11 pixbuf. */
void nvx_volume_hud_bounds(int expanded, int *x, int *y, int *w, int *h);
void nvx_volume_hud_draw(int expanded);

/* Vẽ chữ theo cỡ pixel tường minh (xem nova_ui_x11.c). */
int nv_textw_px(const char *str, int px);
void nv_text_px(int x, int y, int px, uint32_t rgb, const char *str);
int nv_textw_px_sp(const char *str, int px, int sp);
void nv_text_px_sp(int x, int y, int px, uint32_t rgb, const char *str, int sp);

#endif
