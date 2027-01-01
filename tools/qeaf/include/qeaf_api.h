#ifndef VQEAF_QEAF_API_H
#define VQEAF_QEAF_API_H
#include <stdint.h>
#include <stddef.h>

#define VQEAF_FRAMEWORK_ABI_MAJOR 1u
#define VQEAF_FRAMEWORK_ABI_MINOR 0u
#define VQEAF_FRAMEWORK_ABI_VERSION ((VQEAF_FRAMEWORK_ABI_MAJOR<<16)|VQEAF_FRAMEWORK_ABI_MINOR)

/* App-facing calling convention. x86_64 native modules use the SysV ABI even
 * when the host simulator is built for Windows; aarch64 uses AAPCS64. Keeping
 * this in the shared header makes both sides of every call agree. */
#if defined(__x86_64__) && (defined(_WIN32) || defined(_WIN64) || defined(__WINDOWS__))
#define QEAF_APP_CALL __attribute__((sysv_abi))
#else
#define QEAF_APP_CALL
#endif

typedef struct { uint32_t size; uint32_t abi_version; void (*log_utf8)(const char *message); int (*draw_text)(int x,int y,const char *utf8); } qeaf_app_api_v1;

/* Framework API v2 (QEAPP native ABI v2). Apps call only through this table;
 * they never receive kernel pointers, hardware registers or libc entry points.
 * The layout is frozen by docs/QEAPP_NATIVE_ABI_V2.md. */
#define VQEAF_APP_API_V2_VERSION 2u
typedef struct {
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
} qeaf_app_api_v2;

/* Framework API v3 (QEAPP native ABI v3). Strict superset of v2: the first
 * six fields are byte-identical to qeaf_app_api_v2, so a v3 table can be
 * passed to a v2-aware prefix reader. v3 adds pixel blitting (video/media
 * frames) and ranged file reads (streaming large media without loading the
 * whole file). The v2 table remains frozen; v3 modules declare
 * min_api 3 and import "qeaf_app_api_v3". */
#define VQEAF_APP_API_V3_VERSION 3u

/* Copies `h` rows of `w` RGB565 pixels into the app framebuffer at (x,y).
 * `stride` is the source row pitch in pixels (>= w). Rows/columns outside
 * the canvas are clipped, not rejected. Returns 0, or -1 without any
 * permission or on invalid arguments. Requires ui.display. */
typedef int (QEAF_APP_CALL *qeaf_blit_pixels_fn)(int x, int y, int w, int h,
                                                 int stride,
                                                 const uint16_t *rgb565);

/* Reads up to `size` bytes at `offset` from a file into a caller-provided
 * buffer. Unlike read_file the buffer is not owned by the runtime and must
 * not be passed to free(); the transient copy is charged against the
 * app's memory quota for the duration of the call. Returns 0, or -1 when
 * the range is out of bounds or storage.read is not granted. */
typedef int (QEAF_APP_CALL *qeaf_read_file_part_fn)(const char *path,
                                                    uint32_t offset,
                                                    size_t size, void *out);

typedef struct {
    /* v2 prefix (frozen layout, keep byte-identical). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    /* v3 additions. */
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
} qeaf_app_api_v3;

/* Framework API v4 (QEAPP native ABI v4). Strict superset of v3: the first
 * nine fields are byte-identical to qeaf_app_api_v3, so a v4 table can be
 * passed to a v2/v3-aware prefix reader. v4 exposes the typography weight
 * scale to apps through draw_text_weighted. The v2 and v3 tables remain
 * frozen; v4 modules declare min_api 4 and import "qeaf_app_api_v4". */
#define VQEAF_APP_API_V4_VERSION 4u

/* Text weight passed to draw_text_weighted. Mirrors the shell typography
 * vqeaf_font_weight_t (platform/violet/ui/fonts/vqeaf_fonts.h): 0 = regular,
 * 1 = bold. Any other value is rejected by the runtime. */
#define QEAF_TEXT_WEIGHT_REGULAR 0u
#define QEAF_TEXT_WEIGHT_BOLD    1u

/* Draws `utf8` at (x,y) in the given text weight. weight must be
 * QEAF_TEXT_WEIGHT_REGULAR or QEAF_TEXT_WEIGHT_BOLD; the bold face is a real
 * heavier raster, not a colour change. Returns 0, or -1 without ui.display,
 * on a NULL string, or on an unknown weight. Requires ui.display. */
typedef int (QEAF_APP_CALL *qeaf_draw_text_weighted_fn)(int x, int y,
                                                        const char *utf8,
                                                        uint32_t weight);

typedef struct {
    /* v2 prefix (frozen layout, keep byte-identical). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    /* v3 additions (keep byte-identical). */
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    /* v4 additions. */
    qeaf_draw_text_weighted_fn draw_text_weighted;
} qeaf_app_api_v4;

/* Framework API v5 (QEAPP native ABI v5). Strict superset of v4: the first
 * ten fields are byte-identical to qeaf_app_api_v4, so a v5 table can be
 * passed to a v2/v3/v4-aware prefix reader. v5 exposes the shell's layout
 * weight semantics (vqeaf_weight / weighted_row / weighted_column) to apps as
 * a pure proportional rect split, so immediate-mode canvases can lay out in
 * ratios without owning an LVGL widget tree. The v2/v3/v4 tables remain
 * frozen; v5 modules declare min_api 5 and import "qeaf_app_api_v5". */
#define VQEAF_APP_API_V5_VERSION 5u

#define QEAF_LAYOUT_AXIS_HORIZONTAL 0u
#define QEAF_LAYOUT_AXIS_VERTICAL   1u

typedef struct { int32_t x, y, w, h; } qeaf_rect_t;

/* Pure proportional split, shared verbatim by every runtime so host and
 * device agree pixel-for-pixel. Mirrors LVGL flex-grow: after reserving
 * gap*(n-1) pixels, the remaining span is divided in ratio to weights[i];
 * the integer remainder is handed one pixel at a time to the leading rects
 * so the sizes always sum to the free span exactly. */
static inline int qeaf_layout_split_rect(int x, int y, int w, int h,
                                         uint32_t axis, const uint32_t *weights,
                                         uint32_t n, uint32_t gap,
                                         qeaf_rect_t *out)
{
    if(weights == NULL || out == NULL || n == 0) return -1;
    if(axis != QEAF_LAYOUT_AXIS_HORIZONTAL && axis != QEAF_LAYOUT_AXIS_VERTICAL)
        return -1;
    if(w < 0 || h < 0) return -1;
    int32_t span = (axis == QEAF_LAYOUT_AXIS_HORIZONTAL) ? w : h;
    int32_t gaps = (int32_t)gap * (int32_t)(n - 1);
    if(gaps > span) return -1;
    int32_t free_span = span - gaps;
    uint64_t total = 0;
    for(uint32_t i = 0; i < n; i++) total += weights[i];
    if(total == 0) return -1;
    int32_t used = 0, pos = (axis == QEAF_LAYOUT_AXIS_HORIZONTAL) ? x : y;
    int32_t assigned = 0;
    for(uint32_t i = 0; i < n; i++) {
        int32_t size = (int32_t)((uint64_t)free_span * weights[i] / total);
        out[i].x = x; out[i].y = y; out[i].w = w; out[i].h = h;
        if(axis == QEAF_LAYOUT_AXIS_HORIZONTAL) { out[i].x = pos; out[i].w = size; }
        else                                    { out[i].y = pos; out[i].h = size; }
        pos += size + (int32_t)gap;
        assigned += size;
        used = pos;
    }
    /* Hand the rounding remainder to the leading rects, one pixel each. */
    int32_t rem = free_span - assigned;
    for(uint32_t i = 0; i < n && rem > 0; i++, rem--) {
        if(axis == QEAF_LAYOUT_AXIS_HORIZONTAL) {
            out[i].w += 1;
            for(uint32_t j = i + 1; j < n; j++) out[j].x += 1;
        } else {
            out[i].h += 1;
            for(uint32_t j = i + 1; j < n; j++) out[j].y += 1;
        }
    }
    (void)used;
    return 0;
}

/* Splits (x,y,w,h) into n sub-rects along `axis` proportional to weights[i],
 * with `gap` pixels between neighbours; writes n rects to out. Pure
 * computation: no permission and no display side effect. Returns 0, or -1 on
 * NULL weights/out, n==0, unknown axis, negative w/h, gap overflow or zero
 * total weight. */
typedef int (QEAF_APP_CALL *qeaf_layout_split_weighted_fn)(
    int x, int y, int w, int h, uint32_t axis, const uint32_t *weights,
    uint32_t n, uint32_t gap, qeaf_rect_t *out);

typedef struct {
    /* v2 prefix (frozen layout, keep byte-identical). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    /* v3 additions (keep byte-identical). */
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    /* v4 additions (keep byte-identical). */
    qeaf_draw_text_weighted_fn draw_text_weighted;
    /* v5 additions. */
    qeaf_layout_split_weighted_fn layout_split_weighted;
} qeaf_app_api_v5;

/* Framework API v6 (QEAPP native ABI v6). Strict superset of v5: the first
 * twelve fields are byte-identical to qeaf_app_api_v5, so a v6 table can be
 * passed to any v2-v5-aware prefix reader. v6 adds the typography and shape
 * primitives a Material Design immediate-mode UI needs: measured text,
 * scalable text with explicit palette colours, rounded surfaces and elevation.
 * The v2-v5 tables remain frozen; v6 modules declare min_api 6 and import
 * "qeaf_app_api_v6". Existing v5 packages keep running unchanged. */
#define VQEAF_APP_API_V6_VERSION 6u

/* Material 3 type scale expressed in whole 8x8 glyph cells, so the runtime can
 * rasterise crisply without a font file or a libc. CAPTION/LABEL were 8px in
 * the old shell; they are doubled here precisely because the UI was unreadable. */
#define QEAF_TEXT_SIZE_CAPTION   16u
#define QEAF_TEXT_SIZE_LABEL     20u
#define QEAF_TEXT_SIZE_BODY      24u
#define QEAF_TEXT_SIZE_TITLE     32u
#define QEAF_TEXT_SIZE_HEADLINE  48u
#define QEAF_TEXT_SIZE_DISPLAY   64u

typedef struct {
    int32_t width;    /* total advance of the UTF-8 string in pixels */
    int32_t height;   /* raster cell height in pixels */
    int32_t advance;  /* per-glyph advance in pixels */
} qeaf_text_metrics_t;

/* Shared, allocation-free metrics so host and device agree before drawing.
 * Non-ASCII bytes are rendered through the runtime's placeholder glyph and
 * count as one cell, matching raster_text_ex(). */
static inline int qeaf_text_metrics_compute(const char *utf8,
                                            uint32_t size_px,
                                            qeaf_text_metrics_t *out)
{
    if(utf8 == NULL || out == NULL) return -1;
    uint32_t scale = size_px / 8u;
    if(scale == 0u) scale = 1u;
    out->advance = (int32_t)(8u * scale);
    out->height = out->advance;
    size_t count = 0;
    while(utf8[count] != '\0') count++;
    out->width = (int32_t)count * out->advance;
    return 0;
}

/* Returns 0, or -1 on NULL arguments. No permission and no framebuffer write. */
typedef int (QEAF_APP_CALL *qeaf_measure_text_fn)(const char *utf8,
                                                   uint32_t size_px,
                                                   qeaf_text_metrics_t *out);

/* Draws `utf8` with (x,y) as the top-left of the first glyph cell. `size_px`
 * is rounded down to a whole 8px cell for crisp nearest-neighbour scaling;
 * `weight` uses the v4 weight constants. Foreground/background are RGB565;
 * the background is painted for every glyph cell so a redraw cannot ghost.
 * Requires ui.display. Returns 0, or -1 on invalid arguments/permission. */
typedef int (QEAF_APP_CALL *qeaf_draw_text_ex_fn)(int x, int y,
                                                   const char *utf8,
                                                   uint32_t size_px,
                                                   uint32_t weight,
                                                   uint16_t fg, uint16_t bg);

/* Fills a rounded rectangle with a solid RGB565 colour. Radius is clamped to
 * half the smaller dimension; corners are quarter-circle spans computed with
 * integer maths only. Requires ui.display. */
typedef int (QEAF_APP_CALL *qeaf_fill_rounded_rect_fn)(int x, int y, int w,
                                                        int h, int radius,
                                                        uint16_t color);

/* Paints a soft layered shadow behind a surface at (x,y,w,h). Call this before
 * the surface itself. level 0 disables the shadow; 1/2/3 are Material's low,
 * medium and high elevations. Requires ui.display. */
#define QEAF_ELEVATION_NONE   0u
#define QEAF_ELEVATION_LOW    1u
#define QEAF_ELEVATION_MEDIUM 2u
#define QEAF_ELEVATION_HIGH   3u

typedef int (QEAF_APP_CALL *qeaf_draw_elevation_fn)(int x, int y, int w,
                                                     int h, int radius,
                                                     uint32_t level);

/* Deterministic rounded-corner span: returns the inclusive-free horizontal
 * bounds [left,right) for scanline `py`. Shared by host and device so a v6
 * surface is pixel-identical on both. No libc, no relocation. */
static inline int qeaf_rounded_rect_row(int x, int y, int w, int h,
                                        int radius, int py,
                                        int *left, int *right)
{
    if(left == NULL || right == NULL || w <= 0 || h <= 0 ||
       py < y || py >= y + h) return -1;
    if(radius < 0) radius = 0;
    if(radius > w / 2) radius = w / 2;
    if(radius > h / 2) radius = h / 2;
    int dy = 0;
    if(py < y + radius) dy = y + radius - py;
    else if(py >= y + h - radius) dy = py - (y + h - radius - 1);
    int inset = 0;
    if(dy > 0 && radius > 0) {
        long long limit = (long long)radius * radius - (long long)dy * dy;
        if(limit < 0) limit = 0;
        while(inset < radius) {
            int dx = radius - inset;
            if((long long)dx * dx <= limit) break;
            inset++;
        }
    }
    *left = x + inset;
    *right = x + w - inset;
    return *left < *right ? 0 : -1;
}

typedef struct {
    /* v2 prefix (frozen layout, keep byte-identical). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    /* v3 additions (keep byte-identical). */
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    /* v4 additions (keep byte-identical). */
    qeaf_draw_text_weighted_fn draw_text_weighted;
    /* v5 additions (keep byte-identical). */
    qeaf_layout_split_weighted_fn layout_split_weighted;
    /* v6 additions. */
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
} qeaf_app_api_v6;

/* Framework API v7 (QEAPP native ABI v7). Strict superset of v6: the first
 * fifteen fields are byte-identical to qeaf_app_api_v6, so the runtime can pass
 * a v7 table to a v7 module and keep a separate v6 table for v2-v6 modules.
 *
 * v7 adds the three calls an app needs to keep its own data: write a file,
 * enumerate a directory, and remove a file. Writes are confined to the app's
 * own data directory (the host decides where that is); `storage.write.app` is
 * the permission that gates them, and a host that has not granted it returns
 * -1 rather than silently dropping the write.
 *
 * v7 also adds a monotonic millisecond clock. A timer alone cannot animate a
 * clock-free app, so a v7 module may export the optional on_tick lifecycle
 * hook (see qeaf_native_abi.h); the host calls it at roughly 60 Hz and passes
 * both the current clock and the elapsed milliseconds.
 *
 * The v6 table remains frozen on disk and at runtime. A v6 module must receive
 * the v6 table: existing modules check `abi_version == 6` in create(). A v7
 * module receives this table and may use the new entries.
 */
#define VQEAF_APP_API_V7_VERSION 7u

/* Writes `size` bytes to `path`, creating it and any missing parent
 * directories, truncating an existing file. `path` is relative to the app's
 * data directory. Requires storage.write.app. Returns the number of bytes
 * written, or -1 on a bad path, a path outside the app's data directory, a
 * missing permission, an oversized write, or a full filesystem. Writes are
 * staged in the same directory and renamed so a crash cannot expose a partial
 * file at the final name. */
typedef int (QEAF_APP_CALL *qeaf_write_file_fn)(const char *path,
                                                 const void *data,
                                                 size_t size);

/* Writes the names of the entries in `path` into `buffer`, one per line,
 * NUL terminated. `path` is relative to the app's data directory. Returns the
 * number of bytes written (never `capacity` or more) or -1 on a bad buffer, a
 * missing directory or a missing permission. The text is truncated rather than
 * rejected, so a caller with a small buffer still gets a usable list; an empty
 * directory writes nothing and returns 0. Directories are reported with a
 * trailing '/'. Requires storage.read. */
typedef int (QEAF_APP_CALL *qeaf_list_dir_fn)(const char *path, char *buffer,
                                               uint32_t capacity);

/* Removes `path` relative to the app's data directory. Returns 0 on success,
 * -1 when the path does not exist, is outside the app's data directory, or the
 * permission is missing. Removing a non-empty directory fails. */
typedef int (QEAF_APP_CALL *qeaf_remove_file_fn)(const char *path);

/* Monotonic milliseconds. The epoch is unspecified (normally boot); it never
 * goes backwards and is not a wall-clock date. */
typedef uint64_t (QEAF_APP_CALL *qeaf_now_ms_fn)(void);

typedef struct {
    /* v2..v6 prefix (frozen layout, keep byte-identical). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    /* v7 additions. Storage keeps the draft order; the clock is appended last. */
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
} qeaf_app_api_v7;

/* True when `api` is a v7-or-later table, judged by the two fields every
 * revision shares (size then abi_version). Checking `size` as well as the
 * version is what makes reading the extra fields safe: a host that bumps the
 * version but not the size is a host bug, and this returns 0 for it instead of
 * letting the app call through a truncated table. */
static inline int qeaf_api_supports_v7(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v7) &&
           head[1] >= VQEAF_APP_API_V7_VERSION;
}

/* The v7 view of `api`, or NULL on a v6-or-earlier table. The host passes this
 * table only to v7 modules; a v6 module cannot reach v7 calls through its v6
 * table. */
static inline const qeaf_app_api_v7 *qeaf_api_v7(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v7(api) ? (const qeaf_app_api_v7 *)api : NULL;
}

/* Framework API v8: shared OS services. Strict superset of v7; v2-v7
 * layouts and module imports remain frozen. New modules import
 * qeaf_app_api_v8 and receive this table only when they declare ABI 8. */
#define VQEAF_APP_API_V8_VERSION 8u

typedef enum {
    QEAF_CLIP_TEXT = 1,
    QEAF_CLIP_FILE = 2,
    QEAF_CLIP_IMAGE = 3,
    QEAF_CLIP_URI = 4
} qeaf_clip_kind_t;

typedef enum {
    QEAF_IME_TEXT = 0,
    QEAF_IME_NUMERIC = 1,
    QEAF_IME_PASSWORD = 2
} qeaf_ime_kind_t;

typedef int (QEAF_APP_CALL *qeaf_clip_set_text_fn)(const char *utf8);
typedef int (QEAF_APP_CALL *qeaf_clip_set_uri_fn)(const char *uri);
typedef int (QEAF_APP_CALL *qeaf_clip_set_file_fn)(const char *sandbox_or_abs_path);
typedef int (QEAF_APP_CALL *qeaf_clip_peek_fn)(int want_kind, char *out, size_t cap);
typedef int (QEAF_APP_CALL *qeaf_clip_count_fn)(void);
typedef void (QEAF_APP_CALL *qeaf_clip_clear_fn)(void);
typedef int (QEAF_APP_CALL *qeaf_ime_request_fn)(qeaf_ime_kind_t kind,
                                                  const char *initial_utf8);
typedef int (QEAF_APP_CALL *qeaf_ime_poll_fn)(char *out, size_t cap);
typedef void (QEAF_APP_CALL *qeaf_ime_cancel_fn)(void);
typedef int (QEAF_APP_CALL *qeaf_font_scale_percent_fn)(void);

typedef struct {
    /* v2-v7 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    /* v8 shared OS services. */
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
} qeaf_app_api_v8;

static inline int qeaf_api_supports_v8(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v8) &&
           head[1] >= VQEAF_APP_API_V8_VERSION;
}

static inline const qeaf_app_api_v8 *qeaf_api_v8(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v8(api) ? (const qeaf_app_api_v8 *)api : NULL;
}

/* Framework API v9: internet connectivity. Strict superset of v8; v2-v8
 * layouts and module imports remain frozen. New modules import
 * qeaf_app_api_v9 and receive this table only when they declare ABI 9.
 *
 * A module is a freestanding single-threaded native image: no libc, no
 * syscall, no thread, so it cannot open a socket itself. Every call below is
 * a request to the host runtime, which owns the socket and enforces the
 * `net.internet` permission on each call. Sockets are non-blocking: the app
 * drives them from on_tick() and never stalls the canvas.
 *
 * Only plain TCP and UDP over IPv4 are part of this revision. TLS/HTTPS,
 * listening sockets, raw packets, multicast and IPv6 are not.
 */
#define VQEAF_APP_API_V9_VERSION 9u

/* Maximum sockets one app may hold open at once. */
#define QEAF_NET_MAX_SOCKETS 8u
/* Maximum payload accepted by a single send/recv call; the rest is chunked. */
#define QEAF_NET_MAX_IO 1048576u

typedef enum {
    QEAF_NET_TCP = 1,
    QEAF_NET_UDP = 2
} qeaf_net_kind_t;

/* Non-negative states returned by net_state(). */
typedef enum {
    QEAF_NET_CLOSED = 0,
    QEAF_NET_CONNECTING = 1,
    QEAF_NET_OPEN = 2
} qeaf_net_state_t;

/* Negative results shared by the v9 network calls. QEAF_NET_ERR_GENERIC (-1)
 * is also what the C wrappers return on a host without a v9 table. */
#define QEAF_NET_ERR_GENERIC (-1)
#define QEAF_NET_ERR_PERM    (-2)
#define QEAF_NET_ERR_ARG     (-3)
#define QEAF_NET_ERR_LIMIT   (-4)
#define QEAF_NET_ERR_RESOLVE (-5)
#define QEAF_NET_ERR_TIMEOUT (-6)
#define QEAF_NET_ERR_REFUSED (-7)
#define QEAF_NET_ERR_UNREACH (-8)
#define QEAF_NET_ERR_AGAIN   (-9)
#define QEAF_NET_ERR_STATE   (-10)
#define QEAF_NET_ERR_CLOSED  (-11)

/* Resolves `host` (dotted IPv4 literal or DNS name) into a dotted IPv4
 * string. Writes NUL-terminated text into `out` (`cap` >= 16) and returns
 * its length, or a negative QEAF_NET_ERR_*. Requires net.internet. A literal
 * returns without a DNS query; a hostname may block for the resolver. */
typedef int (QEAF_APP_CALL *qeaf_net_resolve_fn)(const char *host, char *out,
                                                  size_t cap);

/* Opens a socket to host:port; `kind` is QEAF_NET_TCP or QEAF_NET_UDP.
 * Returns a handle (1..QEAF_NET_MAX_SOCKETS) immediately; TCP starts a
 * non-blocking connect and the app polls net_state() until QEAF_NET_OPEN or
 * an error, while UDP connects the datagram socket right away. Requires
 * net.internet. */
typedef int (QEAF_APP_CALL *qeaf_net_open_fn)(int kind, const char *host,
                                               uint16_t port);

/* Returns QEAF_NET_OPEN/QEAF_NET_CONNECTING (>= 0) or a negative
 * QEAF_NET_ERR_*. A TCP connect that does not finish within the host's
 * connect timeout (10 s) reports QEAF_NET_ERR_TIMEOUT. The error is sticky
 * until net_close(). */
typedef int (QEAF_APP_CALL *qeaf_net_state_fn)(int sock);

/* Sends up to `len` bytes (clamped to QEAF_NET_MAX_IO). Returns the number
 * of bytes accepted (> 0), 0 for an empty request, QEAF_NET_ERR_AGAIN when
 * the send buffer is full, or another negative error. The socket must be
 * QEAF_NET_OPEN. */
typedef int (QEAF_APP_CALL *qeaf_net_send_fn)(int sock, const void *data,
                                               size_t len);

/* Receives up to `cap` bytes (clamped to QEAF_NET_MAX_IO). Returns the number
 * of bytes read (> 0), 0 when the peer closed the stream in an orderly way,
 * QEAF_NET_ERR_AGAIN when no data is ready, QEAF_NET_ERR_CLOSED when the
 * connection was reset, or another negative error. */
typedef int (QEAF_APP_CALL *qeaf_net_recv_fn)(int sock, void *buffer,
                                               size_t cap);

/* Closes the socket and releases the handle slot. Returns 0, or a negative
 * error for an unknown handle. Safe to call in any state. */
typedef int (QEAF_APP_CALL *qeaf_net_close_fn)(int sock);

typedef struct {
    /* v2-v8 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    /* v9 internet connectivity. */
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
} qeaf_app_api_v9;

static inline int qeaf_api_supports_v9(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v9) &&
           head[1] >= VQEAF_APP_API_V9_VERSION;
}

static inline const qeaf_app_api_v9 *qeaf_api_v9(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v9(api) ? (const qeaf_app_api_v9 *)api : NULL;
}

/* Framework API v10: system overlay notifications.
 *
 * Strict superset of v9; the v2-v9 prefix is byte-identical and old modules
 * keep their frozen tables. A v10 module can ask the OS-owned overlay layer
 * to show a download/toast pill above the app canvas, below the system
 * keyboard and secure dialogs. The app only sends metadata (title, detail,
 * progress, flags) - it never receives overlay pixels and cannot draw on it.
 * The overlay is removed when the app stops, is destroyed or crashes.
 */
#define VQEAF_APP_API_V10_VERSION 10u

#define QEAF_OVERLAY_TITLE_MAX  64u
#define QEAF_OVERLAY_DETAIL_MAX 96u
/* progress is 0..1000; this value means "indeterminate". */
#define QEAF_OVERLAY_PROGRESS_INDETERMINATE 0xFFFFFFFFu

#define QEAF_OVERLAY_CANCELLABLE 1u
#define QEAF_OVERLAY_TRANSIENT    2u   /* short toast, hides itself */
#define QEAF_OVERLAY_STICKY     4u

/* state field of qeaf_overlay_info_t. */
typedef enum {
    QEAF_OVERLAY_RUNNING = 0,
    QEAF_OVERLAY_DONE = 1,
    QEAF_OVERLAY_FAILED = 2,
    QEAF_OVERLAY_CANCELLED = 3
} qeaf_overlay_state_t;

/* action bits returned by overlay_poll(). */
#define QEAF_OVERLAY_ACTION_CANCEL  1u
#define QEAF_OVERLAY_ACTION_OPEN    2u
#define QEAF_OVERLAY_ACTION_DISMISS 4u

/* Negative results shared by the v10 overlay calls. */
#define QEAF_OVERLAY_ERR_GENERIC (-1)
#define QEAF_OVERLAY_ERR_PERM    (-2)
#define QEAF_OVERLAY_ERR_ARG     (-3)
#define QEAF_OVERLAY_ERR_LIMIT   (-4)
#define QEAF_OVERLAY_ERR_ID      (-5)

typedef struct {
    uint32_t size;        /* sizeof(qeaf_overlay_info_t) */
    uint32_t id;          /* 0 = OS assigns */
    uint32_t progress;    /* 0..1000 or QEAF_OVERLAY_PROGRESS_INDETERMINATE */
    uint32_t flags;       /* QEAF_OVERLAY_* */
    uint8_t  state;       /* qeaf_overlay_state_t */
    char     title[64];
    char     detail[96];
} qeaf_overlay_info_t;

/* Shows an overlay; writes the OS id to out_id when non-NULL. Requires the
 * ui.overlay permission. Returns 0 or a negative QEAF_OVERLAY_ERR_*. */
typedef int (QEAF_APP_CALL *qeaf_overlay_show_fn)(
    const qeaf_overlay_info_t *info, uint32_t *out_id);
/* Replaces title/detail/progress/state of an existing overlay. */
typedef int (QEAF_APP_CALL *qeaf_overlay_update_fn)(
    uint32_t id, const qeaf_overlay_info_t *info);
/* Removes one overlay now. */
typedef int (QEAF_APP_CALL *qeaf_overlay_hide_fn)(uint32_t id);
/* Non-blocking read of user actions (QEAF_OVERLAY_ACTION_*); 0 when none.
 * The app calls it from on_tick and handles the bits itself. */
typedef int (QEAF_APP_CALL *qeaf_overlay_poll_fn)(uint32_t id,
                                                  uint32_t *action_bits);

typedef struct {
    /* v2-v9 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
    /* v10 system overlay. */
    qeaf_overlay_show_fn overlay_show;
    qeaf_overlay_update_fn overlay_update;
    qeaf_overlay_hide_fn overlay_hide;
    qeaf_overlay_poll_fn overlay_poll;
} qeaf_app_api_v10;

static inline int qeaf_api_supports_v10(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v10) &&
           head[1] >= VQEAF_APP_API_V10_VERSION;
}

static inline const qeaf_app_api_v10 *qeaf_api_v10(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v10(api) ? (const qeaf_app_api_v10 *)api : NULL;
}

/* Framework API v11: OS-brokered PCM audio service.
 *
 * Strict superset of v10; the v2-v10 prefix is byte-identical and old modules
 * keep their frozen tables. A v11 module streams signed 16-bit little-endian
 * interleaved PCM to/from the OS audio service (on LinuxViolet: nova-audiod,
 * owning the sm6150 LPASS/ADSP sound card, WCD9375 codec and TAS2563 speaker
 * amplifier). The module remains freestanding and never opens /dev/snd.
 *
 * Playback calls require the audio.playback permission; capture calls require
 * audio.capture. Calls are non-blocking: an app drives them from on_tick().
 * There is no decoder in this ABI - callers supply raw PCM frames or decode
 * inside the module. Streams are released when closed, when the app exits,
 * or when qeaf-run hands the foreground to the shell.
 */
#define VQEAF_APP_API_V11_VERSION 11u

/* Maximum open stream handles per app (handles are 1..QEAF_AUDIO_MAX_STREAMS). */
#define QEAF_AUDIO_MAX_STREAMS 2u
/* Maximum PCM bytes accepted by one write/read call; longer buffers are clamped. */
#define QEAF_AUDIO_MAX_IO 65536u
#define QEAF_AUDIO_RATE_MIN 8000u
#define QEAF_AUDIO_RATE_MAX 192000u
#define QEAF_AUDIO_CHANNELS_MIN 1u
#define QEAF_AUDIO_CHANNELS_MAX 8u

typedef enum {
    QEAF_AUDIO_PLAYBACK = 1,
    QEAF_AUDIO_CAPTURE = 2
} qeaf_audio_direction_t;

/* Hardware routes owned by the OS service (WCD9375 + TAS2563 on violet):
 * AUTO selects headphone + speaker, HEADPHONE the WCD9375 HP path, SPEAKER
 * the TAS2563 PRI_MI2S amp, MIC the WCD9375 AMIC1 capture path and VOICE the
 * speaker + microphone combination. */
typedef enum {
    QEAF_AUDIO_ROUTE_AUTO = 0,
    QEAF_AUDIO_ROUTE_SPEAKER = 1,
    QEAF_AUDIO_ROUTE_HEADPHONE = 2,
    QEAF_AUDIO_ROUTE_MIC = 3,
    QEAF_AUDIO_ROUTE_VOICE = 4
} qeaf_audio_route_t;

/* Negative results shared by the v11 audio calls. */
#define QEAF_AUDIO_ERR_GENERIC (-1)
#define QEAF_AUDIO_ERR_PERM    (-2)
#define QEAF_AUDIO_ERR_ARG     (-3)
#define QEAF_AUDIO_ERR_LIMIT   (-4)
#define QEAF_AUDIO_ERR_STATE   (-5)
#define QEAF_AUDIO_ERR_ID      (-6)
#define QEAF_AUDIO_ERR_IO      (-7)
#define QEAF_AUDIO_ERR_AGAIN   (-8)
#define QEAF_AUDIO_ERR_BUSY    (-9)
#define QEAF_AUDIO_ERR_NOT_READY (-10)

/* Opens a stream at `rate` Hz and `channels` interleaved S16_LE channels.
 * Returns a handle (1..QEAF_AUDIO_MAX_STREAMS) or a negative error. Requires
 * audio.playback for playback and audio.capture for capture. The OS service
 * allows one active playback and one active capture device; another opener
 * gets QEAF_AUDIO_ERR_BUSY. */
typedef int (QEAF_APP_CALL *qeaf_audio_open_fn)(uint32_t direction,
                                                 uint32_t rate,
                                                 uint32_t channels);
/* Non-blocking write of PCM frames to a playback stream. `bytes` must be a
 * multiple of the stream frame size (2 * channels) and is clamped to
 * QEAF_AUDIO_MAX_IO. Returns bytes accepted (> 0), 0 for an empty request,
 * QEAF_AUDIO_ERR_AGAIN when the host buffer is full, or another negative
 * error. Requires audio.playback. */
typedef int (QEAF_APP_CALL *qeaf_audio_write_fn)(int stream,
                                                 const void *pcm,
                                                 size_t bytes);
/* Non-blocking read of PCM frames from a capture stream into `pcm`; `cap` is
 * rounded down to a whole frame and clamped to QEAF_AUDIO_MAX_IO. Returns
 * bytes read (> 0), QEAF_AUDIO_ERR_AGAIN when no capture data is buffered,
 * or another negative error. Requires audio.capture. */
typedef int (QEAF_APP_CALL *qeaf_audio_read_fn)(int stream, void *pcm,
                                                size_t cap);
/* Closes a stream handle. Safe to call once; returns 0 or QEAF_AUDIO_ERR_ID
 * (or QEAF_AUDIO_ERR_PERM when the matching audio permission is missing). */
typedef int (QEAF_APP_CALL *qeaf_audio_close_fn)(int stream);
/* Sets the system Media volume (0..100), updating the OS central volume
 * state so the shell HUD and volume keys stay in sync. Requires
 * audio.playback. Returns 0 or a negative error. */
typedef int (QEAF_APP_CALL *qeaf_audio_set_volume_fn)(uint32_t level);
/* Returns the effective system Media volume (0..100, 0 while muted) or a
 * negative error. Requires audio.playback. */
typedef int (QEAF_APP_CALL *qeaf_audio_get_volume_fn)(void);
/* Applies an OS hardware route (qeaf_audio_route_t). Requires
 * audio.playback. Returns 0 or a negative error. */
typedef int (QEAF_APP_CALL *qeaf_audio_set_route_fn)(uint32_t route);
/* Copies a NUL-terminated status line (card/busy/route/volume) into `out`;
 * returns its length or a negative error. Requires either audio permission. */
typedef int (QEAF_APP_CALL *qeaf_audio_status_fn)(char *out, size_t cap);

typedef struct {
    /* v2-v10 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
    qeaf_overlay_show_fn overlay_show;
    qeaf_overlay_update_fn overlay_update;
    qeaf_overlay_hide_fn overlay_hide;
    qeaf_overlay_poll_fn overlay_poll;
    /* v11 OS-brokered PCM audio service. */
    qeaf_audio_open_fn audio_open;
    qeaf_audio_write_fn audio_write;
    qeaf_audio_read_fn audio_read;
    qeaf_audio_close_fn audio_close;
    qeaf_audio_set_volume_fn audio_set_volume;
    qeaf_audio_get_volume_fn audio_get_volume;
    qeaf_audio_set_route_fn audio_set_route;
    qeaf_audio_status_fn audio_status;
} qeaf_app_api_v11;

static inline int qeaf_api_supports_v11(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v11) &&
           head[1] >= VQEAF_APP_API_V11_VERSION;
}

static inline const qeaf_app_api_v11 *qeaf_api_v11(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v11(api) ? (const qeaf_app_api_v11 *)api : NULL;
}

/* Framework API v12: OS-owned GPU service.
 *
 * The app never touches /dev/kgsl or the hardware: it asks the OS for GPU
 * information and for validated jobs (a fill today, draw later). The runtime
 * owns the Adreno device through Turnip/KGSL and enforces the gpu.use
 * permission. This keeps the process sandbox (no libc, no syscall, no mmap of
 * GPU memory) intact.
 */
#define VQEAF_APP_API_V12_VERSION 12u

typedef struct {
    uint32_t size;            /* sizeof(qeaf_gpu_info_t) */
    uint32_t vendor_id;       /* PCI-style vendor id (0x5143 = Qualcomm) */
    uint32_t device_id;
    uint32_t api_version;     /* packed major.minor.patch */
    uint32_t driver_version;
    char     device_name[64]; /* e.g. "Turnip Adreno (TM) 612" */
    char     driver_name[64]; /* e.g. "Turnip" */
} qeaf_gpu_info_t;

/* Negative results shared by the v12 GPU calls. */
#define QEAF_GPU_ERR_GENERIC (-1)
#define QEAF_GPU_ERR_PERM    (-2)
#define QEAF_GPU_ERR_ARG     (-3)
#define QEAF_GPU_ERR_LIMIT   (-4)
#define QEAF_GPU_ERR_STATE   (-5)
#define QEAF_GPU_ERR_ID      (-6)
#define QEAF_GPU_ERR_IO      (-7)
#define QEAF_GPU_ERR_UNSUPPORTED (-8)

/* Fills `out` with the OS GPU description. Requires gpu.use. Returns 0. */
typedef int (QEAF_APP_CALL *qeaf_gpu_info_fn)(qeaf_gpu_info_t *out);

/* Asks the OS to allocate `size` bytes of GPU memory, run a GPU fill with
 * `pattern`, wait for completion and give the first word back through
 * `out_first`. This is the validated end-to-end GPU job used to prove the
 * path; requires gpu.use. Returns 0 or a negative QEAF_GPU_ERR_*. */
typedef int (QEAF_APP_CALL *qeaf_gpu_fill_test_fn)(uint32_t size,
                                                    uint32_t pattern,
                                                    uint32_t *out_first);

typedef struct {
    /* v2-v11 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
    qeaf_overlay_show_fn overlay_show;
    qeaf_overlay_update_fn overlay_update;
    qeaf_overlay_hide_fn overlay_hide;
    qeaf_overlay_poll_fn overlay_poll;
    qeaf_audio_open_fn audio_open;
    qeaf_audio_write_fn audio_write;
    qeaf_audio_read_fn audio_read;
    qeaf_audio_close_fn audio_close;
    qeaf_audio_set_volume_fn audio_set_volume;
    qeaf_audio_get_volume_fn audio_get_volume;
    qeaf_audio_set_route_fn audio_set_route;
    qeaf_audio_status_fn audio_status;
    /* v12 OS-owned GPU service. */
    qeaf_gpu_info_fn gpu_info;
    qeaf_gpu_fill_test_fn gpu_fill_test;
} qeaf_app_api_v12;

static inline int qeaf_api_supports_v12(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v12) &&
           head[1] >= VQEAF_APP_API_V12_VERSION;
}

static inline const qeaf_app_api_v12 *qeaf_api_v12(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v12(api) ? (const qeaf_app_api_v12 *)api : NULL;
}

/* Framework API v13: host-brokered HTTP/HTTPS and gRPC service.
 *
 * Strict superset of v12. A freestanding module has no libc, no TLS stack
 * and no thread, so it cannot speak HTTP/HTTPS or HTTP/2 itself. In this
 * revision the host owns up to QEAF_HTTP_SERVICE_MAX HTTP handles and
 * QEAF_GRPC_MAX_CALLS gRPC calls per app, terminates TLS with its own trust
 * store, follows redirects and enforces net.internet on every call.
 *
 * The goal is parity with the Android client APIs an app developer expects:
 * OkHttp / HttpURLConnection map to qeaf_http_start/poll/status/header/read/
 * close (framework/application_api/qeaf_web.h), Retrofit maps to the thin
 * resource helpers in qeaf_rest.h, and gRPC unary calls map to
 * qeaf_grpc_call/poll/status/message/close (qeaf_grpc.h).
 *
 * Calls are non-blocking: http_start returns a handle at once and the app
 * polls http_poll from on_tick(); grpc_call is polled the same way until
 * grpc_poll stops returning QEAF_GRPC_ERR_AGAIN. A non-200 HTTP response to
 * grpc_call maps to grpc-status (404->12, 401->16, 403->7, 429/502/503/504->
 * 14, others->2) and its body is not parsed as a gRPC frame. Response
 * bodies are capped at QEAF_HTTP_SERVICE_MAX_IO / QEAF_GRPC_MAX_IO bytes.
 */
#define VQEAF_APP_API_V13_VERSION 13u

#define QEAF_HTTP_SERVICE_MAX 4u
#define QEAF_HTTP_SERVICE_MAX_IO 1048576u
#define QEAF_GRPC_MAX_CALLS 4u
#define QEAF_GRPC_MAX_IO 1048576u

/* Method enum for qeaf_http_start_fn. */
typedef enum {
    QEAF_HTTP_SVC_GET = 1,
    QEAF_HTTP_SVC_POST = 2,
    QEAF_HTTP_SVC_PUT = 3,
    QEAF_HTTP_SVC_DELETE = 4,
    QEAF_HTTP_SVC_PATCH = 5,
    QEAF_HTTP_SVC_HEAD = 6,
    QEAF_HTTP_SVC_OPTIONS = 7
} qeaf_http_svc_method_t;

/* Negative results shared by the v13 HTTP/gRPC calls. */
#define QEAF_HTTP_SVC_ERR_GENERIC (-1)
#define QEAF_HTTP_SVC_ERR_PERM (-2)
#define QEAF_HTTP_SVC_ERR_ARG (-3)
#define QEAF_HTTP_SVC_ERR_LIMIT (-4)
#define QEAF_HTTP_SVC_ERR_AGAIN (-5)
#define QEAF_HTTP_SVC_ERR_STATE (-6)
#define QEAF_HTTP_SVC_ERR_NET (-7)
#define QEAF_HTTP_SVC_ERR_TLS (-8)
#define QEAF_HTTP_SVC_ERR_HTTP (-9)
#define QEAF_HTTP_SVC_ERR_TOO_LARGE (-10)

#define QEAF_GRPC_ERR_GENERIC (-1)
#define QEAF_GRPC_ERR_PERM (-2)
#define QEAF_GRPC_ERR_ARG (-3)
#define QEAF_GRPC_ERR_LIMIT (-4)
#define QEAF_GRPC_ERR_AGAIN (-5)
#define QEAF_GRPC_ERR_STATE (-6)
#define QEAF_GRPC_ERR_NET (-7)
#define QEAF_GRPC_ERR_TLS (-8)
#define QEAF_GRPC_ERR_PROTO (-9)
#define QEAF_GRPC_ERR_TOO_LARGE (-10)

/* Starts an HTTP request to `url` (http:// or https://). `headers` is an
 * optional list of raw "Name: value\r\n" lines. `body`/`body_len` may be
 * NULL/0. Returns a handle (1..QEAF_HTTP_SERVICE_MAX) immediately or a
 * negative QEAF_HTTP_SVC_ERR_*. Requires net.internet. */
typedef int (QEAF_APP_CALL *qeaf_http_start_fn)(int method, const char *url,
                                                 const char *headers,
                                                 const void *body,
                                                 size_t body_len);

/* Polls a request. Returns 0 while pending, 1 when the response is complete
 * (headers and body buffered in the host), or a negative error. */
typedef int (QEAF_APP_CALL *qeaf_http_poll_fn)(int handle);

/* Returns the HTTP status code (100..599) when complete, or a negative
 * QEAF_HTTP_SVC_ERR_* (ERR_AGAIN while still pending). */
typedef int (QEAF_APP_CALL *qeaf_http_status_fn)(int handle);

/* Copies the value of response header `name` (case-insensitive) into `out`
 * NUL-terminated and returns its length, 0 when the header is absent, or a
 * negative error. */
typedef int (QEAF_APP_CALL *qeaf_http_header_fn)(int handle, const char *name,
                                                  char *out, size_t cap);

/* Reads response body bytes. Returns bytes copied (> 0), 0 at end of body,
 * QEAF_HTTP_SVC_ERR_AGAIN when the response is not ready yet, or another
 * negative error. */
typedef int (QEAF_APP_CALL *qeaf_http_read_fn)(int handle, void *buffer,
                                                size_t cap);

/* Releases the handle and its buffered response. Returns 0 or
 * QEAF_HTTP_SVC_ERR_ARG for an unknown handle. */
typedef int (QEAF_APP_CALL *qeaf_http_close_fn)(int handle);

/* Starts a gRPC unary call to `url` (https://host:port/package.Service/Method).
 * `request` is the raw protobuf message (framing is added by the host);
 * `metadata` is optional "key: value\r\n" lines; `response`/`response_cap`
 * receive the response protobuf message. Returns a handle (1..4) or a
 * negative QEAF_GRPC_ERR_*. Requires net.internet and HTTPS (the host frame
 * uses TLS + HTTP/2). */
typedef int (QEAF_APP_CALL *qeaf_grpc_call_fn)(const char *url,
                                                const void *request,
                                                size_t request_len,
                                                const char *metadata,
                                                void *response,
                                                size_t response_cap);

/* Polls a gRPC call. Returns QEAF_GRPC_ERR_AGAIN while pending, the response
 * message length (>= 0, also 0 for an empty message) when complete, or
 * another negative QEAF_GRPC_ERR_*. */
typedef int (QEAF_APP_CALL *qeaf_grpc_poll_fn)(int handle);

/* Returns the grpc-status code (0 = OK) once the call is complete, or a
 * negative QEAF_GRPC_ERR_* (ERR_STATE while pending). */
typedef int (QEAF_APP_CALL *qeaf_grpc_status_fn)(int handle);

/* Copies the grpc-message text into `out` and returns its length, or a
 * negative error. */
typedef int (QEAF_APP_CALL *qeaf_grpc_message_fn)(int handle, char *out,
                                                    size_t cap);

/* Releases the gRPC call handle. Returns 0 or QEAF_GRPC_ERR_ARG. */
typedef int (QEAF_APP_CALL *qeaf_grpc_close_fn)(int handle);

typedef struct {
    /* v2-v12 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
    qeaf_overlay_show_fn overlay_show;
    qeaf_overlay_update_fn overlay_update;
    qeaf_overlay_hide_fn overlay_hide;
    qeaf_overlay_poll_fn overlay_poll;
    qeaf_audio_open_fn audio_open;
    qeaf_audio_write_fn audio_write;
    qeaf_audio_read_fn audio_read;
    qeaf_audio_close_fn audio_close;
    qeaf_audio_set_volume_fn audio_set_volume;
    qeaf_audio_get_volume_fn audio_get_volume;
    qeaf_audio_set_route_fn audio_set_route;
    qeaf_audio_status_fn audio_status;
    qeaf_gpu_info_fn gpu_info;
    qeaf_gpu_fill_test_fn gpu_fill_test;
    /* v13 host-brokered HTTP/HTTPS and gRPC service. */
    qeaf_http_start_fn http_start;
    qeaf_http_poll_fn http_poll;
    qeaf_http_status_fn http_status;
    qeaf_http_header_fn http_header;
    qeaf_http_read_fn http_read;
    qeaf_http_close_fn http_close;
    qeaf_grpc_call_fn grpc_call;
    qeaf_grpc_poll_fn grpc_poll;
    qeaf_grpc_status_fn grpc_status;
    qeaf_grpc_message_fn grpc_message;
    qeaf_grpc_close_fn grpc_close;
} qeaf_app_api_v13;

static inline int qeaf_api_supports_v13(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v13) &&
           head[1] >= VQEAF_APP_API_V13_VERSION;
}

static inline const qeaf_app_api_v13 *qeaf_api_v13(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v13(api) ? (const qeaf_app_api_v13 *)api : NULL;
}

/* Framework API v14: host-brokered Bluetooth service.
 *
 * Strict superset of v13. A module cannot touch HCI or BlueZ itself; it asks
 * the host to scan nearby Classic/SPP devices and to open an RFCOMM stream.
 * Every call requires the bt.use permission and is non-blocking: scans are
 * polled from on_tick() and connections expose a state machine. Wrappers live
 * in framework/application_api/qeaf_bluetooth.h and map to the Android
 * BluetoothAdapter / BluetoothSocket surface.
 */
#define VQEAF_APP_API_V14_VERSION 14u

#define QEAF_BT_MAX_SCANS 2u
#define QEAF_BT_MAX_CONNECTIONS 4u
#define QEAF_BT_MAX_IO 65536u

#define QEAF_BT_CONNECTING 0
#define QEAF_BT_OPEN 1

/* Negative results shared by the v14 Bluetooth calls. */
#define QEAF_BT_ERR_GENERIC (-1)
#define QEAF_BT_ERR_PERM (-2)
#define QEAF_BT_ERR_ARG (-3)
#define QEAF_BT_ERR_LIMIT (-4)
#define QEAF_BT_ERR_AGAIN (-5)
#define QEAF_BT_ERR_STATE (-6)
#define QEAF_BT_ERR_NOT_FOUND (-7)
#define QEAF_BT_ERR_UNAVAILABLE (-8)
#define QEAF_BT_ERR_REFUSED (-9)
#define QEAF_BT_ERR_CLOSED (-10)
#define QEAF_BT_ERR_DONE (-11)

/* Copies a NUL-terminated adapter status line into `out` and returns its
 * length, or a negative error. Requires bt.use. */
typedef int (QEAF_APP_CALL *qeaf_bt_info_fn)(char *out, size_t cap);

/* Starts a device discovery with an optional case-insensitive name filter
 * (NULL or "" for all). Returns a scan handle (1..QEAF_BT_MAX_SCANS) or a
 * negative error. Requires bt.use. */
typedef int (QEAF_APP_CALL *qeaf_bt_scan_start_fn)(const char *name_filter);

/* Polls a scan. Writes one "AA:BB:CC:DD:EE:FF\tName" line (NUL-terminated)
 * and returns its length, 0 while the scan is still working, QEAF_BT_ERR_DONE
 * when no more devices are known, or another negative error. */
typedef int (QEAF_APP_CALL *qeaf_bt_scan_poll_fn)(int scan, char *out,
                                                   size_t cap);

/* Stops a scan and frees its handle. Returns 0 or a negative error. */
typedef int (QEAF_APP_CALL *qeaf_bt_scan_stop_fn)(int scan);

/* Opens an RFCOMM connection to `address` ("AA:BB:CC:DD:EE:FF") on `channel`
 * (1..30; 0 selects the SPP channel 1). Returns a connection handle
 * (1..QEAF_BT_MAX_CONNECTIONS) immediately or a negative error. Requires
 * bt.use. */
typedef int (QEAF_APP_CALL *qeaf_bt_open_fn)(const char *address,
                                              uint16_t channel);

/* Returns QEAF_BT_OPEN/QEAF_BT_CONNECTING (>= 0) or a negative error. The
 * error is sticky until bt_close(). */
typedef int (QEAF_APP_CALL *qeaf_bt_state_fn)(int conn);

/* Sends up to `len` bytes (clamped to QEAF_BT_MAX_IO). Returns bytes
 * accepted (> 0), 0 for an empty request, QEAF_BT_ERR_AGAIN when the send
 * buffer is full, or another negative error. */
typedef int (QEAF_APP_CALL *qeaf_bt_send_fn)(int conn, const void *data,
                                             size_t len);

/* Receives up to `cap` bytes (clamped to QEAF_BT_MAX_IO). Returns bytes read
 * (> 0), 0 when the peer closed the stream, QEAF_BT_ERR_AGAIN when no data is
 * ready, or another negative error. */
typedef int (QEAF_APP_CALL *qeaf_bt_recv_fn)(int conn, void *buffer,
                                             size_t cap);

/* Closes a connection handle. Returns 0 or a negative error. */
typedef int (QEAF_APP_CALL *qeaf_bt_close_fn)(int conn);

typedef struct {
    /* v2-v13 prefix (frozen layout). */
    uint32_t size;
    uint32_t abi_version;
    void (QEAF_APP_CALL *log_utf8)(const char *message);
    int  (QEAF_APP_CALL *draw_text)(int x, int y, const char *utf8);
    int  (QEAF_APP_CALL *request_permission)(const char *permission);
    int  (QEAF_APP_CALL *read_file)(const char *path, void **out, size_t *size);
    void (QEAF_APP_CALL *free)(void *ptr);
    qeaf_blit_pixels_fn blit_pixels;
    qeaf_read_file_part_fn read_file_part;
    qeaf_draw_text_weighted_fn draw_text_weighted;
    qeaf_layout_split_weighted_fn layout_split_weighted;
    qeaf_measure_text_fn measure_text;
    qeaf_draw_text_ex_fn draw_text_ex;
    qeaf_fill_rounded_rect_fn fill_rounded_rect;
    qeaf_draw_elevation_fn draw_elevation;
    qeaf_write_file_fn write_file;
    qeaf_list_dir_fn list_dir;
    qeaf_remove_file_fn remove_file;
    qeaf_now_ms_fn now_ms;
    qeaf_clip_set_text_fn clip_set_text;
    qeaf_clip_set_uri_fn clip_set_uri;
    qeaf_clip_set_file_fn clip_set_file;
    qeaf_clip_peek_fn clip_peek;
    qeaf_clip_count_fn clip_count;
    qeaf_clip_clear_fn clip_clear;
    qeaf_ime_request_fn ime_request;
    qeaf_ime_poll_fn ime_poll;
    qeaf_ime_cancel_fn ime_cancel;
    qeaf_font_scale_percent_fn font_scale_percent;
    qeaf_net_resolve_fn net_resolve;
    qeaf_net_open_fn net_open;
    qeaf_net_state_fn net_state;
    qeaf_net_send_fn net_send;
    qeaf_net_recv_fn net_recv;
    qeaf_net_close_fn net_close;
    qeaf_overlay_show_fn overlay_show;
    qeaf_overlay_update_fn overlay_update;
    qeaf_overlay_hide_fn overlay_hide;
    qeaf_overlay_poll_fn overlay_poll;
    qeaf_audio_open_fn audio_open;
    qeaf_audio_write_fn audio_write;
    qeaf_audio_read_fn audio_read;
    qeaf_audio_close_fn audio_close;
    qeaf_audio_set_volume_fn audio_set_volume;
    qeaf_audio_get_volume_fn audio_get_volume;
    qeaf_audio_set_route_fn audio_set_route;
    qeaf_audio_status_fn audio_status;
    qeaf_gpu_info_fn gpu_info;
    qeaf_gpu_fill_test_fn gpu_fill_test;
    qeaf_http_start_fn http_start;
    qeaf_http_poll_fn http_poll;
    qeaf_http_status_fn http_status;
    qeaf_http_header_fn http_header;
    qeaf_http_read_fn http_read;
    qeaf_http_close_fn http_close;
    qeaf_grpc_call_fn grpc_call;
    qeaf_grpc_poll_fn grpc_poll;
    qeaf_grpc_status_fn grpc_status;
    qeaf_grpc_message_fn grpc_message;
    qeaf_grpc_close_fn grpc_close;
    /* v14 host-brokered Bluetooth service. */
    qeaf_bt_info_fn bt_info;
    qeaf_bt_scan_start_fn bt_scan_start;
    qeaf_bt_scan_poll_fn bt_scan_poll;
    qeaf_bt_scan_stop_fn bt_scan_stop;
    qeaf_bt_open_fn bt_open;
    qeaf_bt_state_fn bt_state;
    qeaf_bt_send_fn bt_send;
    qeaf_bt_recv_fn bt_recv;
    qeaf_bt_close_fn bt_close;
} qeaf_app_api_v14;

static inline int qeaf_api_supports_v14(const void *api)
{
    const uint32_t *head = (const uint32_t *)api;
    if(api == NULL) return 0;
    return head[0] >= (uint32_t)sizeof(qeaf_app_api_v14) &&
           head[1] >= VQEAF_APP_API_V14_VERSION;
}

static inline const qeaf_app_api_v14 *qeaf_api_v14(const qeaf_app_api_v6 *api)
{
    return qeaf_api_supports_v14(api) ? (const qeaf_app_api_v14 *)api : NULL;
}

/* Lifecycle exports. create returns an app handle (NULL on failure);
 * start/pause/resume/stop return 0 on success; destroy returns void. */
typedef void *(QEAF_APP_CALL *qeapp_create_fn)(const qeaf_app_api_v2 *api);
typedef int  (QEAF_APP_CALL *qeapp_lifecycle_fn)(void *handle);
typedef void (QEAF_APP_CALL *qeapp_destroy_fn)(void *handle);

uint32_t vqeaf_framework_abi_version(void);
#endif