/* Date & Time pickers for Settings, backed by the VQEAFEngine .vqe libraries:
 *   qeaf_date_picker.h  (vqeafengine-date-picker-0.1.0.vqe)
 *   qeaf_time_picker.h  (vqeafengine-time-picker-0.1.0.vqe)
 *   qeaf_menu.h         (vqeafengine-menu-0.1.0.vqe)
 *
 * The libraries are header-only C11 freestanding and paint through a
 * qeaf_app_api_v6 table; datetime_vq.c implements that table on an offscreen
 * RGB565/RGBA canvas and presents it as a VQE image node over a dim scrim.
 */
#ifndef SHELL_VQ_DATETIME_H
#define SHELL_VQ_DATETIME_H

struct vqe_node;

void vq_dt_open_date(void);
void vq_dt_open_time(void);
void vq_dt_open_tz(void);
void vq_dt_open_font(void);
void vq_dt_close(void);
int  vq_dt_active(void);
void vq_dt_draw(struct vqe_node *root);
int  vq_dt_tap(int x, int y);
int  vq_dt_back(void);

#ifdef NOVA_SHELL_HOST
void vq_dt_host_preview(const char *what);
int  vq_dt_host_test(void);
#endif

#endif
