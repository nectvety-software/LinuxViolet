/**
 * @file vqg_types.h
 * @brief VQGraphies vocabulary: opaque handles, semantic tokens, enums.
 *
 * VQGraphies (VQG) is a drawing library layered on top of LVGL. It keeps
 * LVGL's rendering engine but exposes a different, opinionated vocabulary so
 * that application code talks about *surfaces, ink, tones and skins* instead
 * of *objects, styles, parts and themes*.
 *
 * Naming contract (see docs/NAMING.md):
 *   - every public symbol is prefixed with `vqg_` / `VQG_`
 *   - nouns: node, sheet, skin, palette, tone, role, ink, surface, gap, face
 *   - verbs come last:  vqg_node_new, vqg_skin_wear, vqg_paint_surface
 *   - no symbol is ever named after its LVGL counterpart
 */

#ifndef VQG_TYPES_H
#define VQG_TYPES_H

#include "vqe.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * HANDLES
 *
 * Thin names over the engine's nodes. Application code holds these two
 * handles; everything else is a token.
 *===========================================================================*/

/** A drawable element. */
typedef vqe_node_t vqg_node_t;

/** A root surface that owns a tree of nodes. */
typedef vqe_node_t vqg_sheet_t;

/** A resolved colour. */
typedef vqe_color_t vqg_color_t;

#define VQG_COLOR(hex) vqe_hex(hex)

/*============================================================================
 * SEMANTIC COLOUR ROLES
 *
 * Code never names a hue. It names what the colour *means*; each skin decides
 * what that meaning looks like. Swapping a skin re-resolves every role.
 *===========================================================================*/
typedef enum {
    VQG_ROLE_CANVAS = 0,   /**< Backdrop behind everything          */
    VQG_ROLE_SURFACE,      /**< Default card / panel background     */
    VQG_ROLE_SURFACE_HI,   /**< Raised, hovered, highlighted panel  */
    VQG_ROLE_SURFACE_LO,   /**< Sunken well, track, inactive area   */
    VQG_ROLE_INK,          /**< Primary text and icons              */
    VQG_ROLE_INK_SOFT,     /**< Secondary text                     */
    VQG_ROLE_INK_FAINT,    /**< Tertiary text, disabled, hints      */
    VQG_ROLE_ACCENT,       /**< Brand colour, primary action        */
    VQG_ROLE_ACCENT_HI,    /**< Lighter brand colour for gradients  */
    VQG_ROLE_ON_ACCENT,    /**< Text drawn on top of accent         */
    VQG_ROLE_HAIRLINE,     /**< Borders and dividers                */
    VQG_ROLE_POSITIVE,     /**< Success, up, healthy                */
    VQG_ROLE_CAUTION,      /**< Warning, pending                    */
    VQG_ROLE_NEGATIVE,     /**< Error, down, critical               */
    VQG_ROLE_INFO,         /**< Neutral emphasis, links             */
    VQG_ROLE_COUNT
} vqg_role_t;

/*============================================================================
 * TONES
 *
 * A tone is an intent, not a colour. Painters map a tone to a role pair
 * (tint background + legible foreground) so a chip/badge always stays
 * readable, whatever the skin.
 *===========================================================================*/
typedef enum {
    VQG_TONE_NEUTRAL = 0,
    VQG_TONE_ACCENT,
    VQG_TONE_POSITIVE,
    VQG_TONE_CAUTION,
    VQG_TONE_NEGATIVE,
    VQG_TONE_INFO,
    VQG_TONE_COUNT
} vqg_tone_t;

/*============================================================================
 * TYPOGRAPHIC ROLES
 *
 * The skin owns the actual font face and size. Code only picks a role.
 *===========================================================================*/
typedef enum {
    VQG_TYPE_DISPLAY = 0,  /**< Hero numbers, page titles    */
    VQG_TYPE_TITLE,        /**< Card titles, section heads   */
    VQG_TYPE_SUBTITLE,     /**< Large body, lead paragraph   */
    VQG_TYPE_BODY,         /**< Default reading text         */
    VQG_TYPE_LABEL,        /**< Buttons, tabs, compact labels*/
    VQG_TYPE_CAPTION,      /**< Footnotes, axis ticks, meta  */
    VQG_TYPE_COUNT
} vqg_type_t;

/*============================================================================
 * METRIC ROLES
 *
 * Spacing, radii, stroke weights and elevation steps. Values live in the skin
 * so that a "crisp" skin and a "soft" skin share the same layout code.
 *===========================================================================*/
typedef enum {
    VQG_GAP_XS = 0,
    VQG_GAP_SM,
    VQG_GAP_MD,
    VQG_GAP_LG,
    VQG_GAP_XL,

    VQG_RADIUS_SM,
    VQG_RADIUS_MD,
    VQG_RADIUS_LG,
    VQG_RADIUS_PILL,

    VQG_STROKE_HAIR,
    VQG_STROKE_THICK,

    VQG_ELEV_SM,
    VQG_ELEV_MD,
    VQG_ELEV_LG,

    VQG_METRIC_COUNT
} vqg_metric_t;

/*============================================================================
 * SURFACE DEPTH
 *
 * How a panel sits in the visual stack. The skin decides the actual shadow,
 * border and fill used to express it.
 *===========================================================================*/
typedef enum {
    VQG_DEPTH_SUNKEN = 0,  /**< Below the page: wells, tracks   */
    VQG_DEPTH_FLAT,        /**< Level with the page             */
    VQG_DEPTH_RAISED,      /**< Lifted card, the common case    */
    VQG_DEPTH_FLOATING     /**< Popovers, sheets, dialogs       */
} vqg_depth_t;

/*============================================================================
 * ACTION VARIANTS
 *===========================================================================*/
typedef enum {
    VQG_ACTION_SOLID = 0,  /**< Filled with accent               */
    VQG_ACTION_OUTLINE,    /**< Transparent, hairline + ink      */
    VQG_ACTION_GHOST,      /**< Transparent, no border           */
    VQG_ACTION_COUNT
} vqg_action_t;

/*============================================================================
 * ALIGNMENT / FLOW (small, intent-level subset of flexbox)
 *===========================================================================*/
typedef enum {
    VQG_FLOW_ROW = 0,
    VQG_FLOW_COLUMN
} vqg_flow_t;

typedef enum {
    VQG_ALIGN_START = 0,
    VQG_ALIGN_CENTER,
    VQG_ALIGN_END,
    VQG_ALIGN_STRETCH,
    VQG_ALIGN_BETWEEN
} vqg_align_t;

#ifdef __cplusplus
}
#endif

#endif /* VQG_TYPES_H */
