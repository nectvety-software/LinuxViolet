/**
 * @file vqg_kit.h
 * @brief Composed kits: pre-assembled panels built out of nodes + paint.
 *
 * Kits are the "high level" of VQG. They return the pieces so callers can
 * still reach in and adjust, but they already look right for the active skin.
 */

#ifndef VQG_KIT_H
#define VQG_KIT_H

#include "vqg_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * APP CHROME
 *===========================================================================*/

/** Header bar: optional eyebrow, title, optional trailing chip. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * eyebrow;  /**< may be NULL */
    vqg_node_t * title;
    vqg_node_t * chip;     /**< may be NULL */
} vqg_header_kit_t;

vqg_header_kit_t vqg_kit_header(vqg_node_t * parent,
                                const char * eyebrow,
                                const char * title,
                                const char * chip_text,
                                vqg_tone_t chip_tone);

/*============================================================================
 * STACK OF ROWS
 *===========================================================================*/

/** One row inside a list panel. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * lead;   /**< left icon/text slot, may be NULL */
    vqg_node_t * title;
    vqg_node_t * detail; /**< may be NULL */
    vqg_node_t * tail;   /**< right slot (chip, value), may be NULL */
} vqg_row_kit_t;

/** A panel that stacks rows with hairline separators. */
vqg_node_t * vqg_kit_panel(vqg_node_t * parent, const char * title);

/** Append a two-line row with a trailing chip. Returns the row pieces. */
vqg_row_kit_t vqg_kit_row(vqg_node_t * panel,
                          const char * title,
                          const char * detail,
                          const char * tail_text,
                          vqg_tone_t tail_tone);

/*============================================================================
 * METRIC TILE
 *===========================================================================*/

/** A stat tile: caption, big value, delta chip. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * caption;
    vqg_node_t * value;
    vqg_node_t * delta;   /**< chip node, may be NULL */
} vqg_stat_kit_t;

vqg_stat_kit_t vqg_kit_stat(vqg_node_t * parent,
                            const char * caption,
                            const char * value,
                            const char * delta_text,
                            vqg_tone_t delta_tone);

/** Update a stat tile in place. */
void vqg_kit_stat_update(vqg_stat_kit_t * kit, const char * value,
                         const char * delta_text, vqg_tone_t delta_tone);

/*============================================================================
 * GRID
 *===========================================================================*/

/** Evenly divided grid container. Children are added with vqg_kit_grid_cell. */
vqg_node_t * vqg_kit_grid(vqg_node_t * parent, uint32_t columns, int32_t gap);

/** A cell inside a grid. */
vqg_node_t * vqg_kit_grid_cell(vqg_node_t * grid);

/*============================================================================
 * GAUGE
 *===========================================================================*/

/** Arc gauge with a centred reading. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * arc;
    vqg_node_t * reading;
    vqg_node_t * caption;
} vqg_gauge_kit_t;

vqg_gauge_kit_t vqg_kit_gauge(vqg_node_t * parent, int32_t size,
                              const char * caption);

void vqg_kit_gauge_set(vqg_gauge_kit_t * kit, int32_t pct, const char * reading);

/*============================================================================
 * TREND (LINE CHART)
 *===========================================================================*/

typedef struct {
    vqg_node_t * root;
    vqg_node_t * chart;
    void       * series;   /**< reserved; the engine keeps one series */
} vqg_trend_kit_t;

vqg_trend_kit_t vqg_kit_trend(vqg_node_t * parent, uint32_t points,
                              int32_t min, int32_t max, vqg_tone_t tone);

void vqg_kit_trend_push(vqg_trend_kit_t * kit, int32_t value);
void vqg_kit_trend_fill(vqg_trend_kit_t * kit, const int32_t * values, uint32_t count);

/*============================================================================
 * ACCORDION / SEGMENTED CONTROL
 *===========================================================================*/

/** Segmented control: returns the root; segments are added with vqg_kit_segment. */
vqg_node_t * vqg_kit_segments(vqg_node_t * parent, uint32_t count, int32_t gap);

/** Configure one segment. Calling with active=true selects it. */
vqg_node_t * vqg_kit_segment(vqg_node_t * segments, const char * label, bool active);

#ifdef __cplusplus
}
#endif

#endif /* VQG_KIT_H */
