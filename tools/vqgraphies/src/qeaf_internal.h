/**
 * @file qeaf_internal.h
 * @brief Shared helpers for the QEAF component sources.
 */

#ifndef QEAF_INTERNAL_H
#define QEAF_INTERNAL_H

#include "qeaf/qeaf.h"

vqe_font_t * qeaf__face(int px);
vqe_color_t  qeaf__tone(qeaf_tone_t tone);
vqe_color_t  qeaf__mix(vqe_color_t a, vqe_color_t b, uint8_t t);
int32_t      qeaf__height(qeaf_size_t size);
int32_t      qeaf__pad(qeaf_size_t size);
int32_t      qeaf__font(qeaf_size_t size);
/** Scale a reference-design pixel value by the current qeaf_scale(). */
int32_t      qeaf__px(int32_t px);

vqe_node_t * qeaf__node(vqe_node_t * parent);
vqe_node_t * qeaf__surface(vqe_node_t * parent, vqe_color_t bg, int16_t radius,
                           int16_t pad, bool shadow);
vqe_node_t * qeaf__text(vqe_node_t * parent, const char * text, int px,
                        vqe_color_t ink);
vqe_node_t * qeaf__row(vqe_node_t * parent, int16_t gap);
vqe_node_t * qeaf__col(vqe_node_t * parent, int16_t gap);

void qeaf__base(qeaf_base_t * c, vqe_node_t * root, vqe_node_t * body,
                vqe_node_t * main, qeaf_size_t size, bool interactive);
void qeaf__pressed(vqe_node_t * n);
void qeaf__fade_in(vqe_node_t * n);
vqe_node_t * qeaf__scrim(vqe_node_t * parent);

/** Tap handler: delete the node in user. */
void qeaf__dismiss(vqe_node_t * node, void * user);

/** Small callback registry: node -> function + user. */
void qeaf__on_tap(vqe_node_t * n, qeaf_tap_cb_t cb, void * user);
void qeaf__tap_fire(vqe_node_t * n);
void qeaf__on_value(vqe_node_t * n, qeaf_value_cb_t cb, void * user);
void qeaf__slider_bind(vqe_node_t * slider, vqe_node_t * value_label,
                       qeaf_value_cb_t cb, void * user);

#endif /* QEAF_INTERNAL_H */
