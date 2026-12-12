/**
 * @file vqg_kit.c
 * @brief Composed kits built from nodes + paint.
 */

#include "vqg/vqg_kit.h"
#include "vqg/vqg_node.h"
#include "vqg/vqg_paint.h"
#include "vqg/vqg_skin.h"

#include <stdio.h>
#include <string.h>

/*============================================================================
 * HEADER
 *===========================================================================*/

vqg_header_kit_t vqg_kit_header(vqg_node_t * parent,
                                const char * eyebrow,
                                const char * title,
                                const char * chip_text,
                                vqg_tone_t chip_tone)
{
    vqg_header_kit_t kit = { 0 };
    if(!parent) return kit;

    kit.root = vqg_node_new(parent);
    vqg_node_width(kit.root, VQG_PCT(100));
    vqg_node_height(kit.root, VQG_FIT_CONTENT);
    vqg_node_flow(kit.root, VQG_FLOW_ROW, VQG_ALIGN_START, VQG_ALIGN_CENTER,
                  vqg_gap(VQG_GAP_MD));

    vqg_node_t * stack = vqg_node_new(kit.root);
    vqg_node_grow(stack, true);
    vqg_node_height(stack, VQG_FIT_CONTENT);
    vqg_node_column(stack, 2);

    if(eyebrow && eyebrow[0]) {
        kit.eyebrow = vqg_node_text(stack, eyebrow, VQG_TYPE_CAPTION);
        kit.eyebrow->style.letter_space = 2;
    }

    kit.title = vqg_node_text(stack, title ? title : "", VQG_TYPE_TITLE);

    if(chip_text && chip_text[0]) {
        kit.chip = vqg_node_chip(kit.root, chip_text, chip_tone);
    }

    return kit;
}

/*============================================================================
 * PANEL + ROWS
 *===========================================================================*/

vqg_node_t * vqg_kit_panel(vqg_node_t * parent, const char * title)
{
    if(!parent) return NULL;

    vqg_node_t * panel = vqg_node_surface(parent, VQG_DEPTH_RAISED);
    vqg_node_width(panel, VQG_PCT(100));
    vqg_node_height(panel, VQG_FIT_CONTENT);
    vqg_node_column(panel, 0);
    vqg_node_pad(panel, 0);

    if(title && title[0]) {
        vqg_node_t * head = vqg_node_new(panel);
        vqg_node_width(head, VQG_PCT(100));
        vqg_node_height(head, VQG_FIT_CONTENT);
        vqg_node_pad(head, vqg_gap(VQG_GAP_MD));
        vqg_node_pad_hor(head, vqg_gap(VQG_GAP_LG));

        vqg_node_t * label = vqg_node_text(head, title, VQG_TYPE_LABEL);
        vqg_node_fill_width(label);

        vqg_paint_divider_bottom(head);
    }

    return panel;
}

vqg_row_kit_t vqg_kit_row(vqg_node_t * panel,
                          const char * title,
                          const char * detail,
                          const char * tail_text,
                          vqg_tone_t tail_tone)
{
    vqg_row_kit_t row = { 0 };
    if(!panel) return row;

    row.root = vqg_node_new(panel);
    vqg_node_width(row.root, VQG_PCT(100));
    vqg_node_height(row.root, VQG_FIT_CONTENT);
    vqg_node_pad(row.root, vqg_gap(VQG_GAP_MD));
    vqg_node_pad_hor(row.root, vqg_gap(VQG_GAP_LG));
    vqg_node_flow(row.root, VQG_FLOW_ROW, VQG_ALIGN_START, VQG_ALIGN_CENTER,
                  vqg_gap(VQG_GAP_MD));
    vqg_paint_divider_bottom(row.root);

    vqg_node_t * stack = vqg_node_new(row.root);
    vqg_node_grow(stack, true);
    vqg_node_height(stack, VQG_FIT_CONTENT);
    vqg_node_column(stack, 2);

    row.title = vqg_node_text(stack, title ? title : "", VQG_TYPE_BODY);
    vqg_paint_text_as(row.title, VQG_TYPE_BODY, VQG_ROLE_INK);

    if(detail && detail[0]) {
        row.detail = vqg_node_text(stack, detail, VQG_TYPE_CAPTION);
    }

    if(tail_text && tail_text[0]) {
        row.tail = vqg_node_chip(row.root, tail_text, tail_tone);
    }

    return row;
}

/*============================================================================
 * STAT TILE
 *===========================================================================*/

vqg_stat_kit_t vqg_kit_stat(vqg_node_t * parent,
                            const char * caption,
                            const char * value,
                            const char * delta_text,
                            vqg_tone_t delta_tone)
{
    vqg_stat_kit_t kit = { 0 };
    if(!parent) return kit;

    kit.root = vqg_node_surface(parent, VQG_DEPTH_RAISED);
    vqg_node_width(kit.root, VQG_FIT_CONTENT);
    vqg_node_height(kit.root, VQG_FIT_CONTENT);
    vqg_node_column(kit.root, vqg_gap(VQG_GAP_XS) + 2);
    vqg_node_pad(kit.root, vqg_gap(VQG_GAP_MD));

    kit.caption = vqg_node_text(kit.root, caption ? caption : "", VQG_TYPE_CAPTION);
    kit.caption->style.letter_space = 1;

    kit.value = vqg_node_text(kit.root, value ? value : "--", VQG_TYPE_TITLE);

    if(delta_text && delta_text[0]) {
        vqg_node_t * wrap = vqg_node_new(kit.root);
        vqg_node_height(wrap, VQG_FIT_CONTENT);
        vqg_node_row(wrap, vqg_gap(VQG_GAP_XS));
        kit.delta = vqg_node_chip(wrap, delta_text, delta_tone);
    }

    return kit;
}

void vqg_kit_stat_update(vqg_stat_kit_t * kit, const char * value,
                         const char * delta_text, vqg_tone_t delta_tone)
{
    if(!kit) return;

    if(kit->value && value) vqg_node_say(kit->value, value);

    if(kit->delta) {
        if(delta_text && delta_text[0]) {
            vqg_paint_chip(kit->delta, delta_tone);
            if(kit->delta->first) vqg_node_say(kit->delta->first, delta_text);
            else vqg_node_say(kit->delta, delta_text);
        }
        else {
            vqg_node_drop(kit->delta);
            kit->delta = NULL;
        }
    }
}

/*============================================================================
 * GRID
 *===========================================================================*/

#define VQG_MAX_GRIDS 16

typedef struct {
    vqg_node_t * grid;
    vqg_node_t * row;
    int32_t      column;
    int32_t      columns;
    int32_t      gap;
} grid_state_t;

static grid_state_t s_grids[VQG_MAX_GRIDS];

static grid_state_t * grid_of(vqg_node_t * grid, bool create)
{
    for(int i = 0; i < VQG_MAX_GRIDS; i++)
        if(s_grids[i].grid == grid) return &s_grids[i];

    if(!create) return NULL;

    for(int i = 0; i < VQG_MAX_GRIDS; i++) {
        if(!s_grids[i].grid) {
            memset(&s_grids[i], 0, sizeof(s_grids[i]));
            s_grids[i].grid = grid;
            return &s_grids[i];
        }
    }
    return NULL;
}

vqg_node_t * vqg_kit_grid(vqg_node_t * parent, uint32_t columns, int32_t gap)
{
    if(!parent || columns == 0) return NULL;

    vqg_node_t * grid = vqg_node_new(parent);
    vqg_node_width(grid, VQG_PCT(100));
    vqg_node_height(grid, VQG_FIT_CONTENT);
    vqg_node_column(grid, gap);

    grid_state_t * st = grid_of(grid, true);
    if(st) {
        st->columns = (int32_t)columns;
        st->gap = gap;
    }

    return grid;
}

vqg_node_t * vqg_kit_grid_cell(vqg_node_t * grid)
{
    if(!grid) return NULL;

    grid_state_t * st = grid_of(grid, true);
    if(!st) return NULL;

    if(!st->row || st->column >= st->columns) {
        st->row = vqg_node_new(grid);
        vqg_node_width(st->row, VQG_PCT(100));
        vqg_node_height(st->row, VQG_FIT_CONTENT);
        vqg_node_row(st->row, st->gap);
        st->column = 0;
    }

    vqg_node_t * cell = vqg_node_new(st->row);
    vqg_node_grow(cell, true);
    vqg_node_height(cell, VQG_FIT_CONTENT);
    st->column++;
    return cell;
}

/*============================================================================
 * GAUGE
 *===========================================================================*/

vqg_gauge_kit_t vqg_kit_gauge(vqg_node_t * parent, int32_t size,
                              const char * caption)
{
    vqg_gauge_kit_t kit = { 0 };
    if(!parent) return kit;

    kit.root = vqg_node_new(parent);
    vqg_node_size(kit.root, size, size);

    kit.arc = vqe_arc(kit.root);
    vqe_node_set_size(kit.arc, size, size);
    kit.arc->flags &= ~VQE_FLAG_CLICKABLE;

    int32_t w = size >= 140 ? vqg_metric(VQG_STROKE_THICK) * 4 : 10;
    kit.arc->style.border_w = (int16_t)w;
    kit.arc->style.track = vqg_color_of(VQG_ROLE_SURFACE_LO);
    kit.arc->style.accent = vqg_color_of(VQG_ROLE_ACCENT);
    vqe_node_set_range(kit.arc, 0, 100);
    vqe_node_set_value(kit.arc, 0);

    kit.reading = vqg_node_text(kit.root, "0%", VQG_TYPE_TITLE);
    kit.reading->style.text_align = VQE_TEXT_CENTER;
    vqg_node_width(kit.reading, VQG_PCT(100));
    vqg_node_trail(kit.reading, VQG_ALIGN_CENTER, VQG_ALIGN_CENTER, 0, 2);

    if(caption && caption[0]) {
        kit.caption = vqg_node_text(kit.root, caption, VQG_TYPE_CAPTION);
        kit.caption->style.text_align = VQE_TEXT_CENTER;
        vqg_node_width(kit.caption, VQG_PCT(100));
        vqg_node_trail(kit.caption, VQG_ALIGN_CENTER, VQG_ALIGN_END, 0, -6);
    }

    return kit;
}

void vqg_kit_gauge_set(vqg_gauge_kit_t * kit, int32_t pct, const char * reading)
{
    if(!kit || !kit->arc) return;

    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;

    vqe_node_set_value(kit->arc, pct);

    if(kit->reading) {
        if(reading) {
            vqg_node_say(kit->reading, reading);
        }
        else {
            char buf[8];
            snprintf(buf, sizeof(buf), "%d%%", (int)pct);
            vqg_node_say(kit->reading, buf);
        }
    }
}

/*============================================================================
 * TREND
 *===========================================================================*/

vqg_trend_kit_t vqg_kit_trend(vqg_node_t * parent, uint32_t points,
                              int32_t min, int32_t max, vqg_tone_t tone)
{
    vqg_trend_kit_t kit = { 0 };
    if(!parent) return kit;

    if(points < 2) points = 2;

    kit.chart = vqe_chart(parent);
    vqg_node_width(kit.chart, VQG_PCT(100));
    vqg_node_height(kit.chart, 140);

    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);
    if(tone == VQG_TONE_ACCENT) ink = vqg_color_of(VQG_ROLE_ACCENT);

    kit.chart->style.accent = ink;
    kit.chart->style.track = vqg_color_of(VQG_ROLE_HAIRLINE);
    kit.chart->min = min;
    kit.chart->max = max;

    kit.root = kit.chart;
    return kit;
}

void vqg_kit_trend_push(vqg_trend_kit_t * kit, int32_t value)
{
    if(kit && kit->chart) vqe_node_add_point(kit->chart, value);
}

void vqg_kit_trend_fill(vqg_trend_kit_t * kit, const int32_t * values, uint32_t count)
{
    if(!kit || !kit->chart || !values) return;
    for(uint32_t i = 0; i < count; i++)
        vqe_node_add_point(kit->chart, values[i]);
}

/*============================================================================
 * SEGMENTS
 *===========================================================================*/

vqg_node_t * vqg_kit_segments(vqg_node_t * parent, uint32_t count, int32_t gap)
{
    if(!parent) return NULL;

    vqg_node_t * seg = vqg_node_surface(parent, VQG_DEPTH_SUNKEN);
    vqg_node_width(seg, VQG_PCT(100));
    vqg_node_height(seg, VQG_FIT_CONTENT);
    vqg_node_row(seg, gap);
    vqg_node_pad(seg, gap / 2);
    (void)count;

    return seg;
}

vqg_node_t * vqg_kit_segment(vqg_node_t * segments, const char * label, bool active)
{
    if(!segments) return NULL;

    vqg_node_t * node = vqg_node_new(segments);
    vqg_node_grow(node, true);
    vqg_node_height(node, VQG_FIT_CONTENT);
    vqg_paint_surface(node, active ? VQG_DEPTH_RAISED : VQG_DEPTH_FLAT);
    vqg_node_round(node, VQG_RADIUS_MD);

    if(!active) {
        node->style.bg_opa = 0;
        node->style.shadow_w = 0;
        node->style.shadow_opa = 0;
        node->style.border_w = 0;
    }

    vqg_node_pad(node, vqg_gap(VQG_GAP_XS) + 4);
    vqg_node_flow(node, VQG_FLOW_ROW, VQG_ALIGN_CENTER, VQG_ALIGN_CENTER, 0);
    node->style.pad_left = node->style.pad_right = (int16_t)vqg_gap(VQG_GAP_SM);

    vqg_node_t * text = vqe_label(node, label ? label : "",
                                  vqg_face(VQG_TYPE_LABEL),
                                  vqg_color_of(active ? VQG_ROLE_INK
                                                      : VQG_ROLE_INK_SOFT));
    text->flags &= ~VQE_FLAG_CLICKABLE;
    text->style.text_align = VQE_TEXT_CENTER;

    return node;
}
