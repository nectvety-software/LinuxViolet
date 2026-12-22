/**
 * @file vqe.h
 * @brief VQE — the standalone engine under VQGraphies.
 *
 * This header provides a node tree, a small style
 * system, flex layout, a software renderer, bitmap text, widgets, a display
 * with timers and pointer input.
 *
 *   vqe_display_t * d = vqe_display_create(720, 1280, fb);
 *   vqe_node_t * root = vqe_node_new(NULL);
 *   vqe_set_flow(root, VQE_FLOW_COLUMN, VQE_ALIGN_START, VQE_ALIGN_STRETCH, 12);
 *   vqe_label(root, "Hello", body_font, ink);
 *   vqe_display_set_root(d, root);
 *   vqe_display_refresh(d);
 *
 * The engine is young: it has no animation, no RTL, no kerning and no
 * multi-line text editor yet.
 */

#ifndef VQE_H
#define VQE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vqe_node    vqe_node_t;
typedef struct vqe_display vqe_display_t;
typedef struct vqe_font    vqe_font_t;

/*============================================================================
 * COLOUR AND AREA
 *===========================================================================*/

typedef struct {
    uint8_t r, g, b;
} vqe_color_t;

#define VQE_RGB(r, g, b) ((vqe_color_t){ (uint8_t)(r), (uint8_t)(g), (uint8_t)(b) })
#define VQE_WHITE        VQE_RGB(255, 255, 255)
#define VQE_BLACK        VQE_RGB(0, 0, 0)

vqe_color_t vqe_hex(uint32_t rgb);
/** amount 0 = a, 255 = b. */
vqe_color_t vqe_mix(vqe_color_t a, vqe_color_t b, uint8_t amount);

typedef struct {
    int32_t x1, y1, x2, y2;   /**< inclusive corners */
} vqe_area_t;

static inline int32_t vqe_area_w(vqe_area_t a) { return a.x2 - a.x1 + 1; }
static inline int32_t vqe_area_h(vqe_area_t a) { return a.y2 - a.y1 + 1; }

/*============================================================================
 * STYLE
 *===========================================================================*/

typedef enum {
    VQE_ALIGN_START = 0,
    VQE_ALIGN_CENTER,
    VQE_ALIGN_END,
    VQE_ALIGN_STRETCH,
    VQE_ALIGN_BETWEEN
} vqe_align_t;

typedef enum {
    VQE_FLOW_NONE = 0,
    VQE_FLOW_ROW,
    VQE_FLOW_COLUMN
} vqe_flow_t;

typedef enum {
    VQE_TEXT_LEFT = 0,
    VQE_TEXT_CENTER,
    VQE_TEXT_RIGHT
} vqe_text_align_t;

/** Width or height: size to the content. */
#define VQE_SIZE_CONTENT (-1)

typedef struct {
    vqe_color_t bg;                 /**< fill                          */
    vqe_color_t border;
    vqe_color_t text;
    vqe_color_t accent;             /**< filled part, checked track    */
    vqe_color_t track;              /**< unfilled part                 */
    vqe_color_t knob;

    uint8_t  bg_opa;                /**< 0..255                        */
    uint8_t  border_opa;
    uint8_t  shadow_opa;

    int16_t  border_w;
    int16_t  radius;

    int16_t  pad_top, pad_right, pad_bottom, pad_left;
    int16_t  margin_top, margin_right, margin_bottom, margin_left;

    int32_t  w, h;                  /**< fixed px or VQE_SIZE_CONTENT   */
    int16_t  w_pct;                 /**< >0: percent of parent content  */
    int16_t  h_pct;

    bool     grow;                  /**< share free space along flow    */

    uint8_t  shadow_w;
    int16_t  shadow_dy;

    vqe_text_align_t text_align;
    bool     wrap;                  /**< labels wrap at their width      */
    uint8_t  opa;                   /**< 0..255, applies to the subtree  */

    vqe_color_t bg2;                /**< second stop when gradient      */
    bool     gradient;              /**< vertical bg -> bg2 gradient     */

    int8_t   letter_space;          /**< extra px between glyphs       */
    int8_t   line_space;            /**< extra px between lines        */
    int16_t  min_w, min_h;
    /** Border sides: 0 = all, else TOP|BOTTOM|LEFT|RIGHT bits. */
    uint8_t  border_side;
} vqe_style_t;

enum {
    VQE_SIDE_TOP    = 1u << 0,
    VQE_SIDE_BOTTOM = 1u << 1,
    VQE_SIDE_LEFT   = 1u << 2,
    VQE_SIDE_RIGHT  = 1u << 3
};

void vqe_style_init(vqe_style_t * s);
void vqe_style_pad(vqe_style_t * s, int16_t all);
void vqe_style_pad_hor(vqe_style_t * s, int16_t hor);
void vqe_style_pad_ver(vqe_style_t * s, int16_t ver);
void vqe_style_margin(vqe_style_t * s, int16_t all);

/*============================================================================
 * NODES
 *===========================================================================*/

typedef enum {
    VQE_NODE_PLAIN = 0,
    VQE_NODE_LABEL,
    VQE_NODE_BAR,
    VQE_NODE_SLIDER,
    VQE_NODE_SWITCH,
    VQE_NODE_CHECKBOX,
    VQE_NODE_ARC,
    VQE_NODE_CHART,
    VQE_NODE_TEXTAREA,
    VQE_NODE_PICKER,
    VQE_NODE_IMAGE,
    VQE_NODE_PATH
} vqe_kind_t;

/** Vector path. Build with vqe_path_parse() or the move/line/curve calls. */
typedef struct vqe_path vqe_path_t;

vqe_path_t *vqe_path_new(void);
void        vqe_path_free(vqe_path_t * path);
void        vqe_path_reset(vqe_path_t * path);
bool        vqe_path_parse(vqe_path_t * path, const char * svg);
void        vqe_path_move_to(vqe_path_t * path, float x, float y);
void        vqe_path_line_to(vqe_path_t * path, float x, float y);
void        vqe_path_quad_to(vqe_path_t * path, float cx, float cy,
                             float x, float y);
void        vqe_path_cubic_to(vqe_path_t * path, float c1x, float c1y,
                              float c2x, float c2y, float x, float y);
void        vqe_path_close(vqe_path_t * path);

enum {
    VQE_FLAG_CLICKABLE = 1u << 0,
    VQE_FLAG_CHECKED   = 1u << 1,
    VQE_FLAG_PRESSED   = 1u << 2,
    VQE_FLAG_SCROLL    = 1u << 3,
    VQE_FLAG_HIDDEN    = 1u << 4,
    VQE_FLAG_ABS       = 1u << 5,
    VQE_FLAG_FOCUS     = 1u << 6,
    VQE_FLAG_CLIP      = 1u << 7,
    VQE_FLAG_MULTILINE = 1u << 8,
    VQE_FLAG_SCROLLBAR = 1u << 9
};

#define VQE_TEXT_MAX 160
#define VQE_POINTS_MAX 64

struct vqe_node {
    vqe_node_t * parent, * first, * last, * next, * prev;

    vqe_kind_t  kind;
    uint32_t    flags;

    vqe_style_t style;
    vqe_style_t style_pressed;   /**< optional; bg_opa 0 = derive */
    vqe_style_t style_checked;

    vqe_flow_t  flow;
    vqe_align_t main_align;
    vqe_align_t cross_align;
    int16_t     gap;

    /* Result of the last layout. Absolute, inclusive pixel corners. */
    int32_t x, y, w, h;

    int32_t scroll_y;
    int32_t content_h;

    char        text[VQE_TEXT_MAX];
    char        placeholder[VQE_TEXT_MAX];   /**< textarea prompt          */
    char        options[VQE_TEXT_MAX];       /**< picker options, \n separated */
    vqe_font_t * font;

    int32_t value;               /**< bar, slider, arc, switch state */
    int32_t min, max;
    int32_t points[VQE_POINTS_MAX];
    int32_t point_count;

    /** Absolute placement inside the parent (VQE_FLAG_ABS). */
    int16_t abs_h, abs_v;
    int16_t abs_dx, abs_dy;

    int32_t cursor;              /**< textarea caret, 0..strlen       */
    bool    masked;              /**< textarea password mode          */

    /* Image nodes. img_mode: 1 = RGB565 mask (0xFFFF transparent), the
     * source colour is replaced by img_tint; 2 = 0xAARRGGBB pixels;
     * 3 = opaque 0xAARRGGBB (alpha byte ignored, 1:1 blits use memcpy). */
    const void * img_data;
    int16_t     img_w, img_h;
    uint8_t     img_mode;
    uint8_t     img_scale;
    vqe_color_t img_tint;

    /* Vector path nodes. The caller owns the path; the node only borrows it. */
    vqe_path_t * path;
    int32_t      path_w, path_h;   /**< viewbox, 0 = path bounds         */

    void * user;
    void (*on_tap)(vqe_node_t * node, void * user);
    void (*on_change)(vqe_node_t * node, int32_t value, void * user);
};

/** Create a plain node. A NULL parent makes it a root. */
vqe_node_t * vqe_node_new(vqe_node_t * parent);
void         vqe_node_delete(vqe_node_t * node);

void vqe_node_set_flow(vqe_node_t * n, vqe_flow_t flow,
                       vqe_align_t main, vqe_align_t cross, int16_t gap);
void vqe_node_set_size(vqe_node_t * n, int32_t w, int32_t h);
void vqe_node_set_pct(vqe_node_t * n, int16_t w_pct, int16_t h_pct);
void vqe_node_set_pad(vqe_node_t * n, int16_t all);
void vqe_node_set_bg(vqe_node_t * n, vqe_color_t colour, uint8_t opa);
void vqe_node_set_text(vqe_node_t * n, const char * text);
void vqe_node_set_value(vqe_node_t * n, int32_t value);
void vqe_node_add_point(vqe_node_t * n, int32_t value);
void vqe_node_set_range(vqe_node_t * n, int32_t min, int32_t max);

/** Place a node absolutely inside its parent's content box. */
void vqe_node_align(vqe_node_t * n, vqe_align_t hor, vqe_align_t ver,
                    int16_t dx, int16_t dy);
/** Absolute position relative to the parent's content box. */
void vqe_node_set_pos(vqe_node_t * n, int16_t x, int16_t y);
void vqe_node_set_opa(vqe_node_t * n, uint8_t opa);
void vqe_node_set_multiline(vqe_node_t * n, bool on);

/* Widgets. All take an existing parent and return the new node. */
void vqe_node_set_path(vqe_node_t * n, vqe_path_t * path,
                       int32_t view_w, int32_t view_h);
/** Create a path node filled with @p tint. */
vqe_node_t * vqe_path_node(vqe_node_t * parent, vqe_path_t * path,
                           int32_t view_w, int32_t view_h, vqe_color_t tint);

vqe_node_t * vqe_label(vqe_node_t * parent, const char * text,
                       vqe_font_t * font, vqe_color_t ink);
vqe_node_t * vqe_bar(vqe_node_t * parent);
vqe_node_t * vqe_slider(vqe_node_t * parent);
vqe_node_t * vqe_switch(vqe_node_t * parent);
vqe_node_t * vqe_checkbox(vqe_node_t * parent, const char * label,
                          vqe_font_t * font, bool on);
vqe_node_t * vqe_arc(vqe_node_t * parent);
vqe_node_t * vqe_chart(vqe_node_t * parent);

/**
 * A bitmap drawn at scale (1 = native). The RGB565 mask treats 0xFFFF as
 * transparent and paints every other pixel with tint.
 */
vqe_node_t * vqe_image_mask(vqe_node_t * parent, const uint16_t * mask,
                            int32_t w, int32_t h, vqe_color_t tint,
                            int32_t scale);
/** A 0xAARRGGBB bitmap drawn at scale (nearest neighbour). */
vqe_node_t * vqe_image_rgba(vqe_node_t * parent, const uint32_t * pixels,
                            int32_t w, int32_t h, int32_t scale);
/** Fully opaque 0xAARRGGBB bitmap; 1:1 blits are a straight row copy. */
vqe_node_t * vqe_image_opaque(vqe_node_t * parent, const uint32_t * pixels,
                              int32_t w, int32_t h);

/** Single-line field. "+" separated options become a picker. */
vqe_node_t * vqe_textarea(vqe_node_t * parent, const char * placeholder,
                          vqe_font_t * font, vqe_color_t ink);
vqe_node_t * vqe_picker(vqe_node_t * parent, const char * options,
                        vqe_font_t * font, vqe_color_t ink);
void         vqe_picker_set_options(vqe_node_t * n, const char * options);
int32_t      vqe_picker_index(vqe_node_t * n);
void         vqe_picker_choose(vqe_node_t * n, int32_t index);
const char * vqe_picker_text(vqe_node_t * n);

/** Button: a padded surface with a centred label child. */
vqe_node_t * vqe_button(vqe_node_t * parent, const char * label,
                        vqe_font_t * font, vqe_color_t bg, vqe_color_t ink,
                        int16_t radius);

void vqe_node_set_tap(vqe_node_t * n, void (*cb)(vqe_node_t *, void *),
                      void * user);
void vqe_node_set_change(vqe_node_t * n, void (*cb)(vqe_node_t *, int32_t, void *),
                         void * user);

bool vqe_node_checked(vqe_node_t * n);
void vqe_node_set_checked(vqe_node_t * n, bool on);

/*============================================================================
 * LAYOUT
 *===========================================================================*/

/**
 * Lay out a tree inside a w x h box, then update ancestors' content height.
 * Call it before drawing. It is safe to call every frame.
 */
void vqe_layout(vqe_node_t * root, int32_t w, int32_t h);

/** Topmost node under a point, honouring scroll and clipping. */
vqe_node_t * vqe_node_hit(vqe_node_t * root, int32_t x, int32_t y);

/*============================================================================
 * FONT
 *===========================================================================*/

/** Load a TrueType font at a pixel size. Cached by path and size. */
vqe_font_t * vqe_font_open(const char * ttf_path, int32_t px);
/** Same, with synthetic weight (0 regular, 1 medium, 2 bold) and italic
 *  shear. Cached by path, size and style. */
vqe_font_t * vqe_font_open_style(const char * ttf_path, int32_t px,
                                uint8_t weight, uint8_t italic);
void         vqe_font_close_all(void);

int32_t vqe_font_height(vqe_font_t * font);
int32_t vqe_font_line_height(vqe_font_t * font);
int32_t vqe_font_width(vqe_font_t * font, const char * text, int32_t max_w);

/*============================================================================
 * DISPLAY
 *===========================================================================*/

typedef void (*vqe_flush_cb)(void * user, const vqe_area_t * area,
                             const uint32_t * fb);

vqe_display_t * vqe_display_create(int32_t w, int32_t h, uint32_t * fb);
void            vqe_display_free(vqe_display_t * d);
void            vqe_display_set_root(vqe_display_t * d, vqe_node_t * root);
/** Swap the surface, e.g. after a double buffer flip. */
void            vqe_display_set_fb(vqe_display_t * d, uint32_t * fb);
/** Swap the surface and set its row pitch in pixels. Use this when the
 *  framebuffer pitch is padded beyond the width (DRM dumb buffers). */
void            vqe_display_set_fb_stride(vqe_display_t * d, uint32_t * fb,
                                          int32_t stride);
void            vqe_display_set_flush(vqe_display_t * d,
                                      vqe_flush_cb cb, void * user);
/** A refresh normally clears/black-fills behind the root. Pass false when the
 * caller's root paints every pixel (saves a full-screen pass per frame). */
void            vqe_display_set_clear(vqe_display_t * d, bool on);
/** Layout the root tree and draw it into the framebuffer. */
void            vqe_display_refresh(vqe_display_t * d);

/*============================================================================
 * TIME AND TIMERS
 *===========================================================================*/

uint32_t vqe_time(void);
void     vqe_tick(uint32_t ms);
int32_t  vqe_timer_add(uint32_t period_ms, void (*cb)(void *), void * user);
void     vqe_timer_cancel(int32_t id);

/*============================================================================
 * INPUT
 *===========================================================================*/

/**
 * Feed one pointer event. A press over a switch, checkbox or slider changes
 * its value and calls on_change; a complete click calls on_tap.
 * @return true when a node handled the event.
 */
bool vqe_input_pointer(vqe_display_t * d, int32_t x, int32_t y, bool down);
/** Move while pressed: drags a slider. */
bool vqe_input_move(vqe_display_t * d, int32_t x, int32_t y);

/** Type into the focused textarea. ch = 0 does nothing. */
bool vqe_input_key(vqe_display_t * d, uint32_t ch);
bool vqe_input_backspace(vqe_display_t * d);
void vqe_input_blur(vqe_display_t * d);

/** Keyboard focus: Tab moves, Enter activates, arrows move the caret. */
bool vqe_input_focus_next(vqe_display_t * d);
bool vqe_input_focus_prev(vqe_display_t * d);
bool vqe_input_focus_activate(vqe_display_t * d);
bool vqe_input_cursor(vqe_display_t * d, int32_t delta);

/*============================================================================
 * ANIMATION
 *===========================================================================*/

/** Fade a node (and its children) to an opacity over @p ms. */
void vqe_anim_fade(vqe_node_t * n, uint8_t to, uint32_t ms);
/** Animate a scroll container to a y offset. */
void vqe_anim_scroll(vqe_node_t * n, int32_t to, uint32_t ms);
/** Stop every animation on a node. */
void vqe_anim_stop(vqe_node_t * n);

/*============================================================================
 * PROFILER (debug)
 *===========================================================================*/

/** Enable/disable per-node-kind draw timing. */
void vqe_prof_enable(int on);
void vqe_prof_reset(void);
/** Accumulated draw time and call count for one node kind. */
void vqe_prof_get(int kind, int64_t * us, uint64_t * calls);
/** Slowest single node draws (index 0..9, unsorted). img: node has a bitmap. */
void vqe_prof_slow_get(int i, int64_t * us, int32_t * w, int32_t * h,
                       int32_t * kind, int32_t * img);
/** Extra fields for a slow entry: background opacity and corner radius. */
void vqe_prof_slow_get2(int i, int32_t * opa, int32_t * radius);

#ifdef __cplusplus
}
#endif

#endif /* VQE_H */
