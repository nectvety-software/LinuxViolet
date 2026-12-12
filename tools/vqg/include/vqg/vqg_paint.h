/**
 * @file vqg_paint.h
 * @brief Painting vocabulary: surfaces, ink, strokes, actions, chips.
 *
 * VQG separates *structure* (vqg_node.h) from *paint* (this file). A painter
 * takes a node and an intent ("give me a raised card", "give me a solid
 * primary action") and applies the current skin's tokens to it. Painters are
 * idempotent: re-running them after a skin change is how re-skinning works.
 */

#ifndef VQG_PAINT_H
#define VQG_PAINT_H

#include "vqg_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * SURFACES
 *===========================================================================*/

/**
 * Paint a node as a surface sitting at @p depth in the visual stack.
 * Clears engine styling first, so it is safe on a raw node.
 */
void vqg_paint_surface(vqg_node_t * node, vqg_depth_t depth);

/** Paint as the page backdrop (no border, no radius, canvas colour). */
void vqg_paint_canvas(vqg_node_t * node);

/** Fill a node with a semantic role, keeping existing shape. */
void vqg_paint_fill(vqg_node_t * node, vqg_role_t role);

/**
 * Wash a node in a tone's tint, keeping its existing shape.
 * Unlike a chip this adds no pill radius, padding or border — it is a
 * background hint (avatars, selection bands, tone-tinted wells).
 */
void vqg_paint_wash(vqg_node_t * node, vqg_tone_t tone);

/*============================================================================
 * INK (TEXT)
 *===========================================================================*/

/** Apply a typographic role: font, colour, spacing. */
void vqg_paint_text(vqg_node_t * node, vqg_type_t role);

/** Same, but with an explicit colour role instead of the role's default. */
void vqg_paint_text_as(vqg_node_t * node, vqg_type_t role, vqg_role_t ink);

/** Same, but the ink comes from a tone's foreground colour. */
void vqg_paint_text_on(vqg_node_t * node, vqg_type_t role, vqg_tone_t tone);

/*============================================================================
 * STROKES
 *===========================================================================*/

/** Hairline divider along one edge of the node. */
void vqg_paint_divider_top(vqg_node_t * node);
void vqg_paint_divider_bottom(vqg_node_t * node);

/** Remove any border previously painted by VQG. */
void vqg_paint_border_none(vqg_node_t * node);

/*============================================================================
 * ACTIONS (BUTTONS)
 *===========================================================================*/

/**
 * Paint a node as a tappable action in the given variant and tone.
 * Handles idle / pressed / checked states.
 */
void vqg_paint_action(vqg_node_t * node, vqg_action_t variant, vqg_tone_t tone);

/*============================================================================
 * CHIPS / BADGES
 *===========================================================================*/

/** Small pill label: tone-coloured fill with legible ink and a hairline. */
void vqg_paint_chip(vqg_node_t * node, vqg_tone_t tone);

/*============================================================================
 * METERS (PROGRESS / RANGE)
 *===========================================================================*/

/** Style a bar as a track + indicator metre using the accent role. */
void vqg_paint_meter(vqg_node_t * node, vqg_tone_t tone);

/*============================================================================
 * FOCUS RING
 *===========================================================================*/

/** Apply or clear the focus ring used for keyboard navigation. */
void vqg_paint_focus_ring(vqg_node_t * node, bool on);

/*============================================================================
 * COMPOSITE WIDGETS
 *
 * These widgets draw themselves from several LVGL parts, so a single
 * bg/border/text style is not enough. Each painter below styles every part
 * the widget uses, so the control matches the skin instead of falling back
 * to LVGL defaults.
 *===========================================================================*/

/** Style a bar as a slider: sunken track, accent indicator, disc knob. */
void vqg_paint_slider(vqg_node_t * node, vqg_tone_t tone);

/** Style a switch: sunken track, accent when checked, surface knob. */
void vqg_paint_switch(vqg_node_t * node, vqg_tone_t tone);

/** Style a checkbox: bordered box, accent fill + check when checked. */
void vqg_paint_checkbox(vqg_node_t * node, vqg_tone_t tone);

/** Style a text area as a framed field: surface_lo fill, hairline, ink text. */
void vqg_paint_field(vqg_node_t * node);

/**
 * Frame a *container* as an input row.
 *
 * Use this when an application wraps a field in its own row (a leading glyph,
 * a trailing unit): the container carries the fill, hairline and padding, so
 * the inner text area must stay unpadded — see vqg_paint_field_ink.
 */
void vqg_paint_input_row(vqg_node_t * node);

/**
 * Ink only: text, placeholder and cursor colours, no frame and no padding.
 *
 * This is the inner half of vqg_paint_field, for a text area living inside a
 * vqg_paint_input_row container. Painting the frame on both would double the
 * padding and push the text out of its box.
 */
void vqg_paint_field_ink(vqg_node_t * node);

/** Style a dropdown: a field plus its popup list. */
void vqg_paint_picker(vqg_node_t * node);

/*============================================================================
 * SELECTION
 *===========================================================================*/

/**
 * Mark a node as selected: an accent wash plus a leading accent bar, over
 * whatever else it already wears (a row inside a list, a grid cell).
 * Passing false returns it to a plain surface.
 */
void vqg_paint_mark(vqg_node_t * node, bool selected);

#ifdef __cplusplus
}
#endif

#endif /* VQG_PAINT_H */
