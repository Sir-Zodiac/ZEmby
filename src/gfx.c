/* ZEmby for AmigaOS - drawing in memory
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The modern surface does not draw with the functions of graphics.library, because they know neither smooth letters nor
 * transparency. It draws into a picture in memory instead, 32 bits per pixel. When a part of it is finished, gfx_show()
 * copies it to the window at once - so nothing ever flickers.
 *
 * All functions keep to the clip area; coordinates outside of it are allowed.
 */
#include <graphics/rastport.h>
#include <proto/graphics.h>
#include "common.h"
#include "gfx.h"
#include "font_data.h"

static Colour *px;                          /* the picture */
static LONG pw, ph, large;
static LONG cx0, cy0, cx1, cy1;             /* clip area; the right and lower edges do not belong to it */

BOOL gfx_size(LONG w, LONG h)
{
    if (px && w == pw && h == ph) return TRUE;
    if (px) FreeVec(px);
    px = AllocVec(w * h * 4, MEMF_ANY | MEMF_CLEAR);
    pw = px ? w : 0;
    ph = px ? h : 0;
    gfx_clip(0, 0, pw, ph);
    return (BOOL)(px != NULL);
}

void gfx_exit(void)
{
    if (px) FreeVec(px);
    px = NULL;
    pw = ph = 0;
}

void gfx_scale(LONG l)
{
    large = l;
}

void gfx_clip(LONG x, LONG y, LONG w, LONG h)
{
    cx0 = x < 0 ? 0 : x;
    cy0 = y < 0 ? 0 : y;
    cx1 = x + w > pw ? pw : x + w;
    cy1 = y + h > ph ? ph : y + h;
}

void gfx_show(struct RastPort *rp, LONG dx, LONG dy, LONG x, LONG y, LONG w, LONG h)
{
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > pw) w = pw - x;
    if (y + h > ph) h = ph - y;
    if (w > 0 && h > 0) image_copy(px, pw * 4, x, y, rp, dx + x, dy + y, w, h);
}

/* Mixes two colours. Red and blue are calculated together in one number: there is enough room between them. */
Colour gfx_mix(Colour a, Colour b, LONG n)
{
    ULONG m = 256 - n;
    return ((((a & 0xFF00FF) * m + (b & 0xFF00FF) * n) >> 8) & 0xFF00FF) | ((((a & 0xFF00) * m + (b & 0xFF00) * n) >> 8) & 0xFF00);
}

/* cuts an area to the clip area; FALSE = nothing remains */
static BOOL cut(LONG *x, LONG *y, LONG *w, LONG *h)
{
    LONG x1 = *x + *w, y1 = *y + *h;
    if (*x < cx0) *x = cx0;
    if (*y < cy0) *y = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    *w = x1 - *x;
    *h = y1 - *y;
    return (BOOL)(*w > 0 && *h > 0);
}

void gfx_fill(LONG x, LONG y, LONG w, LONG h, Colour c)
{
    Colour *p;
    LONG i;
    if (!cut(&x, &y, &w, &h)) return;
    for (p = px + y * pw + x; h--; p += pw)
        for (i = 0; i < w; i++) p[i] = c;
}

void gfx_shade(LONG x, LONG y, LONG w, LONG h, Colour c, LONG n)
{
    Colour *p;
    LONG i;
    if (!cut(&x, &y, &w, &h)) return;
    for (p = px + y * pw + x; h--; p += pw)
        for (i = 0; i < w; i++) p[i] = gfx_mix(p[i], c, n);
}

void gfx_gradient(LONG x, LONG y, LONG w, LONG h, Colour a, Colour b)
{
    LONG i;
    for (i = 0; i < h; i++) gfx_fill(x, y + i, w, 1, gfx_mix(a, b, i * 256 / h));
}

void gfx_dot(LONG x, LONG y, Colour c)
{
    if (x >= cx0 && x < cx1 && y >= cy0 && y < cy1) px[y * pw + x] = c;
}

static LONG root(LONG v) /* integer square root */
{
    LONG r = 0, b;
    for (b = 1 << 14; b; b >>= 1)
        if ((r + b) * (r + b) <= v) r += b;
    return r;
}

/* How much of the pixel (x,y) in a corner square lies inside of the circle with radius r? 0..256 */
static LONG cover(LONG x, LONG y, LONG r)
{
    LONG dx = (r - x) * 16 - 8, dy = (r - y) * 16 - 8, d = r * 16 - root(dx * dx + dy * dy); /* distance to the edge in 1/16 */
    return d >= 8 ? 256 : d <= -8 ? 0 : (d + 8) * 16;
}

static void corner(LONG x, LONG y, Colour c, LONG n)
{
    if (n > 0 && x >= cx0 && x < cx1 && y >= cy0 && y < cy1) {
        Colour *p = px + y * pw + x;
        *p = n >= 256 ? c : gfx_mix(*p, c, n);
    }
}

void gfx_box(LONG x, LONG y, LONG w, LONG h, LONG r, Colour c)
{
    LONG i, k;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    gfx_fill(x, y + r, w, h - 2 * r, c);
    gfx_fill(x + r, y, w - 2 * r, r, c);
    gfx_fill(x + r, y + h - r, w - 2 * r, r, c);
    for (k = 0; k < r; k++)
        for (i = 0; i < r; i++) {
            LONG n = cover(i, k, r);
            corner(x + i, y + k, c, n);
            corner(x + w - 1 - i, y + k, c, n);
            corner(x + i, y + h - 1 - k, c, n);
            corner(x + w - 1 - i, y + h - 1 - k, c, n);
        }
}

void gfx_corners(LONG x, LONG y, LONG w, LONG h, LONG r, Colour c)
{
    LONG i, k;
    for (k = 0; k < r; k++)
        for (i = 0; i < r; i++) {
            LONG n = 256 - cover(i, k, r);
            corner(x + i, y + k, c, n);
            corner(x + w - 1 - i, y + k, c, n);
            corner(x + i, y + h - 1 - k, c, n);
            corner(x + w - 1 - i, y + h - 1 - k, c, n);
        }
}

void gfx_frame(LONG x, LONG y, LONG w, LONG h, LONG r, LONG t, Colour c)
{
    LONG i, k;
    gfx_fill(x + r, y, w - 2 * r, t, c);
    gfx_fill(x + r, y + h - t, w - 2 * r, t, c);
    gfx_fill(x, y + r, t, h - 2 * r, c);
    gfx_fill(x + w - t, y + r, t, h - 2 * r, c);
    for (k = 0; k < r; k++)
        for (i = 0; i < r; i++) { /* inside of the outer circle and outside of the inner one */
            LONG n = cover(i, k, r) - (i >= t && k >= t ? cover(i - t, k - t, r - t) : 0);
            corner(x + i, y + k, c, n);
            corner(x + w - 1 - i, y + k, c, n);
            corner(x + i, y + h - 1 - k, c, n);
            corner(x + w - 1 - i, y + h - 1 - k, c, n);
        }
}

void gfx_picture(struct Picture *m, LONG x, LONG y)
{
    LONG ox = x, oy = y, w = m->w, h = m->h, i;
    const UBYTE *rgb = m->rgb; /* necessary: with m->rgb[...] vbcc calculates only with 16 bits, because the array is declared with 1 */
    Colour *p;
    if (!cut(&x, &y, &w, &h)) return;
    for (p = px + y * pw + x; h--; p += pw, y++) {
        const UBYTE *s = rgb + ((y - oy) * m->w + x - ox) * 3;
        for (i = 0; i < w; i++, s += 3) p[i] = (ULONG)s[0] << 16 | (ULONG)s[1] << 8 | s[2];
    }
}

/* draws a mask with 16 levels of coverage in one colour: a letter or an icon */
static void mask(const UBYTE *b, LONG w, LONG h, LONG x, LONG y, Colour c)
{
    LONG row = (w + 1) / 2, i, k;
    if (x + w <= cx0 || x >= cx1 || y + h <= cy0 || y >= cy1) return;
    for (k = 0; k < h; k++, b += row) {
        Colour *p;
        if (y + k < cy0 || y + k >= cy1) continue;
        p = px + (y + k) * pw + x;
        for (i = 0; i < w; i++) {
            LONG v = i & 1 ? b[i >> 1] & 15 : b[i >> 1] >> 4;
            if (!v || x + i < cx0 || x + i >= cx1) continue;
            p[i] = v == 15 ? c : gfx_mix(p[i], c, v * 17);
        }
    }
}

void gfx_icon(LONG icon, LONG size, LONG x, LONG y, Colour c)
{
    const UBYTE *b = (const UBYTE *)(size == 16 ? icons16 : size == 20 ? icons20 : icons48);
    mask(b + icon * (size * size / 2), size, size, x, y, c);
}

/* the fonts contain the characters 32..126 and 160..255 */
static LONG glyph(char ch)
{
    UBYTE c = ch;
    return c >= 160 ? c - 160 + 95 : c >= 32 && c < 127 ? c - 32 : '?' - 32;
}

LONG gfx_font_w(LONG f)
{
    return fonts[f + large * 3].w;
}

LONG gfx_font_h(LONG f)
{
    return fonts[f + large * 3].h;
}

void gfx_text(LONG f, LONG x, LONG y, const char *t, LONG n, Colour c)
{
    const struct Font *F = &fonts[f + large * 3];
    LONG size = (F->w + 1) / 2 * F->h;
    for (; *t && n; t++, n--, x += F->w)
        if (*t != ' ' && x < cx1) mask(F->bits + glyph(*t) * size, F->w, F->h, x, y, c);
}

void gfx_text_fit(LONG f, LONG x, LONG y, LONG w, const char *t, Colour c)
{
    LONG fw = gfx_font_w(f), n = w / fw, l = strcspn(t, "\n"); /* one line */
    if (n < 1) return;
    if (l <= n) {
        gfx_text(f, x, y, t, l, c);
        return;
    }
    n = n > 2 ? n - 2 : 0;
    while (n > 0 && t[n - 1] == ' ') n--;
    gfx_text(f, x, y, t, n, c);
    gfx_text(f, x + n * fw, y, "..", -1, c);
}

LONG gfx_text_wrap(LONG f, LONG x, LONG y, LONG w, LONG bottom, const char *t, Colour c)
{
    LONG fh = gfx_font_h(f), max = w / gfx_font_w(f);
    if (max < 1) return y;
    while (*t && y + fh <= bottom) {
        LONG n = 0, k;
        while (t[n] && t[n] != '\n' && n < max) n++;
        if (t[n] && t[n] != '\n' && t[n] != ' ') { /* go back to the end of a word */
            for (k = n; k > 0 && t[k] != ' ' && !(t[k - 1] == '-' && k > 3); k--) ; /* or behind a hyphen */
            if (k > 0) n = k;
        }
        if (y + 2 * fh > bottom && strlen(t) > n) { /* last line that fits */
            gfx_text_fit(f, x, y, w, t, c);
            return y + fh;
        }
        gfx_text(f, x, y, t, n, c);
        t += n;
        while (*t == ' ') t++;
        if (*t == '\n') t++;
        y += fh;
    }
    return y;
}

BOOL gfx_pixel_at(const char *t, LONG n, LONG x, LONG y)
{
    if (x < 0 || x >= n * 8 || y < 0 || y > 7) return FALSE;
    return (BOOL)(((const UBYTE *)fontPixel)[glyph(t[x >> 3]) * 8 + y] >> (7 - (x & 7)) & 1);
}

void gfx_pixels(LONG x, LONG y, LONG z, const char *t, const Colour *rows)
{
    LONG n = strlen(t), i, k, j;
    for (k = 0; k < 8; k++)
        for (i = 0; i < n * 8; i++)
            if (gfx_pixel_at(t, n, i, k))
                for (j = 0; j < z; j++) gfx_fill(x + i * z, y + k * z + j, z, 1, rows[k * z + j]);
}
