/* Visual feedback bridge for the VQE shell.
 *
 * Applies the header-only library from vqeafengine-visual-feedback-0.1.0.vqe
 * (org.vqeafengine.visual-feedback, framework/application_api/
 * qeaf_visual_feedback.h) to the VQE shell's 32-bit RGBA canvas.  The library
 * animation state/curves (press -> release -> ripple/glow/highlight/rim/
 * shimmer) stay in the package header; only the final pixel blend is adapted
 * from RGB565 fill_rounded_rect to RGBA so text/icons under the ripple remain
 * visible.
 */
#ifndef SHELL_VQ_FEEDBACK_H
#define SHELL_VQ_FEEDBACK_H

#include <stdint.h>

struct vqe_node;

/* Start a tap feedback for the clickable node under (x,y). Call after layout
 * and before the tap callback changes the screen; view_id lets shell_rebuild()
 * drop effects that would otherwise land on a different page. */
void vq_feedback_tap(struct vqe_node *node, int x, int y, uint32_t now_ms,
                     int view_id);

/* Same effect for custom-drawn controls that are hit-tested by geometry
 * instead of clicked VQE nodes (Phone dialpad, PIN keypad pills). */
void vq_feedback_region(int x, int y, int w, int h, int radius,
                        uint32_t base_rgb, int tap_x, int tap_y,
                        uint32_t now_ms, int view_id);

/* Monotonic milliseconds shared with the shell feedback clock. */
uint32_t vq_feedback_now_ms(void);

/* Cancel effects when the displayed view no longer matches. */
void vq_feedback_sync_view(int view_id);
void vq_feedback_cancel_all(void);

/* True while at least one effect still needs frames (or a final clean frame). */
int vq_feedback_active(uint32_t now_ms);

/* Blend active feedback onto a freshly rendered shell frame (called from
 * present() while redrawing, before the buffer is copied to the panel). */
void vq_feedback_paint(uint32_t *pixels, int w, int h, uint32_t now_ms);

#endif
