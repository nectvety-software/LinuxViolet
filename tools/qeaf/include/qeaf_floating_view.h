/* Floating view model for the QEAF native API.
 *
 * Header-only C11 port of the Rust `floating_view.rs` source in the same
 * .vqe package, itself a port of FloatingViewAIX
 * (<https://github.com/jarlisson2/FloatingViewAIX>, MIT) from the Android
 * WindowManager overlay to the QEAF canvas:
 *
 *   - setup/show/dismiss/restore lifecycle (permission-gated like the
 *     SYSTEM_ALERT_WINDOW check; on QEAF the app supplies the flag);
 *   - draggable position with the original 5 px threshold, single pointer
 *     only, per-move delta;
 *   - click on release without drag when clickable;
 *   - position get/set, focus request/lose;
 *   - overlap placement with nine gravities and four margins.
 *
 * Events are queued (PositionMoved, ClickView, PermissionResult) and polled
 * with qeaf_fv_next_event(). No OS calls, no allocator.
 */
#ifndef VQEAF_QEAF_FLOATING_VIEW_H
#define VQEAF_QEAF_FLOATING_VIEW_H

#include <stdint.h>
#include <stddef.h>

#define QEAF_FV_MAX_EVENTS 16
/* Pixels a touch must travel before it counts as a drag. */
#define QEAF_FV_DRAG_THRESHOLD 5

typedef struct {
    int32_t x, y;
} qeaf_fv_point_t;

typedef struct {
    int32_t x, y, w, h;
} qeaf_fv_rect_t;

typedef struct {
    int32_t left, top, right, bottom;
} qeaf_fv_margins_t;

typedef enum {
    QEAF_FV_TOP_LEFT = 0,
    QEAF_FV_TOP_CENTER = 1,
    QEAF_FV_TOP_RIGHT = 2,
    QEAF_FV_CENTER_LEFT = 3,
    QEAF_FV_CENTER = 4,
    QEAF_FV_CENTER_RIGHT = 5,
    QEAF_FV_BOTTOM_LEFT = 6,
    QEAF_FV_BOTTOM_CENTER = 7,
    QEAF_FV_BOTTOM_RIGHT = 8
} qeaf_fv_gravity_t;

typedef enum {
    QEAF_FV_EVENT_POSITION_MOVED = 0,
    QEAF_FV_EVENT_CLICK_VIEW,
    QEAF_FV_EVENT_PERMISSION_RESULT
} qeaf_fv_event_kind_t;

typedef struct {
    uint8_t kind;
    qeaf_fv_point_t point;
    uint8_t allowed; /* PermissionResult */
} qeaf_fv_event_t;

typedef enum {
    QEAF_FV_TOUCH_DOWN = 0,
    QEAF_FV_TOUCH_MOVE,
    QEAF_FV_TOUCH_UP,
    QEAF_FV_TOUCH_CANCEL
} qeaf_fv_touch_phase_t;

typedef struct {
    uint8_t phase;
    qeaf_fv_point_t point;
    uint8_t pointers; /* multi-touch never drags */
} qeaf_fv_touch_t;

typedef struct {
    uint8_t shown;
    uint8_t clickable;
    uint8_t focused;
    uint8_t permission;
    uint8_t consumed_by_move;
    qeaf_fv_point_t position;
    qeaf_fv_point_t home;
    qeaf_fv_point_t last;
    qeaf_fv_point_t first;
    int32_t width;
    int32_t height;
    qeaf_fv_event_t events[QEAF_FV_MAX_EVENTS];
    uint8_t event_head;
    uint8_t event_tail;
    uint32_t drags;
    uint32_t clicks;
} qeaf_fv_t;

static inline void qeaf_fv_init(qeaf_fv_t *fv)
{
    uint8_t i;
    fv->shown = 0;
    fv->clickable = 0;
    fv->focused = 0;
    fv->permission = 0;
    fv->consumed_by_move = 0;
    fv->position.x = 0; fv->position.y = 0;
    fv->home = fv->position;
    fv->last = fv->position;
    fv->first = fv->position;
    fv->width = 0;
    fv->height = 0;
    for(i = 0; i < QEAF_FV_MAX_EVENTS; i++) fv->events[i].kind = 0xFF;
    fv->event_head = 0;
    fv->event_tail = 0;
    fv->drags = 0;
    fv->clicks = 0;
}

static inline void qeaf_fv_push(qeaf_fv_t *fv, qeaf_fv_event_t event)
{
    uint8_t next = (uint8_t)((fv->event_head + 1) % QEAF_FV_MAX_EVENTS);
    if(next == fv->event_tail)
        fv->event_tail = (uint8_t)((fv->event_tail + 1) % QEAF_FV_MAX_EVENTS);
    fv->events[fv->event_head] = event;
    fv->event_head = next;
}

static inline int qeaf_fv_next_event(qeaf_fv_t *fv, qeaf_fv_event_t *out)
{
    if(fv->event_tail == fv->event_head) return 0;
    *out = fv->events[fv->event_tail];
    fv->event_tail = (uint8_t)((fv->event_tail + 1) % QEAF_FV_MAX_EVENTS);
    return 1;
}

static inline qeaf_fv_event_t qeaf_fv_make_event(uint8_t kind)
{
    qeaf_fv_event_t event;
    event.kind = kind;
    event.point.x = 0;
    event.point.y = 0;
    event.allowed = 0;
    return event;
}

/* SetupView: prepares the floating view at (x, y). */
static inline void qeaf_fv_setup(qeaf_fv_t *fv, int clickable, int32_t x, int32_t y)
{
    fv->shown = 0;
    fv->clickable = clickable ? 1 : 0;
    fv->position.x = x;
    fv->position.y = y;
    fv->home = fv->position;
    fv->last = fv->position;
    fv->first = fv->position;
}

static inline void qeaf_fv_set_size(qeaf_fv_t *fv, int32_t width, int32_t height)
{
    fv->width = width > 0 ? width : 0;
    fv->height = height > 0 ? height : 0;
}

static inline int qeaf_fv_check_draw_overlay_permission(const qeaf_fv_t *fv)
{
    return fv->permission != 0;
}

static inline void qeaf_fv_set_permission(qeaf_fv_t *fv, int allowed)
{
    fv->permission = allowed ? 1 : 0;
}

/* RequestDrawOverlayPermission: no OS intent exists on QEAF, so the answer
 * is the flag the app already stored. */
static inline void qeaf_fv_request_draw_overlay_permission(qeaf_fv_t *fv)
{
    qeaf_fv_event_t event = qeaf_fv_make_event(QEAF_FV_EVENT_PERMISSION_RESULT);
    event.allowed = fv->permission;
    qeaf_fv_push(fv, event);
}

/* ShowFloatingView: only shows when the overlay permission is granted. */
static inline int qeaf_fv_show(qeaf_fv_t *fv)
{
    if(!fv->permission) return 0;
    fv->shown = 1;
    return 1;
}

static inline void qeaf_fv_dismiss(qeaf_fv_t *fv)
{
    fv->shown = 0;
}

/* RestoreFloatingView: back to the setup position, no longer floating. */
static inline int qeaf_fv_restore(qeaf_fv_t *fv)
{
    if(!fv->shown && fv->position.x == fv->home.x && fv->position.y == fv->home.y)
        return 0;
    fv->shown = 0;
    fv->position = fv->home;
    fv->focused = 0;
    return 1;
}

static inline void qeaf_fv_close(qeaf_fv_t *fv)
{
    fv->shown = 0;
    fv->focused = 0;
}

static inline int qeaf_fv_is_visible(const qeaf_fv_t *fv)
{
    return fv->shown != 0;
}

static inline qeaf_fv_point_t qeaf_fv_position(const qeaf_fv_t *fv)
{
    return fv->position;
}

/* SetPosition: moves and fires PositionMoved while shown. */
static inline void qeaf_fv_set_position(qeaf_fv_t *fv, int32_t x, int32_t y)
{
    fv->position.x = x;
    fv->position.y = y;
    if(fv->shown) {
        qeaf_fv_event_t event = qeaf_fv_make_event(QEAF_FV_EVENT_POSITION_MOVED);
        event.point = fv->position;
        qeaf_fv_push(fv, event);
    }
}

static inline int qeaf_fv_clickable(const qeaf_fv_t *fv)
{
    return fv->clickable != 0;
}

static inline void qeaf_fv_set_clickable(qeaf_fv_t *fv, int clickable)
{
    fv->clickable = clickable ? 1 : 0;
}

static inline qeaf_fv_rect_t qeaf_fv_bounds(const qeaf_fv_t *fv)
{
    qeaf_fv_rect_t rect;
    rect.x = fv->position.x;
    rect.y = fv->position.y;
    rect.w = fv->width;
    rect.h = fv->height;
    return rect;
}

static inline int qeaf_fv_rect_contains(qeaf_fv_rect_t rect, qeaf_fv_point_t point)
{
    return point.x >= rect.x && point.x < rect.x + rect.w &&
           point.y >= rect.y && point.y < rect.y + rect.h;
}

/* RequestFocusFloatingView / LoseFocusFloatingView. */
static inline int qeaf_fv_request_focus(qeaf_fv_t *fv)
{
    if(!fv->shown) return 0;
    fv->focused = 1;
    return 1;
}

static inline int qeaf_fv_lose_focus(qeaf_fv_t *fv)
{
    if(!fv->shown) return 0;
    fv->focused = 0;
    return 1;
}

static inline int qeaf_fv_has_focus(const qeaf_fv_t *fv)
{
    return fv->focused != 0;
}

/* OverlapView: places a w x h child inside parent with gravity and margins.
 * FrameLayout margin arithmetic is approximated by centring margins. */
static inline qeaf_fv_rect_t qeaf_fv_overlap(qeaf_fv_rect_t parent, int32_t w, int32_t h,
                                             qeaf_fv_margins_t margins,
                                             qeaf_fv_gravity_t gravity)
{
    qeaf_fv_rect_t rect;
    rect.w = w;
    rect.h = h;
    switch(gravity) {
    case QEAF_FV_TOP_LEFT: case QEAF_FV_CENTER_LEFT: case QEAF_FV_BOTTOM_LEFT:
        rect.x = parent.x + margins.left;
        break;
    case QEAF_FV_TOP_CENTER: case QEAF_FV_CENTER: case QEAF_FV_BOTTOM_CENTER:
        rect.x = parent.x + (parent.w - w) / 2 + (margins.left - margins.right) / 2;
        break;
    default:
        rect.x = parent.x + parent.w - w - margins.right;
        break;
    }
    switch(gravity) {
    case QEAF_FV_TOP_LEFT: case QEAF_FV_TOP_CENTER: case QEAF_FV_TOP_RIGHT:
        rect.y = parent.y + margins.top;
        break;
    case QEAF_FV_CENTER_LEFT: case QEAF_FV_CENTER: case QEAF_FV_CENTER_RIGHT:
        rect.y = parent.y + (parent.h - h) / 2 + (margins.top - margins.bottom) / 2;
        break;
    default:
        rect.y = parent.y + parent.h - h - margins.bottom;
        break;
    }
    return rect;
}

static inline qeaf_fv_gravity_t qeaf_fv_gravity_from_int(int32_t value)
{
    if(value >= 0 && value <= 8) return (qeaf_fv_gravity_t)value;
    return QEAF_FV_TOP_LEFT;
}

static inline qeaf_fv_margins_t qeaf_fv_margins_from_list(const int32_t *values, uint8_t count)
{
    qeaf_fv_margins_t margins;
    margins.left = count > 0 ? values[0] : 0;
    margins.top = count > 1 ? values[1] : 0;
    margins.right = count > 2 ? values[2] : 0;
    margins.bottom = count > 3 ? values[3] : 0;
    return margins;
}

/* Feeds one touch event; returns whether the gesture was consumed.
 * Same rules as the original listener: a movement of at least
 * QEAF_FV_DRAG_THRESHOLD px (measured from the previous point to the first
 * point) with one pointer drags, multi-touch never drags, and a release
 * without dragging clicks when clickable. */
static inline int qeaf_fv_touch(qeaf_fv_t *fv, qeaf_fv_touch_t touch)
{
    if(!fv->shown) return 0;
    switch(touch.phase) {
    case QEAF_FV_TOUCH_DOWN:
        fv->last = touch.point;
        fv->first = touch.point;
        fv->consumed_by_move = fv->clickable ? 0 : 1;
        break;
    case QEAF_FV_TOUCH_MOVE: {
        int32_t total_x = fv->last.x - fv->first.x;
        int32_t total_y = fv->last.y - fv->first.y;
        int32_t delta_x = touch.point.x - fv->last.x;
        int32_t delta_y = touch.point.y - fv->last.y;
        fv->last = touch.point;
        if(total_x < 0) total_x = -total_x;
        if(total_y < 0) total_y = -total_y;
        if(total_x >= QEAF_FV_DRAG_THRESHOLD || total_y >= QEAF_FV_DRAG_THRESHOLD) {
            if(touch.pointers == 1) {
                qeaf_fv_event_t event = qeaf_fv_make_event(QEAF_FV_EVENT_POSITION_MOVED);
                fv->position.x += delta_x;
                fv->position.y += delta_y;
                fv->consumed_by_move = 1;
                fv->drags++;
                event.point = fv->position;
                qeaf_fv_push(fv, event);
            } else {
                fv->consumed_by_move = 0;
            }
        } else {
            fv->consumed_by_move = 0;
        }
        break;
    }
    case QEAF_FV_TOUCH_UP:
        if(fv->clickable && !fv->consumed_by_move) {
            qeaf_fv_event_t event = qeaf_fv_make_event(QEAF_FV_EVENT_CLICK_VIEW);
            fv->clicks++;
            event.point = fv->position;
            qeaf_fv_push(fv, event);
        }
        fv->consumed_by_move = fv->clickable ? 0 : 1;
        break;
    default:
        fv->consumed_by_move = 0;
        break;
    }
    return fv->consumed_by_move;
}

#endif /* VQEAF_QEAF_FLOATING_VIEW_H */
