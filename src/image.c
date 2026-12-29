/* ZEmby for AmigaOS - pictures
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The server sends covers as JPEG in exactly the size we need. stb_image.h (public domain) decodes them. For drawing there are
 * two ways: on a true colour Workbench (graphics card) the pixels are copied directly; on a screen with 256 or fewer
 * colours we borrow pens from the Workbench and mix the missing colours by dithering.
 */
#include <graphics/gfx.h>
#include <graphics/view.h>
#include <intuition/screens.h>
#include <proto/graphics.h>
#include "common.h"

/* Memory for the decoder: AllocVec() instead of malloc(), because the pictures are decoded in another process. */
static void *img_malloc(ULONG n)
{
    return AllocVec(n, MEMF_ANY);
}
static void img_free(void *p)
{
    if (p) FreeVec(p);
}
static void *img_realloc(void *p, ULONG old, ULONG n)
{
    void *q = AllocVec(n, MEMF_ANY);
    if (q && p) CopyMem(p, q, old < n ? old : n);
    if (q && p) FreeVec(p);
    return q;
}
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_ZLIB
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 4096
#define STBI_ASSERT(x)
#define STBI_MALLOC(n) img_malloc(n)
#define STBI_FREE(p) img_free(p)
#define STBI_REALLOC_SIZED(p, o, n) img_realloc(p, o, n)
#include "stb_image.h"

struct Picture *image_decode(const UBYTE *data, LONG len)
{
    int w, h, c;
    struct Picture *i = NULL;
    UBYTE *p = stbi_load_from_memory(data, len, &w, &h, &c, 3);
    if (!p) return NULL;
    if ((i = AllocVec(sizeof *i + w * h * 3, MEMF_ANY))) {
        i->w = w;
        i->h = h;
        CopyMem(p, i->rgb, w * h * 3);
    }
    img_free(p);
    return i;
}

void image_free(struct Picture *i)
{
    if (i) FreeVec(i);
}

/* ---- drawing ---- */

/* cybergraphics.library is not part of the NDK; the only function we need is declared here (offset -126) */
struct Library *CyberGfxBase;
#define RECTFMT_RGB  0
#define RECTFMT_ARGB 2
ULONG __WPA(__reg("a6") struct Library *, __reg("a0") APTR, __reg("d0") UWORD, __reg("d1") UWORD, __reg("d2") UWORD, __reg("a1") struct RastPort *,
            __reg("d3") UWORD, __reg("d4") UWORD, __reg("d5") UWORD, __reg("d6") UWORD, __reg("d7") UBYTE) = "\tjsr\t-126(a6)";

static BOOL truecolor;
static struct ColorMap *cm;
#define NR 5 /* 5 x 6 x 4 = 120 colours; the eye distinguishes green best and blue worst */
#define NG 6
#define NB 4
static LONG pens[NR * NG * NB];

/* copies 32 bit pixels (see gfx.c) to a true colour screen; "row" = bytes per line of the picture */
void image_copy(APTR pixels, LONG row, LONG sx, LONG sy, struct RastPort *rp, LONG x, LONG y, LONG w, LONG h)
{
    if (truecolor) __WPA(CyberGfxBase, pixels, sx, sy, row, rp, x, y, w, h, RECTFMT_ARGB);
}

BOOL image_truecolor(void)
{
    return truecolor;
}

BOOL image_open(struct Screen *s)
{
    LONG r, g, b, n = 0;
    CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
    truecolor = CyberGfxBase && GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH) > 8;
    if (truecolor) return TRUE;
    cm = s->ViewPort.ColorMap;
    for (r = 0; r < NR; r++)
        for (g = 0; g < NG; g++)
            for (b = 0; b < NB; b++)
                pens[n++] = ObtainBestPen(cm, 0xFFFFFFFFUL / (NR - 1) * r, 0xFFFFFFFFUL / (NG - 1) * g, 0xFFFFFFFFUL / (NB - 1) * b,
                                          OBP_Precision, PRECISION_IMAGE, OBP_FailIfBad, FALSE, TAG_DONE);
    return TRUE;
}

void image_close(void)
{
    LONG i;
    if (cm)
        for (i = 0; i < NR * NG * NB; i++)
            if (pens[i] >= 0) ReleasePen(cm, pens[i]);
    cm = NULL;
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    CyberGfxBase = NULL;
}

void image_draw(struct Picture *m, struct RastPort *rp, LONG x, LONG y)
{
    static const UBYTE bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5}; /* order of brightness in a 4x4 block */
    UBYTE *line, *p;
    LONG l, i;
    if (truecolor) {
        __WPA(CyberGfxBase, m->rgb, 0, 0, m->w * 3, rp, x, y, m->w, m->h, RECTFMT_RGB);
        return;
    }
    if (!(line = AllocVec(m->w + 16, MEMF_ANY))) return;
    for (l = 0, p = m->rgb; l < m->h; l++) {
        for (i = 0; i < m->w; i++, p += 3) {
            LONG d = bayer[(l & 3) << 2 | (i & 3)] * 16 + 8, r, g, b; /* 8 .. 248 */
            r = (p[0] * (NR - 1) + d) >> 8;
            g = (p[1] * (NG - 1) + d) >> 8;
            b = (p[2] * (NB - 1) + d) >> 8;
            line[i] = pens[(r * NG + g) * NB + b];
        }
        WriteChunkyPixels(rp, x, y + l, x + m->w - 1, y + l, line, m->w);
    }
    FreeVec(line);
}
