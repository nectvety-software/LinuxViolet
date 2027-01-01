/* Built-in IMX586 CAM pipeline backend for nova-camera (see nova-isp.c). */
#ifndef NOVA_ISP_H
#define NOVA_ISP_H

/* Full bring-up: session, sensor, CSIPHY, ISP RDI0 streaming. 0 = ok. */
int nisp_open(int w, int h);

int nisp_is_open(void);
int nisp_width(void);
int nisp_height(void);

/* Wait for the next frame. 1 = frame ready, 0 = timeout, -1 = error. */
int nisp_frame(void);

/* Last frame debayered to a 1000x750 RGB888 preview (internal buffer). */
int nisp_preview_rgb(const unsigned char **rgb, int *w, int *h);

/* Full-resolution (w/2 x h/2) debayered RGB888 (internal buffer). */
int nisp_photo_rgb(const unsigned char **rgb, int *w, int *h);

void nisp_close(void);

#endif
