/* qeaf_responsive.h - responsive layout and interaction metrics for QEAF.
 *
 * Two responsive layers:
 *
 *   layout / adaptive   one LayoutMetrics derived from the output size,
 *                       physical DPI, rotation transform, safe-area insets,
 *                       orientation, window class and input kind; breakpoints
 *                       and a grid helper for 2-column <-> many-column reflow;
 *   latency / pacing    a frame model for the UI thread: VSync deadline,
 *                       touch latency, overlay vs background queue pressure
 *                       and a throttle decision.
 *
 * Everything goes through one metrics struct, which is the fix for the
 * classic rotation bug (hard-coded px or a forgotten output transform): the
 * hit-test rect and the safe insets are recomputed from the same numbers.
 *
 * Header-only C11, freestanding: no libc, no allocation, no float.
 */
#ifndef VQEAF_QEAF_RESPONSIVE_H
#define VQEAF_QEAF_RESPONSIVE_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_RESP_DPI_BASE 160
#define QEAF_RESP_COMPACT_MAX 599
#define QEAF_RESP_MEDIUM_MAX 839
#define QEAF_RESP_SHORT_MAX 479

#define QEAF_RESP_TOUCH_DP 48
#define QEAF_RESP_MOUSE_DP 32
#define QEAF_RESP_KEY_DP 24
#define QEAF_RESP_PAD_DP 32

/* Layout policy defaults (dp). */
#define QEAF_RESP_CONTENT_MAX_DP 840
#define QEAF_RESP_MODAL_MEDIUM_DP 560
#define QEAF_RESP_MODAL_EXPANDED_DP 640
#define QEAF_RESP_NAV_BAR_DP 56
#define QEAF_RESP_NAV_RAIL_DP 80

#define QEAF_RESP_NAV_BOTTOM 0u
#define QEAF_RESP_NAV_RAIL 1u

#define QEAF_RESP_PORTRAIT 0u
#define QEAF_RESP_LANDSCAPE 1u
#define QEAF_RESP_SQUARE 2u

#define QEAF_RESP_COMPACT 0u
#define QEAF_RESP_MEDIUM 1u
#define QEAF_RESP_EXPANDED 2u

#define QEAF_RESP_SHORT 0u
#define QEAF_RESP_TALL 1u

#define QEAF_RESP_INPUT_TOUCH 0u
#define QEAF_RESP_INPUT_MOUSE 1u
#define QEAF_RESP_INPUT_KEYBOARD 2u
#define QEAF_RESP_INPUT_GAMEPAD 3u

/* Reflow change bits. */
#define QEAF_RESP_CHANGED_SIZE 1u
#define QEAF_RESP_CHANGED_ORIENTATION 2u
#define QEAF_RESP_CHANGED_DENSITY 4u
#define QEAF_RESP_CHANGED_INSETS 8u
#define QEAF_RESP_CHANGED_INPUT 16u
#define QEAF_RESP_CHANGED_CLASS 32u

/* Frame priorities, higher wins. */
#define QEAF_RESP_PRIO_BACKGROUND 0u
#define QEAF_RESP_PRIO_NORMAL 1u
#define QEAF_RESP_PRIO_UI 2u
#define QEAF_RESP_PRIO_OVERLAY 3u

/* Known OS integration issues (symptom -> cause -> fix). */
#define QEAF_RESP_ISSUE_NONE 0u
#define QEAF_RESP_ISSUE_HARD_PX 1u
#define QEAF_RESP_ISSUE_IME 2u
#define QEAF_RESP_ISSUE_OVERLAY_STALL 3u

typedef struct {
    int32_t left, top, right, bottom;   /* physical pixels */
} qeaf_resp_insets_t;

/* Output as the compositor sees it (DRM/KMS, Wayland or X11). */
typedef struct {
    int32_t width_px;
    int32_t height_px;
    int32_t physical_w_mm;
    int32_t physical_h_mm;
    uint8_t transform;   /* 0, 1, 2, 3 = 0/90/180/270 degrees */
    uint8_t input;       /* QEAF_RESP_INPUT_* */
} qeaf_resp_output_t;

typedef struct {
    qeaf_resp_output_t output;
    qeaf_resp_insets_t status;
    qeaf_resp_insets_t cutout;
    qeaf_resp_insets_t ime;
    qeaf_resp_insets_t gesture;
} qeaf_resp_config_t;

/* The single source of truth for layout and hit-testing. */
typedef struct {
    int32_t width_dp;
    int32_t height_dp;
    int32_t dpi;
    int32_t scale_q8;        /* 256 = mdpi (160 dpi) */
    uint8_t orientation;
    uint8_t window_class;
    uint8_t size_class;
    uint8_t input;
    qeaf_resp_insets_t insets; /* combined, in dp */
    qeaf_resp_insets_t safe;   /* same values as a named inset set */
    int32_t safe_x, safe_y, safe_w, safe_h;
    int32_t ime_dp;            /* IME inset alone, in dp (0 = hidden) */
} qeaf_resp_metrics_t;

/* Rectangle in dp used by the responsive layout helpers below. */
typedef struct {
    int32_t x, y, w, h;
} qeaf_resp_rect_t;

typedef struct {
    int32_t page;
    int32_t scroll;
    int32_t focused;
} qeaf_resp_state_t;

typedef struct {
    int32_t x, y, w, h;
    int32_t columns;
    int32_t rows;
} qeaf_resp_grid_t;

typedef struct {
    uint32_t vsync_ms;
    uint32_t frame_start_ms;
    uint32_t input_ms;
    uint32_t last_latency_ms;
    uint32_t overlay_pending;
    uint32_t background_pending;
    uint8_t ui_priority;
    uint8_t dropped;
} qeaf_resp_frame_t;

typedef struct {
    const char *symptom;
    const char *cause;
    const char *fix;
} qeaf_resp_issue_t;

static inline int32_t qeaf_resp_clamp(int32_t value, int32_t low, int32_t high)
{
    if(value < low) return low;
    if(value > high) return high;
    return value;
}

static inline int32_t qeaf_resp_max(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

/* Physical DPI from a pixel size and its millimetres, rounded. */
static inline int32_t qeaf_resp_dpi(int32_t px, int32_t mm)
{
    if(px <= 0 || mm <= 0) return QEAF_RESP_DPI_BASE;
    int32_t dpi = (int32_t)(((int64_t)px * 254 + mm * 5) / (mm * 10));
    return qeaf_resp_clamp(dpi, 72, 640);
}

/* Applies the output transform: 90/270 swap width and height. */
static inline void qeaf_resp_oriented(const qeaf_resp_output_t *output,
                                      int32_t *width, int32_t *height,
                                      int32_t *width_mm, int32_t *height_mm)
{
    int swap = output != NULL && (output->transform & 1u) != 0u;
    int32_t w = output != NULL ? output->width_px : 0;
    int32_t h = output != NULL ? output->height_px : 0;
    int32_t wm = output != NULL ? output->physical_w_mm : 0;
    int32_t hm = output != NULL ? output->physical_h_mm : 0;
    if(width != NULL) *width = swap ? h : w;
    if(height != NULL) *height = swap ? w : h;
    if(width_mm != NULL) *width_mm = swap ? hm : wm;
    if(height_mm != NULL) *height_mm = swap ? wm : hm;
}

static inline uint8_t qeaf_resp_orientation(int32_t width_dp, int32_t height_dp)
{
    if(width_dp <= 0 || height_dp <= 0) return QEAF_RESP_PORTRAIT;
    int32_t longer = width_dp > height_dp ? width_dp : height_dp;
    int32_t diff = width_dp > height_dp ? width_dp - height_dp : height_dp - width_dp;
    if((int64_t)diff * 100 <= longer) return QEAF_RESP_SQUARE;
    return width_dp > height_dp ? QEAF_RESP_LANDSCAPE : QEAF_RESP_PORTRAIT;
}

static inline uint8_t qeaf_resp_window_class(int32_t width_dp)
{
    if(width_dp <= QEAF_RESP_COMPACT_MAX) return QEAF_RESP_COMPACT;
    if(width_dp <= QEAF_RESP_MEDIUM_MAX) return QEAF_RESP_MEDIUM;
    return QEAF_RESP_EXPANDED;
}

static inline uint8_t qeaf_resp_size_class(int32_t height_dp)
{
    return height_dp <= QEAF_RESP_SHORT_MAX ? QEAF_RESP_SHORT : QEAF_RESP_TALL;
}

static inline const char *qeaf_resp_orientation_name(uint8_t orientation)
{
    switch(orientation) {
    case QEAF_RESP_LANDSCAPE: return "landscape";
    case QEAF_RESP_SQUARE: return "square";
    default: return "portrait";
    }
}

static inline const char *qeaf_resp_window_class_name(uint8_t window_class)
{
    switch(window_class) {
    case QEAF_RESP_MEDIUM: return "medium";
    case QEAF_RESP_EXPANDED: return "expanded";
    default: return "compact";
    }
}

static inline const char *qeaf_resp_input_name(uint8_t input)
{
    switch(input) {
    case QEAF_RESP_INPUT_MOUSE: return "mouse";
    case QEAF_RESP_INPUT_KEYBOARD: return "keyboard";
    case QEAF_RESP_INPUT_GAMEPAD: return "gamepad";
    default: return "touch";
    }
}

static inline const char *qeaf_resp_priority_name(uint8_t priority)
{
    switch(priority) {
    case QEAF_RESP_PRIO_OVERLAY: return "overlay";
    case QEAF_RESP_PRIO_UI: return "ui";
    case QEAF_RESP_PRIO_NORMAL: return "normal";
    default: return "background";
    }
}

/* ---- one LayoutMetrics for everything ---------------------------------- */
static inline int32_t qeaf_resp_px_to_dp(int32_t px, int32_t scale_q8)
{
    if(scale_q8 <= 0) return px;
    return (int32_t)((int64_t)px * 256 / scale_q8);
}

static inline int32_t qeaf_resp_dp_to_px(int32_t dp, int32_t scale_q8)
{
    if(scale_q8 <= 0) return dp;
    return (int32_t)((int64_t)dp * scale_q8 / 256);
}

/* Combines output, DPI, transform, insets and input into one struct. Insets
 * in the config are physical pixels; the result is in dp. */
static inline qeaf_resp_metrics_t qeaf_resp_update(
    const qeaf_resp_config_t *config)
{
    qeaf_resp_metrics_t metrics;
    for(size_t i = 0; i < sizeof(metrics); i++) ((uint8_t *)&metrics)[i] = 0;
    if(config == NULL) return metrics;

    int32_t width_px = 0, height_px = 0, width_mm = 0, height_mm = 0;
    qeaf_resp_oriented(&config->output, &width_px, &height_px, &width_mm,
                       &height_mm);
    metrics.dpi = qeaf_resp_dpi(width_px, width_mm);
    metrics.scale_q8 = metrics.dpi * 256 / QEAF_RESP_DPI_BASE;
    if(metrics.scale_q8 < 64) metrics.scale_q8 = 64;
    metrics.width_dp = qeaf_resp_px_to_dp(width_px, metrics.scale_q8);
    metrics.height_dp = qeaf_resp_px_to_dp(height_px, metrics.scale_q8);
    metrics.orientation = qeaf_resp_orientation(metrics.width_dp,
                                                metrics.height_dp);
    metrics.window_class = qeaf_resp_window_class(metrics.width_dp);
    metrics.size_class = qeaf_resp_size_class(metrics.height_dp);
    metrics.input = config->output.input;

    const qeaf_resp_insets_t *sets[4] = {
        &config->status, &config->cutout, &config->ime, &config->gesture
    };
    qeaf_resp_insets_t px = { 0, 0, 0, 0 };
    for(int i = 0; i < 4; i++) {
        px.left = qeaf_resp_max(px.left, sets[i]->left);
        px.top = qeaf_resp_max(px.top, sets[i]->top);
        px.right = qeaf_resp_max(px.right, sets[i]->right);
        px.bottom = qeaf_resp_max(px.bottom, sets[i]->bottom);
    }
    metrics.insets.left = qeaf_resp_px_to_dp(px.left, metrics.scale_q8);
    metrics.insets.top = qeaf_resp_px_to_dp(px.top, metrics.scale_q8);
    metrics.insets.right = qeaf_resp_px_to_dp(px.right, metrics.scale_q8);
    metrics.insets.bottom = qeaf_resp_px_to_dp(px.bottom, metrics.scale_q8);
    metrics.safe = metrics.insets;
    metrics.safe_x = metrics.insets.left;
    metrics.safe_y = metrics.insets.top;
    metrics.safe_w = metrics.width_dp - metrics.insets.left -
                     metrics.insets.right;
    metrics.safe_h = metrics.height_dp - metrics.insets.top -
                     metrics.insets.bottom;
    if(metrics.safe_w < 0) metrics.safe_w = 0;
    if(metrics.safe_h < 0) metrics.safe_h = 0;
    metrics.ime_dp = qeaf_resp_px_to_dp(
        qeaf_resp_max(qeaf_resp_max(config->ime.left, config->ime.right),
                      qeaf_resp_max(config->ime.top, config->ime.bottom)),
        metrics.scale_q8);
    return metrics;
}

/* ---- adaptive layout rects in dp --------------------------------------- */

static inline qeaf_resp_rect_t qeaf_resp_rect(int32_t x, int32_t y,
                                              int32_t w, int32_t h)
{
    qeaf_resp_rect_t r;
    r.x = x; r.y = y; r.w = w; r.h = h;
    return r;
}

/* Safe area derived in qeaf_resp_update, in dp. */
static inline qeaf_resp_rect_t qeaf_resp_safe_rect(
    const qeaf_resp_metrics_t *metrics)
{
    if(metrics == NULL) return qeaf_resp_rect(0, 0, 0, 0);
    return qeaf_resp_rect(metrics->safe_x, metrics->safe_y,
                          metrics->safe_w, metrics->safe_h);
}

/* The whole logical surface. Native OS apps (shell, browser, IoT) paint edge
 * to edge under the status bar and home indicator; QEAPP backgrounds should
 * do the same. */
static inline qeaf_resp_rect_t qeaf_resp_full_rect(
    const qeaf_resp_metrics_t *metrics)
{
    if(metrics == NULL) return qeaf_resp_rect(0, 0, 0, 0);
    return qeaf_resp_rect(0, 0, metrics->width_dp, metrics->height_dp);
}

/* Edge-to-edge content: the full surface minus the IME, so the app stays
 * visible above the keyboard but still paints under the system bars. */
static inline qeaf_resp_rect_t qeaf_resp_edge_to_edge_rect(
    const qeaf_resp_metrics_t *metrics)
{
    if(metrics == NULL) return qeaf_resp_rect(0, 0, 0, 0);
    int32_t height = metrics->height_dp - metrics->ime_dp;
    if(height < 0) height = 0;
    return qeaf_resp_rect(0, 0, metrics->width_dp, height);
}

/* Horizontal page gutter: compact 16 dp, medium 24 dp, expanded 32 dp. */
static inline int32_t qeaf_resp_gutter_dp(uint8_t window_class)
{
    if(window_class == QEAF_RESP_EXPANDED) return 32;
    if(window_class == QEAF_RESP_MEDIUM) return 24;
    return 16;
}

/* Centred content column clipped to max_width_dp (<= 0 uses 840 dp). */
static inline qeaf_resp_rect_t qeaf_resp_content_rect(
    const qeaf_resp_metrics_t *metrics, int32_t max_width_dp)
{
    int32_t max_w = max_width_dp > 0 ? max_width_dp : QEAF_RESP_CONTENT_MAX_DP;
    qeaf_resp_rect_t safe = qeaf_resp_safe_rect(metrics);
    if(max_w > safe.w) max_w = safe.w;
    if(max_w < 0) max_w = 0;
    return qeaf_resp_rect(safe.x + (safe.w - max_w) / 2, safe.y,
                          max_w, safe.h);
}

/* Navigation policy: bottom bar on compact, rail on medium/expanded. */
static inline uint8_t qeaf_resp_nav_mode(const qeaf_resp_metrics_t *metrics)
{
    if(metrics != NULL && metrics->window_class == QEAF_RESP_COMPACT)
        return QEAF_RESP_NAV_BOTTOM;
    return QEAF_RESP_NAV_RAIL;
}

static inline const char *qeaf_resp_nav_mode_name(uint8_t mode)
{
    return mode == QEAF_RESP_NAV_RAIL ? "rail" : "bottom";
}

static inline int32_t qeaf_resp_nav_bar_height_dp(void)
{
    return QEAF_RESP_NAV_BAR_DP;
}

static inline int32_t qeaf_resp_nav_rail_width_dp(void)
{
    return QEAF_RESP_NAV_RAIL_DP;
}

/* Modal sheet width: compact fills safe area minus 16 dp side margins, medium
 * caps at 560 dp, expanded at 640 dp. */
static inline int32_t qeaf_resp_modal_width_dp(
    const qeaf_resp_metrics_t *metrics)
{
    if(metrics == NULL) return 0;
    if(metrics->window_class == QEAF_RESP_EXPANDED) {
        int32_t limit = metrics->safe_w - 64;
        int32_t w = QEAF_RESP_MODAL_EXPANDED_DP;
        if(limit < w) w = limit;
        return w > 0 ? w : metrics->safe_w;
    }
    if(metrics->window_class == QEAF_RESP_MEDIUM) {
        int32_t limit = metrics->safe_w - 48;
        int32_t w = QEAF_RESP_MODAL_MEDIUM_DP;
        if(limit < w) w = limit;
        return w > 0 ? w : metrics->safe_w;
    }
    {
        int32_t w = metrics->safe_w - 32;
        return w > 0 ? w : metrics->safe_w;
    }
}

/* Centred modal rect of height_dp capped to the safe area. */
static inline qeaf_resp_rect_t qeaf_resp_dialog_rect(
    const qeaf_resp_metrics_t *metrics, int32_t height_dp)
{
    qeaf_resp_rect_t safe = qeaf_resp_safe_rect(metrics);
    int32_t w = qeaf_resp_modal_width_dp(metrics);
    int32_t h = height_dp;
    if(h > safe.h) h = safe.h;
    if(h < 0) h = 0;
    return qeaf_resp_rect(safe.x + (safe.w - w) / 2,
                          safe.y + (safe.h - h) / 2, w, h);
}

static inline int32_t qeaf_resp_ime_inset_dp(
    const qeaf_resp_metrics_t *metrics)
{
    return metrics != NULL ? metrics->ime_dp : 0;
}

static inline int qeaf_resp_ime_visible(const qeaf_resp_metrics_t *metrics)
{
    return metrics != NULL && metrics->ime_dp > 0;
}

/* Convenience: the metrics an app uses while drawing into a QEAPP canvas of
 * canvas_w x canvas_h px. Do NOT pass the physical panel size here: the panel
 * mapping (and its 1.5x scale) belongs to qeaf_resp_present(). Mixing the two
 * makes dp_to_px 1.5x too large and content overflows the canvas. */
static inline qeaf_resp_metrics_t qeaf_resp_canvas_metrics(
    int32_t canvas_w, int32_t canvas_h, int32_t physical_w_mm,
    int32_t physical_h_mm, uint8_t input)
{
    qeaf_resp_config_t config;
    for(size_t i = 0; i < sizeof(config); i++) ((uint8_t *)&config)[i] = 0;
    config.output.width_px = canvas_w;
    config.output.height_px = canvas_h;
    config.output.physical_w_mm = physical_w_mm;
    config.output.physical_h_mm = physical_h_mm;
    config.output.input = input;
    return qeaf_resp_update(&config);
}

/* Minimum physical touch target for the input kind, in dp. */
static inline int32_t qeaf_resp_touch_target_dp(uint8_t input)
{
    switch(input) {
    case QEAF_RESP_INPUT_MOUSE: return QEAF_RESP_MOUSE_DP;
    case QEAF_RESP_INPUT_KEYBOARD: return QEAF_RESP_KEY_DP;
    case QEAF_RESP_INPUT_GAMEPAD: return QEAF_RESP_PAD_DP;
    default: return QEAF_RESP_TOUCH_DP;
    }
}

/* Extra hit slop around a target, in dp. */
static inline int32_t qeaf_resp_hit_slop_dp(uint8_t input)
{
    switch(input) {
    case QEAF_RESP_INPUT_TOUCH: return 8;
    case QEAF_RESP_INPUT_MOUSE: return 4;
    default: return 0;
    }
}

/* ---- adaptive grid ----------------------------------------------------- */
static inline int32_t qeaf_resp_columns(const qeaf_resp_metrics_t *metrics,
                                        int32_t min_item_dp, int32_t gap_dp)
{
    if(metrics == NULL || min_item_dp <= 0) return 1;
    if(gap_dp < 0) gap_dp = 0;
    if(min_item_dp > 0x3FFFFFFF - gap_dp) return 1;
    int32_t columns = (metrics->safe_w + gap_dp) / (min_item_dp + gap_dp);
    if(columns < 1) columns = 1;
    if(columns > 8) columns = 8;
    return columns;
}

static inline int32_t qeaf_resp_cell_w(const qeaf_resp_metrics_t *metrics,
                                       int32_t columns, int32_t gap_dp)
{
    if(metrics == NULL || columns <= 0) return 0;
    if(gap_dp < 0) gap_dp = 0;
    int32_t width = (metrics->safe_w - gap_dp * (columns - 1)) / columns;
    return width > 0 ? width : 0;
}

static inline qeaf_resp_grid_t qeaf_resp_grid(const qeaf_resp_metrics_t *metrics,
                                              int32_t item_count,
                                              int32_t min_item_dp,
                                              int32_t gap_dp,
                                              int32_t item_h_dp,
                                              int32_t origin_y_dp)
{
    qeaf_resp_grid_t grid;
    for(size_t i = 0; i < sizeof(grid); i++) ((uint8_t *)&grid)[i] = 0;
    if(metrics == NULL || item_count <= 0) return grid;
    grid.columns = qeaf_resp_columns(metrics, min_item_dp, gap_dp);
    grid.rows = (item_count + grid.columns - 1) / grid.columns;
    grid.x = metrics->safe_x;
    grid.y = metrics->safe_y + origin_y_dp;
    grid.w = metrics->safe_w;
    grid.h = grid.rows * item_h_dp +
             (grid.rows > 0 ? (grid.rows - 1) * gap_dp : 0);
    return grid;
}

/* Rect of one cell in the adaptive grid, in dp. Returns a zero rect when
 * index is out of range. `origin_y_dp` is added to the safe top. */
static inline qeaf_resp_rect_t qeaf_resp_grid_cell(
    const qeaf_resp_metrics_t *metrics, int32_t index, int32_t item_count,
    int32_t min_item_dp, int32_t gap_dp, int32_t item_h_dp,
    int32_t origin_y_dp)
{
    qeaf_resp_rect_t cell = qeaf_resp_rect(0, 0, 0, 0);
    if(metrics == NULL || index < 0 || index >= item_count ||
       min_item_dp <= 0 || item_h_dp <= 0) return cell;
    int32_t columns = qeaf_resp_columns(metrics, min_item_dp, gap_dp);
    int32_t cell_w = qeaf_resp_cell_w(metrics, columns, gap_dp);
    if(columns <= 0 || cell_w <= 0) return cell;
    int32_t col = index % columns;
    int32_t row = index / columns;
    cell.x = metrics->safe_x + col * (cell_w + gap_dp);
    cell.y = metrics->safe_y + origin_y_dp + row * (item_h_dp + gap_dp);
    cell.w = cell_w;
    cell.h = item_h_dp;
    return cell;
}

/* ---- presentation: canvas -> panel mapping ----------------------------- */
/* The OS presents the app canvas inside the framebuffer. Reserving the status
 * bar and home indicator before scaling is what makes a QEAPP look smaller
 * than the shell: 720x1560 is exactly 2/3 of 1080x2340, so the full panel maps
 * at 1.5x with no bars at all. These helpers model both cases. */
#define QEAF_RESP_PRESENT_FIT 0u      /* contain: letterbox */
#define QEAF_RESP_PRESENT_FILL 1u     /* cover: crop, no bars */
#define QEAF_RESP_PRESENT_STRETCH 2u  /* fill both axes (may distort) */

typedef struct {
    int32_t panel_w;
    int32_t panel_h;
    int32_t canvas_w;
    int32_t canvas_h;
    int32_t view_x;
    int32_t view_y;
    int32_t view_w;
    int32_t view_h;
    int32_t scale_x_q16;
    int32_t scale_y_q16;
    int32_t bar_x;        /* letterbox per axis (FIT) */
    int32_t bar_y;
    int32_t cropped_x;    /* logical pixels cropped (FILL) */
    int32_t cropped_y;
    uint8_t policy;
    uint8_t fullscreen;   /* the view covers the panel exactly */
} qeaf_resp_presentation_t;

static inline qeaf_resp_presentation_t qeaf_resp_present(
    int32_t panel_w, int32_t panel_h, int32_t canvas_w, int32_t canvas_h,
    uint8_t policy)
{
    qeaf_resp_presentation_t out;
    for(size_t i = 0; i < sizeof(out); i++) ((uint8_t *)&out)[i] = 0;
    if(panel_w <= 0 || panel_h <= 0 || canvas_w <= 0 || canvas_h <= 0)
        return out;
    out.panel_w = panel_w;
    out.panel_h = panel_h;
    out.canvas_w = canvas_w;
    out.canvas_h = canvas_h;
    out.policy = policy;
    int64_t sx = (int64_t)panel_w * 65536 / canvas_w;
    int64_t sy = (int64_t)panel_h * 65536 / canvas_h;
    if(policy == QEAF_RESP_PRESENT_STRETCH) {
        out.scale_x_q16 = (int32_t)sx;
        out.scale_y_q16 = (int32_t)sy;
        out.view_w = panel_w;
        out.view_h = panel_h;
    } else if(policy == QEAF_RESP_PRESENT_FILL) {
        int64_t scale = sx > sy ? sx : sy;
        out.scale_x_q16 = (int32_t)scale;
        out.scale_y_q16 = (int32_t)scale;
        out.view_w = (int32_t)((int64_t)canvas_w * scale >> 16);
        out.view_h = (int32_t)((int64_t)canvas_h * scale >> 16);
        out.view_x = (panel_w - out.view_w) / 2;
        out.view_y = (panel_h - out.view_h) / 2;
        out.cropped_x = out.view_w - panel_w;
        out.cropped_y = out.view_h - panel_h;
    } else {
        int64_t scale = sx < sy ? sx : sy;
        out.scale_x_q16 = (int32_t)scale;
        out.scale_y_q16 = (int32_t)scale;
        out.view_w = (int32_t)((int64_t)canvas_w * scale >> 16);
        out.view_h = (int32_t)((int64_t)canvas_h * scale >> 16);
        out.view_x = (panel_w - out.view_w) / 2;
        out.view_y = (panel_h - out.view_h) / 2;
        out.bar_x = out.view_x;
        out.bar_y = out.view_y;
    }
    out.fullscreen = out.view_w == panel_w && out.view_h == panel_h;
    return out;
}

/* Same mapping inside the area left after system insets (the current OS
 * behaviour). view_x/view_y are absolute on the panel. */
static inline qeaf_resp_presentation_t qeaf_resp_present_inset(
    int32_t panel_w, int32_t panel_h, qeaf_resp_insets_t insets,
    int32_t canvas_w, int32_t canvas_h, uint8_t policy)
{
    int32_t area_w = panel_w - insets.left - insets.right;
    int32_t area_h = panel_h - insets.top - insets.bottom;
    if(area_w < 1) area_w = 1;
    if(area_h < 1) area_h = 1;
    qeaf_resp_presentation_t out = qeaf_resp_present(
        area_w, area_h, canvas_w, canvas_h, policy);
    out.view_x += insets.left;
    out.view_y += insets.top;
    out.panel_w = panel_w;
    out.panel_h = panel_h;
    return out;
}

/* Largest logical canvas with the panel's aspect ratio, clamped to the ABI
 * maximum: makes FIT exactly fullscreen for any panel. */
static inline void qeaf_resp_fullscreen_canvas(int32_t panel_w, int32_t panel_h,
                                               int32_t max_w, int32_t max_h,
                                               int32_t *canvas_w,
                                               int32_t *canvas_h)
{
    if(canvas_w != NULL) *canvas_w = 0;
    if(canvas_h != NULL) *canvas_h = 0;
    if(panel_w <= 0 || panel_h <= 0 || max_w <= 0 || max_h <= 0) return;
    int32_t w = max_w;
    int32_t h = (int32_t)((int64_t)max_w * panel_h / panel_w);
    if(h > max_h) {
        h = max_h;
        w = (int32_t)((int64_t)max_h * panel_w / panel_h);
    }
    if(w < 1) w = 1;
    if(h < 1) h = 1;
    if(canvas_w != NULL) *canvas_w = w;
    if(canvas_h != NULL) *canvas_h = h;
}

/* ---- reflow without losing state --------------------------------------- */
static inline uint32_t qeaf_resp_diff(const qeaf_resp_metrics_t *before,
                                      const qeaf_resp_metrics_t *after)
{
    if(before == NULL || after == NULL) return 0;
    uint32_t changed = 0;
    if(before->width_dp != after->width_dp ||
       before->height_dp != after->height_dp)
        changed |= QEAF_RESP_CHANGED_SIZE;
    if(before->orientation != after->orientation)
        changed |= QEAF_RESP_CHANGED_ORIENTATION;
    if(before->dpi != after->dpi || before->scale_q8 != after->scale_q8)
        changed |= QEAF_RESP_CHANGED_DENSITY;
    if(before->safe_x != after->safe_x || before->safe_y != after->safe_y ||
       before->safe_w != after->safe_w || before->safe_h != after->safe_h)
        changed |= QEAF_RESP_CHANGED_INSETS;
    if(before->input != after->input)
        changed |= QEAF_RESP_CHANGED_INPUT;
    if(before->window_class != after->window_class ||
       before->size_class != after->size_class)
        changed |= QEAF_RESP_CHANGED_CLASS;
    return changed;
}

/* Page, scroll and focus deliberately survive a rotation: the Control Center
 * must stay on page 2. Only the geometry is recomputed. */
static inline uint32_t qeaf_resp_reflow(const qeaf_resp_metrics_t *before,
                                       const qeaf_resp_metrics_t *after,
                                       qeaf_resp_state_t *state)
{
    (void)state;
    return qeaf_resp_diff(before, after);
}

/* ---- frame pacing and touch latency ------------------------------------ */
static inline void qeaf_resp_frame_init(qeaf_resp_frame_t *frame,
                                        uint32_t vsync_ms, uint8_t ui_priority)
{
    if(frame == NULL) return;
    for(size_t i = 0; i < sizeof(*frame); i++) ((uint8_t *)frame)[i] = 0;
    frame->vsync_ms = vsync_ms == 0 ? 16 : vsync_ms;
    frame->ui_priority = ui_priority;
}

static inline void qeaf_resp_frame_begin(qeaf_resp_frame_t *frame,
                                         uint32_t now_ms)
{
    if(frame == NULL) return;
    if(frame->frame_start_ms != 0 &&
       now_ms - frame->frame_start_ms > frame->vsync_ms)
        frame->dropped++;
    frame->frame_start_ms = now_ms;
}

static inline void qeaf_resp_frame_input(qeaf_resp_frame_t *frame,
                                         uint32_t now_ms)
{
    if(frame != NULL) frame->input_ms = now_ms;
}

/* Milliseconds from the touch to this point; 0 when no touch is pending. */
static inline uint32_t qeaf_resp_frame_latency(qeaf_resp_frame_t *frame,
                                                uint32_t now_ms)
{
    if(frame == NULL || frame->input_ms == 0) return 0;
    frame->last_latency_ms = now_ms - frame->input_ms;
    return frame->last_latency_ms;
}

/* The current frame already ran past its VSync slot. */
static inline int qeaf_resp_frame_overdue(const qeaf_resp_frame_t *frame,
                                          uint32_t now_ms)
{
    if(frame == NULL || frame->frame_start_ms == 0) return 0;
    return now_ms - frame->frame_start_ms > frame->vsync_ms;
}

/* Background work must yield while the overlay queue is deep. */
static inline int qeaf_resp_should_throttle(const qeaf_resp_frame_t *frame)
{
    if(frame == NULL) return 0;
    return frame->overlay_pending > 2u || frame->background_pending > 8u;
}

static inline uint32_t qeaf_resp_next_deadline(const qeaf_resp_frame_t *frame)
{
    if(frame == NULL) return 0;
    return frame->frame_start_ms + frame->vsync_ms;
}

/* ---- known integration issues ------------------------------------------ */
static const qeaf_resp_issue_t qeaf_resp_issues[] = {
    { "Rotated screen clips buttons or the hit-test is offset",
      "hard-coded px or a missing output_transform",
      "recompute logical_rect and safe insets on one LayoutMetrics" },
    { "The IME hides the input field",
      "ime_inset is not applied to the window/overlay",
      "shrink or offset the viewport by the IME height and keep the action bar on its edge" },
    { "Overlay swipe stutters under load",
      "render/IPC share one queue with background work",
      "separate the overlay queue and throttle progress updates" },
};

static inline const qeaf_resp_issue_t *qeaf_resp_issue(uint8_t id)
{
    if(id == QEAF_RESP_ISSUE_NONE ||
       id > QEAF_RESP_ISSUE_OVERLAY_STALL) return NULL;
    return &qeaf_resp_issues[id - 1u];
}

/* ---- dynamic resolution ------------------------------------------------- */
/* Feed the measured frame time; the returned percentage is the size to
 * render the next frame (the app recreates its target or adjusts scale). */
typedef struct {
    int32_t scale_percent;
    int32_t min_percent;
    int32_t max_percent;
    int32_t target_ms;
    uint32_t slow_frames;
    uint32_t fast_frames;
    uint32_t changes;
} qeaf_resp_dynamic_resolution_t;

static inline qeaf_resp_dynamic_resolution_t qeaf_resp_dynamic_resolution(
    int32_t target_ms, int32_t min_percent, int32_t max_percent)
{
    qeaf_resp_dynamic_resolution_t d;
    for(size_t i = 0; i < sizeof(d); i++) ((uint8_t *)&d)[i] = 0;
    d.scale_percent = 100;
    d.target_ms = target_ms > 0 ? target_ms : 16;
    d.min_percent = qeaf_resp_clamp(min_percent, 25, 100);
    d.max_percent = qeaf_resp_clamp(max_percent, d.min_percent, 200);
    if(d.scale_percent < d.min_percent) d.scale_percent = d.min_percent;
    if(d.scale_percent > d.max_percent) d.scale_percent = d.max_percent;
    return d;
}

/* Three slow frames drop 10%, thirty fast frames gain 10%. */
static inline int32_t qeaf_resp_resolution_step(
    qeaf_resp_dynamic_resolution_t *d, uint32_t frame_ms)
{
    if(d == NULL) return 100;
    if((int32_t)frame_ms > d->target_ms + d->target_ms / 8) {
        d->slow_frames++;
        d->fast_frames = 0;
    } else if((int32_t)frame_ms < d->target_ms / 2) {
        d->fast_frames++;
        d->slow_frames = 0;
    } else {
        d->slow_frames = 0;
        d->fast_frames = 0;
    }
    if(d->slow_frames >= 3) {
        d->scale_percent -= 10;
        d->slow_frames = 0;
        d->changes++;
        if(d->scale_percent < d->min_percent) d->scale_percent = d->min_percent;
    } else if(d->fast_frames >= 30) {
        d->scale_percent += 10;
        d->fast_frames = 0;
        d->changes++;
        if(d->scale_percent > d->max_percent) d->scale_percent = d->max_percent;
    }
    return d->scale_percent;
}

#endif /* VQEAF_QEAF_RESPONSIVE_H */
