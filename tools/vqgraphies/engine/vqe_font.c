/**
 * @file vqe_font.c
 * @brief TrueType loading, glyph cache, text measurement and wrapping.
 *
 * stb_truetype does the outlines. The engine owns the cache, the metrics and
 * the line breaking, so the rest of the code only sees vqe_font_t.
 */

#include "vqe_internal.h"
#include "vqg_gles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"

#define VQE_MAX_GLYPHS 1024
#define VQE_FONT_CACHE 32

typedef struct {
    int32_t  advance;
    int16_t  w, h;
    int16_t  xoff, yoff;
    uint8_t * bitmap;
} glyph_t;

typedef struct {
    uint32_t cp;
    glyph_t  g;
} glyph_slot_t;

struct vqe_font {
    char              path[192];
    int32_t           px;
    uint8_t           weight;      /* 0 regular, 1 medium, 2 bold */
    uint8_t           italic;
    unsigned char *   data;
    stbtt_fontinfo    info;
    unsigned char *   fallback_data;
    stbtt_fontinfo    fallback;
    int               has_fallback;
    float             scale;
    int32_t           ascent, descent, line_h;
    glyph_slot_t *    glyphs;      /* grown on demand, keyed by code point */
    int32_t           glyph_count;
    struct vqe_font * next;
};

static vqe_font_t * s_fonts;

/*============================================================================
 * LOAD
 *===========================================================================*/

static unsigned char * read_file(const char * path, size_t * size)
{
    FILE * f = fopen(path, "rb");
    if(!f) return NULL;

    if(fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if(n <= 0) { fclose(f); return NULL; }
    rewind(f);

    unsigned char * data = (unsigned char *)malloc((size_t)n);
    if(!data) { fclose(f); return NULL; }

    if(fread(data, 1, (size_t)n, f) != (size_t)n) {
        free(data);
        fclose(f);
        return NULL;
    }

    fclose(f);
    *size = (size_t)n;
    return data;
}

int32_t vqe__utf8_decode(const char * s, uint32_t * cp)
{
    const unsigned char * p = (const unsigned char *)s;
    if(!p || !p[0]) { if(cp) *cp = 0; return 0; }

    uint32_t c = p[0];
    int32_t n = 1;

    if(c < 0x80) {
        /* one byte */
    }
    else if((c & 0xE0) == 0xC0 && p[1]) {
        c = ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu);
        n = 2;
    }
    else if((c & 0xF0) == 0xE0 && p[1] && p[2]) {
        c = ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
        n = 3;
    }
    else if((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        c = ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12)
            | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
        n = 4;
    }
    else {
        c = '?';
    }

    if(cp) *cp = c;
    return n;
}

static void bake_glyph(vqe_font_t * f, uint32_t cp, glyph_t * g)
{
    stbtt_fontinfo * face = &f->info;
    if(stbtt_FindGlyphIndex(face, (int)cp) == 0 && f->has_fallback &&
       stbtt_FindGlyphIndex(&f->fallback, (int)cp) != 0) {
        face = &f->fallback;
    }
    if(stbtt_FindGlyphIndex(face, (int)cp) == 0 && cp != '?')
        cp = '?';

    float scale = stbtt_ScaleForPixelHeight(face, (float)f->px);
    int advance = 0, lsb = 0;
    stbtt_GetCodepointHMetrics(face, (int)cp, &advance, &lsb);
    g->advance = (int32_t)(advance * scale + 0.5f);
    /* Synthetic weight widens the cell like a real bold face; italic adds
     * the shear overhang so the next glyph does not collide. */
    if(f->weight == 1)
        g->advance += (f->px + 12) / 24;
    else if(f->weight >= 2)
        g->advance += (f->px + 6) / 12;
    if(f->italic)
        g->advance += (f->px + 8) / 16;

    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char * bmp = stbtt_GetCodepointBitmap(face, scale,
                                                   scale, (int)cp,
                                                   &w, &h, &xoff, &yoff);
    g->w = (int16_t)w;
    g->h = (int16_t)h;
    g->xoff = (int16_t)xoff;
    g->yoff = (int16_t)yoff;

    if(bmp && w > 0 && h > 0) {
        g->bitmap = (uint8_t *)malloc((size_t)w * (size_t)h);
        if(g->bitmap) memcpy(g->bitmap, bmp, (size_t)w * (size_t)h);
    }

    if(bmp) stbtt_FreeBitmap(bmp, NULL);
}

static void add_glyph(vqe_font_t * f, uint32_t cp)
{
    if(f->glyph_count >= VQE_MAX_GLYPHS) return;

    glyph_slot_t * grown = (glyph_slot_t *)realloc(
        f->glyphs, (size_t)(f->glyph_count + 1) * sizeof(glyph_slot_t));
    if(!grown) return;

    f->glyphs = grown;
    glyph_slot_t * slot = &f->glyphs[f->glyph_count];
    memset(slot, 0, sizeof(*slot));
    slot->cp = cp;
    bake_glyph(f, cp, &slot->g);
    f->glyph_count++;
}

vqe_font_t * vqe_font_open(const char * ttf_path, int32_t px)
{
    return vqe_font_open_style(ttf_path, px, 0, 0);
}

vqe_font_t * vqe_font_open_style(const char * ttf_path, int32_t px,
                                uint8_t weight, uint8_t italic)
{
    if(!ttf_path || px <= 0) return NULL;
    if(weight > 2) weight = 2;
    italic = italic ? 1 : 0;

    for(vqe_font_t * f = s_fonts; f; f = f->next) {
        if(f->px == px && f->weight == weight && f->italic == italic &&
           strcmp(f->path, ttf_path) == 0) return f;
    }

    if(px > 256) px = 256;

    vqe_font_t * f = (vqe_font_t *)calloc(1, sizeof(*f));
    if(!f) return NULL;

    snprintf(f->path, sizeof(f->path), "%s", ttf_path);
    f->px = px;
    f->weight = weight;
    f->italic = italic;

    size_t size = 0;
    f->data = read_file(ttf_path, &size);
    if(!f->data) { free(f); return NULL; }

    int offset = stbtt_GetFontOffsetForIndex(f->data, 0);
    if(offset < 0 || !stbtt_InitFont(&f->info, f->data, offset)) {
        free(f->data);
        free(f);
        return NULL;
    }

    /* Fonts such as Ubuntu lack many Vietnamese precomposed glyphs. Keep
     * Roboto beside the primary face and use it for any missing glyph so
     * Vietnamese text never degrades to '?'. */
    const char *slash = strrchr(ttf_path, '/');
    char fb_path[192];
    if(slash)
        snprintf(fb_path, sizeof(fb_path), "%.*s/Roboto.ttf",
                 (int)(slash - ttf_path), ttf_path);
    else
        snprintf(fb_path, sizeof(fb_path), "Roboto.ttf");
    if(strcmp(fb_path, ttf_path) != 0) {
        size_t fb_size = 0;
        f->fallback_data = read_file(fb_path, &fb_size);
        if(f->fallback_data) {
            int fb_off = stbtt_GetFontOffsetForIndex(f->fallback_data, 0);
            if(fb_off >= 0 &&
               stbtt_InitFont(&f->fallback, f->fallback_data, fb_off)) {
                f->has_fallback = 1;
            } else {
                free(f->fallback_data);
                f->fallback_data = NULL;
            }
        }
    }

    int ascent = 0, descent = 0, line_gap = 0;
    stbtt_GetFontVMetrics(&f->info, &ascent, &descent, &line_gap);

    f->scale   = stbtt_ScaleForPixelHeight(&f->info, (float)px);
    f->ascent  = (int32_t)(ascent * f->scale + 0.5f);
    f->descent = (int32_t)(descent * f->scale - 0.5f);   /* negative */
    f->line_h  = f->ascent - f->descent;

    /* Glyphs are baked lazily on first use. */
    f->glyphs = NULL;
    f->glyph_count = 0;

    f->next = s_fonts;
    s_fonts = f;
    return f;
}

void vqe_font_close_all(void)
{
    vqe_font_t * f = s_fonts;
    while(f) {
        vqe_font_t * next = f->next;
        for(int32_t i = 0; i < f->glyph_count; i++)
            free(f->glyphs[i].g.bitmap);
        free(f->glyphs);
        free(f->data);
        free(f->fallback_data);
        free(f);
        f = next;
    }
    s_fonts = NULL;
}

/*============================================================================
 * METRICS
 *===========================================================================*/

int32_t vqe_font_height(vqe_font_t * font)
{
    return font ? font->line_h : 0;
}

int32_t vqe_font_line_height(vqe_font_t * font)
{
    return font ? font->line_h : 0;
}

int32_t vqe__font_ascent(vqe_font_t * font)
{
    return font ? font->ascent : 0;
}

int32_t vqe__font_cp_advance(vqe_font_t * font, uint32_t cp)
{
    if(!font) return 0;

    for(int32_t i = 0; i < font->glyph_count; i++) {
        if(font->glyphs[i].cp == cp) return font->glyphs[i].g.advance;
    }

    add_glyph(font, cp);

    for(int32_t i = 0; i < font->glyph_count; i++) {
        if(font->glyphs[i].cp == cp) return font->glyphs[i].g.advance;
    }
    return 0;
}

int32_t vqe__font_advance(vqe_font_t * font, const char * utf8)
{
    uint32_t cp = 0;
    if(!font || vqe__utf8_decode(utf8, &cp) <= 0) return 0;
    return vqe__font_cp_advance(font, cp);
}

static int32_t slice_width(vqe_font_t * font, const char * text, int32_t len)
{
    int32_t w = 0;
    int32_t i = 0;

    while(i < len) {
        uint32_t cp = 0;
        int32_t n = vqe__utf8_decode(text + i, &cp);
        if(n <= 0) break;
        w += vqe__font_cp_advance(font, cp);
        i += n;
    }
    return w;
}

/*============================================================================
 * WRAPPING
 *===========================================================================*/

static void emit_line(const char ** starts, int32_t * lens, int32_t * count,
                      int32_t cap, const char * s, int32_t len)
{
    if(*count >= cap || !s) return;

    while(len > 0 && s[len - 1] == ' ') len--;       /* no trailing spaces */
    starts[*count] = s;
    lens[*count] = len;
    (*count)++;
}

/** Put one word that is wider than max_w into chunks. */
static void split_long_word(vqe_font_t * font, const char * word, int32_t len,
                            int32_t max_w, const char ** starts,
                            int32_t * lens, int32_t * count, int32_t cap)
{
    int32_t start = 0;
    while(start < len && *count < cap) {
        int32_t end = start;
        int32_t w = 0;
        while(end < len) {
            uint32_t cp = 0;
            int32_t n = vqe__utf8_decode(word + end, &cp);
            if(n <= 0) { n = 1; cp = '?'; }
            int32_t adv = vqe__font_cp_advance(font, cp);
            if(w + adv > max_w && end > start) break;
            w += adv;
            end += n;
        }
        emit_line(starts, lens, count, cap, word + start, end - start);
        start = end;
    }
}

int32_t vqe__font_wrap(vqe_font_t * font, const char * text, int32_t max_w,
                       const char ** starts, int32_t * lens, int32_t cap)
{
    if(!font || !text || !starts || !lens || cap <= 0) return 0;

    int32_t count = 0;
    const char * p = text;

    while(*p && count < cap) {
        const char * end = p;
        while(*end && *end != '\n') end++;

        if(max_w <= 0) {
            emit_line(starts, lens, &count, cap, p, (int32_t)(end - p));
        }
        else {
            const char * line_start = NULL;
            int32_t line_len = 0, line_w = 0;
            const char * s = p;

            while(s < end && count < cap) {
                while(s < end && *s == ' ') s++;
                if(s >= end) break;

                const char * word = s;
                while(s < end && *s != ' ') s++;
                int32_t wlen = (int32_t)(s - word);
                int32_t ww = slice_width(font, word, wlen);

                if(ww > max_w) {
                    if(line_start) {
                        emit_line(starts, lens, &count, cap, line_start, line_len);
                        line_start = NULL;
                        line_len = line_w = 0;
                    }
                    split_long_word(font, word, wlen, max_w, starts, lens,
                                    &count, cap);
                    continue;
                }

                if(!line_start) {
                    line_start = word;
                    line_len = wlen;
                    line_w = ww;
                }
                else {
                    int32_t space_w = vqe__font_cp_advance(font, ' ');
                    if(line_w + space_w + ww <= max_w) {
                        line_len = (int32_t)(word + wlen - line_start);
                        line_w += space_w + ww;
                    }
                    else {
                        emit_line(starts, lens, &count, cap, line_start, line_len);
                        line_start = word;
                        line_len = wlen;
                        line_w = ww;
                    }
                }
            }

            if(line_start && count < cap) {
                emit_line(starts, lens, &count, cap, line_start, line_len);
            }
        }

        p = (*end == '\n') ? end + 1 : end;
    }

    return count;
}

void vqe__font_blit(vqe_canvas_t * c, vqe_font_t * font, uint32_t cp,
                    int32_t pen_x, int32_t baseline_y, vqe_color_t colour)
{
    if(!font) return;

    /* Make sure the glyph is cached, then find its slot. */
    vqe__font_cp_advance(font, cp);

    glyph_t * g = NULL;
    for(int32_t i = 0; i < font->glyph_count; i++) {
        if(font->glyphs[i].cp == cp) { g = &font->glyphs[i].g; break; }
    }
    if(!g || !g->bitmap || g->w <= 0 || g->h <= 0) return;

    /* Synthetic weight adds horizontal ink copies; italic shears each row
     * so the top of the glyph leans right. Both are baked here because the
     * engine owns the final pixel blend. */
    int shear = font->italic ? (font->px * 22 + 50) / 100 : 0;
    if(c->gpu) {
        uint32_t argb = 0xFF000000u | ((uint32_t)colour.r << 16) |
                        ((uint32_t)colour.g << 8) | (uint32_t)colour.b;
        int32_t gx = pen_x + g->xoff;
        int32_t gy = baseline_y + g->yoff;
        vqg_gles_set_state(c->clip.x1, c->clip.y1, c->clip.x2, c->clip.y2,
                           c->clip_radius, c->opa);
        if(shear)
            vqg_gles_draw_a8_shear(gx, gy, g->w, g->h, g->bitmap, argb, shear);
        else
            vqg_gles_draw_a8(gx, gy, g->w, g->h, g->bitmap, argb);
        if(font->weight > 0)
            vqg_gles_draw_a8(gx + 1, gy, g->w, g->h, g->bitmap, argb);
        if(font->weight > 1)
            vqg_gles_draw_a8(gx + 2, gy, g->w, g->h, g->bitmap, argb);
        return;
    }
    int denom = g->h > 1 ? g->h - 1 : 1;
    for(int32_t row = 0; row < g->h; row++) {
        int32_t sx = shear ? (g->h - 1 - row) * shear / denom : 0;
        for(int32_t col = 0; col < g->w; col++) {
            uint8_t a = g->bitmap[(size_t)row * (size_t)g->w + (size_t)col];
            if(!a) continue;
            int32_t px = pen_x + g->xoff + col + sx;
            int32_t py = baseline_y + g->yoff + row;
            vqe__put_px(c, px, py, colour, a);
            if(font->weight > 0) vqe__put_px(c, px + 1, py, colour, a);
            if(font->weight > 1) vqe__put_px(c, px + 2, py, colour, a);
        }
    }
}

int32_t vqe_font_width(vqe_font_t * font, const char * text, int32_t max_w)
{
    if(!font || !text) return 0;

    const char * starts[64];
    int32_t lens[64];
    int32_t n = vqe__font_wrap(font, text, max_w, starts, lens, 64);

    int32_t widest = 0;
    for(int32_t i = 0; i < n; i++) {
        int32_t w = slice_width(font, starts[i], lens[i]);
        if(w > widest) widest = w;
    }
    return widest;
}
