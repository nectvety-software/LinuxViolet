/**
 * @file vqg_view.h
 * @brief Component vocabulary: pre-built, skinnable UI pieces.
 *
 * If @ref vqg_paint.h is the *adjective* layer ("make this node look raised")
 * and @ref vqg_kit.h is the *section* layer ("give me a header"), this is the
 * *component* layer: the named pieces an application actually composes screens
 * out of — cards, lists, buttons, text boxes, pickers, toggles.
 *
 * Design rules shared by every component:
 *   - the constructor returns a typed **view struct** with named child slots,
 *     so callers never have to walk the tree by hand;
 *   - every component records its paint intent, so wearing another skin
 *     re-colours it correctly (components with internal parts register a
 *     repaint hook — see vqg_component_* in the .c file);
 *   - nothing in this layer knows a hex colour, a font size or a pixel radius.
 *
 * Naming: `<prefix>_<component>_<verb>`. Constructors end in `_new`, mutators
 * are verbs (`_set_`, `_add_`, `_push_`, `_mark_`, `_choose_`).
 */

#ifndef VQG_VIEW_H
#define VQG_VIEW_H

/* Components are built from nodes, and their callbacks are the node
 * callback types (vqg_tap_cb_t, vqg_toggle_cb_t). */
#include "vqg_types.h"
#include "vqg_node.h"

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * CARD
 *
 * A titled panel. The canonical container: header row (title + optional
 * trailing chip), a body area, and optional footer actions.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;     /**< the card surface                        */
    vqg_node_t * header;   /**< title row, NULL when untitled           */
    vqg_node_t * title;    /**< title label,   NULL when untitled       */
    vqg_node_t * trail;    /**< trailing chip, NULL when not requested  */
    vqg_node_t * body;     /**< content area — add children here        */
    vqg_node_t * footer;   /**< action row, NULL when not requested     */
} vqg_card_view_t;

/**
 * Create a card.
 * @param parent    host node
 * @param title     heading text, or NULL for a bare panel
 * @param chip      optional chip label in the header, or NULL
 * @param tone      chip tone (ignored when @p chip is NULL)
 */
vqg_card_view_t vqg_card_new(vqg_node_t * parent, const char * title,
                             const char * chip, vqg_tone_t tone);

/** Change the card heading in place. */
void vqg_card_set_title(vqg_card_view_t * card, const char * title);

/** Set / replace the header chip. Pass NULL text to remove it. */
void vqg_card_set_chip(vqg_card_view_t * card, const char * text, vqg_tone_t tone);

/** Create the footer action row on demand and return it. */
vqg_node_t * vqg_card_footer(vqg_card_view_t * card);

/*============================================================================
 * DIALOG
 *
 * A floating panel: title, message, then a row of actions on the right.
 * The panel fills its parent's width, so put it in a narrow container or an
 * overlay to make it read as a modal. Every part is painted through the
 * vocabulary, so wearing another skin updates it in place.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;    /**< floating surface                   */
    vqg_node_t * title;
    vqg_node_t * body;    /**< message label                      */
    vqg_node_t * actions; /**< right-aligned action row           */
} vqg_dialog_view_t;

/** Create a dialog panel with a title and a message. */
vqg_dialog_view_t vqg_dialog_new(vqg_node_t * parent, const char * title,
                                 const char * message);

/** Append an action to the dialog. Returns the button node. */
vqg_node_t * vqg_dialog_action(vqg_dialog_view_t * dialog, const char * label,
                               vqg_action_t variant, vqg_tone_t tone);

/*============================================================================
 * LIST VIEW
 *
 * A card whose body is a stack of rows separated by hairlines. Rows are
 * themselves components (vqg_row_view_t) so each can carry lead/tail slots.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;     /**< outer card surface                       */
    vqg_node_t * body;     /**< row container                            */
    uint32_t     count;    /**< rows currently present                   */
    vqg_node_t * empty;    /**< placeholder shown while count == 0       */
} vqg_list_view_t;

/** One row: optional lead label/icon, two text lines, optional tail chip. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * lead;    /**< NULL unless requested                    */
    vqg_node_t * title;
    vqg_node_t * detail;  /**< NULL when no detail text                 */
    vqg_node_t * tail;    /**< trailing chip, NULL when not requested   */
} vqg_row_view_t;

/** Create an empty list card with a placeholder message. */
vqg_list_view_t vqg_list_new(vqg_node_t * parent, const char * title,
                             const char * empty_text);

/**
 * Append a row. `lead_text` is a short leading marker (an index, an icon
 * character); pass NULL to omit it. `tail_text` is a chip label.
 */
vqg_row_view_t vqg_list_add(vqg_list_view_t * list,
                            const char * lead_text,
                            const char * title,
                            const char * detail,
                            const char * tail_text,
                            vqg_tone_t tail_tone);

/** Update the tail chip of an existing row. */
void vqg_row_set_tail(vqg_row_view_t * row, const char * text, vqg_tone_t tone);

/** Toggle a row's "selected" treatment (accent hairline + tinted fill). */
void vqg_row_mark(vqg_row_view_t * row, bool selected);

/** Remove every row. */
void vqg_list_clear(vqg_list_view_t * list);

/*============================================================================
 * BUTTON
 *
 * A labelled action with an optional leading glyph and a pressed/held state.
 * Wraps vqg_paint_action so it never drifts from the paint vocabulary.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;
    vqg_node_t * icon;   /**< NULL unless a glyph was requested        */
    vqg_node_t * label;
} vqg_button_view_t;

/**
 * Create a button.
 * @param glyph  short leading string (e.g. "+") or NULL
 */
vqg_button_view_t vqg_button_new(vqg_node_t * parent, const char * glyph,
                                 const char * label, vqg_action_t variant,
                                 vqg_tone_t tone);

/** Change the caption. */
void vqg_button_set_label(vqg_button_view_t * button, const char * label);

/** Re-style the button in place (variant / tone). */
void vqg_button_set_style(vqg_button_view_t * button, vqg_action_t variant,
                          vqg_tone_t tone);

/** Disable or re-enable. Disabled buttons lose tone but keep geometry. */
void vqg_button_set_enabled(vqg_button_view_t * button, bool enabled);

/** Attach a tap handler. */
void vqg_button_on_tap(vqg_button_view_t * button, vqg_tap_cb_t cb, void * user);

/*============================================================================
 * TEXT BOX
 *
 * A single-line or multi-line input with a floating caption, placeholder,
 * an optional leading glyph and an optional trailing unit/hint label.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;     /**< framed field container                 */
    vqg_node_t * caption;  /**< label above the field, NULL if none    */
    vqg_node_t * glyph;    /**< leading symbol label, NULL if none     */
    vqg_node_t * field;    /**< the textarea                           */
    vqg_node_t * hint;     /**< trailing unit label, NULL if none      */
} vqg_textbox_view_t;

/**
 * Create a text box.
 * @param caption      label above the field, or NULL
 * @param placeholder  grey prompt text, or NULL
 * @param glyph        short leading string, or NULL
 * @param hint         trailing unit text, or NULL
 * @param multiline    false for a one-line field
 */
vqg_textbox_view_t vqg_textbox_new(vqg_node_t * parent, const char * caption,
                                   const char * placeholder, const char * glyph,
                                   const char * hint, bool multiline);

/** Read the current contents. Never NULL (empty string when blank). */
const char * vqg_textbox_text(const vqg_textbox_view_t * box);

/** Replace the contents. */
void vqg_textbox_set_text(vqg_textbox_view_t * box, const char * text);

/** Mask the contents (password mode). */
void vqg_textbox_mask(vqg_textbox_view_t * box, bool masked);

/** Mark the field as invalid: negative border, negative caption. */
void vqg_textbox_set_invalid(vqg_textbox_view_t * box, bool invalid);

/** Called on every keystroke. */
void vqg_textbox_on_change(vqg_textbox_view_t * box, vqg_tap_cb_t cb, void * user);

/*============================================================================
 * PICKER (DROPDOWN)
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;    /**< same as field                          */
    vqg_node_t * caption; /**< NULL if none                           */
    vqg_node_t * field;   /**< the dropdown                           */
} vqg_picker_view_t;

/**
 * Create a dropdown.
 * @param options  newline-separated options, e.g. "Alpha\nBeta\nGamma"
 */
vqg_picker_view_t vqg_picker_new(vqg_node_t * parent, const char * caption,
                                 const char * options);

/** Selected option index. */
uint32_t vqg_picker_index(const vqg_picker_view_t * picker);

/** Select by index. */
void vqg_picker_choose(vqg_picker_view_t * picker, uint32_t index);

/** Copy the selected option text into @p buf. */
void vqg_picker_text(const vqg_picker_view_t * picker, char * buf, uint32_t size);

/** Replace the option set. */
void vqg_picker_set_options(vqg_picker_view_t * picker, const char * options);

/*============================================================================
 * TOGGLE (SWITCH)
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;   /**< row container                          */
    vqg_node_t * title;
    vqg_node_t * detail; /**< NULL if no detail                      */
    vqg_node_t * sw;     /**< the switch                             */
} vqg_toggle_view_t;

vqg_toggle_view_t vqg_toggle_new(vqg_node_t * parent, const char * title,
                                 const char * detail, bool on);

bool vqg_toggle_is_on(const vqg_toggle_view_t * toggle);
void vqg_toggle_set(vqg_toggle_view_t * toggle, bool on);
void vqg_toggle_on_change(vqg_toggle_view_t * toggle, vqg_toggle_cb_t cb, void * user);

/*============================================================================
 * CHECK ROW (CHECKBOX)
 *
 * A check row is one LVGL widget that draws both the box and its caption, so
 * there is no separate label node: the caption is read and written through
 * the accessors below.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;   /**< the checkbox widget                    */
} vqg_check_view_t;

/** Create a check row with a caption. */
vqg_check_view_t vqg_check_new(vqg_node_t * parent, const char * label, bool on);

bool vqg_check_is_on(const vqg_check_view_t * check);
void vqg_check_set(vqg_check_view_t * check, bool on);

/** Replace the caption drawn beside the box. */
void vqg_check_set_label(vqg_check_view_t * check, const char * label);

/** Current caption. Never NULL; empty string when blank. */
const char * vqg_check_label(const vqg_check_view_t * check);

void vqg_check_on_change(vqg_check_view_t * check, vqg_toggle_cb_t cb, void * user);

/*============================================================================
 * SLIDE (SLIDER)
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;   /**< caption / value row                    */
    vqg_node_t * caption;
    vqg_node_t * readout; /**< live numeric label                    */
    vqg_node_t * slider;  /**< the slider                            */
} vqg_slide_view_t;

vqg_slide_view_t vqg_slide_new(vqg_node_t * parent, const char * caption,
                               int32_t min, int32_t max, int32_t value);

int32_t vqg_slide_value(const vqg_slide_view_t * slide);
void    vqg_slide_set(vqg_slide_view_t * slide, int32_t value);
void    vqg_slide_on_change(vqg_slide_view_t * slide, vqg_tap_cb_t cb, void * user);

/*============================================================================
 * METER (PROGRESS BAR)
 *
 * A labelled quantity: caption on the left, live readout on the right, and a
 * tone-filled track below. The reading is kept in sync by the constructor, so
 * callers only set the value.
 *===========================================================================*/
typedef struct {
    vqg_node_t * root;    /**< caption / readout / bar column         */
    vqg_node_t * caption;
    vqg_node_t * readout; /**< live numeric label                     */
    vqg_node_t * bar;     /**< the bar widget                        */
} vqg_meter_view_t;

/** Create a meter with a range and an initial value. */
vqg_meter_view_t vqg_meter_new(vqg_node_t * parent, const char * caption,
                               int32_t min, int32_t max, int32_t value,
                               vqg_tone_t tone);

/** Current value. */
int32_t vqg_meter_value(const vqg_meter_view_t * meter);

/**
 * Set the value. The readout shows `reading` when given, otherwise the
 * percentage of the range.
 */
void vqg_meter_set(vqg_meter_view_t * meter, int32_t value,
                   const char * reading);

/*============================================================================
 * BADGE / AVATAR / DIVIDER
 *===========================================================================*/

/** A chip stand-alone (alias with a clearer name for headline use). */
vqg_node_t * vqg_badge_new(vqg_node_t * parent, const char * text, vqg_tone_t tone);

/** Circular monogram avatar: initials on an accent-tinted disc. */
typedef struct {
    vqg_node_t * root;
    vqg_node_t * initials;
} vqg_avatar_view_t;

vqg_avatar_view_t vqg_avatar_new(vqg_node_t * parent, const char * initials,
                                 int32_t size, vqg_tone_t tone);

/** Full-width hairline divider. */
vqg_node_t * vqg_divider_new(vqg_node_t * parent);

/** Vertical spacing node of a metric gap. */
vqg_node_t * vqg_spacer_new(vqg_node_t * parent, vqg_metric_t gap);

#ifdef __cplusplus
}
#endif

#endif /* VQG_VIEW_H */
