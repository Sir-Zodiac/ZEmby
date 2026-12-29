/* ZEmby for AmigaOS - drawing in memory (gfx.c)
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ZEMBY_GFX_H
#define ZEMBY_GFX_H
#include "font_ids.h"

typedef ULONG Colour;                       /* 0x00RRGGBB */
struct Font { LONG w, h; const UBYTE *bits; }; /* all letters have the same width */
enum { FONT_SMALL, FONT_NORMAL, FONT_TITLE };

BOOL gfx_size(LONG w, LONG h);              /* (new) size of the picture; FALSE = not enough memory */
void gfx_exit(void);
void gfx_scale(LONG large);                 /* 1 = larger fonts and icons for very large screens */
void gfx_show(struct RastPort *rp, LONG dx, LONG dy, LONG x, LONG y, LONG w, LONG h); /* copies a part to the window */
void gfx_clip(LONG x, LONG y, LONG w, LONG h); /* nothing is drawn outside of this area */

Colour gfx_mix(Colour a, Colour b, LONG n); /* 0 = a ... 256 = b */
void gfx_fill(LONG x, LONG y, LONG w, LONG h, Colour c);
void gfx_shade(LONG x, LONG y, LONG w, LONG h, Colour c, LONG n);             /* transparent, 0..256 */
void gfx_gradient(LONG x, LONG y, LONG w, LONG h, Colour top, Colour bottom);
void gfx_box(LONG x, LONG y, LONG w, LONG h, LONG r, Colour c);               /* rounded corners */
void gfx_frame(LONG x, LONG y, LONG w, LONG h, LONG r, LONG t, Colour c);     /* t = thickness */
void gfx_corners(LONG x, LONG y, LONG w, LONG h, LONG r, Colour c);           /* paints only outside of the rounding */
void gfx_dot(LONG x, LONG y, Colour c);
void gfx_picture(struct Picture *m, LONG x, LONG y);
void gfx_icon(LONG icon, LONG size, LONG x, LONG y, Colour c);                /* size: 16, 20 or 48 */
LONG gfx_font_w(LONG font);
LONG gfx_font_h(LONG font);
void gfx_text(LONG font, LONG x, LONG y, const char *t, LONG n, Colour c);    /* n = -1: whole text */
void gfx_text_fit(LONG font, LONG x, LONG y, LONG w, const char *t, Colour c); /* shortened with ".." */
LONG gfx_text_wrap(LONG font, LONG x, LONG y, LONG w, LONG bottom, const char *t, Colour c); /* returns the next y */
void gfx_pixels(LONG x, LONG y, LONG zoom, const char *t, const Colour *rows); /* pixel font; one colour per line of pixels */
BOOL gfx_pixel_at(const char *t, LONG n, LONG x, LONG y);                     /* pixel font: is this point set? */
extern const WORD sinus[256];               /* full circle, 16384 = 1 */
#endif
