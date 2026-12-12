/**
 * @file vqg_look.h
 * @brief Internal: the paint recipe attached to every painted node.
 *
 * Not part of the public API. A "look" is a tiny, skin-independent record of
 * *what a node should look like* in intent terms. Re-skinning works by walking
 * the tree and replaying each look against the new skin.
 */

#ifndef VQG_LOOK_H
#define VQG_LOOK_H

#include "vqg/vqg_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VQG_LOOK_NONE = 0,
    VQG_LOOK_SURFACE,
    VQG_LOOK_CANVAS,
    VQG_LOOK_FILL,
    VQG_LOOK_TINT      /**< tone-tinted wash; arg holds the tone  */
} vqg_look_kind_t;

typedef enum {
    VQG_INK_NONE = 0,
    VQG_INK_ROLE,
    VQG_INK_EXPLICIT,
    VQG_INK_TONE       /**< ink derived from a tone; arg = tone  */
} vqg_ink_kind_t;

typedef struct {
    uint8_t surface : 3;   /**< vqg_look_kind_t          */
    uint8_t surface_arg : 4; /**< depth, role index, tone */

    uint8_t ink : 2;       /**< vqg_ink_kind_t           */
    uint8_t ink_role : 4;  /**< typographic role         */
    uint8_t ink_color : 4; /**< colour role / tone       */

    uint8_t action : 3;    /**< 0 = none, else variant+1 */
    uint8_t action_tone : 3;

    uint8_t chip : 1;      /**< 1 = chip                  */
    uint8_t chip_tone : 3;

    uint8_t meter : 1;     /**< 1 = meter                 */
    uint8_t meter_tone : 3;

    uint8_t divider : 2;   /**< 0 none, 1 top, 2 bottom   */

    /* Composite widgets: each owns several LVGL parts and needs its own
     * replay path, so the kind and tone are stored here. */
    uint8_t widget : 3;      /**< vqg_widget_kind_t       */
    uint8_t widget_tone : 3;

    /* Selected-row treatment: accent wash plus a leading accent bar. */
    uint8_t mark : 1;
} vqg_look_t;

/** Composite widget kinds that need a part-by-part replay. */
typedef enum {
    VQG_WIDGET_NONE = 0,
    VQG_WIDGET_SLIDER,
    VQG_WIDGET_SWITCH,
    VQG_WIDGET_CHECKBOX,
    VQG_WIDGET_FIELD,
    VQG_WIDGET_PICKER,
    VQG_WIDGET_INPUT_ROW,   /**< text box shell (surface + hairline) */
    VQG_WIDGET_COUNT
} vqg_widget_kind_t;

/** Get (creating if needed) the look attached to a node. */
vqg_look_t * vqg__look(vqg_node_t * node);

/** Read the look, or NULL. */
const vqg_look_t * vqg__look_peek(const vqg_node_t * node);

/** Drop the look (used when a node is deleted). */
void vqg__look_release(vqg_node_t * node);

/** Apply a look to a node without recording it. */
void vqg__look_apply(vqg_node_t * node, const vqg_look_t * look);

/** Forget the recorded look for a node (repaint will skip it). */
void vqg__look_clear(vqg_node_t * node);

#ifdef __cplusplus
}
#endif

#endif /* VQG_LOOK_H */
