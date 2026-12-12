/**
 * @file vqg_node.h
 * @brief Structure vocabulary: sheets, nodes, stacking, flow, trees.
 *
 * These helpers create and arrange the tree. They deliberately avoid LVGL's
 * layout jargon: a "column stack" instead of "flex flow column", "nip" instead
 * of "pad", "trail" instead of "align".
 */

#ifndef VQG_NODE_H
#define VQG_NODE_H

#include "vqg_types.h"

#if defined(__GNUC__)
#define VQG_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define VQG_PRINTF(fmt, args)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * SHEETS
 *===========================================================================*/

/**
 * Begin a VQGraphies session: initialise the engine, enrol the built-in
 * skins and create a blank sheet the size of the display.
 * Call once, after the display is registered.
 */
vqg_sheet_t * vqg_begin(void);

/** Create a child sheet (a full-bleed page). Not shown until presented. */
vqg_sheet_t * vqg_sheet_new(void);

/** Make a sheet the visible one, animating in from @p direction if non-NULL. */
void vqg_sheet_present(vqg_sheet_t * sheet);

/** Currently visible sheet. */
vqg_sheet_t * vqg_sheet_current(void);

/** Remove a sheet and its whole tree. */
void vqg_sheet_dismiss(vqg_sheet_t * sheet);

/*============================================================================
 * NODES
 *===========================================================================*/

/** Create a plain transparent node inside @p parent. */
vqg_node_t * vqg_node_new(vqg_node_t * parent);

/** Create a node pre-painted as a surface at the given depth. */
vqg_node_t * vqg_node_surface(vqg_node_t * parent, vqg_depth_t depth);

/** Create a styled text node. */
vqg_node_t * vqg_node_text(vqg_node_t * parent, const char * text, vqg_type_t role);

/** Create an action (button) node with a centred label. */
vqg_node_t * vqg_node_action(vqg_node_t * parent, const char * label,
                             vqg_action_t variant, vqg_tone_t tone);

/** Create a chip/badge node. */
vqg_node_t * vqg_node_chip(vqg_node_t * parent, const char * label, vqg_tone_t tone);

/** Create a horizontal rule that follows the hairline token. */
vqg_node_t * vqg_node_rule(vqg_node_t * parent);

/** Delete a node and its children. Safe on NULL. */
void vqg_node_drop(vqg_node_t * node);

/** Set the visible text of a text node (created by vqg_node_text). */
void vqg_node_say(vqg_node_t * node, const char * text);

/** Make a text node take the full width of its parent and wrap. */
void vqg_node_fill_width(vqg_node_t * node);

/** Toggle wrapping on a text node. */
void vqg_node_wrap(vqg_node_t * node, bool wrap);

/** Set formatted text: vqg_node_say_fmt(node, "%d%%", pct). */
void vqg_node_say_fmt(vqg_node_t * node, const char * fmt, ...) VQG_PRINTF(2, 3);

/*============================================================================
 * GEOMETRY
 *===========================================================================*/

/** Fixed width / height. Use VQG_FIT_CONTENT to size to children. */
#define VQG_FIT_CONTENT VQE_SIZE_CONTENT

void vqg_node_size(vqg_node_t * node, int32_t w, int32_t h);
void vqg_node_width(vqg_node_t * node, int32_t w);
void vqg_node_height(vqg_node_t * node, int32_t h);

/** A percentage of the parent's content box. */
#define VQG_PCT(x) (-1000 - (x))

/** Outer spacing around a node. */
void vqg_node_nip(vqg_node_t * node, int32_t all);
void vqg_node_nip_hor(vqg_node_t * node, int32_t hor);
void vqg_node_nip_ver(vqg_node_t * node, int32_t ver);

/** Inner spacing (padding) of a container. */
void vqg_node_pad(vqg_node_t * node, int32_t all);
void vqg_node_pad_hor(vqg_node_t * node, int32_t hor);

/** Corner rounding, using the skin ramp or an absolute amount. */
void vqg_node_round(vqg_node_t * node, vqg_metric_t radius);

/** Allow / forbid scrolling inside a container. */
void vqg_node_scrolls(vqg_node_t * node, bool vertical);

/** Make a node clip its children to its rounded shape. */
void vqg_node_clips(vqg_node_t * node, bool clip);

/** Share of leftover space along the flow axis (0 = natural, 1 = fill). */
void vqg_node_grow(vqg_node_t * node, bool grow);

/*============================================================================
 * FLOW (lay out children in a line)
 *===========================================================================*/

/**
 * Arrange children along a flow.
 * @param flow        row or column
 * @param main        alignment along the flow axis
 * @param cross       alignment across the flow axis
 * @param gap         space between children, in px
 */
void vqg_node_flow(vqg_node_t * node, vqg_flow_t flow,
                   vqg_align_t main, vqg_align_t cross, int32_t gap);

/** Convenience: children left-to-right, vertically centred. */
void vqg_node_row(vqg_node_t * node, int32_t gap);

/** Convenience: children top-to-bottom, left aligned, stretchable. */
void vqg_node_column(vqg_node_t * node, int32_t gap);

/*============================================================================
 * PLACEMENT
 *===========================================================================*/

/** Snap to a corner/edge of the parent, with an offset. */
void vqg_node_trail(vqg_node_t * node, vqg_align_t trailing,
                    vqg_align_t vertical, int32_t dx, int32_t dy);

/** Centre in the parent. */
void vqg_node_center(vqg_node_t * node);

/*============================================================================
 * BEHAVIOUR HOOKS
 *===========================================================================*/

/** Called when the node is tapped (released inside). */
typedef void (*vqg_tap_cb_t)(vqg_node_t * node, void * user);

/** Called when the node is checked / unchecked. */
typedef void (*vqg_toggle_cb_t)(vqg_node_t * node, bool checked, void * user);

/**
 * Called during a re-skin repaint, after the node's recorded look has been
 * replayed. Widgets that VQG paints imperatively (arcs, charts) use this to
 * re-apply their own colours when the skin changes.
 */
typedef void (*vqg_repaint_cb_t)(vqg_node_t * node, void * user);

void vqg_node_on_tap(vqg_node_t * node, vqg_tap_cb_t cb, void * user);
void vqg_node_on_toggle(vqg_node_t * node, vqg_toggle_cb_t cb, void * user);
void vqg_node_on_repaint(vqg_node_t * node, vqg_repaint_cb_t cb, void * user);

/** Make a node pressable / checkable. */
void vqg_node_clickable(vqg_node_t * node, bool on);
void vqg_node_checkable(vqg_node_t * node, bool on);
bool vqg_node_checked(vqg_node_t * node);

#ifdef __cplusplus
}
#endif

#endif /* VQG_NODE_H */
