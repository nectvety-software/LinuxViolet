/**
 * @file vqg_skin.h
 * @brief Skins: the pack of tokens that decides how VQGraphies looks.
 *
 * A skin is pure data — a palette, a metric ramp, a type ramp and a couple of
 * shape traits. Nothing in a skin knows about widgets. Applying a skin walks
 * the live node tree and re-paints it, so switching skins at runtime is a
 * normal operation, not a restart.
 *
 * Naming note: what LVGL calls a "theme", VQG calls a **skin**; what LVGL
 * calls a "theme style", VQG calls a **palette entry**.
 */

#ifndef VQG_SKIN_H
#define VQG_SKIN_H

#include "vqg_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * SKIN STRUCTURE
 *===========================================================================*/

/** Type ramp: one font pointer per @ref vqg_type_t role. */
typedef struct {
    vqe_font_t * face[VQG_TYPE_COUNT];
    int32_t           letter_space[VQG_TYPE_COUNT];
    int32_t           line_space[VQG_TYPE_COUNT];
} vqg_type_ramp_t;

/** Metric ramp: one integer per @ref vqg_metric_t role. */
typedef struct {
    int32_t v[VQG_METRIC_COUNT];
} vqg_metric_ramp_t;

/** Shape traits that give a skin its character. */
typedef struct {
    bool squared;        /**< true: force right angles everywhere        */
    bool flat;           /**< true: no shadows, borders carry the depth  */
    bool uppercase_labels; /**< true: label buttons are upper-cased       */
} vqg_shape_traits_t;

/**
 * A complete skin. Treat as immutable data: build one from a preset, tweak a
 * few fields, then register it.
 */
typedef struct {
    const char       * name;      /**< Unique, e.g. "aurora"               */
    const char       * summary;   /**< One line, for pickers               */
    bool               light;     /**< Light-on-dark or dark-on-light       */
    vqg_color_t        palette[VQG_ROLE_COUNT];
    vqg_type_ramp_t    type;
    vqg_metric_ramp_t  metrics;
    vqg_shape_traits_t shape;
} vqg_skin_t;

/*============================================================================
 * BUILT-IN PRESETS
 *
 * Each returns a fully populated skin. Returned structs are static storage;
 * copy them before mutating.
 *===========================================================================*/
const vqg_skin_t * vqg_skin_preset_aurora(void);   /**< light, soft, cool accent */
const vqg_skin_t * vqg_skin_preset_ember(void);    /**< dark, warm, glowing      */
const vqg_skin_t * vqg_skin_preset_graphite(void); /**< dark, neutral, minimal   */
const vqg_skin_t * vqg_skin_preset_paper(void);    /**< light, warm, editorial   */
const vqg_skin_t * vqg_skin_preset_terminal(void); /**< black, mono, squared     */

/** Number of built-in presets, and indexed access (0-based). */
uint32_t           vqg_skin_preset_count(void);
const vqg_skin_t * vqg_skin_preset_at(uint32_t index);

/*============================================================================
 * REGISTRY + ACTIVATION
 *===========================================================================*/

/**
 * Register a skin so it can be worn later. The pointer must stay valid for
 * the lifetime of the program. Re-registering a name replaces the entry.
 * @return index of the skin, or -1 on failure
 */
int32_t vqg_skin_enroll(const vqg_skin_t * skin);

/** Look a skin up by name. NULL when unknown. */
const vqg_skin_t * vqg_skin_find(const char * name);

/** Currently worn skin. Never NULL after vqg_begin(). */
const vqg_skin_t * vqg_skin_current(void);

/**
 * Wear a skin: make it current and re-paint every live node.
 * @param name  registered skin name, e.g. "ember"
 * @return true on success, false if the name is unknown
 */
bool vqg_skin_wear(const char * name);

/** Wear by pointer (must already be enrolled). */
bool vqg_skin_wear_skin(const vqg_skin_t * skin);

/** Wear the next preset, wrapping around. Returns the new skin. */
const vqg_skin_t * vqg_skin_cycle(int32_t delta);

/*============================================================================
 * TOKEN ACCESS
 *===========================================================================*/

/** Resolve a semantic role against the current skin. */
vqg_color_t vqg_color_of(vqg_role_t role);

/** Resolve a tone to its (fill, ink) pair for chips/badges. */
void vqg_tone_pair(vqg_tone_t tone, vqg_color_t * fill, vqg_color_t * ink);

/** Metric lookup, e.g. vqg_gap(VQG_GAP_MD) or vqg_radius(VQG_RADIUS_LG). */
int32_t vqg_metric(vqg_metric_t m);
#define vqg_gap(m)    vqg_metric((m))
#define vqg_radius(m) vqg_metric((m))

/** Font for a typographic role. Never NULL after vqg_begin(). */
vqe_font_t * vqg_face(vqg_type_t role);

/** True when the current skin paints light text on a dark base. */
bool vqg_is_dark(void);

#ifdef __cplusplus
}
#endif

#endif /* VQG_SKIN_H */
