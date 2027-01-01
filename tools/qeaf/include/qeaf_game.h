/* 2D game engine layer for the QEAPP native API v6.
 *
 * Header-only on purpose, exactly like qeaf_material.h: a .qen module is
 * freestanding position-independent code, it has no libc, no allocator, no
 * syscall and no widget tree. Every helper below is a `static inline`
 * function that either does pure integer maths or forwards to one entry of
 * the qeaf_app_api_v6 table, so it compiles into direct function-pointer
 * calls with no absolute relocations and no runtime dependency.
 *
 * ---------------------------------------------------------------------------
 * THE ONE CONSTRAINT THAT SHAPES THIS WHOLE HEADER: ABI v6 has no clock.
 * ---------------------------------------------------------------------------
 * A v6 app owns its time and passes dt_ms to qeaf_g_tick(). ABI v7 adds a
 * monotonic now_ms table entry and an optional on_tick(handle, now_ms, dt_ms)
 * export; the runtime calls it at roughly 60 Hz. The helpers below stay
 * dt-driven either way, so the same physics/animation code works in both
 * revisions. There is still no sleep() and no implicit frame callback in the
 * rendering functions.
 *
 * The rest of this comment describes the v6 shape, which remains frozen:
 *
 * ---------------------------------------------------------------------------
 */
#ifndef VQEAF_QEAF_GAME_H
#define VQEAF_QEAF_GAME_H

#include "qeaf_api.h"
#include "qeaf_material.h"
#include "qeaf_native_abi.h"

/* ===========================================================================
 * Q16.16 fixed point
 * =========================================================================*/
#define QEAF_G_FX_SHIFT 16
#define QEAF_G_FX_ONE   (1 << QEAF_G_FX_SHIFT)
#define QEAF_G_FX_HALF  (QEAF_G_FX_ONE / 2)

typedef int32_t qeaf_g_fix;

/* Whole numbers: QEAF_G_FX(3) == 3.0. Fractions stay exact enough for the
 * canvas: QEAF_G_FX_FRAC(1, 3) is 0.33332..., i.e. 1/2000 px of drift. */
#define QEAF_G_FX(i)          ((qeaf_g_fix)((i) * QEAF_G_FX_ONE))
#define QEAF_G_FX_FRAC(n, d)  ((qeaf_g_fix)(((n) * QEAF_G_FX_ONE) / (d)))

static inline qeaf_g_fix qeaf_g_fx_from_int(int32_t value)
{
    return (qeaf_g_fix)((int64_t)value * QEAF_G_FX_ONE);
}

/* Truncates toward zero; the remainder keeps sign and stays inside
 * (-QEAF_G_FX_ONE, QEAF_G_FX_ONE), which is what the sub-pixel accumulator
 * below relies on. */
static inline int32_t qeaf_g_fx_to_int(qeaf_g_fix value)
{
    return value / QEAF_G_FX_ONE;
}

/* Rounds half away from zero. Use this for pixel positions that must not
 * drift when the value is negative. */
static inline int32_t qeaf_g_fx_round(qeaf_g_fix value)
{
    if(value >= 0) return (value + QEAF_G_FX_HALF) / QEAF_G_FX_ONE;
    return -((-value + QEAF_G_FX_HALF) / QEAF_G_FX_ONE);
}

static inline int32_t qeaf_g_fx_floor(qeaf_g_fix value)
{
    int32_t whole = value / QEAF_G_FX_ONE;
    if(value < 0 && (value % QEAF_G_FX_ONE) != 0) whole--;
    return whole;
}

static inline qeaf_g_fix qeaf_g_fx_mul(qeaf_g_fix a, qeaf_g_fix b)
{
    return (qeaf_g_fix)(((int64_t)a * (int64_t)b) >> QEAF_G_FX_SHIFT);
}

static inline qeaf_g_fix qeaf_g_fx_div(qeaf_g_fix a, qeaf_g_fix b)
{
    if(b == 0) return 0;
    return (qeaf_g_fix)((((int64_t)a) << QEAF_G_FX_SHIFT) / (int64_t)b);
}

static inline qeaf_g_fix qeaf_g_fx_abs(qeaf_g_fix value)
{
    return value < 0 ? -value : value;
}

static inline qeaf_g_fix qeaf_g_fx_clamp(qeaf_g_fix value,
                                         qeaf_g_fix low, qeaf_g_fix high)
{
    if(value < low) return low;
    if(value > high) return high;
    return value;
}

/* Integer lerp: low + (high - low) * num / den, with den <= 0 treated as
 * "snap to high". Used by camera smoothing and knockback fade. */
static inline qeaf_g_fix qeaf_g_fx_lerp(qeaf_g_fix low, qeaf_g_fix high,
                                        int32_t num, int32_t den)
{
    if(den <= 0) return high;
    return low + (qeaf_g_fix)(((int64_t)(high - low) * num) / den);
}

/* ===========================================================================
 * Rectangles
 *
 * qeaf_rect_t comes from qeaf_api.h (int32_t x, y, w, h) and is the same type
 * the v5 layout splitter hands back, so layout rects and game rects are
 * interchangeable with no conversion.
 * =========================================================================*/
static inline qeaf_rect_t qeaf_g_rect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    qeaf_rect_t r;
    r.x = x; r.y = y; r.w = w; r.h = h;
    return r;
}

static inline int32_t qeaf_g_rect_right(qeaf_rect_t r)  { return r.x + r.w; }
static inline int32_t qeaf_g_rect_bottom(qeaf_rect_t r) { return r.y + r.h; }
static inline int32_t qeaf_g_rect_cx(qeaf_rect_t r)     { return r.x + r.w / 2; }
static inline int32_t qeaf_g_rect_cy(qeaf_rect_t r)     { return r.y + r.h / 2; }

static inline int32_t qeaf_g_rect_area(qeaf_rect_t r)
{
    if(r.w <= 0 || r.h <= 0) return 0;
    return r.w * r.h;
}

/* Half-open overlap: touching edges do not overlap, which is what a platformer
 * wants when the player stands exactly on a tile. */
static inline int qeaf_g_rect_overlaps(qeaf_rect_t a, qeaf_rect_t b)
{
    if(a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0) return 0;
    return a.x < b.x + b.w && b.x < a.x + a.w &&
           a.y < b.y + b.h && b.y < a.y + a.h;
}

static inline int qeaf_g_rect_contains(qeaf_rect_t r, int32_t x, int32_t y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static inline qeaf_rect_t qeaf_g_rect_intersect(qeaf_rect_t a, qeaf_rect_t b)
{
    int32_t x0 = a.x > b.x ? a.x : b.x;
    int32_t y0 = a.y > b.y ? a.y : b.y;
    int32_t x1 = qeaf_g_rect_right(a) < qeaf_g_rect_right(b)
                     ? qeaf_g_rect_right(a) : qeaf_g_rect_right(b);
    int32_t y1 = qeaf_g_rect_bottom(a) < qeaf_g_rect_bottom(b)
                     ? qeaf_g_rect_bottom(a) : qeaf_g_rect_bottom(b);
    if(x1 <= x0 || y1 <= y0) return qeaf_g_rect(x0, y0, 0, 0);
    return qeaf_g_rect(x0, y0, x1 - x0, y1 - y0);
}

/* Area of the overlap. Used for "which pickup did I touch" ranking and for
 * debug overlays; returns 0 when the rects only touch. */
static inline int32_t qeaf_g_rect_overlap_area(qeaf_rect_t a, qeaf_rect_t b)
{
    return qeaf_g_rect_area(qeaf_g_rect_intersect(a, b));
}

static inline qeaf_rect_t qeaf_g_rect_offset(qeaf_rect_t r, int32_t dx, int32_t dy)
{
    return qeaf_g_rect(r.x + dx, r.y + dy, r.w, r.h);
}

/* ===========================================================================
 * Circle collision
 *
 * Pure integer squared-distance test: no sqrt, no float, no libm. Radii are
 * pixels, centres are pixels. Overlap is inclusive so a bullet whose radius
 * exactly reaches the target still hits.
 * =========================================================================*/
static inline int qeaf_g_circle_overlaps(int32_t ax, int32_t ay, int32_t ar,
                                         int32_t bx, int32_t by, int32_t br)
{
    int64_t dx = (int64_t)ax - (int64_t)bx;
    int64_t dy = (int64_t)ay - (int64_t)by;
    int64_t sum = (int64_t)ar + (int64_t)br;
    return dx * dx + dy * dy <= sum * sum;
}

static inline int qeaf_g_circle_rect_overlaps(int32_t cx, int32_t cy, int32_t r,
                                              qeaf_rect_t box)
{
    int32_t nx = cx < box.x ? box.x : (cx > qeaf_g_rect_right(box) - 1
                                           ? qeaf_g_rect_right(box) - 1 : cx);
    int32_t ny = cy < box.y ? box.y : (cy > qeaf_g_rect_bottom(box) - 1
                                           ? qeaf_g_rect_bottom(box) - 1 : cy);
    int64_t dx = (int64_t)cx - (int64_t)nx;
    int64_t dy = (int64_t)cy - (int64_t)ny;
    return dx * dx + dy * dy <= (int64_t)r * (int64_t)r;
}

/* ===========================================================================
 * Integer division helpers
 *
 * C truncates toward zero, which turns -1px into tile 0 instead of tile -1 and
 * makes an actor standing exactly on a left-hand map edge collide with nothing.
 * Everything below uses these instead of `/` for tile addressing.
 * =========================================================================*/
static inline int32_t qeaf_g_floor_div(int32_t a, int32_t b)
{
    int32_t q;
    if(b == 0) return 0;
    q = a / b;
    if((a % b) != 0 && ((a < 0) != (b < 0))) q--;
    return q;
}

/* Ceiling division: number of tile columns touched by a span of `w` px. */
static inline int32_t qeaf_g_ceil_div(int32_t a, int32_t b)
{
    if(b <= 0) return 0;
    return qeaf_g_floor_div(a + b - 1, b);
}

/* ===========================================================================
 * Tile map
 *
 * Tile value 0 is empty; 1..255 is a tile id. The renderer indexes the scene's
 * tileset atlas with (id - 1), so a tile sheet is authored as a plain grid of
 * frames. The map is stored row-major with `cols` u8 per row: a 40x64 level is
 * 2560 bytes, which is why it lives in .rodata instead of being allocated.
 * =========================================================================*/
typedef struct {
    int32_t cols;
    int32_t rows;
    int32_t tile_w;
    int32_t tile_h;
    const uint8_t *tiles;
    uint8_t solid_max; /* tile ids 1..solid_max block movement */
} qeaf_g_tilemap_t;

static inline int32_t qeaf_g_tilemap_pixel_w(const qeaf_g_tilemap_t *map)
{
    if(map == NULL) return 0;
    return map->cols * map->tile_w;
}

static inline int32_t qeaf_g_tilemap_pixel_h(const qeaf_g_tilemap_t *map)
{
    if(map == NULL) return 0;
    return map->rows * map->tile_h;
}

/* Outside the map counts as empty: the level edge does not become an invisible
 * wall, and the caller decides whether to clamp the actor instead. */
static inline uint8_t qeaf_g_tile_at(const qeaf_g_tilemap_t *map,
                                     int32_t col, int32_t row)
{
    if(map == NULL || map->tiles == NULL) return 0;
    if(col < 0 || row < 0 || col >= map->cols || row >= map->rows) return 0;
    return map->tiles[row * map->cols + col];
}

static inline uint8_t qeaf_g_tile_at_px(const qeaf_g_tilemap_t *map,
                                        int32_t px, int32_t py)
{
    if(map == NULL || map->tile_w <= 0 || map->tile_h <= 0) return 0;
    return qeaf_g_tile_at(map, qeaf_g_floor_div(px, map->tile_w),
                          qeaf_g_floor_div(py, map->tile_h));
}

/* Writes a tile, ignoring out-of-range coordinates.
 *
 * Level data is authored by hand and a single wrong row index used to scribble
 * past the end of a file-scope array into whatever .bss came next. Every write
 * goes through here so a bad level cell is a no-op instead of corruption; it
 * returns 1 when the write landed. */
static inline int qeaf_g_tile_set(qeaf_g_tilemap_t *map, int32_t col,
                                  int32_t row, uint8_t id)
{
    if(map == NULL) return 0;
    if(col < 0 || row < 0 || col >= map->cols || row >= map->rows) return 0;
    if(map->tiles == NULL) return 0;
    ((uint8_t *)map->tiles)[row * map->cols + col] = id;
    return 1;
}

/* Fills every cell with `id`. */
static inline void qeaf_g_tile_fill(qeaf_g_tilemap_t *map, uint8_t id)
{
    if(map == NULL || map->tiles == NULL) return;
    for(int32_t i = 0; i < map->cols * map->rows; i++)
        ((uint8_t *)map->tiles)[i] = id;
}

/* Fills a horizontal run; each cell is bounds-checked by qeaf_g_tile_set so a
 * run that overshoots the right edge is silently clipped. */
static inline int32_t qeaf_g_tile_run(qeaf_g_tilemap_t *map, int32_t col,
                                      int32_t row, int32_t length, uint8_t id)
{
    int32_t placed = 0;
    for(int32_t i = 0; i < length; i++)
        placed += qeaf_g_tile_set(map, col + i, row, id);
    return placed;
}

/* True when `id` blocks movement. 1..solid_max are the solid band, so a level
 * can carry decoration tiles (water, grass, lamps) that the player walks over
 * without the renderer and the collider disagreeing about which is which. */
static inline int qeaf_g_tile_solid(const qeaf_g_tilemap_t *map, uint8_t id)
{
    uint8_t limit = map != NULL ? map->solid_max : 0u;
    return id != 0u && id <= limit;
}

/* True when any solid tile lies under `box`. */
static inline int qeaf_g_box_hits_map(const qeaf_g_tilemap_t *map, qeaf_rect_t box)
{
    if(map == NULL || map->tiles == NULL) return 0;
    if(box.w <= 0 || box.h <= 0) return 0;
    if(map->tile_w <= 0 || map->tile_h <= 0) return 0;
    int32_t c0 = qeaf_g_floor_div(box.x, map->tile_w);
    int32_t c1 = qeaf_g_floor_div(box.x + box.w - 1, map->tile_w);
    int32_t r0 = qeaf_g_floor_div(box.y, map->tile_h);
    int32_t r1 = qeaf_g_floor_div(box.y + box.h - 1, map->tile_h);
    for(int32_t row = r0; row <= r1; row++) {
        for(int32_t col = c0; col <= c1; col++) {
            if(qeaf_g_tile_solid(map, qeaf_g_tile_at(map, col, row))) return 1;
        }
    }
    return 0;
}

/* Clamps a tile id to the tile count the tileset can draw, so a bad level byte
 * shows as the last tile instead of reading past the sheet. */
static inline int32_t qeaf_g_tile_sprite(const qeaf_g_tilemap_t *map,
                                         int32_t col, int32_t row,
                                         int32_t frame_count)
{
    uint8_t id = qeaf_g_tile_at(map, col, row);
    if(id == 0) return -1;
    int32_t index = (int32_t)id - 1;
    if(frame_count > 0 && index >= frame_count) index = frame_count - 1;
    return index;
}

/* ===========================================================================
 * Axis-aligned movement with tile collision
 *
 * One pixel at a time, leading edge first. This is not the fastest scheme in
 * existence, but at 720x1560 a frame never moves more than a handful of pixels
 * and it is exactly reproducible: host and device resolve the same contacts in
 * the same order, which swept AABB does not guarantee once fixed-point
 * remainders are involved.
 *
 * Both functions return 1 when the move was blocked on that axis (and the
 * caller should zero the velocity), 0 when the actor moved the whole delta.
 * =========================================================================*/
static inline int qeaf_g_move_x(qeaf_rect_t *box, int32_t dx,
                                const qeaf_g_tilemap_t *map)
{
    if(box == NULL || dx == 0) return 0;
    int32_t step = dx > 0 ? 1 : -1;
    int32_t remaining = dx > 0 ? dx : -dx;
    while(remaining-- > 0) {
        qeaf_rect_t probe = *box;
        probe.x += step;
        if(qeaf_g_box_hits_map(map, probe)) return 1;
        box->x = probe.x;
    }
    return 0;
}

static inline int qeaf_g_move_y(qeaf_rect_t *box, int32_t dy,
                                const qeaf_g_tilemap_t *map)
{
    if(box == NULL || dy == 0) return 0;
    int32_t step = dy > 0 ? 1 : -1;
    int32_t remaining = dy > 0 ? dy : -dy;
    while(remaining-- > 0) {
        qeaf_rect_t probe = *box;
        probe.y += step;
        if(qeaf_g_box_hits_map(map, probe)) return 1;
        box->y = probe.y;
    }
    return 0;
}

/* ===========================================================================
 * Sprite atlas
 *
 * An atlas is one flat RGB565 sheet cut into a uniform grid of frames. That is
 * the only image model ABI v6 can feed to blit_pixels (x, y, w, h, stride,
 * pixels), and a flat grid keeps frame addressing to two integer divisions.
 *
 * There is no image decoder in a .qen: a module cannot read a PNG and cannot
 * allocate. Sprites are either baked into .rodata at build time or painted at
 * startup with the qeaf_g_paint_* helpers below into a static uint16_t buffer.
 * =========================================================================*/
typedef struct {
    const uint16_t *pixels;  /* RGB565, row-major, top-left origin */
    int32_t sheet_w;         /* sheet width in pixels */
    int32_t sheet_h;         /* sheet height in pixels */
    int32_t frame_w;
    int32_t frame_h;
    int32_t stride;          /* source row pitch in pixels; 0 means sheet_w */
    int32_t cols;
    int32_t rows;
} qeaf_g_atlas_t;

static inline int32_t qeaf_g_atlas_stride(const qeaf_g_atlas_t *atlas)
{
    if(atlas == NULL) return 0;
    return atlas->stride > 0 ? atlas->stride : atlas->sheet_w;
}

/* Fills cols/rows from the sheet and frame sizes. Returns the frame count, or
 * -1 on a degenerate description (a partial frame is not addressable).
 *
 * Validation happens before any field is written, so a rejected call leaves the
 * atlas exactly as it was. That matters because the caller cannot check the
 * error and keep using the old atlas otherwise. */
static inline int32_t qeaf_g_atlas_init(qeaf_g_atlas_t *atlas,
                                        const uint16_t *pixels,
                                        int32_t sheet_w, int32_t sheet_h,
                                        int32_t frame_w, int32_t frame_h,
                                        int32_t stride)
{
    if(atlas == NULL || pixels == NULL) return -1;
    if(sheet_w <= 0 || sheet_h <= 0 || frame_w <= 0 || frame_h <= 0) return -1;
    int32_t cols = sheet_w / frame_w;
    int32_t rows = sheet_h / frame_h;
    if(cols <= 0 || rows <= 0) return -1;
    atlas->pixels = pixels;
    atlas->sheet_w = sheet_w;
    atlas->sheet_h = sheet_h;
    atlas->frame_w = frame_w;
    atlas->frame_h = frame_h;
    atlas->stride = stride > 0 ? stride : sheet_w;
    atlas->cols = cols;
    atlas->rows = rows;
    return cols * rows;
}

static inline int32_t qeaf_g_atlas_frame_count(const qeaf_g_atlas_t *atlas)
{
    if(atlas == NULL) return 0;
    return atlas->cols * atlas->rows;
}

/* Source rectangle of a frame inside the sheet, in sheet pixels. */
static inline int qeaf_g_atlas_frame_rect(const qeaf_g_atlas_t *atlas,
                                          int32_t index, qeaf_rect_t *out)
{
    if(atlas == NULL || out == NULL || index < 0) return -1;
    if(index >= qeaf_g_atlas_frame_count(atlas)) return -1;
    int32_t col = atlas->cols > 0 ? index % atlas->cols : 0;
    int32_t row = atlas->cols > 0 ? index / atlas->cols : 0;
    *out = qeaf_g_rect(col * atlas->frame_w, row * atlas->frame_h,
                       atlas->frame_w, atlas->frame_h);
    return 0;
}

/* Blits one frame with its top-left corner at (x,y) in canvas coordinates.
 * Returns 0, or -1 when the frame index or the API entry is missing. */
static inline int qeaf_g_draw_frame(const qeaf_app_api_v6 *api,
                                    const qeaf_g_atlas_t *atlas,
                                    int32_t index, int32_t x, int32_t y)
{
    if(api == NULL || api->blit_pixels == NULL) return -1;
    qeaf_rect_t src;
    if(qeaf_g_atlas_frame_rect(atlas, index, &src) != 0) return -1;
    const uint16_t *base = atlas->pixels +
                           (int32_t)src.y * qeaf_g_atlas_stride(atlas) + src.x;
    return api->blit_pixels(x, y, atlas->frame_w, atlas->frame_h,
                            qeaf_g_atlas_stride(atlas), base);
}

/* Blits one frame so its bottom-centre sits on the bottom-centre of `footprint`.
 * That is the alignment a side-scroller needs: feet stay on the tile grid no
 * matter how tall the art is, and a taller sprite does not sink into the floor.
 */
static inline int qeaf_g_draw_frame_foot(const qeaf_app_api_v6 *api,
                                         const qeaf_g_atlas_t *atlas,
                                         int32_t index, qeaf_rect_t footprint)
{
    if(atlas == NULL) return -1;
    int32_t x = footprint.x + (footprint.w - atlas->frame_w) / 2;
    int32_t y = footprint.y + footprint.h - atlas->frame_h;
    return qeaf_g_draw_frame(api, atlas, index, x, y);
}

/* Writes a horizontally mirrored copy of one frame into caller storage.
 *
 * A .qen can neither allocate nor flip during a blit, so "face the other way"
 * has to become real pixels once, at setup. dst must hold frame_w*frame_h
 * pixels starting at (0,0) with pitch dst_stride. Returns 0, or -1 on a
 * degenerate frame / NULL storage. */
static inline int qeaf_g_atlas_mirror_frame(const qeaf_g_atlas_t *atlas,
                                            int32_t index,
                                            uint16_t *dst,
                                            int32_t dst_stride)
{
    if(atlas == NULL || dst == NULL) return -1;
    qeaf_rect_t src;
    if(qeaf_g_atlas_frame_rect(atlas, index, &src) != 0) return -1;
    if(dst_stride <= 0) dst_stride = atlas->frame_w;
    int32_t pitch = qeaf_g_atlas_stride(atlas);
    const uint16_t *row = atlas->pixels + (int32_t)src.y * pitch + src.x;
    for(int32_t y = 0; y < atlas->frame_h; y++) {
        uint16_t *out = dst + (int32_t)y * dst_stride;
        for(int32_t x = 0; x < atlas->frame_w; x++)
            out[x] = row[atlas->frame_w - 1 - x];
        row += pitch;
    }
    return 0;
}

/* ===========================================================================
 * Procedural art
 *
 * No PNG decoder, no allocator, no fonts: the fastest path from "a .qen with an
 * empty .rodata" to "a screen with a character on it" is to rasterise the
 * sprites at startup into static uint16_t buffers. Every helper clips to the
 * buffer bounds, so an out-of-range shape is a no-op rather than a corruption.
 * =========================================================================*/
static inline void qeaf_g_paint_clear(uint16_t *buf, int32_t w, int32_t h,
                                      int32_t stride, uint16_t color)
{
    if(buf == NULL || w <= 0 || h <= 0) return;
    if(stride <= 0) stride = w;
    for(int32_t y = 0; y < h; y++) {
        uint16_t *row = buf + (int32_t)y * stride;
        for(int32_t x = 0; x < w; x++) row[x] = color;
    }
}

static inline void qeaf_g_paint_rect(uint16_t *buf, int32_t bw, int32_t bh,
                                     int32_t stride, qeaf_rect_t r,
                                     uint16_t color)
{
    if(buf == NULL || bw <= 0 || bh <= 0) return;
    if(stride <= 0) stride = bw;
    int32_t x0 = r.x < 0 ? 0 : r.x;
    int32_t y0 = r.y < 0 ? 0 : r.y;
    int32_t x1 = r.x + r.w > bw ? bw : r.x + r.w;
    int32_t y1 = r.y + r.h > bh ? bh : r.y + r.h;
    for(int32_t y = y0; y < y1; y++) {
        uint16_t *row = buf + (int32_t)y * stride;
        for(int32_t x = x0; x < x1; x++) row[x] = color;
    }
}

/* Filled circle, integer midpoint-free form: for every scanline inside the
 * bounding box, the horizontal half-span is the largest dx with
 * dx*dx + dy*dy <= r*r. Cheap, exact and identical on every target. */
static inline void qeaf_g_paint_disc(uint16_t *buf, int32_t bw, int32_t bh,
                                     int32_t stride, int32_t cx, int32_t cy,
                                     int32_t radius, uint16_t color)
{
    if(buf == NULL || radius <= 0 || bw <= 0 || bh <= 0) return;
    if(stride <= 0) stride = bw;
    int64_t rr = (int64_t)radius * radius;
    int32_t y0 = cy - radius < 0 ? 0 : cy - radius;
    int32_t y1 = cy + radius >= bh ? bh - 1 : cy + radius;
    for(int32_t y = y0; y <= y1; y++) {
        int64_t dy = (int64_t)y - cy;
        int64_t rest = rr - dy * dy;
        if(rest < 0) continue;
        int32_t span = 0;
        while((int64_t)(span + 1) * (span + 1) <= rest) span++;
        int32_t x0 = cx - span < 0 ? 0 : cx - span;
        int32_t x1 = cx + span >= bw ? bw - 1 : cx + span;
        uint16_t *row = buf + (int32_t)y * stride;
        for(int32_t x = x0; x <= x1; x++) row[x] = color;
    }
}

/* Annulus between radius-thickness and radius. */
static inline void qeaf_g_paint_ring(uint16_t *buf, int32_t bw, int32_t bh,
                                     int32_t stride, int32_t cx, int32_t cy,
                                     int32_t radius, int32_t thickness,
                                     uint16_t color)
{
    if(buf == NULL || radius <= 0 || thickness <= 0 || bw <= 0 || bh <= 0) return;
    if(stride <= 0) stride = bw;
    int32_t inner = radius - thickness;
    if(inner < 0) inner = 0;
    int64_t ro = (int64_t)radius * radius;
    int64_t ri = (int64_t)inner * inner;
    int32_t y0 = cy - radius < 0 ? 0 : cy - radius;
    int32_t y1 = cy + radius >= bh ? bh - 1 : cy + radius;
    for(int32_t y = y0; y <= y1; y++) {
        int64_t dy = (int64_t)y - cy;
        int64_t span_o = ro - dy * dy;
        if(span_o < 0) continue;
        int64_t span_i = ri - dy * dy;
        int32_t outer = 0;
        while((int64_t)(outer + 1) * (outer + 1) <= span_o) outer++;
        int32_t hole = 0;
        if(span_i > 0) {
            while((int64_t)(hole + 1) * (hole + 1) <= span_i) hole++;
        }
        uint16_t *row = buf + (int32_t)y * stride;
        for(int32_t x = -outer; x <= outer; x++) {
            if(x >= -hole && x <= hole) continue;
            int32_t px = cx + x;
            if(px < 0 || px >= bw) continue;
            row[px] = color;
        }
    }
}

/* Vertical gradient between two colours. Used for sky/background plates, which
 * is the cheapest way to stop an immediate-mode game from looking flat. */
static inline void qeaf_g_paint_vgradient(uint16_t *buf, int32_t w, int32_t h,
                                          int32_t stride, uint16_t top,
                                          uint16_t bottom)
{
    if(buf == NULL || w <= 0 || h <= 0) return;
    if(stride <= 0) stride = w;
    int32_t tr = (top >> 11) & 0x1F, tg = (top >> 5) & 0x3F, tb = top & 0x1F;
    int32_t br = (bottom >> 11) & 0x1F, bg2 = (bottom >> 5) & 0x3F, bb = bottom & 0x1F;
    int32_t span = h > 1 ? h - 1 : 1;
    for(int32_t y = 0; y < h; y++) {
        int32_t r = tr + (br - tr) * y / span;
        int32_t g = tg + (bg2 - tg) * y / span;
        int32_t b = tb + (bb - tb) * y / span;
        uint16_t color = (uint16_t)(((r & 0x1F) << 11) | ((g & 0x3F) << 5) | (b & 0x1F));
        uint16_t *row = buf + (int32_t)y * stride;
        for(int32_t x = 0; x < w; x++) row[x] = color;
    }
}

/* ===========================================================================
 * Animation
 *
 * A clip is a contiguous run of atlas frames plus a rate. Playback is driven by
 * the same dt_ms the physics uses, so animation and movement cannot desync no
 * matter how irregular the tick cadence is.
 * =========================================================================*/
typedef struct {
    int32_t first;   /* first atlas frame index */
    int32_t count;   /* frames in the run */
    int32_t fps;     /* playback rate; <= 0 falls back to 12 */
    int32_t loop;    /* 1 = wrap, 0 = hold the last frame */
} qeaf_g_clip_t;

typedef struct {
    const qeaf_g_atlas_t *atlas;
    const qeaf_g_clip_t *clip;
    int32_t elapsed_ms; /* time spent inside the current frame */
    int32_t frame;      /* 0 .. count-1 */
    int32_t done;       /* 1 once a non-looping clip has finished */
} qeaf_g_anim_t;

static inline void qeaf_g_anim_play(qeaf_g_anim_t *anim,
                                    const qeaf_g_atlas_t *atlas,
                                    const qeaf_g_clip_t *clip)
{
    if(anim == NULL) return;
    anim->atlas = atlas;
    anim->clip = clip;
    anim->elapsed_ms = 0;
    anim->frame = 0;
    anim->done = 0;
}

/* Switches clip only when it differs, so calling it every tick from a state
 * machine does not restart the cycle and freeze the animation on frame 0. */
static inline void qeaf_g_anim_switch(qeaf_g_anim_t *anim,
                                      const qeaf_g_atlas_t *atlas,
                                      const qeaf_g_clip_t *clip)
{
    if(anim == NULL) return;
    if(anim->clip == clip && anim->atlas == atlas) return;
    qeaf_g_anim_play(anim, atlas, clip);
}

/* Advances by dt_ms and returns the local frame index, or -1 when the anim has
 * no clip. Accumulates in a while loop, so a long dt cannot skip frames. */
static inline int32_t qeaf_g_anim_advance(qeaf_g_anim_t *anim, int32_t dt_ms)
{
    if(anim == NULL || anim->clip == NULL || anim->clip->count <= 0) return -1;
    if(anim->done && !anim->clip->loop) return anim->frame;
    if(dt_ms <= 0) return anim->frame;
    int32_t fps = anim->clip->fps > 0 ? anim->clip->fps : 12;
    int32_t frame_ms = 1000 / fps;
    if(frame_ms <= 0) frame_ms = 1;
    anim->elapsed_ms += dt_ms;
    while(anim->elapsed_ms >= frame_ms) {
        anim->elapsed_ms -= frame_ms;
        anim->frame++;
        if(anim->frame >= anim->clip->count) {
            if(anim->clip->loop) {
                anim->frame = 0;
            } else {
                anim->frame = anim->clip->count - 1;
                anim->done = 1;
                break;
            }
        }
    }
    return anim->frame;
}

/* Absolute atlas frame to blit, or -1 when the anim is unbound. */
static inline int32_t qeaf_g_anim_frame(const qeaf_g_anim_t *anim)
{
    if(anim == NULL || anim->clip == NULL || anim->atlas == NULL) return -1;
    if(anim->clip->count <= 0) return -1;
    int32_t index = anim->clip->first + anim->frame;
    if(index >= qeaf_g_atlas_frame_count(anim->atlas)) return -1;
    return index;
}

/* ===========================================================================
 * 2D particles (visual SFX)
 *
 * A fixed pool in .bss, no allocation and no clock: the app calls
 * qeaf_g_particles_step(dt_ms) and qeaf_g_particles_draw(api). Positions are
 * screen/canvas pixels, velocities are Q16.16 px/s. ABI v6 has no audio; these
 * particles are the visual stand-in for sound effects.
 * =========================================================================*/
#define QEAF_G_MAX_PARTICLES 64

typedef struct {
    qeaf_g_fix x, y;
    qeaf_g_fix vx, vy;
    int32_t life_ms;
    int32_t max_life_ms;
    int32_t size;
    uint16_t color;
    int32_t active;
} qeaf_g_particle_t;

typedef struct {
    qeaf_g_particle_t items[QEAF_G_MAX_PARTICLES];
    qeaf_g_fix gravity;       /* px/s², default 600 */
    uint32_t seed;
} qeaf_g_particles_t;

static inline void qeaf_g_particles_init(qeaf_g_particles_t *p, uint32_t seed)
{
    if(p == NULL) return;
    for(int32_t i = 0; i < QEAF_G_MAX_PARTICLES; i++) {
        p->items[i].x = 0;
        p->items[i].y = 0;
        p->items[i].vx = 0;
        p->items[i].vy = 0;
        p->items[i].life_ms = 0;
        p->items[i].max_life_ms = 0;
        p->items[i].size = 0;
        p->items[i].color = 0;
        p->items[i].active = 0;
    }
    p->gravity = QEAF_G_FX(600);
    p->seed = seed ? seed : 0x9E3779B9u;
}

static inline uint32_t qeaf_g_particles_rand(qeaf_g_particles_t *p)
{
    uint32_t x = p->seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    p->seed = x;
    return x;
}

/* Spawns one particle at a canvas point. Returns the slot or -1 when full. */
static inline int32_t qeaf_g_particle_spawn(qeaf_g_particles_t *p,
                                            int32_t x, int32_t y,
                                            qeaf_g_fix vx, qeaf_g_fix vy,
                                            uint16_t color, int32_t life_ms,
                                            int32_t size)
{
    if(p == NULL || life_ms <= 0 || size <= 0) return -1;
    for(int32_t i = 0; i < QEAF_G_MAX_PARTICLES; i++) {
        qeaf_g_particle_t *particle = &p->items[i];
        if(particle->active) continue;
        particle->x = (qeaf_g_fix)((int64_t)x * QEAF_G_FX_ONE);
        particle->y = (qeaf_g_fix)((int64_t)y * QEAF_G_FX_ONE);
        particle->vx = vx;
        particle->vy = vy;
        particle->life_ms = life_ms;
        particle->max_life_ms = life_ms;
        particle->size = size;
        particle->color = color;
        particle->active = 1;
        return i;
    }
    return -1;
}

/* Deterministic burst: same seed/count gives the same particles. */
static inline int32_t qeaf_g_particles_burst(qeaf_g_particles_t *p,
                                             int32_t x, int32_t y,
                                             uint16_t color, int32_t count,
                                             qeaf_g_fix speed,
                                             int32_t life_ms, int32_t size)
{
    if(p == NULL || count <= 0) return 0;
    int32_t made = 0;
    for(int32_t i = 0; i < count; i++) {
        int32_t dx = (int32_t)(qeaf_g_particles_rand(p) % 2001u) - 1000;
        int32_t dy = (int32_t)(qeaf_g_particles_rand(p) % 2001u) - 1000;
        qeaf_g_fix vx = (qeaf_g_fix)(((int64_t)speed * dx) / 1000);
        qeaf_g_fix vy = (qeaf_g_fix)(((int64_t)speed * dy) / 1000) -
                        (speed / 2);
        if(qeaf_g_particle_spawn(p, x, y, vx, vy, color, life_ms, size) >= 0)
            made++;
    }
    return made;
}

static inline void qeaf_g_particles_step(qeaf_g_particles_t *p, int32_t dt_ms)
{
    if(p == NULL || dt_ms <= 0) return;
    for(int32_t i = 0; i < QEAF_G_MAX_PARTICLES; i++) {
        qeaf_g_particle_t *particle = &p->items[i];
        if(!particle->active) continue;
        particle->vy += (qeaf_g_fix)(((int64_t)p->gravity * dt_ms) / 1000);
        particle->x += (qeaf_g_fix)(((int64_t)particle->vx * dt_ms) / 1000);
        particle->y += (qeaf_g_fix)(((int64_t)particle->vy * dt_ms) / 1000);
        particle->life_ms -= dt_ms;
        if(particle->life_ms <= 0) {
            particle->active = 0;
            particle->life_ms = 0;
        }
    }
}

static inline int32_t qeaf_g_particles_active(const qeaf_g_particles_t *p)
{
    if(p == NULL) return 0;
    int32_t n = 0;
    for(int32_t i = 0; i < QEAF_G_MAX_PARTICLES; i++)
        if(p->items[i].active) n++;
    return n;
}

static inline void qeaf_g_particles_draw(const qeaf_app_api_v6 *api,
                                         const qeaf_g_particles_t *p)
{
    if(api == NULL || p == NULL || api->fill_rounded_rect == NULL) return;
    for(int32_t i = 0; i < QEAF_G_MAX_PARTICLES; i++) {
        const qeaf_g_particle_t *particle = &p->items[i];
        if(!particle->active) continue;
        int32_t x = qeaf_g_fx_to_int(particle->x) - particle->size / 2;
        int32_t y = qeaf_g_fx_to_int(particle->y) - particle->size / 2;
        (void)api->fill_rounded_rect(x, y, particle->size, particle->size,
                                     particle->size / 2, particle->color);
    }
}

/* ===========================================================================
 * Input
 *
 * Baked-down view of the raw qeaf_input_event_t stream. The runtime delivers
 * one event per call and has no notion of "this frame's input"; this struct
 * turns the stream into the handful of questions a game actually asks (is the
 * pointer down, did this tick press inside this rect, which way is the stick
 * pushed) and clears the one-shot edges when the app calls qeaf_g_input_begin().
 * =========================================================================*/
typedef struct {
    int32_t pointer_x;
    int32_t pointer_y;
    int32_t pointer_down;
    int32_t press_x;       /* where the current press started */
    int32_t press_y;
    int32_t pressed_edge;  /* 1 for the tick the finger landed */
    int32_t released_edge; /* 1 for the tick the finger lifted */
    int32_t press_code;    /* pointer id of the active press */
} qeaf_g_input_t;

static inline void qeaf_g_input_reset(qeaf_g_input_t *in)
{
    if(in == NULL) return;
    in->pointer_x = 0;
    in->pointer_y = 0;
    in->pointer_down = 0;
    in->press_x = 0;
    in->press_y = 0;
    in->pressed_edge = 0;
    in->released_edge = 0;
    in->press_code = 0;
}

/* Call once at the start of a tick, before feeding events. */
static inline void qeaf_g_input_begin(qeaf_g_input_t *in)
{
    if(in == NULL) return;
    in->pressed_edge = 0;
    in->released_edge = 0;
}

/* Folds one runtime event into the view. Keys are ignored here: a .qen game on
 * the violet panel is touch-only, and a key code has no canvas coordinate to
 * map onto. Returns 1 when the event changed the pointer state. */
static inline int qeaf_g_input_feed(qeaf_g_input_t *in,
                                    const qeaf_input_event_t *event)
{
    if(in == NULL || event == NULL) return 0;
    if(event->type != QEAF_INPUT_TOUCH) return 0;
    in->pointer_x = event->x;
    in->pointer_y = event->y;
    if(event->pressed) {
        int was_down = in->pointer_down;
        in->pointer_down = 1;
        in->press_code = (int32_t)event->code;
        if(!was_down) {
            in->pressed_edge = 1;
            in->press_x = event->x;
            in->press_y = event->y;
        }
    } else {
        in->pointer_down = 0;
        in->released_edge = 1;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * Multi-touch pointer table
 *
 * The runtime reports every finger as its own QEAF_INPUT_TOUCH stream tagged
 * with a stable pointer id (`event->code`). Feed each event here to keep the
 * fingers that are currently down: two-thumb controls (move + jump) and
 * multi-button games read the table instead of the single pointer above.
 * -------------------------------------------------------------------------*/
#define QEAF_G_MAX_POINTERS 4

typedef struct {
    int32_t id[QEAF_G_MAX_POINTERS];
    int32_t x[QEAF_G_MAX_POINTERS];
    int32_t y[QEAF_G_MAX_POINTERS];
    int32_t count;   /* fingers currently down */
} qeaf_g_pointers_t;

static inline void qeaf_g_pointers_reset(qeaf_g_pointers_t *p)
{
    if(p == NULL) return;
    p->count = 0;
}

/* Index of the finger with `id`, or -1. */
static inline int qeaf_g_pointers_find(const qeaf_g_pointers_t *p, int32_t id)
{
    if(p == NULL) return -1;
    for(int32_t i = 0; i < p->count && i < QEAF_G_MAX_POINTERS; i++)
        if(p->id[i] == id) return (int)i;
    return -1;
}

/* Folds one runtime event into the table. Returns 1 when the table changed. */
static inline int qeaf_g_pointers_feed(qeaf_g_pointers_t *p,
                                       const qeaf_input_event_t *event)
{
    if(p == NULL || event == NULL) return 0;
    if(event->type != QEAF_INPUT_TOUCH) return 0;
    int32_t id = (int32_t)event->code;
    int i = qeaf_g_pointers_find(p, id);
    if(event->pressed) {
        if(i < 0) {
            if(p->count >= QEAF_G_MAX_POINTERS) return 0;
            i = p->count++;
            p->id[i] = id;
        }
        p->x[i] = event->x;
        p->y[i] = event->y;
        return 1;
    }
    if(i < 0) return 0;
    int last = --p->count;
    if(i != last) {
        p->id[i] = p->id[last];
        p->x[i] = p->x[last];
        p->y[i] = p->y[last];
    }
    return 1;
}

/* True while any finger is inside `r`. */
static inline int qeaf_g_pointers_any_in(const qeaf_g_pointers_t *p,
                                         qeaf_rect_t r)
{
    if(p == NULL) return 0;
    for(int32_t i = 0; i < p->count && i < QEAF_G_MAX_POINTERS; i++)
        if(qeaf_g_rect_contains(r, p->x[i], p->y[i])) return 1;
    return 0;
}

/* True when the current press began inside `r`. Reads the press origin, not the
 * live position, so dragging off a button does not re-trigger it. */
static inline int qeaf_g_input_pressed_in(const qeaf_g_input_t *in,
                                          qeaf_rect_t r)
{
    if(in == NULL || !in->pressed_edge) return 0;
    return qeaf_g_rect_contains(r, in->press_x, in->press_y);
}

/* True while the finger is held inside `r`. */
static inline int qeaf_g_input_held_in(const qeaf_g_input_t *in, qeaf_rect_t r)
{
    if(in == NULL || !in->pointer_down) return 0;
    return qeaf_g_rect_contains(r, in->pointer_x, in->pointer_y);
}

/* ===========================================================================
 * Virtual D-pad and buttons
 *
 * There is no physical d-pad on the panel, so every game ships its own
 * on-screen one. These helpers keep the layout, the hit test and the drawing in
 * one place so a game cannot end up with a button that looks pressed but is not
 * where the hit test thinks it is.
 * =========================================================================*/
#define QEAF_G_DIR_LEFT  0x1
#define QEAF_G_DIR_RIGHT 0x2
#define QEAF_G_DIR_UP    0x4
#define QEAF_G_DIR_DOWN  0x8

typedef struct {
    qeaf_rect_t pad;     /* touch area that counts as "on the stick" */
    qeaf_rect_t left;
    qeaf_rect_t right;
    qeaf_rect_t up;
    qeaf_rect_t down;
    int32_t cx;
    int32_t cy;
    int32_t radius;
} qeaf_g_dpad_t;

/* A four-way pad: one round target, four cardinal zones, 48 px dead zone in
 * the middle so a thumb resting on the hub does not walk off a ledge. */
static inline void qeaf_g_dpad_layout(qeaf_g_dpad_t *pad, int32_t cx, int32_t cy,
                                      int32_t radius)
{
    if(pad == NULL || radius <= 0) return;
    int32_t arm = radius / 2;
    pad->cx = cx;
    pad->cy = cy;
    pad->radius = radius;
    pad->pad = qeaf_g_rect(cx - radius, cy - radius, radius * 2, radius * 2);
    pad->left = qeaf_g_rect(cx - radius, cy - arm, radius * 2, arm * 2);
    pad->right = pad->left;
    pad->up = qeaf_g_rect(cx - arm, cy - radius, arm * 2, radius * 2);
    pad->down = pad->up;
}

/* Which direction the finger is pushing, as a QEAF_G_DIR_* mask. Chooses the
 * dominant axis, so a diagonal drag cannot move on both axes at once and slip
 * through a one-tile gap. */
static inline int32_t qeaf_g_dpad_read(const qeaf_g_dpad_t *pad,
                                       const qeaf_g_input_t *in)
{
    if(pad == NULL || in == NULL || !in->pointer_down) return 0;
    if(!qeaf_g_rect_contains(pad->pad, in->pointer_x, in->pointer_y)) return 0;
    int32_t dx = in->pointer_x - pad->cx;
    int32_t dy = in->pointer_y - pad->cy;
    int32_t dead = pad->radius / 4;
    if(qeaf_g_fx_abs(dx) <= dead && qeaf_g_fx_abs(dy) <= dead) return 0;
    if(qeaf_g_fx_abs(dx) >= qeaf_g_fx_abs(dy))
        return dx < 0 ? QEAF_G_DIR_LEFT : QEAF_G_DIR_RIGHT;
    return dy < 0 ? QEAF_G_DIR_UP : QEAF_G_DIR_DOWN;
}

static inline void qeaf_g_dpad_draw(const qeaf_app_api_v6 *api,
                                    const qeaf_g_dpad_t *pad,
                                    const qeaf_g_input_t *in)
{
    if(api == NULL || pad == NULL || api->fill_rounded_rect == NULL) return;
    int32_t dir = qeaf_g_dpad_read(pad, in);
    (void)api->fill_rounded_rect(pad->pad.x, pad->pad.y, pad->pad.w, pad->pad.h,
                                 pad->radius,
                                 QEAF_MD_RGB565(255, 255, 255));
    uint16_t idle = QEAF_MD_RGB565(198, 206, 218);
    uint16_t hot = QEAF_MD_PRIMARY;
    int32_t arm = pad->radius / 2;
    int32_t inset = arm / 2;
    (void)api->fill_rounded_rect(pad->cx - pad->radius + inset,
                                 pad->cy - arm / 2, arm, arm, arm / 2,
                                 (dir & QEAF_G_DIR_LEFT) ? hot : idle);
    (void)api->fill_rounded_rect(pad->cx + pad->radius - inset - arm,
                                 pad->cy - arm / 2, arm, arm, arm / 2,
                                 (dir & QEAF_G_DIR_RIGHT) ? hot : idle);
    (void)api->fill_rounded_rect(pad->cx - arm / 2,
                                 pad->cy - pad->radius + inset, arm, arm, arm / 2,
                                 (dir & QEAF_G_DIR_UP) ? hot : idle);
    (void)api->fill_rounded_rect(pad->cx - arm / 2,
                                 pad->cy + pad->radius - inset - arm, arm, arm,
                                 arm / 2,
                                 (dir & QEAF_G_DIR_DOWN) ? hot : idle);
}

static inline void qeaf_g_button_draw(const qeaf_app_api_v6 *api, qeaf_rect_t r,
                                      const char *label, int down)
{
    if(api == NULL || api->fill_rounded_rect == NULL) return;
    uint16_t fill = down ? QEAF_MD_PRIMARY : QEAF_MD_RGB565(226, 232, 240);
    uint16_t ink = down ? QEAF_MD_ON_PRIMARY : QEAF_MD_ON_SURFACE;
    (void)api->fill_rounded_rect(r.x, r.y, r.w, r.h, QEAF_MD_RADIUS_PILL, fill);
    qeaf_md_text_centered(api, r.x, r.y, r.w, r.h, label,
                          QEAF_TEXT_SIZE_LABEL, QEAF_TEXT_WEIGHT_BOLD, ink, fill);
}

/* ===========================================================================
 * Virtual analog joystick and buttons
 *
 * The platform is touch-only, so a game draws its own stick. This is the
 * counterpart of qeaf_g_dpad_*: layout, hit test, clamping and drawing live in
 * one place. Call qeaf_g_joystick_update() after folding each input event (and
 * before reading the axes) so a drag updates the knob even when the finger
 * leaves the base. A joystick press is identified by the press origin, not the
 * live position, so sliding off the base does not cancel the stick.
 * =========================================================================*/
typedef struct {
    qeaf_rect_t pad;       /* touch area that counts as "on the stick" */
    int32_t cx;
    int32_t cy;
    int32_t radius;
    int32_t active;        /* a press began on this stick */
    int32_t dx;            /* clamped vector from centre, canvas pixels */
    int32_t dy;
} qeaf_g_joystick_t;

static inline void qeaf_g_joystick_layout(qeaf_g_joystick_t *joy,
                                         int32_t cx, int32_t cy,
                                         int32_t radius)
{
    if(joy == NULL || radius <= 0) return;
    joy->cx = cx;
    joy->cy = cy;
    joy->radius = radius;
    joy->pad = qeaf_g_rect(cx - radius, cy - radius, radius * 2, radius * 2);
    joy->active = 0;
    joy->dx = 0;
    joy->dy = 0;
}

/* Folds the current pointer into the stick. Returns the X axis in -1000..1000
 * (0 when inactive or inside the centre dead zone). */
static inline int32_t qeaf_g_joystick_update(qeaf_g_joystick_t *joy,
                                            const qeaf_g_input_t *in)
{
    if(joy == NULL || in == NULL) return 0;

    if(in->pressed_edge) {
        joy->active = qeaf_g_rect_contains(joy->pad, in->press_x, in->press_y);
        if(!joy->active) {
            joy->dx = 0;
            joy->dy = 0;
        }
    }
    if(!in->pointer_down) {
        joy->active = 0;
        joy->dx = 0;
        joy->dy = 0;
        return 0;
    }
    if(!joy->active) return 0;

    int32_t dx = in->pointer_x - joy->cx;
    int32_t dy = in->pointer_y - joy->cy;
    int64_t len2 = (int64_t)dx * dx + (int64_t)dy * dy;
    int64_t r2 = (int64_t)joy->radius * joy->radius;
    if(len2 > r2) {
        int32_t len = 0;
        while((int64_t)(len + 1) * (len + 1) <= len2) len++;
        if(len > 0) {
            dx = dx * joy->radius / len;
            dy = dy * joy->radius / len;
        }
    }
    int32_t dead = joy->radius / 6;
    if(dx * dx + dy * dy < dead * dead) {
        dx = 0;
        dy = 0;
    }
    joy->dx = dx;
    joy->dy = dy;
    return dx * 1000 / joy->radius;
}

static inline int32_t qeaf_g_joystick_axis_x(const qeaf_g_joystick_t *joy)
{
    if(joy == NULL || !joy->active || joy->radius <= 0) return 0;
    return joy->dx * 1000 / joy->radius;
}

static inline int32_t qeaf_g_joystick_axis_y(const qeaf_g_joystick_t *joy)
{
    if(joy == NULL || !joy->active || joy->radius <= 0) return 0;
    return joy->dy * 1000 / joy->radius;
}

static inline void qeaf_g_joystick_draw(const qeaf_app_api_v6 *api,
                                       const qeaf_g_joystick_t *joy,
                                       const qeaf_g_input_t *in)
{
    if(api == NULL || joy == NULL || api->fill_rounded_rect == NULL) return;
    (void)in;
    int32_t r = joy->radius;
    (void)api->fill_rounded_rect(joy->cx - r, joy->cy - r,
                                 r * 2, r * 2, r,
                                 QEAF_MD_RGB565(32, 48, 72));
    (void)api->fill_rounded_rect(joy->cx - r + 6, joy->cy - r + 6,
                                 r * 2 - 12, r * 2 - 12, r - 6,
                                 QEAF_MD_RGB565(120, 144, 180));
    int32_t kx = joy->cx + (joy->active ? joy->dx / 2 : 0);
    int32_t ky = joy->cy + (joy->active ? joy->dy / 2 : 0);
    (void)api->fill_rounded_rect(kx - r / 2 + 6, ky - r / 2 + 6,
                                 r - 12, r - 12, r / 2 - 6,
                                 QEAF_MD_RGB565(235, 240, 248));
}

/* ===========================================================================
 * Entities
 * =========================================================================*/
#define QEAF_G_ENT_ACTIVE    0x01u
#define QEAF_G_ENT_GRAVITY   0x02u
#define QEAF_G_ENT_ON_GROUND 0x04u
#define QEAF_G_ENT_ANIMATED  0x08u
#define QEAF_G_ENT_SOLID     0x10u  /* participates in entity-vs-entity contact */
#define QEAF_G_ENT_FACING_L  0x20u  /* mirrored art requested */
#define QEAF_G_ENT_DEAD      0x40u

typedef struct {
    qeaf_rect_t box;      /* collision footprint, world pixels */
    qeaf_g_fix vx;        /* px/s, Q16.16 */
    qeaf_g_fix vy;
    qeaf_g_fix sub_x;     /* sub-pixel remainder, kept inside (-ONE, ONE) */
    qeaf_g_fix sub_y;
    const qeaf_g_atlas_t *atlas;
    const qeaf_g_atlas_t *atlas_flip; /* mirrored sheet, optional */
    qeaf_g_anim_t anim;
    int32_t frame;        /* static frame when not ANIMATED */
    uint16_t color;       /* flat colour when atlas == NULL */
    uint32_t flags;
    int32_t id;           /* app-defined tag (player, coin, enemy, ...) */
} qeaf_g_entity_t;

static inline qeaf_g_entity_t *qeaf_g_entity_add(qeaf_g_entity_t *list,
                                                 int32_t *count,
                                                 int32_t capacity)
{
    if(list == NULL || count == NULL || *count < 0 || *count >= capacity) return NULL;
    qeaf_g_entity_t *e = &list[*count];
    (*count)++;
    e->box = qeaf_g_rect(0, 0, 0, 0);
    e->vx = 0;
    e->vy = 0;
    e->sub_x = 0;
    e->sub_y = 0;
    e->atlas = NULL;
    e->atlas_flip = NULL;
    e->anim.clip = NULL;
    e->anim.atlas = NULL;
    e->anim.elapsed_ms = 0;
    e->anim.frame = 0;
    e->anim.done = 0;
    e->frame = 0;
    e->color = 0;
    e->flags = 0;
    e->id = 0;
    return e;
}

/* ===========================================================================
 * Scene
 * =========================================================================*/
#define QEAF_G_MAX_ENTITIES 32

typedef struct {
    const char *name;
    const qeaf_g_tilemap_t *map;
    const qeaf_g_atlas_t *tileset;
    qeaf_g_entity_t entities[QEAF_G_MAX_ENTITIES];
    int32_t entity_count;
    uint16_t background;
    uint16_t backdrop;   /* second colour for the gradient plate, 0 = flat */
} qeaf_g_scene_t;

static inline void qeaf_g_scene_init(qeaf_g_scene_t *scene, const char *name,
                                     const qeaf_g_tilemap_t *map,
                                     const qeaf_g_atlas_t *tileset,
                                     uint16_t background, uint16_t backdrop)
{
    if(scene == NULL) return;
    scene->name = name;
    scene->map = map;
    scene->tileset = tileset;
    scene->entity_count = 0;
    scene->background = background;
    scene->backdrop = backdrop;
}

/* ===========================================================================
 * Camera
 *
 * World coordinates are the tile map's pixels; the camera is a window into
 * them. It never leaves the map, so a level edge shows the edge rather than
 * endless background.
 * =========================================================================*/
typedef struct {
    int32_t x;
    int32_t y;
} qeaf_g_camera_t;

static inline int32_t qeaf_g_camera_clamp_axis(int32_t value, int32_t view,
                                               int32_t world)
{
    int32_t limit = world - view;
    if(limit <= 0) return 0;
    if(value > limit) return limit;
    if(value < 0) return 0;
    return value;
}

/* Eases toward centring `target`, then clamps. weight_num/weight_den is the
 * per-tick share of the remaining distance: 1/4 is a soft follow, den <= 1
 * snaps. Integer only, so the path is identical on host and device. */
static inline void qeaf_g_camera_follow(qeaf_g_camera_t *cam, qeaf_rect_t target,
                                        int32_t view_w, int32_t view_h,
                                        int32_t world_w, int32_t world_h,
                                        int32_t weight_num, int32_t weight_den)
{
    if(cam == NULL) return;
    int32_t want_x = qeaf_g_rect_cx(target) - view_w / 2;
    int32_t want_y = qeaf_g_rect_cy(target) - view_h / 2;
    cam->x = qeaf_g_fx_lerp(cam->x, want_x, weight_num, weight_den);
    cam->y = qeaf_g_fx_lerp(cam->y, want_y, weight_num, weight_den);
    cam->x = qeaf_g_camera_clamp_axis(cam->x, view_w, world_w);
    cam->y = qeaf_g_camera_clamp_axis(cam->y, view_h, world_h);
}

/* ===========================================================================
 * Game
 *
 * The viewport is the rectangle of the canvas the world is painted into. A
 * game with a HUD bar and on-screen controls must not let the level draw under
 * them: the camera window is clipped to the viewport, and the background plate
 * only covers the viewport. Nothing is scissored by the runtime (ABI v6 has no
 * clip stack), so the engine does the clipping itself by refusing to blit
 * outside the viewport rect.
 * =========================================================================*/
typedef struct {
    const qeaf_app_api_v6 *api;
    qeaf_g_scene_t *scene;
    qeaf_g_camera_t camera;
    qeaf_g_input_t input;
    int32_t screen_w;
    int32_t screen_h;
    qeaf_rect_t viewport;   /* world drawing area, canvas pixels */
    qeaf_g_fix gravity;     /* px/s^2, Q16.16 */
    qeaf_g_fix terminal_vy; /* max fall speed, Q16.16 px/s */
    int32_t clock_ms;
    int32_t steps;
    int32_t paused;
    uint32_t rng;
} qeaf_game_t;

static inline void qeaf_g_begin(qeaf_game_t *game, const qeaf_app_api_v6 *api,
                                int32_t screen_w, int32_t screen_h)
{
    if(game == NULL) return;
    game->api = api;
    game->scene = NULL;
    game->camera.x = 0;
    game->camera.y = 0;
    qeaf_g_input_reset(&game->input);
    game->screen_w = screen_w;
    game->screen_h = screen_h;
    game->viewport = qeaf_g_rect(0, 0, screen_w, screen_h);
    game->gravity = QEAF_G_FX(1600);
    game->terminal_vy = QEAF_G_FX(900);
    game->clock_ms = 0;
    game->steps = 0;
    game->paused = 0;
    game->rng = 0x9E3779B9u;
}

/* Shrinks the world drawing area to a sub-rectangle of the canvas, for a game
 * that owns a HUD bar at the top and controls at the bottom. Call after
 * qeaf_g_begin and before the first camera follow. */
static inline void qeaf_g_set_viewport(qeaf_game_t *game, qeaf_rect_t viewport)
{
    if(game == NULL) return;
    if(viewport.w <= 0 || viewport.h <= 0) return;
    qeaf_rect_t limit = qeaf_g_rect(0, 0, game->screen_w, game->screen_h);
    qeaf_rect_t fit = qeaf_g_rect_intersect(viewport, limit);
    if(fit.w <= 0 || fit.h <= 0) return;
    game->viewport = fit;
    /* Re-clamp immediately: the old camera offsets were valid for the old
     * viewport size and would show past the world edge until the next follow. */
    game->camera.x = qeaf_g_camera_clamp_axis(game->camera.x, fit.w,
                                              qeaf_g_tilemap_pixel_w(
                                                  game->scene != NULL
                                                      ? game->scene->map : NULL));
    game->camera.y = qeaf_g_camera_clamp_axis(game->camera.y, fit.h,
                                              qeaf_g_tilemap_pixel_h(
                                                  game->scene != NULL
                                                      ? game->scene->map : NULL));
}

/* Deterministic xorshift32. Seeded by qeaf_g_begin so a replay with the same
 * input script produces the same frame; there is no libc rand() in a .qen. */
static inline uint32_t qeaf_g_rand(qeaf_game_t *game)
{
    if(game == NULL) return 0;
    uint32_t x = game->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    game->rng = x;
    return x;
}

/* Uniform in [low, high). Returns low when the range is empty. */
static inline int32_t qeaf_g_rand_range(qeaf_game_t *game, int32_t low,
                                        int32_t high)
{
    if(high <= low) return low;
    return low + (int32_t)(qeaf_g_rand(game) % (uint32_t)(high - low));
}

/* Moves one entity by dt_ms: gravity, then X and Y against the tile map, with
 * the sub-pixel remainder carried across ticks so a slow walk still advances.
 * Blocked axes zero their velocity, which is what makes an actor rest on a
 * ledge instead of buzzing against it. */
static inline void qeaf_g_entity_step(qeaf_game_t *game, qeaf_g_entity_t *e,
                                      int32_t dt_ms, qeaf_rect_t bounds)
{
    if(game == NULL || e == NULL || dt_ms <= 0) return;
    if(!(e->flags & QEAF_G_ENT_ACTIVE) || (e->flags & QEAF_G_ENT_DEAD)) return;

    if(e->flags & QEAF_G_ENT_GRAVITY) {
        e->vy += (qeaf_g_fix)(((int64_t)game->gravity * dt_ms) / 1000);
        if(e->vy > game->terminal_vy) e->vy = game->terminal_vy;
    }

    const qeaf_g_tilemap_t *map = game->scene != NULL ? game->scene->map : NULL;

    /* X axis. */
    {
        int64_t delta = ((int64_t)e->vx * dt_ms) / 1000;
        e->sub_x += (qeaf_g_fix)delta;
        int32_t whole = qeaf_g_fx_to_int(e->sub_x);
        e->sub_x -= (qeaf_g_fix)whole * QEAF_G_FX_ONE;
        if(whole != 0) {
            if(qeaf_g_move_x(&e->box, whole, map)) {
                e->vx = 0;
                e->sub_x = 0;
            }
        }
    }

    /* Y axis. */
    {
        int64_t delta = ((int64_t)e->vy * dt_ms) / 1000;
        e->sub_y += (qeaf_g_fix)delta;
        int32_t whole = qeaf_g_fx_to_int(e->sub_y);
        e->sub_y -= (qeaf_g_fix)whole * QEAF_G_FX_ONE;
        int32_t landed = 0;
        if(whole != 0) {
            if(qeaf_g_move_y(&e->box, whole, map)) {
                landed = whole > 0;
                e->vy = 0;
                e->sub_y = 0;
            }
        }
        if(landed) e->flags |= QEAF_G_ENT_ON_GROUND;
        else if(whole > 0) e->flags &= ~QEAF_G_ENT_ON_GROUND;
        else if(e->vy != 0) e->flags &= ~QEAF_G_ENT_ON_GROUND;
    }

    /* Level bounds: the map edge is a wall, so a jumpy actor cannot leave the
     * world and disappear behind the camera clamp. */
    if(bounds.w > 0 && bounds.h > 0) {
        if(e->box.x < bounds.x) { e->box.x = bounds.x; e->vx = 0; }
        if(e->box.y < bounds.y) { e->box.y = bounds.y; e->vy = 0; }
        int32_t max_x = bounds.x + bounds.w - e->box.w;
        int32_t max_y = bounds.y + bounds.h - e->box.h;
        if(e->box.x > max_x) { e->box.x = max_x; e->vx = 0; }
        if(e->box.y > max_y) { e->box.y = max_y; e->vy = 0; }
    }

    if(e->flags & QEAF_G_ENT_ANIMATED)
        (void)qeaf_g_anim_advance(&e->anim, dt_ms);
}

/* True when the entity's footprint sits on solid ground, used for coyote-time
 * style jump gating without waiting for a landing tick. */
static inline int qeaf_g_entity_grounded(const qeaf_game_t *game,
                                         const qeaf_g_entity_t *e)
{
    if(game == NULL || e == NULL || game->scene == NULL) return 0;
    qeaf_rect_t probe = qeaf_g_rect(e->box.x, e->box.y + e->box.h, e->box.w, 1);
    return qeaf_g_box_hits_map(game->scene->map, probe);
}

/* Resolves entity-vs-entity contact for pairs where both sides are SOLID.
 *
 * The overlap is split along the axis of least penetration, so a body landing on
 * a crate is pushed up rather than sideways. This is deliberately not a physics
 * solver: no restitution, no impulse, no stacking. A platformer needs "stop
 * overlapping" and nothing more, and a full solver would not fit the per-call
 * budget. If the two axes are equally penetrated the X axis wins, which is
 * arbitrary but deterministic — the same pair always resolves the same way, so a
 * replay stays reproducible.
 */
static inline void qeaf_g_resolve_solids(qeaf_g_scene_t *scene)
{
    if(scene == NULL) return;
    for(int32_t i = 0; i < scene->entity_count; i++) {
        qeaf_g_entity_t *a = &scene->entities[i];
        if(!(a->flags & QEAF_G_ENT_SOLID)) continue;
        if(!(a->flags & QEAF_G_ENT_ACTIVE) || (a->flags & QEAF_G_ENT_DEAD))
            continue;
        for(int32_t j = i + 1; j < scene->entity_count; j++) {
            qeaf_g_entity_t *b = &scene->entities[j];
            if(!(b->flags & QEAF_G_ENT_SOLID)) continue;
            if(!(b->flags & QEAF_G_ENT_ACTIVE) || (b->flags & QEAF_G_ENT_DEAD))
                continue;
            if(!qeaf_g_rect_overlaps(a->box, b->box)) continue;

            qeaf_rect_t hit = qeaf_g_rect_intersect(a->box, b->box);
            if(hit.w <= 0 || hit.h <= 0) continue;

            /* Push each body half the penetration, with the odd pixel going to
             * the first one so the two stay in contact instead of overlapping
             * by one pixel after the split. */
            if(hit.w <= hit.h) {
                int32_t left = hit.w / 2;
                int32_t right = hit.w - left;
                if(qeaf_g_rect_cx(a->box) <= qeaf_g_rect_cx(b->box)) {
                    a->box.x -= left;
                    b->box.x += right;
                } else {
                    a->box.x += left;
                    b->box.x -= right;
                }
                a->vx = 0;
                b->vx = 0;
            } else {
                int32_t up = hit.h / 2;
                int32_t down = hit.h - up;
                if(qeaf_g_rect_cy(a->box) <= qeaf_g_rect_cy(b->box)) {
                    a->box.y -= up;
                    b->box.y += down;
                    /* A body pushed down against its will is standing on the
                     * other: mark it grounded so a jump can fire next tick. */
                    b->flags |= QEAF_G_ENT_ON_GROUND;
                    a->vy = 0;
                    b->vy = 0;
                } else {
                    a->box.y += up;
                    b->box.y -= down;
                    a->flags |= QEAF_G_ENT_ON_GROUND;
                    a->vy = 0;
                    b->vy = 0;
                }
            }
        }
    }
}

/* Advances the whole active scene by dt_ms.
 *
 * Order matters and is fixed: every entity integrates and collides against the
 * tile map first, then SOLID pairs are resolved, so contact resolution always
 * sees final positions rather than a half-updated list. */
static inline void qeaf_g_scene_update(qeaf_game_t *game, int32_t dt_ms)
{
    if(game == NULL || game->scene == NULL || dt_ms <= 0) return;
    qeaf_g_scene_t *scene = game->scene;
    qeaf_rect_t bounds = qeaf_g_rect(0, 0, qeaf_g_tilemap_pixel_w(scene->map),
                                     qeaf_g_tilemap_pixel_h(scene->map));
    for(int32_t i = 0; i < scene->entity_count; i++)
        qeaf_g_entity_step(game, &scene->entities[i], dt_ms, bounds);
    qeaf_g_resolve_solids(scene);
}

/* ---- rendering ---------------------------------------------------------- */

/* Draws the visible slice of the tile map into `viewport`.
 *
 * ABI v6 has no clip stack, so the engine clips by arithmetic: tiles whose
 * destination falls entirely outside the viewport are skipped, and a tile that
 * straddles the edge is blitted only for its inside rows (the source pointer is
 * advanced by the clipped amount with the same stride, so a partial tile is one
 * blit rather than a per-pixel loop).
 */
static inline void qeaf_g_draw_map(const qeaf_app_api_v6 *api,
                                   const qeaf_g_scene_t *scene,
                                   const qeaf_g_camera_t *cam,
                                   qeaf_rect_t viewport)
{
    if(api == NULL || scene == NULL || cam == NULL) return;
    const qeaf_g_tilemap_t *map = scene->map;
    if(map == NULL || map->tiles == NULL) return;
    if(map->tile_w <= 0 || map->tile_h <= 0) return;
    if(viewport.w <= 0 || viewport.h <= 0) return;
    if(api->blit_pixels == NULL) return;
    const qeaf_g_atlas_t *set = scene->tileset;
    if(set == NULL) return;
    int32_t frames = qeaf_g_atlas_frame_count(set);
    int32_t stride = qeaf_g_atlas_stride(set);
    if(stride <= 0) return;

    int32_t c0 = qeaf_g_floor_div(cam->x, map->tile_w);
    int32_t c1 = qeaf_g_floor_div(cam->x + viewport.w - 1, map->tile_w);
    int32_t r0 = qeaf_g_floor_div(cam->y, map->tile_h);
    int32_t r1 = qeaf_g_floor_div(cam->y + viewport.h - 1, map->tile_h);
    if(c0 < 0) c0 = 0;
    if(r0 < 0) r0 = 0;
    if(c1 >= map->cols) c1 = map->cols - 1;
    if(r1 >= map->rows) r1 = map->rows - 1;

    for(int32_t row = r0; row <= r1; row++) {
        for(int32_t col = c0; col <= c1; col++) {
            int32_t index = qeaf_g_tile_sprite(map, col, row, frames);
            if(index < 0) continue;
            qeaf_rect_t src;
            if(qeaf_g_atlas_frame_rect(set, index, &src) != 0) continue;
            /* Destination in canvas space, then clipped to the viewport. */
            int32_t dx = viewport.x + (col * map->tile_w - cam->x);
            int32_t dy = viewport.y + (row * map->tile_h - cam->y);
            qeaf_rect_t want = qeaf_g_rect(dx, dy, set->frame_w, set->frame_h);
            if(want.x >= viewport.x + viewport.w ||
               want.y >= viewport.y + viewport.h ||
               want.x + want.w <= viewport.x ||
               want.y + want.h <= viewport.y) continue;
            int32_t clip_left = viewport.x > want.x ? viewport.x - want.x : 0;
            int32_t clip_top = viewport.y > want.y ? viewport.y - want.y : 0;
            int32_t clip_right = 0, clip_bottom = 0;
            if(want.x + want.w > viewport.x + viewport.w)
                clip_right = want.x + want.w - (viewport.x + viewport.w);
            if(want.y + want.h > viewport.y + viewport.h)
                clip_bottom = want.y + want.h - (viewport.y + viewport.h);
            int32_t w = set->frame_w - clip_left - clip_right;
            int32_t h = set->frame_h - clip_top - clip_bottom;
            if(w <= 0 || h <= 0) continue;
            const uint16_t *base = set->pixels +
                                   (int32_t)(src.y + clip_top) * stride +
                                   (src.x + clip_left);
            (void)api->blit_pixels(want.x + clip_left, want.y + clip_top,
                                   w, h, stride, base);
        }
    }
}

static inline void qeaf_g_draw_entities(const qeaf_app_api_v6 *api,
                                        const qeaf_g_scene_t *scene,
                                        const qeaf_g_camera_t *cam,
                                        qeaf_rect_t viewport)
{
    if(api == NULL || scene == NULL || cam == NULL) return;
    for(int32_t i = 0; i < scene->entity_count; i++) {
        const qeaf_g_entity_t *e = &scene->entities[i];
        if(!(e->flags & QEAF_G_ENT_ACTIVE) || (e->flags & QEAF_G_ENT_DEAD))
            continue;
        qeaf_rect_t at = qeaf_g_rect(viewport.x + e->box.x - cam->x,
                                     viewport.y + e->box.y - cam->y,
                                     e->box.w, e->box.h);
        /* Entities are small, so a full skip outside the viewport is enough:
         * a sprite half off the edge still reads correctly because the tile
         * layer behind it is already clipped to the same rectangle. */
        if(at.x >= viewport.x + viewport.w || at.y >= viewport.y + viewport.h ||
           at.x + at.w <= viewport.x || at.y + at.h <= viewport.y) continue;
        int32_t frame = e->frame;
        const qeaf_g_atlas_t *atlas = e->atlas;
        if(e->flags & QEAF_G_ENT_ANIMATED) {
            int32_t live = qeaf_g_anim_frame(&e->anim);
            if(live >= 0) frame = live;
            if(e->anim.atlas != NULL) atlas = e->anim.atlas;
        }
        if(e->flags & QEAF_G_ENT_FACING_L) {
            if(e->atlas_flip != NULL) atlas = e->atlas_flip;
        }
        if(atlas != NULL && api->blit_pixels != NULL) {
            (void)qeaf_g_draw_frame_foot(api, atlas, frame, at);
        } else if(api->fill_rounded_rect != NULL) {
            (void)api->fill_rounded_rect(at.x, at.y, at.w, at.h, 4, e->color);
        }
    }
}

/* Paints the world into the viewport: background plate, tiles, entities.
 * The HUD and the on-screen controls are the app's job and are drawn after
 * this call, over the pixels the viewport does not own. */
static inline void qeaf_g_render(const qeaf_game_t *game)
{
    if(game == NULL || game->api == NULL || game->scene == NULL) return;
    const qeaf_app_api_v6 *api = game->api;
    const qeaf_g_scene_t *scene = game->scene;
    if(api->fill_rounded_rect == NULL) return;
    qeaf_rect_t vp = game->viewport;
    if(vp.w <= 0 || vp.h <= 0) return;
    uint16_t plate = scene->backdrop != 0 ? scene->backdrop : scene->background;
    if(scene->backdrop != 0 && scene->background != 0) {
        /* A gradient plate reads better than a flat wash behind a platformer:
         * sky at the top of the viewport, haze at the bottom. Painted in bands
         * rather than per scanline — one fill_rounded_rect per row would be a
         * thousand calls per frame on a 1160px viewport. */
        const int32_t band = 16;
        for(int32_t y = 0; y < vp.h; y += band) {
            int32_t h = (vp.h - y) < band ? (vp.h - y) : band;
            int32_t share = vp.h > 1 ? ((y + h / 2) * 31) / (vp.h - 1) : 0;
            int32_t r = ((scene->background >> 11) & 0x1F) * (31 - share) / 31 +
                        ((scene->backdrop >> 11) & 0x1F) * share / 31;
            int32_t g = ((scene->background >> 5) & 0x3F) * (31 - share) / 31 +
                        ((scene->backdrop >> 5) & 0x3F) * share / 31;
            int32_t b = (scene->background & 0x1F) * (31 - share) / 31 +
                        (scene->backdrop & 0x1F) * share / 31;
            uint16_t color = (uint16_t)(((r & 0x1F) << 11) |
                                        ((g & 0x3F) << 5) | (b & 0x1F));
            (void)api->fill_rounded_rect(vp.x, vp.y + y, vp.w, h, 0, color);
        }
    } else {
        (void)api->fill_rounded_rect(vp.x, vp.y, vp.w, vp.h, 0, plate);
    }
    qeaf_g_draw_map(api, scene, &game->camera, vp);
    qeaf_g_draw_entities(api, scene, &game->camera, vp);
}

/* One simulation step plus one repaint. This is the call an app makes from
 * on_input; it is the whole "game loop" a .qen can have. */
static inline void qeaf_g_tick(qeaf_game_t *game, int32_t dt_ms)
{
    if(game == NULL) return;
    if(dt_ms < 0) dt_ms = 0;
    game->clock_ms += dt_ms;
    game->steps++;
    if(!game->paused) qeaf_g_scene_update(game, dt_ms);
    qeaf_g_render(game);
}

/* Runs `steps` fixed steps of `step_ms`, repainting once at the end. A v6 host
 * has no timer, so when the host delivers a burst of events the app can advance
 * several steps per event instead of one. A v7 app can compute the same step
 * count from on_tick's dt_ms. */
static inline void qeaf_g_advance(qeaf_game_t *game, int32_t steps,
                                  int32_t step_ms)
{
    if(game == NULL || steps <= 0) return;
    for(int32_t i = 0; i < steps; i++) {
        game->clock_ms += step_ms;
        game->steps++;
        if(!game->paused) qeaf_g_scene_update(game, step_ms);
    }
    qeaf_g_render(game);
}

/* ===========================================================================
 * On-screen telemetry
 *
 * Useful while a level is being built: proves from a framebuffer dump that the
 * physics loop ran, because there is no console on the panel.
 * =========================================================================*/
static inline void qeaf_g_draw_clock(const qeaf_app_api_v6 *api,
                                     const qeaf_game_t *game, int32_t x, int32_t y)
{
    if(api == NULL || game == NULL || api->draw_text_ex == NULL) return;
    /* Seconds.milliseconds built by hand: a .qen has no formatted output. */
    char text[16];
    int32_t seconds = game->clock_ms / 1000;
    int32_t millis = game->clock_ms % 1000;
    int32_t n = 0;
    if(seconds >= 100) text[n++] = (char)('0' + (seconds / 100) % 10);
    if(seconds >= 10) text[n++] = (char)('0' + (seconds / 10) % 10);
    text[n++] = (char)('0' + seconds % 10);
    text[n++] = '.';
    text[n++] = (char)('0' + (millis / 100) % 10);
    text[n++] = (char)('0' + (millis / 10) % 10);
    text[n++] = (char)('0' + millis % 10);
    text[n++] = 's';
    text[n] = '\0';
    (void)api->draw_text_ex(x, y, text, QEAF_TEXT_SIZE_CAPTION,
                            QEAF_TEXT_WEIGHT_BOLD,
                            QEAF_MD_RGB565(255, 255, 255),
                            QEAF_MD_RGB565(0, 0, 0));
}

/* ===========================================================================
 * Fixed timestep loop
 *
 * The update runs at a fixed step (16 ms = 60 Hz) and the renderer runs once
 * per frame with an interpolation alpha. Input is queued by the app and
 * consumed in the fixed update, so rendering never depends on input timing.
 * =========================================================================*/
typedef struct {
    uint32_t step_ms;
    uint32_t max_frame_ms;
    uint32_t accumulator;
    uint32_t ticks;
    uint32_t frames;
    uint32_t dropped;
    uint32_t last_ms;
    uint32_t frame_ms;
    uint8_t started;
} qeaf_g_loop_t;

static inline qeaf_g_loop_t qeaf_g_loop(uint32_t step_ms, uint32_t max_frame_ms)
{
    qeaf_g_loop_t loop;
    for(size_t i = 0; i < sizeof(loop); i++) ((uint8_t *)&loop)[i] = 0;
    loop.step_ms = step_ms == 0 ? 16 : step_ms;
    loop.max_frame_ms = max_frame_ms == 0 ? 100 : max_frame_ms;
    return loop;
}

/* Returns how many fixed updates to run this frame (0..8). A long stall is
 * clamped instead of spiralling. */
static inline int32_t qeaf_g_loop_begin(qeaf_g_loop_t *loop, uint32_t now_ms)
{
    if(loop == NULL) return 0;
    if(!loop->started) {
        loop->started = 1;
        loop->last_ms = now_ms;
        loop->frames = 1;
        return 1;
    }
    uint32_t delta = now_ms - loop->last_ms;
    loop->last_ms = now_ms;
    if(delta > loop->max_frame_ms) {
        loop->dropped += (delta - loop->max_frame_ms) / loop->step_ms;
        delta = loop->max_frame_ms;
    }
    loop->frame_ms = delta;
    loop->accumulator += delta;
    int32_t steps = 0;
    while(loop->accumulator >= loop->step_ms && steps < 8) {
        loop->accumulator -= loop->step_ms;
        loop->ticks++;
        steps++;
    }
    loop->frames++;
    return steps;
}

/* 0..QEAF_G_FX_ONE interpolation between the last two fixed states. */
static inline qeaf_g_fix qeaf_g_loop_alpha(const qeaf_g_loop_t *loop)
{
    if(loop == NULL || loop->step_ms == 0) return 0;
    return (qeaf_g_fix)(((int64_t)loop->accumulator << QEAF_G_FX_SHIFT) /
                        loop->step_ms);
}

/* Smoothed frames per second, Q16.16. */
static inline qeaf_g_fix qeaf_g_loop_fps(const qeaf_g_loop_t *loop)
{
    if(loop == NULL || loop->frame_ms == 0) return 0;
    return (qeaf_g_fix)((int64_t)1000 * QEAF_G_FX_ONE / loop->frame_ms);
}

/* ===========================================================================
 * Fixed-capacity object pool
 *
 * A free list of indices for entities, particles or bullets. No allocation:
 * the caller stores the objects and uses the index.
 * =========================================================================*/
#define QEAF_G_POOL_MAX 64

typedef struct {
    int32_t next[QEAF_G_POOL_MAX];
    uint8_t used[QEAF_G_POOL_MAX];
    int32_t capacity;
    int32_t free_head;
    int32_t active;
} qeaf_g_pool_t;

static inline void qeaf_g_pool_init(qeaf_g_pool_t *pool, int32_t capacity)
{
    if(pool == NULL) return;
    if(capacity < 0) capacity = 0;
    if(capacity > QEAF_G_POOL_MAX) capacity = QEAF_G_POOL_MAX;
    pool->capacity = capacity;
    pool->free_head = capacity > 0 ? 0 : -1;
    pool->active = 0;
    for(int32_t i = 0; i < QEAF_G_POOL_MAX; i++) {
        pool->used[i] = 0;
        pool->next[i] = i + 1 < capacity ? i + 1 : -1;
    }
}

static inline int32_t qeaf_g_pool_acquire(qeaf_g_pool_t *pool)
{
    if(pool == NULL || pool->free_head < 0) return -1;
    int32_t index = pool->free_head;
    pool->free_head = pool->next[index];
    pool->used[index] = 1;
    pool->active++;
    return index;
}

static inline void qeaf_g_pool_release(qeaf_g_pool_t *pool, int32_t index)
{
    if(pool == NULL || index < 0 || index >= pool->capacity) return;
    if(!pool->used[index]) return;
    pool->used[index] = 0;
    pool->next[index] = pool->free_head;
    pool->free_head = index;
    pool->active--;
}

#endif /* VQEAF_QEAF_GAME_H */
