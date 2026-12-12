/**
 * @file vqg.h
 * @brief VQGraphies — a drawing vocabulary on the VQE engine.
 *
 * VQG sits on the in-repo VQE engine. There is no third-party UI engine.
 *
 *   #include "vqg/vqg.h"
 *
 *   vqg_begin();
 *   vqg_node_t * page = vqg_sheet_current();
 *   vqg_node_t * card = vqg_node_surface(page, VQG_DEPTH_RAISED);
 *   vqg_node_row(card, vqg_gap(VQG_GAP_MD));
 *   vqg_node_text(card, "Hello", VQG_TYPE_TITLE);
 */

#ifndef VQG_H
#define VQG_H

#include "vqg_types.h"
#include "vqg_skin.h"
#include "vqg_paint.h"
#include "vqg_node.h"
#include "vqg_kit.h"
#include "vqg_view.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VQG_VERSION_MAJOR 0
#define VQG_VERSION_MINOR 3
#define VQG_VERSION_PATCH 0
#define VQG_VERSION_STRING "0.2.0"

const char * vqg_version(void);

/**
 * Pump the engine: run timers, animations and redraws.
 * Call from the main loop as often as possible. Returns ms until next call.
 */
uint32_t vqg_pump(void);

/** Force an immediate redraw of the whole tree. */
void vqg_redraw(void);

#ifdef __cplusplus
}
#endif

#endif /* VQG_H */
