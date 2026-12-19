#include "font.h"
#include "rtext.h"
#include <stdlib.h>
#include <string.h>

static unsigned u16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}
static uint32_t u32(const uint8_t *p)
{
    return u16(p) | (uint32_t)u16(p + 2) << 16;
}
static int span(size_t n, uint32_t p, uint64_t len)
{
    return p <= n && len <= n - p;
}

void gt4_font_free(gt4_font *f)
{
    free(f->glyphs);
    free(f->contours);
    tex1_free(f->atlases, f->natlases);
    memset(f, 0, sizeof *f);
}

void gt4_font_uploaded(gt4_font *f)
{
#ifdef MOON_DC
    for (int i = 0; i < f->natlases; i++) {
        tex1_image *a = &f->atlases[i];
        free(a->rgba);
        free(a->native_alpha);
        a->rgba = a->native_alpha = NULL;
        for (int k = 0; k < 6; k++) {
            free(a->mip_rgba[k]);
            a->mip_rgba[k] = NULL;
        }
    }
#else
    (void)f;
#endif
}

int gt4_font_copy(gt4_font *to, const gt4_font *from)
{
    gt4_font f = *from;
    size_t glyphs = from->count * sizeof *f.glyphs, atlases = (size_t)from->natlases * sizeof *f.atlases,
           contours = from->contours ? (size_t)from->count * from->contour_height * 2 : 0;
    f.glyphs = malloc(glyphs + 1);
    f.atlases = malloc(atlases + 1);
    f.contours = contours ? malloc(contours) : NULL;
    if (!f.glyphs || !f.atlases || (contours && !f.contours)) {
        free(f.glyphs);
        free(f.atlases);
        free(f.contours);
        return 0;
    }
    memcpy(f.glyphs, from->glyphs, glyphs);
    memcpy(f.atlases, from->atlases, atlases);
    if (contours)
        memcpy(f.contours, from->contours, contours);
    for (int i = 0; i < f.natlases; i++) {
        f.atlases[i].rgba = f.atlases[i].native_alpha = NULL;
        memset(f.atlases[i].mip_rgba, 0, sizeof f.atlases[i].mip_rgba);
    }
    *to = f;
    return 1;
}

const gt4_glyph *gt4_font_glyph(const gt4_font *f, unsigned c)
{
    return c >= f->first && c - f->first < f->count ? &f->glyphs[c - f->first] : NULL;
}

#ifdef MOON_DC
/* The letters the USA disc's text has (its rtext, names and descriptions were
   searched), the accents such words may bring, and 127, the dash of a time not set. */
static int wanted(unsigned c)
{
    static const uint8_t more[] = {0xa3, 0xa9, 0xab, 0xae, 0xb0, 0xb1, 0xb2, 0xb3, 0xb7, 0xbb, 0xbc, 0xbd, 0xbe,
                                   0xc4, 0xc7, 0xc9, 0xd1, 0xd6, 0xd7, 0xdc, 0xdf, 0xe0, 0xe1, 0xe2, 0xe4, 0xe7,
                                   0xe8, 0xe9, 0xea, 0xeb, 0xed, 0xee, 0xef, 0xf1, 0xf3, 0xf4, 0xf6, 0xfa, 0xfb, 0xfc};
    return c <= 0x7f || c == 0x147 || (c < 0x100 && memchr(more, (int)c, sizeof more));
}
/* the others are drawn without their accent */
static unsigned plain_letter(unsigned c)
{
    static const char of[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
                             "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    return c >= 0xc0 && c < 0x180 ? (unsigned char)of[c - 0xc0] : '?';
}

static int taller(const void *a, const void *b)
{
    const gt4_glyph *p = *(gt4_glyph *const *)a, *q = *(gt4_glyph *const *)b;
    return p->h != q->h ? q->h - p->h : p->w != q->w ? q->w - p->w : p < q ? -1 : p > q;
}

/* A face with every European letter keeps those wanted() alone, packed again:
   a quarter of the texture. As it was when there is no memory. */
static void keep_wanted(gt4_font *f)
{
    if (f->count < 300 || f->first > '?')
        return;
    const int wide = f->atlases[0].width, gap = 1;
    for (int i = 0; i < f->natlases; i++)
        if (f->atlases[i].width != wide || f->atlases[i].height != f->atlases[0].height || !f->atlases[i].rgba)
            return;
    gt4_glyph **order = malloc(f->count * sizeof *order);
    int *at = malloc(f->count * 2 * sizeof *at);
    uint8_t *px[8] = {0};
    int n = 0, x = gap, y = gap, row = 0, ok = order && at && f->natlases <= 8;
    for (unsigned j = 0; ok && j < f->count; j++)
        if (wanted(f->first + j) && f->glyphs[j].w > 0 && f->glyphs[j].h > 0)
            order[n++] = &f->glyphs[j];
    if (ok)
        qsort(order, (size_t)n, sizeof *order, taller);
    for (int i = 0; ok && i < n; i++) {
        if (x + order[i]->w + gap > wide) {
            x = gap;
            y += row + gap;
            row = 0;
        }
        at[i * 2] = x;
        at[i * 2 + 1] = y;
        x += order[i]->w + gap;
        row = order[i]->h > row ? order[i]->h : row;
    }
    const int high = y + row + gap;
    ok = ok && high < f->atlases[0].height;
    for (int a = 0; ok && a < f->natlases; a++)
        ok = (px[a] = calloc((size_t)wide * high, 4)) != NULL;
    if (!ok) {
        for (int a = 0; a < 8; a++)
            free(px[a]);
        free(order);
        free(at);
        return;
    }
    for (int a = 0; a < f->natlases; a++) {
        for (int i = 0; i < n; i++)
            for (int r = 0; r < order[i]->h; r++)
                memcpy(px[a] + ((size_t)(at[i * 2 + 1] + r) * wide + at[i * 2]) * 4,
                       f->atlases[a].rgba + ((size_t)(order[i]->v + r) * wide + order[i]->u) * 4,
                       (size_t)order[i]->w * 4);
        free(f->atlases[a].rgba);
        f->atlases[a].rgba = px[a];
        f->atlases[a].height = f->atlases[a].tex_h = high;
    }
    for (int i = 0; i < n; i++) {
        order[i]->u = at[i * 2];
        order[i]->v = at[i * 2 + 1];
    }
    for (unsigned j = 0; j < f->count; j++) {
        unsigned as = plain_letter(f->first + j) - f->first;
        if (wanted(f->first + j) || as >= f->count)
            continue;
        f->glyphs[j] = f->glyphs[as];
        if (f->contours)
            memcpy(f->contours + (size_t)j * 2 * f->contour_height, f->contours + (size_t)as * 2 * f->contour_height,
                   2 * f->contour_height);
    }
    free(order);
    free(at);
}
#endif

int gt4_font_decode(const uint8_t *d, size_t n, const char *name, gt4_font *out)
{
    gt4_font f = {0};
    memset(out, 0, sizeof *out);
    if (n < 48 || memcmp(d, "FT01", 4))
        return -1;
    unsigned count = u16(d + 16);
    uint32_t faces = u32(d + 20), textures = u32(d + 24);
    /* Both offset arrays have one entry per face in the supported disc. */
    if (!span(n, faces, 4ull * count) || !span(n, textures, 4ull * count))
        return -1;
    for (unsigned i = 0; i < count; i++) {
        uint32_t off = u32(d + faces + 4 * i);
        if (!span(n, off, 32))
            return -1;
        const uint8_t *h = d + off;
        uint32_t label = u32(h);
        if (label >= n || !memchr(d + label, 0, n - label))
            return -1;
        if (strcmp((const char *)d + label, name))
            continue;
        f.first = u16(h + 8);
        unsigned last = u16(h + 10);
        if (last < f.first)
            return -1;
        f.count = last - f.first + 1;
        f.height = h[13];
        f.baseline = h[14];
        f.contour_height = h[15];
        f.pair_gap = h[21];
        f.kanji_w = h[16];
        f.kanji_h = h[17];
        f.kanji_x = (int8_t)h[18];
        f.kanji_y = (int8_t)h[19];
        f.kanji_advance = h[20];
        f.kanji_set = h[22];
        f.space_advance = h[12] >> 1;
        uint32_t glyphs = u32(h + 4), tex = u32(d + textures + 4 * i);
        if (!span(n, glyphs, 20ull * f.count) || tex >= n)
            return -1;
#ifdef MOON_DC
        f.natlases = tex1_decode_rgba(d + tex, n - tex, &f.atlases);
#else
        f.natlases = tex1_decode(d + tex, n - tex, &f.atlases);
#endif
        if (f.natlases <= 0)
            goto fail;
        f.glyphs = calloc(f.count, sizeof *f.glyphs);
        if (!f.glyphs)
            goto fail;
        if (f.contour_height) {
            f.contours = malloc((size_t)f.count * f.contour_height * 2);
            if (!f.contours)
                goto fail;
        }
        for (unsigned j = 0; j < f.count; j++) {
            const uint8_t *g = d + glyphs + 20 * j;
            gt4_glyph *a = &f.glyphs[j];
            a->x = (int8_t)g[0];
            a->y = (int8_t)g[1];
            a->w = g[2];
            a->h = g[3];
            a->advance = (int32_t)u32(g + 4);
            a->bitmap_width = g[2];
            a->u = u16(g + 8);
            a->v = u16(g + 10);
            if (f.contours)
                for (unsigned side = 0; side < 2; side++) {
                    uint32_t contour = u32(g + 12 + side * 4);
                    if (!span(n, contour, f.contour_height))
                        goto fail;
                    memcpy(f.contours + ((size_t)j * 2 + side) * f.contour_height, d + contour,
                           f.contour_height);
                }
            /* A space has ff/ff dimensions: advance without drawing. */
            if (a->w == 255 && a->h == 255)
                a->w = a->h = 0;
            if (a->advance < 0 || a->advance > 1024 || a->u + a->w > f.atlases[0].width ||
                a->v + a->h > f.atlases[0].height)
                goto fail;
        }
        if (f.first <= 32 && 32 - f.first < f.count)
            f.space_advance = (unsigned)f.glyphs[32 - f.first].advance;
#ifdef MOON_DC
        keep_wanted(&f);
#endif
        *out = f;
        return 1;
    }
    return 0;
fail:
    gt4_font_free(&f);
    return -1;
}

float gt4_font_line_width(const gt4_font *f, const char *text, float spacing)
{
    float width = 0;
    int count = 0;
    while (*text && *text != '\n' && *text != '\r') {
        unsigned code = gt4_text_next(&text);
        if (code < 32)
            continue; /* RT03 contains nonprinting tabs, including am_sunday. */
        if (code >= GT4_KANJI_FIRST && f->kanji_advance) { /* 00492748: +1 after a glyph */
            if (count++)
                width += spacing + 1;
            width += f->kanji_advance;
            continue;
        }
        const gt4_glyph *g = gt4_font_glyph(f, code);
        if (!g)
            g = gt4_font_glyph(f, '?');
        if (!g)
            continue;
        if (count++)
            width += spacing;
        width += g->advance;
    }
    return width;
}

int gt4_kanji_glyph(const uint8_t *d, size_t n, unsigned set, unsigned code, int *w, int *h,
                    uint8_t *ink, uint8_t *outlined, size_t capacity)
{
    if (!d || n < 0xb0 || memcmp(d, "KNJI", 4))
        return 0;
    unsigned sets = u16(d + 0x10), palettes = u16(d + 0x12);
    uint32_t list = u32(d + 0x14), clut = u32(d + 0x18);
    if (palettes < 2 || !span(n, clut, 0x80))
        return 0;
    /* 00491C10: an index past the count selects subfont 0. */
    if (set >= sets)
        set = 0;
    if (!sets || !span(n, list, 4ull * sets))
        return 0;
    uint32_t o = u32(d + list + 4 * set);
    if (!span(n, o, 0x18))
        return 0;
    unsigned first = u16(d + o), last = u16(d + o + 2), gw = u16(d + o + 0xc),
             gh = u16(d + o + 0xe);
    uint32_t glyphs = u32(d + o + 4), bytes = u32(d + o + 8), table = u32(d + o + 0x10);
    if (last < first || !gw || !gh || (size_t)gw * gh * 4 > capacity ||
        bytes < ((size_t)gw * gh + 1) / 2 || !span(n, table, 2ull * (last - first + 1)))
        return 0;
    unsigned index = code >= first && code <= last ? u16(d + table + 2 * (code - first)) : 0;
    if (index == 0xffff)
        index = 0;
    uint64_t at = glyphs + (uint64_t)index * bytes;
    if (at > n || bytes > n - at)
        return 0;
    const uint8_t *g = d + glyphs + (size_t)index * bytes;
    for (unsigned i = 0; i < gw * gh; i++) {
        unsigned c =
            (g[i / 2] >> (i & 1 ? 4 : 0)) & 15; /* PSMT4: the left pixel in the low nibble */
        const uint8_t *a = d + clut + 0x40 + 4 * c, *b = d + clut + 4 * c;
        for (unsigned k = 0; k < 3; k++) {
            ink[i * 4 + k] = a[k];
            outlined[i * 4 + k] = b[k];
        }
        /* PS2 alpha 0x80 is opaque */
        ink[i * 4 + 3] = (uint8_t)(a[3] >= 0x80 ? 255 : a[3] * 2);
        outlined[i * 4 + 3] = (uint8_t)(b[3] >= 0x80 ? 255 : b[3] * 2);
    }
    *w = (int)gw;
    *h = (int)gh;
    return 1;
}
