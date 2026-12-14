/**
 * @file qeaf_rs.h
 * @brief Flat C ABI for the Rust wrapper.
 *
 * Components are heap handles so Rust can keep a stable pointer. The nodes
 * still belong to the page tree; free the handle, not the page.
 */

#ifndef QEAF_RS_H
#define QEAF_RS_H

#include "qeaf/qeaf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qeaf_rs_handle qeaf_rs_handle;

/* Page and node helpers. */
vqe_node_t *qeaf_rs_page(int32_t w, int32_t h);
vqe_node_t *qeaf_rs_node(vqe_node_t * parent);
vqe_node_t *qeaf_rs_label(vqe_node_t * parent, const char * text, int px,
                          uint32_t rgb);
vqe_node_t *qeaf_rs_path(vqe_node_t * parent, const char * svg,
                         int32_t view_w, int32_t view_h, uint32_t rgb);
void qeaf_rs_node_size(vqe_node_t * n, int32_t w, int32_t h);
void qeaf_rs_node_pad(vqe_node_t * n, int16_t pad);
void qeaf_rs_node_bg(vqe_node_t * n, uint32_t rgb);
void qeaf_rs_node_column(vqe_node_t * n, int16_t gap);
void qeaf_rs_node_row(vqe_node_t * n, int16_t gap);
void qeaf_rs_node_text(vqe_node_t * n, const char * text);

/* Global setup. */
void qeaf_rs_theme(bool dark);
void qeaf_rs_font_dir(const char * dir);
void qeaf_rs_animations(bool on);

/* 18 components. */
qeaf_rs_handle *qeaf_rs_button(vqe_node_t * parent, const char * label,
                               int variant, int size);
qeaf_rs_handle *qeaf_rs_icon_button(vqe_node_t * parent, const char * glyph,
                                    int variant, int size);
qeaf_rs_handle *qeaf_rs_card(vqe_node_t * parent, const char * title);
qeaf_rs_handle *qeaf_rs_panel(vqe_node_t * parent, const char * title);
qeaf_rs_handle *qeaf_rs_dialog(vqe_node_t * parent, const char * title,
                               const char * message);
qeaf_rs_handle *qeaf_rs_bottom_sheet(vqe_node_t * parent, const char * title);
qeaf_rs_handle *qeaf_rs_navigation_bar(vqe_node_t * parent, const char * title,
                                       const char * back_glyph);
qeaf_rs_handle *qeaf_rs_status_bar(vqe_node_t * parent, const char * clock,
                                   const char * status);
qeaf_rs_handle *qeaf_rs_slider(vqe_node_t * parent, const char * label,
                               int32_t min, int32_t max, int32_t value);
qeaf_rs_handle *qeaf_rs_switch(vqe_node_t * parent, const char * label,
                               bool on);
qeaf_rs_handle *qeaf_rs_checkbox(vqe_node_t * parent, const char * label,
                                 bool on);
qeaf_rs_handle *qeaf_rs_progress(vqe_node_t * parent, const char * label,
                                 int32_t min, int32_t max, int32_t value,
                                 int tone);
qeaf_rs_handle *qeaf_rs_notification(vqe_node_t * parent, const char * title,
                                     const char * detail, int tone);
qeaf_rs_handle *qeaf_rs_widget(vqe_node_t * parent, const char * title,
                               const char * metric, const char * caption);
qeaf_rs_handle *qeaf_rs_app_icon(vqe_node_t * parent, const char * glyph,
                                 const char * label, int tone, int size);
qeaf_rs_handle *qeaf_rs_search_bar(vqe_node_t * parent,
                                   const char * placeholder);
qeaf_rs_handle *qeaf_rs_list_item(vqe_node_t * parent, const char * lead,
                                  const char * title, const char * detail,
                                  const char * trail);
qeaf_rs_handle *qeaf_rs_context_menu(vqe_node_t * parent, int32_t x,
                                     int32_t y);

/* Handle access and actions. */
vqe_node_t *qeaf_rs_root(const qeaf_rs_handle * h);
vqe_node_t *qeaf_rs_body(const qeaf_rs_handle * h);
vqe_node_t *qeaf_rs_field(const qeaf_rs_handle * h);
void qeaf_rs_free(qeaf_rs_handle * h);
void qeaf_rs_close(qeaf_rs_handle * h);
void qeaf_rs_state(qeaf_rs_handle * h, int state);
void qeaf_rs_width(qeaf_rs_handle * h, int32_t px);
void qeaf_rs_height(qeaf_rs_handle * h, int32_t px);
void qeaf_rs_grow(qeaf_rs_handle * h, bool grow);

void qeaf_rs_slider_set(qeaf_rs_handle * h, int32_t value);
void qeaf_rs_switch_set(qeaf_rs_handle * h, bool on);
void qeaf_rs_checkbox_set(qeaf_rs_handle * h, bool on);
void qeaf_rs_progress_set(qeaf_rs_handle * h, int32_t value);
void qeaf_rs_dialog_action(qeaf_rs_handle * h, const char * label, int variant);
void qeaf_rs_menu_item(qeaf_rs_handle * h, const char * label, int tone);
void qeaf_rs_on_tap(qeaf_rs_handle * h, qeaf_tap_cb_t cb, void * user);
void qeaf_rs_tap(qeaf_rs_handle * h);

#ifdef __cplusplus
}
#endif

#endif /* QEAF_RS_H */
