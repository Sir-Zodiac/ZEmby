/* ZEmby for AmigaOS - the modern surface
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 *      +------------------------------------------------+
 *      | ZEMBY  ~~ sine scroller ~~          zemby> _   |  head: logo, stars, copper bars while loading
 *      | <  Emby:Films/...                    Entries 4 |  path
 *      +---------+--------------------------+-----------+
 *      | side    | content: covers or songs | detail    |
 *      +---------+--------------------------+-----------+
 *      | ===o--------------------------- LED spectrum   |  player, only while something is played
 *      | > status line_                    126 MB 21:04 |
 *      +------------------------------------------------+
 *
 * Each of these seven areas is a "part" (SK_...). Whoever changes something calls skin_dirty() with the parts concerned;
 * skin_paint() then draws them in memory (gfx.c) and copies them to the window.
 *
 * While drawing, a list of clickable places is made ("hot spots"). The mouse functions only look into this list, so what can be
 * seen and what can be clicked always match.
 *
 * All of this runs in the main process. skin_frame() is called by the timer and does one step of the animations. While a film
 * is played there are none, so that the player gets all of the computer.
 */
#include <exec/execbase.h>
#include <intuition/intuition.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include "common.h"
#include "gui.h"
#include "gfx.h"

/* ---- colour themes ---- */
static const struct Theme {
    const char *name;
    Colour bg, panel, tile, line, text, dim, accent, onAccent, second, fail;
    Colour copper[6];                       /* gradient for logo, bars and spectrum; the end leads to the beginning */
} themes[] = {
    {"Copper", 0x0B0E1A, 0x12172A, 0x1C2440, 0x2A3558, 0xE8ECF8, 0x8791B2, 0xFF8A3C, 0x1A0D04, 0x35D0FF, 0xFF3344,
     {0x4A22C8, 0xB5179E, 0xF72585, 0xFF6B35, 0xFFC53D, 0xF0529C}},
    {"Phosphor", 0x040805, 0x08110A, 0x0E1F12, 0x1B3B22, 0xB9FFC6, 0x5B9A69, 0x3DFF6E, 0x02140A, 0xD6FF4D, 0xFF5544,
     {0x0B5D25, 0x16A34A, 0x3DFF6E, 0xC9FFD5, 0x3DFF6E, 0x16A34A}},
    {"Kickstart", 0x0050A0, 0x00458C, 0x0A62B8, 0x4C92D4, 0xFFFFFF, 0xB4D2EE, 0xFF8800, 0x101010, 0xFFFFFF, 0xFF2020,
     {0xFFFFFF, 0xFFD9A0, 0xFF8800, 0xFF8800, 0xFFD9A0, 0xFFFFFF}},
    {"Daylight", 0xE6E6EA, 0xFFFFFF, 0xD3D5DE, 0xBFC3D0, 0x14161F, 0x636A80, 0x5B2BE0, 0xFFFFFF, 0xE0218A, 0xD01020,
     {0xE0218A, 0xFF6B35, 0xF5B700, 0x00A878, 0x0A84FF, 0x5B2BE0}},
};
#define NTHEMES ((LONG)(sizeof themes / sizeof themes[0]))
#define C (themes[cfg.theme >= 0 && cfg.theme < NTHEMES ? cfg.theme : 0])

const char *skin_theme(LONG n)
{
    return n < NTHEMES ? themes[n].name : NULL;
}

static Colour copper(LONG phase) /* 0..255 = once through the gradient */
{
    LONG p = (phase & 255) * 6;
    return gfx_mix(C.copper[p >> 8], C.copper[((p >> 8) + 1) % 6], p & 255);
}

/* ---- state ---- */
struct Rect { LONG x, y, w, h; };
static struct Rect head, path, side, cont, det, play, stat;
static LONG large, width, height;           /* inner size of the window */
static LONG dirty;
#define SK_SPECTRUM 128                     /* only the small animated part of the player */
#define P(n) (large ? (n) * 5 / 4 : (n))    /* all measures are larger on very large screens */
#define ICON (large ? 20 : 16)

static LONG frame;                          /* counts the steps of the animation */
static LONG idle;                           /* steps since the last action of the user */
static LONG shown;                          /* scroll position that can be seen; it follows page->scroll */
static LONG contentH;                       /* height of the whole page */
static char statusText[300];
static char failText[300];
static LONG failCode;
static BOOL typing;                         /* the search field is active */
static char query[100];
static struct Rect specRect;

/* ---- hot spots ---- */
enum { H_NONE, H_ITEM, H_SIDE, H_BUTTON, H_SEARCH, H_SEEK, H_SCROLL, H_FAIL, H_SHELF };
static struct Hot { struct Rect r; WORD part, act; LONG arg; } hots[500];
static LONG nHots;
static LONG hoverAct, hoverArg;             /* under the mouse */
static LONG mouseX, mouseY;
static BOOL dragging;                       /* the scroll bar is being moved */
static struct Item *seekItem;               /* the progress bar is being moved, in this film or song */
static LONG seekMs;

static void hot(LONG part, LONG act, LONG arg, LONG x, LONG y, LONG w, LONG h, const struct Rect *in)
{
    struct Hot *k = &hots[nHots];
    if (x < in->x) w -= in->x - x, x = in->x;
    if (y < in->y) h -= in->y - y, y = in->y;
    if (x + w > in->x + in->w) w = in->x + in->w - x;
    if (y + h > in->y + in->h) h = in->y + in->h - y;
    if (w <= 0 || h <= 0 || nHots >= 500) return;
    k->part = part;
    k->act = act;
    k->arg = arg;
    k->r.x = x;
    k->r.y = y;
    k->r.w = w;
    k->r.h = h;
    nHots++;
}

static void hots_forget(LONG part)
{
    LONG i, n = 0;
    for (i = 0; i < nHots; i++)
        if (hots[i].part != part) hots[n++] = hots[i];
    nHots = n;
}

static struct Hot *hot_at(LONG x, LONG y)
{
    LONG i;
    for (i = nHots - 1; i >= 0; i--) /* the last one lies on top */
        if (x >= hots[i].r.x && x < hots[i].r.x + hots[i].r.w && y >= hots[i].r.y && y < hots[i].r.y + hots[i].r.h) return &hots[i];
    return NULL;
}

static BOOL hovered(LONG act, LONG arg)
{
    return (BOOL)(hoverAct == act && hoverArg == arg);
}

/* ---- covers ----
 * They are kept in memory as long as there is room in this table. If one is missing while drawing, an empty tile is drawn and
 * the cover is requested; when it arrives, the page is drawn again. */
#define THUMBS 200
enum { TH_FREE, TH_WANTED, TH_LOADING, TH_READY, TH_FAILED };
static struct Thumb { ULONG hash; LONG state, used, failed; struct Picture *m; char path[230]; } *thumbs;
static LONG paintCount;                     /* to recognize the covers that are visible now */
static LONG loadingCount;
static LONG coverBytes, coverMax;           /* memory used by the covers, and the limit */
#define COVER_AGAIN 60                      /* seconds until a cover that could not be loaded is tried again */

static void cover_free(struct Thumb *t)
{
    if (t->m) coverBytes -= t->m->w * t->m->h * 3;
    image_free(t->m);
    t->m = NULL;
    t->state = TH_FREE;
}

/* keeps the memory for the covers below the limit: those not used for the longest time go first, visible ones stay */
static void covers_limit(void)
{
    while (coverBytes > coverMax) {
        LONG k, old = -1;
        for (k = 0; k < THUMBS; k++)
            if (thumbs[k].state == TH_READY && thumbs[k].used < paintCount - 1 && (old < 0 || thumbs[k].used < thumbs[old].used)) old = k;
        if (old < 0) return;
        cover_free(&thumbs[old]);
    }
}

void skin_retry(void)
{
    LONG k;
    for (k = 0; k < THUMBS && thumbs; k++)
        if (thumbs[k].state == TH_FAILED) thumbs[k].state = TH_FREE;
}

static struct Picture *cover(struct Item *i, LONG w, LONG h)
{
    char p[230], *s;
    ULONG hash = 5381;
    LONG k, best = -1;
    if (!i->imageId[0] || !thumbs) return NULL;
    fmt(p, sizeof p, "/Items/%s/Images/Primary?maxWidth=%ld&maxHeight=%ld&format=jpg&quality=90&tag=%s", i->imageId, w, h, i->imageTag);
    for (s = p; *s; s++) hash = hash * 33 + (UBYTE)*s;
    for (k = 0; k < THUMBS; k++) {
        struct Thumb *t = &thumbs[k];
        if (t->state != TH_FREE && t->hash == hash && !strcmp(t->path, p)) {
            t->used = paintCount;
            if (t->state == TH_FAILED && now_seconds() - t->failed > COVER_AGAIN) t->state = TH_WANTED;
            return t->m;
        }
        /* the best place for a new one: free, or not used for the longest time */
        if (t->state != TH_LOADING && (best < 0 || (t->state == TH_FREE && thumbs[best].state != TH_FREE) ||
                                       (thumbs[best].state != TH_FREE && t->used < thumbs[best].used)))
            best = k;
    }
    if (best < 0 || (thumbs[best].state != TH_FREE && thumbs[best].used >= paintCount - 1)) return NULL; /* everything is needed */
    cover_free(&thumbs[best]);
    thumbs[best].hash = hash;
    thumbs[best].state = TH_WANTED;
    thumbs[best].used = paintCount;
    scopy(thumbs[best].path, p, sizeof thumbs[best].path);
    return NULL;
}

/* requests missing covers, two at a time, and only those that are still visible */
static void covers_request(void)
{
    LONG k;
    for (k = 0; k < THUMBS && thumbs; k++) {
        struct Thumb *t = &thumbs[k];
        if (t->state != TH_WANTED) continue;
        if (t->used < paintCount - 8) t->state = TH_FREE;
        else if (loadingCount < 2) {
            if (!request_image(t->path)) { /* no memory at the moment */
                t->state = TH_FREE;
                return;
            }
            t->state = TH_LOADING;
            loadingCount++;
        }
    }
}

void skin_image(const char *p, struct Picture *m)
{
    LONG k;
    loadingCount--;
    for (k = 0; k < THUMBS && thumbs; k++)
        if (thumbs[k].state == TH_LOADING && !strcmp(thumbs[k].path, p)) {
            thumbs[k].state = m ? TH_READY : TH_FAILED;
            thumbs[k].failed = now_seconds();
            thumbs[k].m = m;
            if (m) coverBytes += m->w * m->h * 3;
            m = NULL;
            covers_limit();
            dirty |= SK_CONTENT | SK_DETAIL | SK_PLAYER;
            break;
        }
    image_free(m);
    covers_request();
}

/* ---- small helpers for drawing ---- */

/* the texts of the classic buttons contain an underscore before the shortcut key */
static const char *plain(int id)
{
    static char b[4][60];
    static LONG n;
    const char *s = T(id);
    char *d = b[n = (n + 1) & 3], *r = d;
    for (; *s && d < r + 58; s++)
        if (*s != '_') *d++ = *s;
    *d = 0;
    return r;
}

static LONG text_w(LONG font, const char *t)
{
    return strlen(t) * gfx_font_w(font);
}

static LONG type_icon(struct Item *i)
{
    switch (i->type) {
    case IT_MOVIE: case IT_VIDEO: return IC_FILM;
    case IT_SERIES: case IT_SEASON: case IT_EPISODE: return IC_TV;
    case IT_ARTIST: return IC_USER;
    case IT_ALBUM: return IC_DISC;
    case IT_AUDIO: return IC_NOTE;
    case IT_PHOTO: return IC_PHOTO;
    case IT_MORE: return IC_MORE;
    case IT_VIEW:
        if (ieq(i->collection, "movies")) return IC_FILM;
        if (ieq(i->collection, "tvshows")) return IC_TV;
        if (ieq(i->collection, "music")) return IC_NOTE;
        if (ieq(i->collection, "homevideos")) return IC_PHOTO;
    }
    return IC_FOLDER;
}

/* a button with icon and text; returns its width */
static LONG button(LONG part, const struct Rect *in, LONG x, LONG y, LONG gadget, LONG icon, const char *t, BOOL strong)
{
    LONG h = P(28), w = P(10) + ICON + (t ? P(7) + text_w(FONT_NORMAL, t) : 0) + P(10);
    BOOL o = gadOff[gadget], hov = (BOOL)(!o && hovered(H_BUTTON, gadget));
    Colour bg = strong && !o ? C.accent : C.tile, fg = o ? C.line : strong ? C.onAccent : C.text;
    if (hov) bg = gfx_mix(bg, 0xFFFFFF, 40);
    gfx_box(x, y, w, h, P(6), bg);
    gfx_icon(icon, ICON, x + P(10), y + (h - ICON) / 2, fg);
    if (t) gfx_text(FONT_NORMAL, x + P(17) + ICON, y + (h - gfx_font_h(FONT_NORMAL)) / 2, t, -1, fg);
    if (!o) hot(part, H_BUTTON, gadget, x, y, w, h, in);
    return w;
}

/* ---- division of the window ---- */
static void set(struct Rect *r, LONG x, LONG y, LONG w, LONG h)
{
    r->x = x;
    r->y = y;
    r->w = w < 0 ? 0 : w;
    r->h = h < 0 ? 0 : h;
}

static void divide(void)
{
    LONG w = width, h = height, top, bottom, sw = w >= P(720) ? P(178) : 0, dw = w >= P(880) ? P(268) : 0;
    set(&head, 0, 0, w, P(54));
    set(&path, 0, head.h, w, P(30));
    set(&stat, 0, h - P(23), w, P(23));
    set(&play, 0, stat.y - (now.active ? P(76) : 0), w, now.active ? P(76) : 0);
    top = path.y + path.h;
    bottom = play.y;
    set(&side, 0, top, sw, bottom - top);
    set(&det, w - dw, top, dw, bottom - top);
    set(&cont, sw, top, w - sw - dw, bottom - top);
}

/* ---- where is which entry? ----
 * Normal pages are one grid of covers, or a table if they contain songs. The start page consists of shelves: each list has a
 * heading and one line that can be moved sideways. All positions are relative to the beginning of the page. */
#define PAD  P(16)
#define GAP  P(14)
#define SHELF_TITLE P(34)

static BOOL is_table(struct Page *p)
{
    return (BOOL)(!p->home && p->lists && p->lists->first && p->lists->first->type == IT_AUDIO);
}

/* size of the pictures in a list: posters are high, episodes are wide, records and photos square */
static void picture_size(struct ItemList *l, LONG *w, LONG *h)
{
    struct Item *i = l->first;
    LONG n, t = IT_FOLDER;
    for (n = 0; i && n < 12; i = i->next, n++) { /* a mixture gets the shape of the films */
        if (i->type == IT_MOVIE || i->type == IT_SERIES || i->type == IT_SEASON) {
            t = IT_MOVIE;
            break;
        }
        if (i->type == IT_EPISODE || i->type == IT_VIEW || i->type == IT_VIDEO) t = i->type;
    }
    *w = t == IT_MOVIE ? P(116) : t == IT_FOLDER ? P(132) : P(192);
    *h = t == IT_MOVIE ? P(174) : t == IT_FOLDER ? P(132) : P(108);
}

static LONG label_h(void)
{
    return P(6) + gfx_font_h(FONT_NORMAL) + gfx_font_h(FONT_SMALL);
}

static LONG row_h(void)
{
    return gfx_font_h(FONT_NORMAL) + P(11);
}

struct Grid { LONG iw, ih, cols, cw, ch; };

static void grid_of(struct ItemList *l, struct Grid *g)
{
    LONG room = cont.w - 2 * PAD - P(6);
    picture_size(l, &g->iw, &g->ih);
    g->cols = (room + GAP) / (g->iw + GAP);
    if (g->cols < 1) g->cols = 1;
    if (page && (page->home || page->loaded >= g->cols)) { /* the pictures grow until the line is full */
        LONG w = (room + GAP) / g->cols - GAP;
        g->ih = g->ih * w / g->iw;
        g->iw = w;
    }
    g->cw = g->iw + GAP;
    g->ch = g->ih + label_h() + GAP;
}

/* finds the list that contains entry n; returns its number in this list */
static LONG in_list(LONG n, struct ItemList **l)
{
    for (*l = page ? page->lists : NULL; *l && n >= (*l)->count; *l = (*l)->next) n -= (*l)->count;
    return n;
}

static BOOL place(LONG n, struct Rect *r)
{
    struct ItemList *l, *k;
    struct Grid g;
    LONG i = in_list(n, &l), y = PAD;
    if (!l) return FALSE;
    if (is_table(page)) {
        set(r, PAD, P(8) + n * row_h(), cont.w - 2 * PAD - P(6), row_h());
        return TRUE;
    }
    if (page->home) {
        for (k = page->lists; k != l; k = k->next) {
            grid_of(k, &g);
            y += SHELF_TITLE + g.ch;
        }
        grid_of(l, &g);
        set(r, PAD + (i - l->scroll) * g.cw, y + SHELF_TITLE, g.iw, g.ih + label_h());
        return TRUE;
    }
    grid_of(page->lists, &g);
    set(r, PAD + n % g.cols * g.cw, y + n / g.cols * g.ch, g.iw, g.ih + label_h());
    return TRUE;
}

static void measure(void)
{
    struct Rect r;
    struct Item *i;
    contentH = 0;
    if (page && page->loaded > 0) {
        LONG n = page->loaded - 1;
        if ((i = page_item(page, n + 1))) n++; /* the entry "More ..." is not counted in "loaded" */
        if (place(n, &r)) contentH = r.y + r.h + PAD;
    }
}

static LONG scroll_max(void)
{
    return contentH > cont.h ? contentH - cont.h : 0;
}

/* ---- head: logo, animations, search field ---- */
static void paint_scroller(LONG x0, LONG x1)
{
    char t[300], b[200];
    LONG n, z = large ? 3 : 2, x, k, total, amp = head.h / 2 - 4 * z - P(3);
    item_info(now.cur, b, sizeof b);
    fmt(t, sizeof t, "%s  *  %s%s%s", T(now.paused ? S_PAUSE : S_NOWPLAYING), now.cur->name, b[0] ? "  -  " : "", b);
    n = strlen(t);
    total = n * 8 * z + (x1 - x0);
    for (x = x0; x < x1; x += z) { /* column by column, each one a little higher or lower than the one before */
        LONG at = ((x - x0 + frame * 2 + total - (x1 - x0) / 2) % total) / z;
        LONG y = head.h / 2 - 4 * z + ((sinus[(x + frame * 5) & 255] * amp) >> 14);
        LONG fade = x - x0 < 32 ? (x - x0) * 8 : x1 - x < 32 ? (x1 - x) * 8 : 256;
        if (at < n * 8)
            for (k = 0; k < 8; k++)
                if (gfx_pixel_at(t, n, at, k)) gfx_shade(x, y + k * z, z, z, copper(x / 3 + k * 6 + frame * 2), fade);
    }
}

static void paint_head(void)
{
    LONG i, k, z = large ? 4 : 3, lx = P(16), ly = (head.h - 8 * z) / 2, sw = P(236), sx = head.w - sw - P(14), t = cfg.effects ? frame : 0;
    Colour rows[40];
    char b[130];
    gfx_clip(head.x, head.y, head.w, head.h);
    gfx_gradient(0, 0, head.w, head.h, gfx_mix(C.bg, C.bg & 0x800000 ? 0xFFFFFF : 0, 70), C.panel);
    if (cfg.effects) {
        for (i = 0; i < 70; i++) { /* three layers of stars; the near ones are faster and brighter */
            LONG layer = i % 3 + 1, x = (i * 7919 % 4093 * 13 - t * layer / 2) % (head.w + 1), y = i * 104729 % 997 % head.h;
            if (x < 0) x += head.w + 1;
            gfx_shade(x, y, layer == 3 ? 2 : 1, 1, C.text, 50 + layer * 45);
        }
        if ((page && page->loading) || loadingCount > 0) /* copper bars as long as something is being loaded */
            for (i = 0; i < 3; i++) {
                LONG bh = P(11), y = head.h / 2 - bh / 2 + ((sinus[(t * 6 + i * 28) & 255] * (head.h / 2 - bh / 2)) >> 14);
                for (k = 0; k < bh; k++) {
                    LONG light = 256 - (k * 2 > bh ? k * 2 - bh : bh - k * 2) * 200 / bh;
                    gfx_fill(0, y + k, head.w, 1, gfx_mix(C.bg, copper(i * 85 + t), light * 3 / 4));
                }
            }
    }
    for (i = 0; i < 8 * z; i++) rows[i] = gfx_mix(C.bg, 0, 160);
    gfx_pixels(lx + z / 2 + 1, ly + z / 2 + 1, z, "ZEMBY", rows); /* shadow */
    for (i = 0; i < 8 * z; i++) rows[i] = copper(i * 5 - t * 2);
    gfx_pixels(lx, ly, z, "ZEMBY", rows);
    lx += 40 * z + P(18); /* five letters of eight pixels */
    if (now.active && now.cur && cfg.effects && now.music) paint_scroller(lx, sx - P(12));
    else if (sx - lx > 160) {
        for (i = 0; i < 8; i++) rows[i] = C.dim;
        gfx_pixels(lx, ly + 8 * z - 8, 1, "THE EMBY CLIENT", rows);
    }
    /* the search field looks like a command line */
    k = P(30);
    gfx_box(sx, (head.h - k) / 2, sw, k, P(6), typing ? C.tile : gfx_mix(C.panel, C.tile, 170));
    gfx_frame(sx, (head.h - k) / 2, sw, k, P(6), 1, typing ? C.accent : hovered(H_SEARCH, 0) ? C.dim : C.line);
    i = (head.h - gfx_font_h(FONT_NORMAL)) / 2;
    gfx_text(FONT_NORMAL, sx + P(10), i, "zemby>", -1, C.accent);
    lx = sx + P(10) + 7 * gfx_font_w(FONT_NORMAL);
    if (typing || query[0]) {
        LONG max = (sx + sw - P(12) - lx) / gfx_font_w(FONT_NORMAL) - 1, n = strlen(query);
        scopy(b, n > max ? query + n - max : query, sizeof b);
        gfx_text(FONT_NORMAL, lx, i, b, -1, C.text);
        if (typing && (frame / 12 & 1) == 0) gfx_fill(lx + text_w(FONT_NORMAL, b), i, gfx_font_w(FONT_NORMAL), gfx_font_h(FONT_NORMAL), C.accent);
    } else {
        fmt(b, sizeof b, "%s", plain(S_PROMPT));
        gfx_text(FONT_NORMAL, lx, i, b, -1, C.dim);
        gfx_text(FONT_NORMAL, sx + sw - P(10) - 3 * gfx_font_w(FONT_NORMAL), i, "[/]", -1, C.line);
    }
    hot(SK_HEAD, H_SEARCH, 0, sx, 0, sw, head.h, &head);
    hot(SK_HEAD, H_BUTTON, G_HOME, 0, 0, P(16) + 40 * z, head.h, &head);
}

/* ---- path: like a path name of AmigaDOS ---- */
static void paint_path(void)
{
    struct Page *p, *stack[12];
    LONG n = 0, x = P(12), y = path.y + (path.h - gfx_font_h(FONT_NORMAL)) / 2, fw = gfx_font_w(FONT_NORMAL), end;
    char b[80];
    BOOL can = (BOOL)!gadOff[G_BACK];
    gfx_clip(path.x, path.y, path.w, path.h);
    gfx_fill(path.x, path.y, path.w, path.h, C.panel);
    gfx_fill(path.x, path.y + path.h - 1, path.w, 1, C.line);
    b[0] = 0;
    if (page && page->loaded) {
        if (page->total > page->loaded) fmt(b, sizeof b, "%ld/%ld", page->loaded, page->total);
        else fmt(b, sizeof b, "%ld", page->loaded);
    }
    end = path.w - P(16) - text_w(FONT_NORMAL, b);
    gfx_text(FONT_NORMAL, end, y, b, -1, C.dim);
    gfx_icon(IC_BACK, ICON, x, path.y + (path.h - ICON) / 2, can ? hovered(H_BUTTON, G_BACK) ? C.accent : C.text : C.line);
    if (can) hot(SK_PATH, H_BUTTON, G_BACK, 0, path.y, P(40), path.h, &path);
    x += ICON + P(12);
    gfx_text(FONT_NORMAL, x, y, "Emby:", -1, C.accent);
    x += 5 * fw;
    for (p = page; p && n < 12; p = p->up)
        if (!p->home) stack[n++] = p;
    while (n-- > 0 && x < end - 4 * fw) {
        LONG w = text_w(FONT_NORMAL, stack[n]->title);
        if (w > end - x - 2 * fw) w = end - x - 2 * fw;
        gfx_text_fit(FONT_NORMAL, x, y, w, stack[n]->title, n ? C.dim : C.text);
        x += w;
        if (n) gfx_text(FONT_NORMAL, x, y, "/", 1, C.line);
        x += fw;
    }
}

/* ---- side bar ---- */
static struct Page *home_page(void)
{
    struct Page *p;
    for (p = page; p && !p->home; p = p->up) ;
    return p;
}

/* entry n: 0 = start page, then the three queries and the libraries */
static struct Item *side_item(LONG n)
{
    struct Page *h = home_page();
    struct ItemList *l;
    struct Item *i;
    if (!h || n < 1) return NULL;
    n--;
    for (i = h->queries ? h->queries->first : NULL; i; i = i->next)
        if (n-- == 0) return i;
    for (l = h->lists; l; l = l->next)
        if (l->order == 3)
            for (i = l->first; i; i = i->next)
                if (n-- == 0) return i;
    return NULL;
}

static void paint_side(void)
{
    struct Page *h = home_page(), *p;
    struct Item *i;
    LONG n, y = side.y + P(10), rh = P(32);
    char b[16], t[130];
    if (!side.w) return;
    gfx_clip(side.x, side.y, side.w, side.h);
    gfx_fill(side.x, side.y, side.w, side.h, C.panel);
    gfx_fill(side.x + side.w - 1, side.y, 1, side.h, C.line);
    for (p = page; p && p->up && !p->up->home; p = p->up) ; /* the page directly above the start page */
    for (n = 0; h && n < 40; n++) {
        BOOL on;
        LONG icon;
        const char *title;
        i = side_item(n);
        if (n && !i) break;
        title = n ? i->name : plain(S_HOME);
        icon = !n ? IC_HOME : n == 1 ? IC_CLOCK : n == 2 ? IC_NEXT : n == 3 ? IC_STAR : type_icon(i);
        on = (BOOL)(n ? p && !p->home && !strcmp(p->title, title) : page->home);
        if (n == 4) {
            gfx_fill(side.x + P(14), y + P(6), side.w - P(28), 1, C.line);
            y += P(13);
        }
        if (on || hovered(H_SIDE, n)) gfx_box(side.x + P(8), y, side.w - P(17), rh - P(2), P(6), on ? C.tile : gfx_mix(C.panel, C.tile, 110));
        if (on) gfx_box(side.x + P(8), y + P(6), P(3), rh - P(14), 1, C.accent);
        gfx_icon(icon, ICON, side.x + P(20), y + (rh - P(2) - ICON) / 2, on ? C.accent : C.dim);
        gfx_text_fit(FONT_NORMAL, side.x + P(29) + ICON, y + (rh - P(2) - gfx_font_h(FONT_NORMAL)) / 2, side.w - P(58) - ICON, title,
                     on ? C.text : gfx_mix(C.dim, C.text, 128));
        if (n < 10) { /* the number is the key for this entry */
            fmt(b, sizeof b, "%ld", n);
            gfx_text(FONT_SMALL, side.x + side.w - P(22), y + (rh - P(2) - gfx_font_h(FONT_SMALL)) / 2, b, -1, gfx_mix(C.line, C.dim, 100));
        }
        hot(SK_SIDE, H_SIDE, n, side.x, y, side.w - 1, rh, &side);
        y += rh;
    }
    if (downloads_state(t, sizeof t) >= 0 && y + P(96) < side.y + side.h) { /* what is being downloaded, and a button to cancel it */
        LONG p = downloads_state(t, sizeof t), bx = side.x + P(12), bw = side.w - P(25), by = side.y + side.h - P(86);
        BOOL hov = hovered(H_BUTTON, G_ABORT);
        gfx_box(bx, by, bw, P(52), P(6), C.tile);
        gfx_icon(IC_LOAD, 16, bx + P(8), by + P(7), C.accent);
        fmt(b, sizeof b, "%ld %%", p);
        gfx_text(FONT_SMALL, bx + P(30), by + P(8), b, -1, C.text);
        gfx_icon(IC_CLOSE, 16, bx + bw - P(24), by + P(7), hov ? C.accent : C.dim);
        hot(SK_SIDE, H_BUTTON, G_ABORT, bx + bw - P(30), by, P(30), P(28), &side);
        gfx_text_fit(FONT_SMALL, bx + P(8), by + P(26), bw - P(16), t, C.dim);
        gfx_fill(bx + P(8), by + P(44), bw - P(16), P(3), C.line);
        gfx_fill(bx + P(8), by + P(44), (bw - P(16)) * p / 100, P(3), C.accent);
    }
    if (serverName[0] && y + P(40) < side.y + side.h) {
        gfx_box(side.x + P(16), side.y + side.h - P(20), P(7), P(7), P(3), C.second);
        gfx_text_fit(FONT_SMALL, side.x + P(29), side.y + side.h - P(17) - gfx_font_h(FONT_SMALL) / 2, side.w - P(40), serverName, C.dim);
    }
}

/* ---- content ---- */

/* an empty cover: gradient and icon */
static void paint_empty(struct Item *i, LONG x, LONG y, LONG w, LONG h)
{
    gfx_gradient(x, y, w, h, C.tile, gfx_mix(C.tile, copper((LONG)(UBYTE)i->name[0] * 11), 70));
    gfx_icon(type_icon(i), 48, x + (w - 48) / 2, y + (h - 48) / 2, gfx_mix(C.tile, C.text, 90));
}

/* a badge in the upper right corner of a cover */
static void paint_badge(struct Item *i, LONG x, LONG y)
{
    char b[12];
    LONG s = P(20), w = s;
    if (i->type == IT_AUDIO || i->type == IT_ALBUM || i->type == IT_ARTIST) return;
    if (i->played) {
        gfx_box(x - s, y, s, s, s / 2, C.accent);
        gfx_icon(IC_CHECK, 16, x - s + (s - 16) / 2, y + (s - 16) / 2, C.onAccent);
    } else if (i->unplayed > 0) {
        fmt(b, sizeof b, "%ld", i->unplayed);
        w = text_w(FONT_SMALL, b) + P(10);
        if (w < s) w = s;
        gfx_box(x - w, y, w, s, s / 2, C.second);
        gfx_text(FONT_SMALL, x - w + (w - text_w(FONT_SMALL, b)) / 2, y + (s - gfx_font_h(FONT_SMALL)) / 2, b, -1, C.bg);
    }
}

static void paint_tile(struct Item *i, LONG n, const struct Rect *r, LONG iw, LONG ih)
{
    struct Picture *m = i->type == IT_MORE ? NULL : cover(i, iw, ih);
    BOOL sel = (BOOL)(n == page->sel);
    LONG x = r->x, y = r->y, rad = P(7);
    char b[220];
    if (sel) gfx_box(x - P(5), y - P(5), r->w + P(10), r->h + P(9), P(10), C.tile);
    else if (hovered(H_ITEM, n)) gfx_box(x - P(5), y - P(5), r->w + P(10), r->h + P(9), P(10), gfx_mix(C.bg, C.tile, 130));
    if (m) {
        if (m->w < iw - 1 || m->h < ih - 1) gfx_fill(x, y, iw, ih, gfx_mix(C.bg, 0, 90)); /* a picture with another shape */
        gfx_picture(m, x + (iw - m->w) / 2, y + (ih - m->h) / 2);
    } else
        paint_empty(i, x, y, iw, ih);
    if (i->posMs > 0 && i->runMs > 100) {
        gfx_shade(x, y + ih - P(5), iw, P(5), 0, 170);
        gfx_fill(x, y + ih - P(5), iw * (i->posMs / 100) / (i->runMs / 100), P(5), C.accent);
    }
    gfx_corners(x, y, iw, ih, rad, sel ? C.tile : hovered(H_ITEM, n) ? gfx_mix(C.bg, C.tile, 130) : C.bg);
    if (sel) gfx_frame(x - P(2), y - P(2), iw + P(4), ih + P(4), rad + P(2), P(2), C.accent);
    paint_badge(i, x + iw - P(5), y + P(5));
    y += ih + P(6);
    item_name(i, b, sizeof b);
    gfx_text_fit(FONT_NORMAL, x, y, iw, b, sel ? C.text : gfx_mix(C.dim, C.text, 190));
    item_info(i, b, sizeof b);
    gfx_text_fit(FONT_SMALL, x, y + gfx_font_h(FONT_NORMAL), iw, b, C.dim);
}

static void paint_row(struct Item *i, LONG n, const struct Rect *r)
{
    BOOL sel = (BOOL)(n == page->sel), plays = (BOOL)(now.active && now.cur && !strcmp(now.cur->id, i->id));
    LONG x = r->x + P(10), y = r->y + (r->h - gfx_font_h(FONT_NORMAL)) / 2, w = r->w - P(20), tw = 8 * gfx_font_w(FONT_NORMAL), k;
    Colour c = plays ? C.accent : sel ? C.text : gfx_mix(C.dim, C.text, 190);
    char b[40];
    if (sel || hovered(H_ITEM, n)) gfx_box(r->x, r->y + 1, r->w, r->h - 2, P(6), sel ? C.tile : gfx_mix(C.bg, C.tile, 110));
    if (sel) gfx_box(r->x, r->y + P(6), P(3), r->h - P(12), 1, C.accent);
    if (plays) /* a small equalizer instead of the number */
        for (k = 0; k < 4; k++) {
            LONG h = P(3) + (((sinus[(frame * 9 + k * 70) & 255] + 16384) * P(10)) >> 15);
            gfx_fill(x + k * P(5), r->y + r->h - P(8) - h, P(4), h, copper(k * 30 + 60));
        }
    else if (i->index > 0) {
        fmt(b, sizeof b, "%02ld", i->index);
        gfx_text(FONT_NORMAL, x, y, b, -1, C.dim);
    }
    x += P(34);
    w -= P(34) + tw;
    gfx_text_fit(FONT_NORMAL, x, y, w * 6 / 10 - P(8), i->name, c);
    gfx_text_fit(FONT_NORMAL, x + w * 6 / 10, y, w * 4 / 10 - P(8), i->artist, C.dim);
    if (i->runMs > 0) {
        fmt_time(b, i->runMs);
        gfx_text(FONT_NORMAL, r->x + r->w - P(10) - text_w(FONT_NORMAL, b), y, b, -1, C.dim);
    }
}

static void paint_failure(void)
{
    LONG w = cont.w - 2 * PAD, h = P(118), x = cont.x + PAD, y = cont.y + PAD, k;
    Colour rows[8];
    char b[60];
    BOOL light = (BOOL)(!cfg.effects || (frame / 14 & 1) == 0);
    gfx_box(x, y, w, h, P(4), 0);
    if (light) gfx_frame(x + P(4), y + P(4), w - P(8), h - P(8), P(2), P(4), C.fail);
    for (k = 0; k < 8; k++) rows[k] = C.fail;
    scopy(b, T(S_FAILURE), sizeof b);
    if (strlen(b) * 8 > w - P(40)) b[(w - P(40)) / 8] = 0;
    gfx_pixels(x + (w - strlen(b) * 8) / 2, y + P(20), 1, b, rows);
    gfx_text_wrap(FONT_NORMAL, x + P(20), y + P(38), w - P(40), y + h - P(28), failText, 0xFFFFFF);
    fmt(b, sizeof b, "ZEmby Meditation #%08lx.%08lx", 0x80000000UL + failCode, (ULONG)now.cur);
    gfx_pixels(x + (w - strlen(b) * 8) / 2, y + h - P(22), 1, b, rows);
    hot(SK_CONTENT, H_FAIL, 0, x, y, w, h, &cont);
}

static void paint_content(void)
{
    struct ItemList *l;
    struct Item *i;
    struct Rect r;
    struct Grid g;
    LONG n = 0;
    gfx_clip(cont.x, cont.y, cont.w, cont.h);
    gfx_fill(cont.x, cont.y, cont.w, cont.h, C.bg);
    measure();
    if (page && page->home) { /* headings of the shelves */
        LONG y = cont.y + PAD - shown;
        for (l = page->lists; l; l = l->next) {
            LONG x = cont.x + PAD, e = cont.x + cont.w - PAD - P(4) - ICON;
            grid_of(l, &g);
            if (l->scroll > l->count - g.cols) l->scroll = l->count > g.cols ? l->count - g.cols : 0; /* no gap at the right */
            if (l->title) gfx_text(FONT_TITLE, x, y, l->title, -1, C.text);
            if (l->count > g.cols) {
                BOOL more = (BOOL)(l->scroll + g.cols < l->count);
                gfx_text(FONT_TITLE, e, y - P(2), ">", 1, more ? hovered(H_SHELF, l->order + 8) ? C.accent : C.text : C.line);
                gfx_text(FONT_TITLE, e - P(26), y - P(2), "<", 1, l->scroll ? hovered(H_SHELF, l->order) ? C.accent : C.text : C.line);
                hot(SK_CONTENT, H_SHELF, l->order + 8, e - P(6), y - P(4), P(26), P(30), &cont);
                hot(SK_CONTENT, H_SHELF, l->order, e - P(32), y - P(4), P(26), P(30), &cont);
            }
            y += SHELF_TITLE + g.ch;
        }
    }
    for (l = page ? page->lists : NULL; l; l = l->next)
        for (i = l->first; i; i = i->next, n++) {
            if (!place(n, &r)) continue;
            r.x += cont.x;
            r.y += cont.y - shown;
            if (r.y > cont.y + cont.h + P(6) || r.y + r.h < cont.y - P(6) || r.x < cont.x || r.x + r.w > cont.x + cont.w) continue;
            if (is_table(page) && i->type != IT_MORE) paint_row(i, n, &r);
            else if (is_table(page)) gfx_text(FONT_NORMAL, r.x + P(44), r.y + P(5), i->name, -1, C.accent);
            else {
                grid_of(page->home ? l : page->lists, &g);
                paint_tile(i, n, &r, g.iw, g.ih);
            }
            hot(SK_CONTENT, H_ITEM, n, r.x - P(5), r.y - P(5), r.w + P(10), r.h + P(10), &cont);
        }
    if (page && !page->loaded && !page->loading) {
        const char *t = T(S_EMPTY);
        gfx_icon(IC_FOLDER, 48, cont.x + (cont.w - 48) / 2, cont.y + cont.h / 2 - P(50), C.line);
        gfx_text(FONT_NORMAL, cont.x + (cont.w - text_w(FONT_NORMAL, t)) / 2, cont.y + cont.h / 2 + P(12), t, -1, C.dim);
    }
    if (scroll_max() > 0) {
        LONG h = cont.h * cont.h / contentH, x = cont.x + cont.w - P(8);
        if (h < P(30)) h = P(30);
        gfx_box(x, cont.y + (cont.h - h) * shown / scroll_max(), P(5), h, P(2), dragging || hovered(H_SCROLL, 0) ? C.accent : C.line);
        hot(SK_CONTENT, H_SCROLL, 0, cont.x + cont.w - P(14), cont.y, P(14), cont.h, &cont);
    }
    if (failText[0]) paint_failure();
}

/* ---- details of the selected entry ---- */
static void paint_detail(void)
{
    struct Item *i = selected();
    struct Picture *m;
    LONG x = det.x + PAD, y = det.y + PAD, w = det.w - 2 * PAD, ph, bh = P(34), bottom = det.y + det.h - PAD, texts;
    char b[300], n[80], t[20];
    LONG k;
    if (!det.w) return;
    gfx_clip(det.x, det.y, det.w, det.h);
    gfx_fill(det.x, det.y, det.w, det.h, C.panel);
    gfx_fill(det.x, det.y, 1, det.h, C.line);
    if (!i || i->type == IT_MORE) return;
    texts = bottom - (gadOff[G_WATCHED] && gadOff[G_DOWNLOAD] ? 0 : bh) - (gadOff[G_PLAY] ? 0 : bh); /* the buttons at the bottom need their place */
    ph = det.h * 45 / 100;
    if (ph > P(300)) ph = P(300);
    m = cover(i, w, ph);
    if (m) {
        gfx_picture(m, x + (w - m->w) / 2, y);
        gfx_corners(x + (w - m->w) / 2, y, m->w, m->h, P(8), C.panel);
        y += m->h;
    } else {
        LONG e = w > ph ? ph : w * 2 / 3;
        paint_empty(i, x + (w - e) / 2, y, e, e);
        gfx_corners(x + (w - e) / 2, y, e, e, P(8), C.panel);
        y += e;
    }
    k = y + P(12) + 2 * gfx_font_h(FONT_TITLE);
    y = gfx_text_wrap(FONT_TITLE, x, y + P(12), w, k < texts ? k : texts, i->name, C.text) + P(3);
    b[0] = 0;
#define ADD(s) (b[0] ? sadd(b, "\n", sizeof b) : (void)0, sadd(b, s, sizeof b))
    if (i->type == IT_EPISODE) {
        if (i->sub[0]) ADD(i->sub);
        if (i->parentIndex >= 0 && i->index >= 0) {
            fmt(n, sizeof n, T(S_SEASON_EP), i->parentIndex, i->index);
            ADD(n);
        }
    }
    if (i->type == IT_AUDIO || i->type == IT_ALBUM) {
        if (i->artist[0]) ADD(i->artist);
        if (i->type == IT_AUDIO && i->sub[0]) ADD(i->sub);
    }
    n[0] = 0;
    if (i->year > 0) fmt(n, sizeof n, "%ld", i->year);
    if (i->runMs > 0) {
        if (n[0]) sadd(n, "  ", sizeof n);
        if (i->runMs >= 60000 && is_video(i)) fmt_add(n, sizeof n, T(S_MINUTES), (i->runMs + 30000) / 60000);
        else {
            fmt_time(t, i->runMs);
            sadd(n, t, sizeof n);
        }
    }
    if (i->played && i->type != IT_AUDIO) {
        if (n[0]) sadd(n, "  ", sizeof n);
        sadd(n, T(S_SEEN), sizeof n);
    }
    if (n[0]) ADD(n);
#undef ADD
    y = gfx_text_wrap(FONT_NORMAL, x, y, w, texts, b, C.second) + P(8);
    /* buttons at the bottom, the description gets what remains */
    if (!gadOff[G_WATCHED] || !gadOff[G_DOWNLOAD]) {
        LONG bw = 0;
        bottom -= bh;
        if (!gadOff[G_WATCHED]) bw = button(SK_DETAIL, &det, x, bottom + P(6), G_WATCHED, IC_CHECK, plain(i->played ? S_UNWATCHED : S_WATCHED), FALSE) + P(8);
        if (!gadOff[G_DOWNLOAD]) button(SK_DETAIL, &det, x + bw, bottom + P(6), G_DOWNLOAD, IC_LOAD, T(S_DOWNLOAD), FALSE);
    }
    if (!gadOff[G_PLAY]) {
        LONG bw;
        bottom -= bh;
        bw = button(SK_DETAIL, &det, x, bottom + P(6), G_PLAY, IC_PLAY, plain(S_PLAY), (BOOL)(i->posMs <= 0));
        if (!gadOff[G_RESUME]) {
            fmt_time(t, i->posMs);
            button(SK_DETAIL, &det, x + bw + P(8), bottom + P(6), G_RESUME, IC_CLOCK, t, TRUE);
        }
    }
    gfx_text_wrap(FONT_SMALL, x, y, w, bottom - P(4), i->overview, gfx_mix(C.dim, C.text, 100));
}

/* ---- spectrum ----
 * A Fourier transform of the 256 samples that are being played shows how loud the low and high tones are. It works with whole
 * numbers; "sinus" is the table of gfx.c. */
#define BANDS 18
#define LEDS  12
static LONG level[BANDS], peak[BANDS];

static void analyse(void)
{
    static const UBYTE edge[BANDS + 1] = {1, 2, 3, 4, 5, 6, 7, 9, 11, 14, 17, 21, 26, 33, 41, 52, 66, 86, 115};
    static WORD in[256];
    static LONG re[256], im[256];
    LONG i, k, j, step, half, b;
    BOOL ok = audio_samples(in, 256);
    for (i = 0; i < 256; i++) { /* sorted for the transform: the bits of the index are reversed */
        for (k = 0, j = i, b = 0; b < 8; b++, j >>= 1) k = k << 1 | (j & 1);
        re[k] = ok ? (in[i] * ((16384 - sinus[(i + 64) & 255]) >> 1)) >> 14 : 0; /* fades in and out at the edges */
        im[i] = 0;
    }
    for (half = 1, step = 128; ok && half < 256; half <<= 1, step >>= 1)
        for (j = 0; j < half; j++) {
            LONG c = sinus[(j * step + 64) & 255], s = -sinus[(j * step) & 255];
            for (i = j; i < 256; i += half * 2) {
                LONG a = re[i + half], d = im[i + half], tr, ti;
                tr = ((a >> 2) * c - (d >> 2) * s) >> 12;
                ti = ((a >> 2) * s + (d >> 2) * c) >> 12;
                re[i + half] = (re[i] - tr) >> 1;
                im[i + half] = (im[i] - ti) >> 1;
                re[i] = (re[i] + tr) >> 1;
                im[i] = (im[i] + ti) >> 1;
            }
        }
    for (b = 0; b < BANDS; b++) {
        LONG max = 0, v = 0;
        for (i = edge[b]; i < edge[b + 1]; i++) {
            LONG x = re[i] < 0 ? -re[i] : re[i], y = im[i] < 0 ? -im[i] : im[i], m = x > y ? x + y / 2 : y + x / 2;
            if (m > max) max = m;
        }
        max = max * (8 + b); /* high tones are always quieter */
        while (max >= 16) { /* logarithm: the ear hears it that way */
            max = max * 11 >> 4;
            v++;
        }
        v = v * 2 / 3;
        if (v > LEDS) v = LEDS;
        level[b] = v > level[b] ? v : level[b] > 0 ? level[b] - 1 : 0;
        if (level[b] >= peak[b]) peak[b] = level[b];
        else if ((frame & 3) == 0 && peak[b] > 0) peak[b]--;
    }
}

static void paint_spectrum(void)
{
    LONG b, k, bw = specRect.w / BANDS, sh = specRect.h / LEDS;
    if (!specRect.w) return;
    gfx_clip(specRect.x, specRect.y, specRect.w, specRect.h);
    gfx_fill(specRect.x, specRect.y, specRect.w, specRect.h, C.panel);
    for (b = 0; b < BANDS; b++)
        for (k = 0; k < LEDS; k++) {
            BOOL on = (BOOL)(k < level[b] || (k == peak[b] - 1 && peak[b] > 0));
            gfx_fill(specRect.x + b * bw, specRect.y + specRect.h - (k + 1) * sh, bw - 2, sh - 1, on ? copper(40 + k * 14) : C.tile);
        }
}

/* ---- player ---- */
static void paint_player(void)
{
    struct Item *i = now.cur;
    struct Picture *m;
    LONG x = P(14), y = play.y + P(16), ih = P(48), w, k, tx;
    LONG run, tw, ly;
    char a[20], b[20], t[260];
    LONG pos = seekItem == i ? seekMs : now.pos; /* while the bar is being moved, it follows the mouse */
    specRect.w = 0;
    if (!play.h || !i) return;
    gfx_clip(play.x, play.y, play.w, play.h);
    gfx_fill(play.x, play.y, play.w, play.h, C.panel);
    run = i->runMs / 1000;
    /* progress over the whole width */
    k = seekItem || hovered(H_SEEK, 0) ? P(6) : P(4);
    ly = play.y + P(4) - k / 2;
    gfx_fill(0, ly, play.w, k, C.line);
    if (run > 0) {
        w = play.w * (pos / 1000) / run;
        if (w > play.w) w = play.w;
        for (x = 0; x < w; x += 4) gfx_fill(x, ly, w - x < 4 ? w - x : 4, k, copper(x * 200 / play.w + 40));
        k = seekItem ? P(7) : P(5);
        gfx_box(w - k, play.y + P(4) - k, 2 * k, 2 * k, k, seekItem ? C.accent : C.text);
        if (!gadOff[G_PAUSE]) hot(SK_PLAYER, H_SEEK, 0, 0, play.y, play.w, P(14), &play);
    }
    x = P(14);
    if ((m = cover(i, P(80), ih))) {
        gfx_picture(m, x, y);
        gfx_corners(x, y, m->w, m->h, P(5), C.panel);
        x += m->w;
    } else {
        gfx_box(x, y, ih, ih, P(5), C.tile);
        gfx_icon(type_icon(i), ICON, x + (ih - ICON) / 2, y + (ih - ICON) / 2, C.dim);
        x += ih;
    }
    x += P(12);
    /* right: spectrum for music, a short text for films */
    k = play.w >= P(680) ? BANDS * P(9) : 0;
    w = play.w - P(14) - k;
    if (now.music && k) set(&specRect, w, y, k, ih / LEDS * LEDS);
    else if (k) {
        const char *s = T(now.transcoded ? S_TRANSCODED : S_DIRECT);
        gfx_text_wrap(FONT_SMALL, w, y + P(8), k, y + ih, s, C.dim);
    }
    /* the buttons left of it */
    tw = 4 * (P(20) + ICON) + 3 * P(6);
    w -= tw + P(18);
    tx = w;
    tx += button(SK_PLAYER, &play, tx, y + P(9), G_PREV, IC_PREV, NULL, FALSE) + P(6);
    tx += button(SK_PLAYER, &play, tx, y + P(9), G_PAUSE, now.paused ? IC_PLAY : IC_PAUSE, NULL, TRUE) + P(6);
    tx += button(SK_PLAYER, &play, tx, y + P(9), G_STOP, IC_STOP, NULL, FALSE) + P(6);
    button(SK_PLAYER, &play, tx, y + P(9), G_NEXT, IC_NEXT, NULL, FALSE);
    /* the rest is for the texts */
    w -= x + P(12);
    gfx_text_fit(FONT_NORMAL, x, y - P(2), w, i->name, C.text);
    t[0] = 0;
    if (i->type == IT_EPISODE && i->parentIndex >= 0) fmt(t, sizeof t, "%ldx%02ld ", i->parentIndex, i->index < 0 ? 0 : i->index);
    sadd(t, now.music && i->artist[0] ? i->artist : i->sub, sizeof t);
    if (!t[0] && i->year > 0) fmt(t, sizeof t, "%ld", i->year);
    gfx_text_fit(FONT_SMALL, x, y - P(1) + gfx_font_h(FONT_NORMAL), w, t, C.dim);
    fmt_time(a, pos);
    fmt_time(b, i->runMs);
    fmt(t, sizeof t, "%s / %s", a, b);
    gfx_text_fit(FONT_SMALL, x, y + ih - gfx_font_h(FONT_SMALL) + P(2), w, t, C.accent);
    if (now.music) {
        fmt(a, sizeof a, "VOL %ld", cfg.volume);
        if (w > text_w(FONT_SMALL, t) + 9 * gfx_font_w(FONT_SMALL))
            gfx_text(FONT_SMALL, x + text_w(FONT_SMALL, t) + 2 * gfx_font_w(FONT_SMALL), y + ih - gfx_font_h(FONT_SMALL) + P(2), a, -1, C.dim);
    }
    paint_spectrum();
}

/* ---- status line ---- */
static void paint_status(void)
{
    LONG y = stat.y + (stat.h - gfx_font_h(FONT_SMALL)) / 2, fw = gfx_font_w(FONT_SMALL), w, n;
    UWORD cpu = SysBase->AttnFlags;
    struct DateStamp d;
    char b[60];
    gfx_clip(stat.x, stat.y, stat.w, stat.h);
    gfx_fill(stat.x, stat.y, stat.w, stat.h, gfx_mix(C.panel, C.bg, 160));
    gfx_fill(stat.x, stat.y, stat.w, 1, C.line);
    DateStamp(&d);
    fmt(b, sizeof b, "68%s  ", cpu & 128 ? "060" : cpu & AFF_68040 ? "040" : cpu & AFF_68030 ? "030" : "020");
    fmt_add(b, sizeof b, T(S_FREE), AvailMem(MEMF_FAST) >> 20);
    fmt_add(b, sizeof b, "  %02ld:%02ld", d.ds_Minute / 60, d.ds_Minute % 60);
    w = stat.w - P(12) - strlen(b) * fw;
    gfx_text(FONT_SMALL, w, y, b, -1, C.dim);
    w -= P(40);
    gfx_text(FONT_SMALL, P(12), y, ">", 1, C.accent);
    gfx_text_fit(FONT_SMALL, P(12) + 2 * fw, y, w, statusText, C.text);
    n = strlen(statusText);
    if (n * fw < w && (typing || !cfg.effects || (frame / 14 & 1) == 0)) gfx_fill(P(12) + (n + 2) * fw + 1, y + 1, fw, gfx_font_h(FONT_SMALL) - 3, C.accent);
}

/* ---- interface to gui.c ---- */
void skin_open(LONG l)
{
    large = l;
    gfx_scale(l);
    thumbs = AllocVec(sizeof(struct Thumb) * THUMBS, MEMF_ANY | MEMF_CLEAR);
    coverMax = AvailMem(MEMF_ANY) / 8; /* the player needs memory, too */
    if (coverMax < 2 << 20) coverMax = 2 << 20;
    if (coverMax > 16 << 20) coverMax = 16 << 20;
    dirty = SK_ALL;
}

void skin_exit(void)
{
    LONG k;
    for (k = 0; k < THUMBS && thumbs; k++) image_free(thumbs[k].m);
    if (thumbs) FreeVec(thumbs);
    thumbs = NULL;
    gfx_exit();
}

void skin_dirty(LONG parts)
{
    dirty |= parts;
}

void skin_status(const char *t)
{
    scopy(statusText, t, sizeof statusText);
    dirty |= SK_STATUS;
    if (now.active) dirty |= SK_PLAYER;
}

void skin_failure(const char *t, LONG code)
{
    scopy(failText, t ? t : "", sizeof failText);
    failCode = code;
    idle = 0;
    dirty |= SK_CONTENT;
}

/* limits the target of scrolling to the page */
static void limit(void)
{
    if (!page) return;
    if (page->scroll > scroll_max()) page->scroll = scroll_max();
    if (page->scroll < 0) page->scroll = 0;
}

void skin_page(void)
{
    static ULONG last;
    measure();
    limit();
    if ((page ? page->number : 0) != last) { /* another page: appears at its old place at once */
        shown = page ? page->scroll : 0;
        failText[0] = 0;
        last = page ? page->number : 0;
    }
    dirty |= SK_ALL;
}

void skin_reveal(void)
{
    struct Rect r;
    struct ItemList *l;
    struct Grid g;
    LONG n;
    if (!page) return;
    n = in_list(page->sel, &l);
    if (l && page->home) { /* move the shelf */
        grid_of(l, &g);
        if (n < l->scroll) l->scroll = n;
        if (n >= l->scroll + g.cols) l->scroll = n - g.cols + 1;
    }
    if (place(page->sel, &r)) {
        LONG top = r.y - PAD - (page->home ? SHELF_TITLE : 0);
        measure();
        if (top < page->scroll) page->scroll = top;
        if (r.y + r.h + PAD > page->scroll + cont.h) page->scroll = r.y + r.h + PAD - cont.h;
        limit();
    }
    dirty |= SK_CONTENT | SK_DETAIL;
}

static void show_part(const struct Rect *r)
{
    if (r->w && r->h) gfx_show(win->RPort, win->BorderLeft, win->BorderTop, r->x, r->y, r->w, r->h);
}

void skin_paint(void)
{
    static BOOL wasActive;
    LONG w, h, d;
    if (!win) return;
    w = win->Width - win->BorderLeft - win->BorderRight;
    h = win->Height - win->BorderTop - win->BorderBottom;
    if (w != width || h != height || wasActive != now.active) {
        if (!gfx_size(w, h)) { /* tried again with the next drawing */
            width = height = 0;
            SetWindowTitles(win, T(S_E_MEMORY), (STRPTR)~0);
            return;
        }
        width = w;
        height = h;
        wasActive = now.active;
        divide();
        measure();
        limit();
        if (shown > scroll_max()) shown = scroll_max();
        dirty = SK_ALL;
    }
    if (!dirty) return;
    d = dirty;
    dirty = 0;
    paintCount++;
#define PART(bit, paint, rect) \
    if (d & (bit)) {           \
        hots_forget(bit);      \
        paint();               \
        show_part(&(rect));    \
    }
    PART(SK_HEAD, paint_head, head)
    PART(SK_PATH, paint_path, path)
    PART(SK_SIDE, paint_side, side)
    PART(SK_CONTENT, paint_content, cont)
    PART(SK_DETAIL, paint_detail, det)
    PART(SK_PLAYER, paint_player, play)
    PART(SK_STATUS, paint_status, stat)
#undef PART
    if ((d & SK_SPECTRUM) && !(d & SK_PLAYER) && play.h) {
        paint_spectrum();
        show_part(&specRect);
    }
    covers_request();
}

LONG skin_frame(void)
{
    BOOL film = (BOOL)(now.active && !now.music), music = (BOOL)(now.active && now.music && !now.paused), alive;
    if (!win) return 1000;
    frame++;
    idle++;
    /* Without any action the stars stop after half a minute; a player for films gets the whole computer. */
    alive = (BOOL)(cfg.effects && !film && (music || (idle < 750 && (win->Flags & WFLG_WINDOWACTIVE))));
    if (page && shown != page->scroll) {
        LONG d = page->scroll - shown;
        if (cfg.effects) d = d > 0 ? (d + 2) / 3 : (d - 2) / 3;
        shown += d;
        dirty |= SK_CONTENT;
    }
    if (alive) {
        dirty |= SK_HEAD;
        if (music) {
            analyse();
            dirty |= SK_SPECTRUM;
            if ((frame & 3) == 0 && page && is_table(page)) dirty |= SK_CONTENT; /* the small equalizer */
        }
        if (frame % 14 == 0) dirty |= SK_STATUS | (failText[0] ? SK_CONTENT : 0);
    } else if (typing)
        dirty |= SK_HEAD;
    if (!alive) dirty |= SK_STATUS; /* the clock */
    return alive || (page && shown != page->scroll) ? 40 : typing ? 250 : 1000;
}

BOOL skin_typing(void)
{
    return typing;
}

/* ---- keyboard ---- */

static LONG limited(LONG n, LONG min, LONG max)
{
    return n < min ? min : n > max ? max : n;
}

/* moves the selection by lines and columns */
static void move(LONG dx, LONG dy)
{
    struct ItemList *l, *k;
    struct Grid g;
    LONG n, i, start = 0;
    if (!page || !page->lists) return;
    n = in_list(page->sel, &l);
    if (!l) return;
    if (is_table(page)) {
        n = page->sel + dy + dx * 10;
    } else if (!page->home) {
        grid_of(page->lists, &g);
        n = page->sel + dx + dy * g.cols;
        if (dy > 0 && !page_item(page, n)) { /* the last line is shorter */
            for (i = page->sel; page_item(page, i + 1); i++) ;
            if (i / g.cols > page->sel / g.cols) n = i;
        }
    } else if (dx) {
        n += dx;
        if (n < 0 || n >= l->count) return;
        n = page->sel + dx;
    } else { /* to the shelf above or below, to the same column */
        LONG column;
        grid_of(l, &g); /* the shelf may have been moved away from the selected entry */
        column = limited(n - l->scroll, 0, g.cols - 1);
        for (k = page->lists; k && (dy > 0 ? k != l : k->next != l); k = k->next) start += k->count;
        if (dy < 0 && l == page->lists) return;
        if (dy > 0) {
            start += l->count;
            k = l->next;
        }
        if (!k) return;
        n = k->scroll + column;
        if (n >= k->count) n = k->count - 1;
        n += start;
    }
    if (n < 0) n = 0;
    while (n > 0 && !page_item(page, n)) n--;
    if (n != page->sel) select_line(n);
}

static void side_open(LONG n)
{
    struct Item *i = side_item(n);
    static struct Item copy;
    static char name[128], id[64], collection[64], where[700];
    if (!n) {
        action(G_HOME);
        return;
    }
    if (!i) return;
    /* back to the start page first; the entry itself belongs to it and stays valid, but let us be careful */
    scopy(name, i->name, sizeof name);
    scopy(id, i->id, sizeof id);
    scopy(collection, i->collection, sizeof collection);
    scopy(where, i->path, sizeof where);
    copy = *i;
    copy.name = name;
    copy.id = id;
    copy.collection = collection;
    copy.path = where;
    page_root();
    open_item(&copy);
}

static void scroll_by(LONG d)
{
    if (!page) return;
    page->scroll += d;
    limit();
    if (!cfg.effects) shown = page->scroll;
    dirty |= SK_CONTENT;
}

void skin_key(UWORD raw, char c, BOOL shift, BOOL repeat)
{
    LONG n = strlen(query);
    idle = 0;
    if (raw & 0x80) return; /* released */
    if (failText[0]) {
        skin_failure(NULL, 0);
        if (!typing) return;
    }
    if (typing && c) {
        dirty |= SK_HEAD;
        if (c == 13) {
            typing = FALSE;
            search_for(query);
        } else if (c == 27) {
            typing = FALSE;
            query[0] = 0;
        } else if (c == 8) {
            if (n) query[n - 1] = 0;
        } else if (((UBYTE)c >= 32 && (UBYTE)c < 127) || (UBYTE)c >= 160) {
            if (n < sizeof query - 1) {
                query[n] = c;
                query[n + 1] = 0;
            }
        }
        return;
    }
    switch (raw) {
    case 0x4C: move(0, shift ? -4 : -1); return;
    case 0x4D: move(0, shift ? 4 : 1); return;
    case 0x4E: move(1, 0); return;
    case 0x4F: move(-1, 0); return;
    case 0x7A: case 0x7B: /* mouse wheel; above the player it changes the volume */
        n = raw == 0x7A ? -1 : 1;
        if (now.active && now.music && mouseY >= play.y && mouseY < play.y + play.h) change_volume(-4 * n);
        else scroll_by(n * P(90));
        return;
    case 0x48: scroll_by(-cont.h * 3 / 4); return; /* page up, page down */
    case 0x49: scroll_by(cont.h * 3 / 4); return;
    }
    if (c >= 'A' && c <= 'Z') c += 32;
    if (repeat && c != '+' && c != '=' && c != '-') return; /* a key that is held down must not do the same again and again */
    switch (c) {
    case 13: open_item(selected()); break;
    case 8: case 27: action(G_BACK); break;
    case ' ': action(G_PAUSE); break;
    case '/': case 6: /* also Ctrl-F */
        typing = TRUE;
        query[0] = 0;
        dirty |= SK_HEAD;
        break;
    case 'p': action(G_PLAY); break;
    case 'c': action(G_RESUME); break;
    case 'w': action(G_WATCHED); break;
    case 's': action(G_STOP); break;
    case 'd': action(G_DOWNLOAD); break;
    case 'n': action(G_NEXT); break;
    case 'b': action(G_PREV); break;
    case '+': case '=': change_volume(4); break;
    case '-': change_volume(-4); break;
    case ',': play_seek(now.pos - 10000); break;
    case '.': play_seek(now.pos + 30000); break;
    case 't': /* next colour theme */
        cfg.theme = (cfg.theme + 1) % NTHEMES;
        settings_changed();
        dirty |= SK_ALL;
        break;
    default:
        if (c >= '0' && c <= '9') side_open(c - '0');
    }
}

/* ---- mouse ---- */
static void drag(LONG y)
{
    if (contentH <= cont.h || !page) return;
    page->scroll = (y - cont.y) * contentH / cont.h - cont.h / 2;
    limit();
    shown = page->scroll;
    dirty |= SK_CONTENT;
}

static LONG clock50(void)
{
    struct DateStamp d;
    DateStamp(&d);
    return (d.ds_Days & 255) * 4320000 + d.ds_Minute * 3000 + d.ds_Tick;
}

void skin_mouse(LONG x, LONG y, BOOL down, BOOL click)
{
    static LONG lastItem = -1, lastTime;
    struct Hot *k = hot_at(x, y), h;
    struct ItemList *l;
    mouseX = x;
    mouseY = y;
    if (click && !down && dragging) {
        dragging = FALSE;
        dirty |= SK_CONTENT;
    }
    if (dragging) {
        drag(y);
        return;
    }
    if (seekItem) { /* the progress bar: play on from there when the button is released */
        if (!now.active || now.cur != seekItem || !play.w) seekItem = NULL; /* the title has ended in the meantime */
        else {
            seekMs = seekItem->runMs / play.w * (x < 0 ? 0 : x > play.w ? play.w : x);
            if (click && !down) {
                seekItem = NULL;
                play_seek(seekMs);
            }
        }
        dirty |= SK_PLAYER;
        return;
    }
    if ((k ? k->act : H_NONE) != hoverAct || (k && k->arg != hoverArg)) { /* the mouse has reached something else */
        LONG i;
        for (i = 0; i < nHots; i++)
            if (hots[i].act == hoverAct && hots[i].arg == hoverArg) dirty |= hots[i].part;
        hoverAct = k ? k->act : H_NONE;
        hoverArg = k ? k->arg : 0;
        if (k) dirty |= k->part;
    }
    if (!click || !down) return;
    idle = 0;
    if (typing && (!k || k->act != H_SEARCH)) {
        typing = FALSE;
        dirty |= SK_HEAD;
    }
    if (failText[0]) {
        skin_failure(NULL, 0);
        return;
    }
    if (!k || (!page && k->act != H_SIDE && k->act != H_BUTTON && k->act != H_SEARCH && k->act != H_SEEK)) return;
    h = *k; /* the list changes with the next drawing */
    switch (h.act) {
    case H_ITEM:
        if (h.arg == lastItem && h.arg == page->sel && clock50() - lastTime < 25) {
            lastItem = -1;
            open_item(selected());
        } else {
            lastItem = h.arg;
            lastTime = clock50();
            select_line(h.arg);
        }
        break;
    case H_SIDE: side_open(h.arg); break;
    case H_BUTTON: action(h.arg); break;
    case H_SEARCH:
        typing = TRUE;
        dirty |= SK_HEAD;
        break;
    case H_SEEK:
        if (now.active && now.cur && now.cur->runMs > 0) {
            seekItem = now.cur;
            seekMs = now.cur->runMs / play.w * x;
            dirty |= SK_PLAYER;
        }
        break;
    case H_SCROLL:
        dragging = TRUE;
        drag(y);
        break;
    case H_SHELF:
        for (l = page->lists; l && l->order != (h.arg & 7); l = l->next) ;
        if (l) {
            struct Grid g;
            grid_of(l, &g);
            l->scroll += h.arg & 8 ? g.cols : -g.cols;
            if (l->scroll > l->count - g.cols) l->scroll = l->count - g.cols;
            if (l->scroll < 0) l->scroll = 0;
            dirty |= SK_CONTENT;
        }
        break;
    }
}
