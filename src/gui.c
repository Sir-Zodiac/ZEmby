/* ZEmby for AmigaOS - the window
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The window is built with ReAction, the gadget system of AmigaOS 3.2:
 *
 *      [Back] [Home]  Search: [______________]
 *      +-------------------------+-----------+
 *      | list of films, series.. | cover     |
 *      |                         | title     |
 *      |                         | text      |
 *      +-------------------------+-----------+
 *      [Play][Continue][Seen]   [|<][Pause][Stop][>|]
 *      status line
 *
 * PAGES: Every list the user opens is a "struct Page". They form a stack: "Back" removes the top one, and the list below is
 * shown at the same place as before, without asking the server again.
 *
 * There are two surfaces: this classic one, and the modern one in skin.c for graphics cards. See gui.h.
 *
 * MAIN LOOP: gui_run() waits for everything at once - the window, answers of the workers, the music process, the video
 * player and a timer that rings once per second. The function pump() handles everything except the window. The
 * settings windows call it too, so the music goes on to the next title while they are open. (Only the file requester stops
 * everything as long as it is open.)
 */
#define INTUI_V36_NAMES_ONLY
#include <stdlib.h>
#include <exec/semaphores.h>
#include <devices/timer.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <intuition/icclass.h>
#include <intuition/imageclass.h>
#include <libraries/gadtools.h>
#include <workbench/workbench.h>
#include <utility/hooks.h>
#include <reaction/reaction.h>
#include <reaction/reaction_macros.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/gadtools.h>
#include <proto/icon.h>
#include <proto/keymap.h>
#include <devices/inputevent.h>
#include <proto/utility.h>
#include <proto/window.h>
#include <proto/layout.h>
#include <proto/listbrowser.h>
#include <proto/button.h>
#include <proto/string.h>
#include <proto/space.h>
#include <proto/label.h>
#include <proto/checkbox.h>
#include <proto/integer.h>
#include <proto/chooser.h>
#include <proto/getfile.h>
#include <clib/alib_protos.h>
#include "common.h"
#include "gui.h"

/* ---- libraries and gadget classes ---- */
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *GadToolsBase, *IconBase, *UtilityBase, *KeymapBase;
struct Library *WindowBase, *LayoutBase, *ListBrowserBase, *ButtonBase, *StringBase, *SpaceBase, *LabelBase, *CheckBoxBase, *IntegerBase,
    *ChooserBase, *GetFileBase;

static const struct { struct Library **base; const char *name; LONG version; } libs[] = {
    {(struct Library **)&IntuitionBase, "intuition.library", 40}, {(struct Library **)&GfxBase, "graphics.library", 40},
    {&GadToolsBase, "gadtools.library", 40},                      {&IconBase, "icon.library", 40},
    {&KeymapBase, "keymap.library", 40},
    {&UtilityBase, "utility.library", 40},                        {&WindowBase, "window.class", 44},
    {&LayoutBase, "gadgets/layout.gadget", 44},                   {&ListBrowserBase, "gadgets/listbrowser.gadget", 44},
    {&ButtonBase, "gadgets/button.gadget", 44},                   {&StringBase, "gadgets/string.gadget", 44},
    {&SpaceBase, "gadgets/space.gadget", 44},                     {&LabelBase, "images/label.image", 44},
    {&CheckBoxBase, "gadgets/checkbox.gadget", 44},               {&IntegerBase, "gadgets/integer.gadget", 44},
    {&ChooserBase, "gadgets/chooser.gadget", 44},                 {&GetFileBase, "gadgets/getfile.gadget", 44},
};
#define NLIBS ((int)(sizeof libs / sizeof libs[0]))

static BOOL libs_open(void)
{
    int i;
    char b[120];
    for (i = 0; i < NLIBS; i++)
        if (!(*libs[i].base = OpenLibrary((STRPTR)libs[i].name, libs[i].version))) {
            fmt(b, sizeof b, ZEMBY_NAME ": %s %ld", libs[i].name, libs[i].version);
            if (Output()) {
                PutStr(b);
                PutStr("\n");
            } else if (IntuitionBase) { /* started by its icon */
                static struct EasyStruct es = {sizeof(struct EasyStruct), 0, ZEMBY_NAME, NULL, NULL};
                char t[200];
                fmt(t, sizeof t, T(S_C_SYSTEM), libs[i].name, libs[i].version);
                es.es_TextFormat = t;
                es.es_GadgetFormat = (STRPTR)T(S_OK);
                EasyRequestArgs(NULL, &es, NULL, NULL);
            }
            return FALSE;
        }
    return TRUE;
}

static void libs_close(void)
{
    int i;
    for (i = NLIBS - 1; i >= 0; i--)
        if (*libs[i].base) CloseLibrary(*libs[i].base);
}

/* ---- data ---- */
#define PAGE_SIZE 300                   /* so many entries are loaded at once */

enum { M_SERVER = 1, M_PLAYER, M_REFRESH, M_DOWNLOAD, M_CANCEL, M_ABOUT, M_QUIT };

static struct Screen *scr;
static struct DrawInfo *dri;
static Object *winObj;
struct Window *win;
static BOOL modern;                     /* the surface of skin.c instead of gadgets */
static struct Gadget *gad[G_COUNT], *detailGad;
BOOL gadOff[G_COUNT];
static struct List nodes;               /* lines of the ListBrowser */
static struct Menu *menu;
static struct MsgPort *replyPort, *appPort;
static struct Worker wLists, wImages, wFiles;
static BYTE audioSig = -1;
static struct timerequest *timer;
static struct MsgPort *timerPort;
static BOOL timerRuns;

struct Page *page;               /* the page being shown */
enum { SERIAL_PHOTO = 1, SERIAL_WATCHED, SERIAL_THUMB, SERIAL_ALBUM, SERIAL_FIRST = 100 };
static ULONG serial = SERIAL_FIRST;     /* last number given to a request; the small ones have a fixed meaning */
static BOOL quit, wantServer;
char serverName[80];
static struct Req *dialogReq, *dialogAnswer; /* request of the server window and its answer */

/* ---- what is being played ---- */
struct Now now;

/* ---- the right side of the window ----
 * Intuition may draw it from another process (when the user changes the size of the window). So it only uses this copy of
 * the data, and a semaphore keeps the two processes from touching it at the same time. */
static struct {
    struct SignalSemaphore sem;
    char title[160], info[200], text[2400];
    struct Picture *image;
} detail;
static BOOL imageBusy;                  /* a picture is being loaded */
static char imageWanted[400], imageLoaded[400];

static struct { struct Window *w; struct Picture *image; struct Item *item; BOOL loading; } photo;

static void page_show(void);
static void update_buttons(void);
static void shelves_load(struct Page *p);
static void shelves_stale(void);
static void item_path(struct Item *i, char *b, LONG size);
static void encoding_stop(void);
static BOOL shelves_cancel(void);
static void play_item(struct Item *i, BOOL resume);
static void photo_show(struct Item *i);
static ULONG pump(ULONG also);
static LONG message(char *b, const char *buttons);

/* ---- small helpers ---- */
static void status(const char *t)
{
    static char text[300], old[300];
    if (!strcmp(t, old)) return;
    scopy(old, t, sizeof old);
    scopy(text, t, sizeof text);
    if (modern) skin_status(text);
    if (gad[G_STATUS]) SetGadgetAttrs(gad[G_STATUS], win, NULL, GA_Text, (ULONG)text, TAG_DONE);
}

static void status1(int id, const char *arg)
{
    char b[300];
    fmt(b, sizeof b, T(id), arg);
    status(b);
}

/* a message that must stay readable for a moment, although the playing time is shown in the same place */
static LONG statusHold;

static void status_hold(const char *t)
{
    status(t);
    statusHold = now_seconds() + 3;
}

/* an error: the modern surface shows it larger */
static void status_fail(const char *t, LONG code)
{
    status(t);
    if (modern) skin_failure(t, code);
}

static void status_error(LONG err, LONG http)
{
    char b[200];
    if (err == ERR_HTTP) {
        fmt(b, sizeof b, T(S_E_HTTP), http);
        status_fail(b, http);
    } else
        status_fail(err_text(err), err);
}

/* deactivates a gadget; only when something changes, to avoid flicker */
static void off(int id, BOOL o)
{
    if (gadOff[id] == o) return;
    gadOff[id] = o;
    if (modern) skin_dirty(SK_DETAIL | SK_PLAYER | SK_PATH);
    else if (gad[id]) SetGadgetAttrs(gad[id], win, NULL, GA_Disabled, o, TAG_DONE);
}

static void send(struct Worker *w, struct Req *q)
{
    if (q) req_send(w, q);
}

/* ticks of the server = milliseconds with four zeros; 0 must stay 0, because "00000" is no valid JSON number */
static void ticks(char *out, LONG ms)
{
    if (ms > 0) fmt(out, 16, "%ld0000", ms);
    else strcpy(out, "0");
}

/* ---- texts for an entry ---- */
void item_name(struct Item *i, char *b, LONG size)
{
    char n[24];
    b[0] = 0;
    if (i->type == IT_EPISODE) {
        if (i->index >= 0) {
            fmt(n, sizeof n, "%ld. ", i->index);
            sadd(b, n, size);
        }
    } else if (i->type == IT_AUDIO && i->index > 0) {
        fmt(n, sizeof n, "%02ld  ", i->index);
        sadd(b, n, size);
    }
    sadd(b, i->name, size);
}

void item_info(struct Item *i, char *b, LONG size)
{
    char n[80];
    b[0] = 0;
    if (i->type == IT_EPISODE && i->sub[0] && !(page && page->season)) { /* "2x05 Name of the series" */
        if (i->parentIndex >= 0) fmt(b, size, "%ldx%02ld ", i->parentIndex, i->index < 0 ? 0 : i->index);
        sadd(b, i->sub, size);
    } else if (i->type == IT_AUDIO)
        scopy(b, i->artist, size);
    else if (i->year > 0)
        fmt(b, size, "%ld", i->year);
    if (i->type == IT_ALBUM && i->artist[0]) scopy(b, i->artist, size); /* the year stands in the description */
    if (i->type == IT_AUDIO || i->type == IT_ALBUM) return; /* for songs the server only counts how often they were played */
    if (i->played) {
        if (b[0]) sadd(b, ", ", size);
        sadd(b, T(S_SEEN), size);
    } else if (i->posMs > 0) {
        if (b[0]) sadd(b, ", ", size);
        fmt_time(n, i->posMs);
        sadd(b, n, size);
    } else if (i->unplayed > 0 && (i->type == IT_SERIES || i->type == IT_SEASON)) {
        if (b[0]) sadd(b, ", ", size);
        fmt(n, sizeof n, T(S_NEW), i->unplayed);
        sadd(b, n, size);
    }
}

BOOL is_video(struct Item *i)
{
    return (BOOL)(i->type == IT_MOVIE || i->type == IT_EPISODE || i->type == IT_VIDEO);
}

/* ---- pages ---- */
struct Item *page_item(struct Page *p, LONG n)
{
    struct ItemList *l;
    struct Item *i;
    if (!p || n < 0) return NULL;
    for (l = p->lists; l; l = l->next)
        for (i = l->first; i; i = i->next)
            if (n-- == 0) return i;
    return NULL;
}

struct Item *selected(void)
{
    return page ? page_item(page, page->sel) : NULL;
}

static void lists_free(struct ItemList *l)
{
    struct ItemList *n;
    for (; l; l = n) {
        n = l->next;
        list_free(l);
    }
}

static void nodes_detach(void)
{
    struct Node *n;
    if (gad[G_LIST]) SetGadgetAttrs(gad[G_LIST], win, NULL, LISTBROWSER_Labels, ~0UL, TAG_DONE);
    while ((n = RemHead(&nodes))) FreeListBrowserNode(n);
}

static struct Node *node_new(struct Item *i)
{
    char name[200], info[200], time[20];
    item_name(i, name, sizeof name);
    item_info(i, info, sizeof info);
    time[0] = 0;
    if (i->runMs > 0) fmt_time(time, i->runMs);
    return AllocListBrowserNode(3, LBNA_UserData, (ULONG)i, LBNA_Column, 0, LBNCA_CopyText, TRUE, LBNCA_Text, (ULONG)name, LBNA_Column, 1,
                                LBNCA_CopyText, TRUE, LBNCA_Text, (ULONG)info, LBNA_Column, 2, LBNCA_CopyText, TRUE, LBNCA_Text, (ULONG)time,
                                LBNCA_Justification, LCJ_RIGHT, TAG_DONE);
}

/* fills the list with the entries of the current page */
static void nodes_attach(void)
{
    struct ItemList *l;
    struct Item *i;
    struct Node *n;
    if (modern) {
        skin_page();
        return;
    }
    for (l = page ? page->lists : NULL; l; l = l->next)
        for (i = l->first; i; i = i->next)
            if ((n = node_new(i))) AddTail(&nodes, n);
    SetGadgetAttrs(gad[G_LIST], win, NULL, LISTBROWSER_Labels, (ULONG)&nodes, LISTBROWSER_Selected, page ? page->sel : -1,
                   LISTBROWSER_MakeVisible, page && page->sel > 0 ? page->sel : 0, TAG_DONE);
}

/* ---- right side: picture and description ---- */

/* draws a text with line breaks between words; returns the y position below it */
static LONG draw_wrapped(struct RastPort *rp, const char *t, LONG x, LONG y, LONG w, LONG bottom)
{
    LONG h = rp->Font->tf_YSize + 1;
    struct TextExtent te;
    while (*t && y + h <= bottom) {
        LONG n = 0, k;
        while (t[n] && t[n] != '\n' && n < 200) n++;
        k = TextFit(rp, (STRPTR)t, n, &te, NULL, 1, w, h + 4);
        if (k <= 0) break;
        if (k < n) { /* go back to the last space */
            LONG s = k;
            while (s > 0 && t[s] != ' ') s--;
            if (s > 0) k = s;
        }
        Move(rp, x, y + rp->Font->tf_Baseline);
        Text(rp, (STRPTR)t, k);
        t += k;
        while (*t == ' ') t++;
        if (*t == '\n') t++;
        y += h;
    }
    return y;
}

/* the largest picture for this area */
static void image_box(LONG w, LONG h, LONG *iw, LONG *ih)
{
    *iw = w / 2;
    *ih = h * 3 / 5;
}

static ULONG detail_render(__reg("a0") struct Hook *hook, __reg("a2") Object *o, __reg("a1") struct gpRender *gpr)
{
    struct IBox *b = NULL;
    struct RastPort *rp = gpr->gpr_RPort;
    LONG x, y, w, h, tx, tw, ty, below, iw, ih;
    GetAttr(SPACE_AreaBox, o, (ULONG *)&b);
    if (!b || !rp || b->Width < 20 || b->Height < 20) return 0;
    x = b->Left + 4;
    y = b->Top + 3;
    w = b->Width - 8;
    h = b->Height - 6;
    ObtainSemaphore(&detail.sem);
    SetAPen(rp, dri->dri_Pens[BACKGROUNDPEN]);
    SetDrMd(rp, JAM1);
    RectFill(rp, b->Left, b->Top, b->Left + b->Width - 1, b->Top + b->Height - 1);
    image_box(w, h, &iw, &ih);
    if (detail.image && detail.image->w <= iw && detail.image->h <= ih) { /* it does not fit any more after a change of the size */
        image_draw(detail.image, rp, x, y);
        iw = detail.image->w;
        ih = detail.image->h;
    }
    SetFont(rp, dri->dri_Font);
    below = y;
    tx = x;
    tw = w;
    if (imageWanted[0]) { /* the title stands beside the picture, the description below */
        tx = x + iw + 8;
        tw = w - iw - 8;
        below = y + ih + 6;
    }
    SetAPen(rp, dri->dri_Pens[HIGHLIGHTTEXTPEN]);
    SetSoftStyle(rp, FSF_BOLD, FSF_BOLD);
    ty = draw_wrapped(rp, detail.title, tx, y, tw, y + h);
    SetSoftStyle(rp, FS_NORMAL, FSF_BOLD);
    SetAPen(rp, dri->dri_Pens[TEXTPEN]);
    ty = draw_wrapped(rp, detail.info, tx, ty + 3, tw, y + h) + 6;
    if (ty > below) below = ty;
    draw_wrapped(rp, detail.text, x, below, w, y + h);
    ReleaseSemaphore(&detail.sem);
    return 0;
}
static struct Hook detailHook = {{NULL, NULL}, (ULONG(*)())detail_render, NULL, NULL};

static void detail_refresh(void)
{
    if (!win || !detailGad) return;
    RefreshGList(detailGad, win, NULL, 1);
}

/* asks for the picture in imageWanted, one at a time: whoever scrolls quickly through the list does not load them all */
static void image_request(void)
{
    struct Req *q;
    if (imageBusy || !imageWanted[0] || !strcmp(imageWanted, imageLoaded)) return;
    if (!(q = req_new(OP_IMAGE, replyPort))) return;
    scopy(q->path, imageWanted, sizeof q->path);
    scopy(q->body, imageWanted, sizeof q->body); /* to recognize it later */
    imageBusy = TRUE;
    send(&wImages, q);
}

/* for the modern surface */
BOOL request_image(const char *path)
{
    struct Req *q = req_new(OP_IMAGE, replyPort);
    if (!q) return FALSE;
    scopy(q->path, path, sizeof q->path);
    q->serial = SERIAL_THUMB;
    send(&wImages, q);
    return TRUE;
}

static void image_arrived(struct Req *q)
{
    imageBusy = FALSE;
    if (!strcmp(q->body, imageWanted)) {
        scopy(imageLoaded, imageWanted, sizeof imageLoaded); /* also after an error: do not ask again and again */
        if (q->image) {
            ObtainSemaphore(&detail.sem);
            image_free(detail.image);
            detail.image = q->image;
            q->image = NULL;
            ReleaseSemaphore(&detail.sem);
            detail_refresh();
        }
    }
    image_request();
}

/* shows the selected entry on the right side */
static void detail_show(void)
{
    struct Item *i = selected();
    struct IBox *b = NULL;
    char n[120], url[400];
    LONG iw, ih;
    if (modern) {
        skin_dirty(SK_DETAIL | SK_CONTENT);
        return;
    }
    url[0] = 0;
    GetAttr(SPACE_AreaBox, detailGad, (ULONG *)&b);
    if (i && i->imageId[0] && b && b->Width > 40) {
        image_box(b->Width - 8, b->Height - 6, &iw, &ih);
        fmt(url, sizeof url, "/Items/%s/Images/Primary?maxWidth=%ld&maxHeight=%ld&format=jpg&quality=90&tag=%s", i->imageId, iw, ih, i->imageTag);
    }
    ObtainSemaphore(&detail.sem);
    if (strcmp(url, imageLoaded)) {
        image_free(detail.image);
        detail.image = NULL;
        imageLoaded[0] = 0;
    }
    scopy(imageWanted, url, sizeof imageWanted);
    detail.title[0] = detail.info[0] = detail.text[0] = 0;
    if (i && i->type != IT_MORE) {
        char *d = detail.info;
        LONG s = sizeof detail.info;
        scopy(detail.title, i->name, sizeof detail.title);
        scopy(detail.text, i->overview, sizeof detail.text);
#define LINE(t) (d[0] ? sadd(d, "\n", s) : (void)0, sadd(d, t, s))
        if (i->type == IT_EPISODE) {
            if (i->sub[0]) LINE(i->sub);
            if (i->parentIndex >= 0 && i->index >= 0) {
                fmt(n, sizeof n, T(S_SEASON_EP), i->parentIndex, i->index);
                LINE(n);
            }
        }
        if (i->type == IT_AUDIO || i->type == IT_ALBUM) {
            if (i->artist[0]) LINE(i->artist);
            if (i->type == IT_AUDIO && i->sub[0]) LINE(i->sub);
        }
        if (i->year > 0) {
            fmt(n, sizeof n, "%ld", i->year);
            LINE(n);
        }
        if (i->runMs >= 60000 && is_video(i)) {
            fmt(n, sizeof n, T(S_MINUTES), (i->runMs + 30000) / 60000);
            LINE(n);
        } else if (i->runMs > 0) {
            fmt_time(n, i->runMs);
            LINE(n);
        }
        if (i->type == IT_AUDIO) ;
        else if (i->played) LINE(T(S_SEEN));
        else if (i->posMs > 0) {
            char t[20];
            fmt_time(t, i->posMs);
            fmt(n, sizeof n, T(S_RESUME_AT), t);
            LINE(n);
        }
#undef LINE
    }
    ReleaseSemaphore(&detail.sem);
    detail_refresh();
    image_request();
}

/* the entry has changed (seen, position): new texts, same place */
static void item_changed(struct Item *i)
{
    struct Node *n;
    struct Item *u;
    if (modern) skin_dirty(SK_DETAIL | SK_CONTENT);
    for (n = nodes.lh_Head; n->ln_Succ; n = n->ln_Succ) {
        u = NULL;
        GetListBrowserNodeAttrs(n, LBNA_UserData, (ULONG)&u, TAG_DONE);
        if (u == i) {
            char info[200];
            item_info(i, info, sizeof info);
            SetGadgetAttrs(gad[G_LIST], win, NULL, LISTBROWSER_Labels, ~0UL, TAG_DONE);
            SetListBrowserNodeAttrs(n, LBNA_Column, 1, LBNCA_CopyText, TRUE, LBNCA_Text, (ULONG)info, TAG_DONE);
            SetGadgetAttrs(gad[G_LIST], win, NULL, LISTBROWSER_Labels, (ULONG)&nodes, LISTBROWSER_Selected, page->sel, TAG_DONE);
            if (i == selected()) detail_show();
            break;
        }
    }
}

static void update_buttons(void)
{
    struct Item *i = selected();
    BOOL can = (BOOL)(i && (is_video(i) || i->type == IT_AUDIO || i->type == IT_ALBUM || i->type == IT_PHOTO));
    BOOL seen = (BOOL)(i && (is_video(i) || i->type == IT_SEASON || i->type == IT_SERIES));
    static BOOL shown = FALSE;
    off(G_BACK, (BOOL)(!page || !page->up));
    off(G_HOME, (BOOL)!page); /* on the start page it loads the page again */
    off(G_PLAY, (BOOL)!can);
    off(G_RESUME, (BOOL)(!can || i->posMs <= 0));
    off(G_WATCHED, (BOOL)!seen);
    off(G_DOWNLOAD, (BOOL)!(can || (i && i->type == IT_SEASON)));
    off(G_PREV, (BOOL)(!now.active || !now.queue || now.queue->count < 2));
    off(G_NEXT, (BOOL)(!now.active || !now.cur || !now.cur->next));
    off(G_PAUSE, (BOOL)(!now.active || (!now.music && (cfg.player != PLAYER_KINORA || !player_can_pause()))));
    off(G_STOP, (BOOL)!now.active);
    if (shown != (BOOL)(seen && i->played)) {
        shown = (BOOL)(seen && i->played);
        if (modern) skin_dirty(SK_DETAIL);
        else SetGadgetAttrs(gad[G_WATCHED], win, NULL, GA_Text, (ULONG)T(shown ? S_UNWATCHED : S_WATCHED), TAG_DONE);
    }
}

static void status_page(void)
{
    char b[120];
    if (now.active || !page) return;
    if (page->loading) status(T(S_LOADING));
    else if (!page->loaded) status(T(S_EMPTY));
    else if (page->total > page->loaded) {
        fmt(b, sizeof b, T(S_ENTRIES_OF), page->loaded, page->total);
        status(b);
    } else if (page->home && serverName[0])
        status1(S_CONNECTED, serverName);
    else {
        fmt(b, sizeof b, T(S_ENTRIES), page->loaded);
        status(b);
    }
}

static void page_show(void)
{
    static char title[200];
    fmt(title, sizeof title, page && page->title[0] ? "%s - " ZEMBY_NAME : ZEMBY_TITLE, page ? page->title : "");
    if (win) SetWindowTitles(win, title, (STRPTR)~0);
    nodes_detach();
    nodes_attach();
    detail_show();
    update_buttons();
    status_page();
}

static void page_free(struct Page *p)
{
    lists_free(p->lists);
    list_free(p->queries);
    FreeVec(p);
}

static void page_back(void)
{
    struct Page *p = page;
    if (!p || !p->up) return;
    nodes_detach();
    page = p->up;
    page_free(p);
    page_show();
    if (page->home) shelves_stale(); /* something may have been watched in the meantime */
}

void page_root(void)
{
    struct Page *p;
    if (!page || !page->up) return;
    nodes_detach();
    while ((p = page)->up) {
        page = p->up;
        page_free(p);
    }
    page_show();
    shelves_stale();
}

static void pages_free(void)
{
    struct Page *p;
    shelves_cancel();
    nodes_detach();
    while ((p = page)) {
        page = p->up;
        page_free(p);
    }
}

/* loads the (next part of the) list of the current page */
static void page_load(void)
{
    struct Req *q = req_new(OP_LIST, replyPort);
    if (!q) return;
    scopy(q->path, page->path, sizeof q->path);
    if (page->loaded && !page->home) fmt_add(q->path, sizeof q->path, "&StartIndex=%ld", page->loaded);
    page->serial = q->serial = ++serial;
    page->loading = TRUE;
    send(&wLists, q);
    status_page();
}

static struct Page *page_open(const char *title, const char *path)
{
    static ULONG number;
    struct Page *p = AllocVec(sizeof *p, MEMF_ANY | MEMF_CLEAR);
    if (!p) return NULL;
    if (shelves_cancel()) shelves_stale(); /* the new page is more important */
    p->number = ++number;
    scopy(p->title, title, sizeof p->title);
    scopy(p->path, path, sizeof p->path);
    p->up = page;
    nodes_detach();
    page = p;
    page_load();
    page_show();
    return p;
}

#define FIELDS "&Fields=Overview,ProductionYear,PrimaryImageAspectRatio&EnableTotalRecordCount=true&ImageTypeLimit=1&EnableImageTypes=Primary"

static void go_home(void)
{
    char p[200];
    pages_free();
    if (modern) {
        skin_failure(NULL, 0);
        skin_retry();
    }
    if (!cfg.host[0] || !cfg.token[0]) {
        page_show();
        status(T(S_NOT_CONNECTED));
        return;
    }
    fmt(p, sizeof p, "/Users/%s/Views?Fields=Overview", cfg.userId);
    if (page_open("", p)) page->home = TRUE;
    update_buttons();
}

/* the three lists on top of the start page */
static void home_entries(struct Page *p)
{
    struct ItemList *l = list_new();
    struct Item *i;
    char b[400];
    if (!l) return;
    if ((i = list_add(l))) {
        i->type = IT_QUERY;
        i->folder = TRUE;
        i->name = list_str(l, T(S_V_RESUME));
        fmt(b, sizeof b, "/Users/%s/Items/Resume?Recursive=true&MediaTypes=Video&Limit=100" FIELDS, cfg.userId);
        i->path = list_str(l, b);
    }
    if ((i = list_add(l))) {
        i->type = IT_QUERY;
        i->folder = TRUE;
        i->name = list_str(l, T(S_V_NEXTUP));
        fmt(b, sizeof b, "/Shows/NextUp?UserId=%s&Limit=100" FIELDS, cfg.userId);
        i->path = list_str(l, b);
    }
    if ((i = list_add(l))) {
        i->type = IT_QUERY;
        i->folder = TRUE;
        i->name = list_str(l, T(S_V_LATEST));
        fmt(b, sizeof b, "/Users/%s/Items/Latest?Limit=60&IncludeItemTypes=Movie,Episode,Video,Audio&GroupItems=true" FIELDS, cfg.userId);
        i->path = list_str(l, b);
    }
    if (modern) { /* there the three are in the side bar, and their contents are shown on shelves */
        list_free(p->queries);
        p->queries = l;
        if (p->lists) {
            p->lists->title = T(S_LIBRARIES);
            p->lists->order = 3;
        }
        shelves_load(p);
        return;
    }
    l->next = p->lists;
    p->lists = l;
    if (!p->last) p->last = l;
    p->loaded += l->count;
}

/* ---- the start page of the modern surface: every query of the side bar gets a shelf with its contents ---- */
static struct Page *home_page(void)
{
    struct Page *p;
    for (p = page; p && !p->home; p = p->up) ;
    return p;
}

/* The shelves are out of date. They are loaded again in a moment, if the start page is still visible then: whoever only passes it on
 * the way to another list does not have to wait for them. */
static void shelves_stale(void)
{
    struct Page *p = home_page();
    if (modern && p && p->queries) p->stale = 2;
}

/* once per second */
static void shelves_tick(void)
{
    if (!page || !page->home || !page->stale || (now.active && !now.music)) return; /* a film is not disturbed */
    if (--page->stale == 0) shelves_load(page);
}

/* gives up the requests that are still on their way; TRUE if there were any */
static BOOL shelves_cancel(void)
{
    struct Page *p = home_page();
    BOOL any = FALSE;
    LONG n;
    for (n = 0; p && n < 3; n++)
        if (p->shelfReq[n]) {
            p->shelfReq[n]->cancelled = TRUE; /* the worker sends it back at once, and shelf_arrived() ignores it */
            p->shelfReq[n] = NULL;
            p->shelfSerial[n] = 0;
            any = TRUE;
        }
    return any;
}

static void shelves_load(struct Page *p)
{
    struct Item *i;
    struct Req *q;
    LONG n = 0;
    shelves_cancel();
    p->stale = 0;
    for (i = p->queries ? p->queries->first : NULL; i && n < 3; i = i->next, n++)
        if ((q = req_new(OP_LIST, replyPort))) {
            scopy(q->path, i->path, sizeof q->path);
            p->shelfSerial[n] = q->serial = ++serial;
            p->shelfReq[n] = q;
            send(&wLists, q);
        }
}

/* puts the contents of a shelf in its place, or replaces them; the selected entry stays the same one if possible */
static BOOL shelf_arrived(struct Req *q)
{
    struct Page *p;
    struct ItemList *l, **at;
    struct Item *old, *i;
    char id[64];
    LONG n, k, order = -1, start, found = -1;
    if (q->cancelled) return TRUE;
    if (!(p = home_page()) || !q->serial) return FALSE;
    for (n = 0; n < 3 && p->shelfSerial[n] != q->serial; n++) ;
    if (n == 3) return FALSE;
    p->shelfSerial[n] = 0;
    p->shelfReq[n] = NULL;
    if (q->err != ERR_NONE || !q->list) return TRUE; /* the page itself reports errors */
    old = p->touched ? page_item(p, p->sel) : NULL;
    scopy(id, old ? old->id : "", sizeof id);
    for (l = p->lists, k = p->sel; l && order < 0; l = l->next) { /* the same entry may stand on several shelves */
        if (k < l->count) order = l->order;
        k -= l->count;
    }
    for (at = &p->lists; *at && (*at)->order < n; at = &(*at)->next) ;
    k = 0;
    if (*at && (*at)->order == n) {
        l = *at;
        *at = l->next;
        k = l->scroll;
        p->loaded -= l->count;
        list_free(l);
    }
    if (q->list->count) {
        l = q->list;
        q->list = NULL;
        l->order = n;
        l->scroll = k < l->count ? k : 0;
        for (i = p->queries->first, k = 0; k < n; k++) i = i->next;
        l->title = i->name;
        l->next = *at;
        *at = l;
        p->loaded += l->count;
    }
    for (p->last = p->lists; p->last && p->last->next; p->last = p->last->next) ;
    if (id[0]) {
        for (l = p->lists, start = 0; l; start += l->count, l = l->next)
            for (i = l->first, k = start; i; i = i->next, k++)
                if (!strcmp(i->id, id) && (found < 0 || l->order == order)) {
                    found = k;
                    if (l->order == order) break;
                }
    }
    if (found >= 0) p->sel = found;
    else if (!p->touched || p->sel >= p->loaded) p->sel = 0; /* otherwise the neighbour of the entry that has disappeared */
    if (p == page) {
        skin_page();
        if (p->touched && found < 0) skin_reveal();
        update_buttons();
        status_page();
    }
    return TRUE;
}

static void page_arrived(struct Req *q)
{
    struct Page *p;
    struct Item *i;
    LONG first;
    for (p = page; p && p->serial != q->serial; p = p->up) ;
    if (!p) return; /* the user has left this page */
    /* The answer may also belong to a page further down in the stack. Then the data are stored, but nothing is shown. */
    p->loading = FALSE;
    if (q->err != ERR_NONE) {
        if (p == page) {
            page_show();
            status_error(q->err, q->status);
        }
        if (q->err == ERR_LOGIN) wantServer = TRUE;
        return;
    }
    if (p == page) nodes_detach();
    /* remove the line "More ..." - it is always the only entry of the last part */
    if (p->last && p->last->first && p->last->first->type == IT_MORE) {
        struct ItemList *l = p->lists;
        while (l->next != p->last) l = l->next;
        list_free(p->last);
        l->next = NULL;
        p->last = l;
    }
    first = p->loaded;
    if (p->last) p->last->next = q->list;
    else p->lists = q->list;
    p->last = q->list;
    p->loaded += q->list->count;
    p->total = q->list->total;
    q->list = NULL;
    if (p->home) home_entries(p);
    else if (p->loaded < p->total && p->last->count) {
        struct ItemList *l = list_new();
        if (l && (i = list_add(l))) {
            i->type = IT_MORE;
            i->name = list_str(l, T(S_MORE));
            p->last->next = l;
            p->last = l;
        } else
            list_free(l);
    }
    if (p == page) {
        if (first && !p->home) p->sel = first;
        page_show();
    }
    if (p->playFirst && p == page && (i = page_item(p, 0)) && i->type == IT_AUDIO) play_item(i, FALSE);
    p->playFirst = FALSE;
}

/* the address of the list "behind" an entry */
static void item_path(struct Item *i, char *b, LONG size)
{
    const char *u = cfg.userId;
    b[0] = 0;
    if (i->type == IT_VIEW && ieq(i->collection, "music"))
        fmt(b, size, "/Users/%s/Items?ParentId=%s&Recursive=true&IncludeItemTypes=MusicAlbum&SortBy=SortName" FIELDS "&Limit=%ld", u, i->id, PAGE_SIZE);
    else if (i->type == IT_VIEW && (ieq(i->collection, "movies") || ieq(i->collection, "tvshows")))
        fmt(b, size, "/Users/%s/Items?ParentId=%s&Recursive=true&IncludeItemTypes=%s&SortBy=SortName" FIELDS "&Limit=%ld", u, i->id,
            ieq(i->collection, "movies") ? "Movie" : "Series", PAGE_SIZE);
    else if (i->type == IT_ARTIST)
        fmt(b, size, "/Users/%s/Items?AlbumArtistIds=%s&Recursive=true&IncludeItemTypes=MusicAlbum&SortBy=ProductionYear,SortName" FIELDS "&Limit=%ld", u,
            i->id, PAGE_SIZE);
    else if (i->type == IT_ALBUM || i->type == IT_SEASON || i->type == IT_SERIES)
        fmt(b, size, "/Users/%s/Items?ParentId=%s&SortBy=ParentIndexNumber,IndexNumber,SortName" FIELDS "&Limit=%ld", u, i->id, PAGE_SIZE);
    else
        fmt(b, size, "/Users/%s/Items?ParentId=%s&SortBy=IsFolder,SortName" FIELDS "&Limit=%ld", u, i->id, PAGE_SIZE);
}

void open_item(struct Item *i)
{
    char path[700], title[128];
    BOOL season, whole;
    if (!i) return;
    if (i->type == IT_MORE) {
        if (!page->loading) page_load();
        return;
    }
    if (i->type == IT_PHOTO) {
        photo_show(i);
        return;
    }
    if (is_video(i) || i->type == IT_AUDIO) {
        play_item(i, TRUE);
        return;
    }
    if (i->type == IT_QUERY) scopy(path, i->path, sizeof path);
    else item_path(i, path, sizeof path);
    scopy(title, i->name, sizeof title);
    season = (BOOL)(i->type == IT_SEASON);
    whole = (BOOL)(i->type != IT_QUERY);
    if (page_open(title, path)) {
        page->season = season;
        page->whole = whole;
    }
}

void search_for(const char *t)
{
    char enc[300], path[700];
    if (!t || !t[0] || !cfg.token[0]) return;
    url_encode(enc, t, sizeof enc);
    fmt(path, sizeof path, "/Users/%s/Items?SearchTerm=%s&Recursive=true&IncludeItemTypes=Movie,Series,Episode,Video,MusicArtist,MusicAlbum,Audio" FIELDS
              "&Limit=%ld", cfg.userId, enc, PAGE_SIZE);
    page_open(t, path);
}

static void search(void)
{
    char *t = NULL;
    GetAttr(STRINGA_TextVal, gad[G_SEARCH], (ULONG *)&t);
    search_for(t);
}

/* ---- playing ---- */
enum { R_START, R_PROGRESS, R_STOP };

/* tells the server what is being played and where; it stores the position and shows it in its dashboard */
static void report(int kind, LONG pos)
{
    struct Req *q;
    char t[24];
    if (!now.cur || !(q = req_new(OP_POST, replyPort))) return;
    ticks(t, pos);
    strcpy(q->path, kind == R_START ? "/Sessions/Playing" : kind == R_PROGRESS ? "/Sessions/Playing/Progress" : "/Sessions/Playing/Stopped");
    fmt(q->body, sizeof q->body, "{\"ItemId\":\"%s\",%s%s%s\"PlaySessionId\":\"%s\",\"PositionTicks\":%s,\"IsPaused\":%s,\"CanSeek\":true,"
                 "\"PlayMethod\":\"%s\",\"QueueableMediaTypes\":[\"Audio\",\"Video\"]%s}", now.cur->id, now.source[0] ? "\"MediaSourceId\":\"" : "", now.source, now.source[0] ? "\"," : "", now.session, t,
        now.paused ? "true" : "false", now.transcoded ? "Transcode" : "DirectStream", kind == R_PROGRESS ? ",\"EventName\":\"TimeUpdate\"" : "");
    now.lastReport = now_seconds();
    send(&wLists, q);
}

/* Takes over the new position into the lists that are in memory. The rules are those of the server: less than 5 % seen =
 * not begun, more than 90 % = seen. */
static void remember_position(const char *id, LONG pos, LONG run, BOOL ended)
{
    struct Page *p;
    struct ItemList *l;
    struct Item *i;
    for (p = page; p; p = p->up)
        for (l = p->lists; l; l = l->next)
            for (i = l->first; i; i = i->next)
                if (!strcmp(i->id, id)) {
                    LONG percent = run > 100 ? pos / (run / 100) : 0;
                    if (ended || percent >= 90) {
                        i->played = TRUE;
                        i->posMs = 0;
                    } else
                        i->posMs = percent >= 5 ? pos : 0;
                    if (p == page) item_changed(i);
                }
}

/* what happens when something has stopped playing, for whatever reason */
static void play_finished(BOOL ended)
{
    if (!now.active) return;
    if (now.reported) {
        report(R_STOP, ended && now.cur->runMs > 0 ? now.cur->runMs : now.pos);
        if (!now.music) remember_position(now.cur->id, now.pos, now.cur->runMs, ended);
    } else /* stopped before it began: the server may already be converting it */
        encoding_stop();
    now.active = now.paused = now.reported = FALSE;
    if (!now.music) shelves_stale(); /* "Continue watching" and "Next episodes" are different now */
    update_buttons();
}

static void play_stop(void)
{
    now.nextSerial = 0;
    if (!now.active) return;
    if (now.music) audio_stop();
    else player_stop();
    now.serial = now.nextSerial = 0; /* answers that are still on their way are ignored */
    play_finished(FALSE);
    status1(S_P_ENDED, now.cur->name);
}

/* The server can stop converting this film or song. */
static void encoding_stop(void)
{
    struct Req *q;
    if (!now.session[0] || !(q = req_new(OP_DELETE, replyPort))) return;
    fmt(q->path, sizeof q->path, "/Videos/ActiveEncodings?DeviceId=%s&PlaySessionId=%s", cfg.deviceId, now.session);
    send(&wLists, q);
}

/* Plays the song from this position. Every start needs a session number of its own: for one that it knows already, the server sends
 * the same sound again, from the old position. */
static void music_from(LONG ms)
{
    encoding_stop();
    fmt(now.session, sizeof now.session, "amiga%lx%lx", now_seconds(), ++serial);
    audio_play(now.cur->id, now.session, ms);
}

static void play_current(LONG startMs)
{
    struct Item *i = now.cur;
    if (!i) return;
    now.active = TRUE;
    now.paused = now.reported = now.transcoded = FALSE;
    now.startMs = now.pos = startMs;
    now.session[0] = now.source[0] = 0;
    if (now.music) {
        music_from(startMs);
        status(T(S_A_BUFFERING));
    } else {
        struct Req *q = req_new(OP_PLAYINFO, replyPort);
        if (!q) return;
        if (shelves_cancel()) shelves_stale(); /* the film is more important */
        scopy(q->path, i->id, sizeof q->path);
        now.serial = q->serial = ++serial;
        send(&wLists, q);
        status(T(S_P_STARTING));
    }
    update_buttons();
}

static struct Item *queue_add(struct Item *i)
{
    struct Item *n = list_add(now.queue);
    if (!n) return NULL;
    n->type = i->type;
    n->id = list_str(now.queue, i->id);
    n->name = list_str(now.queue, i->name);
    n->sub = list_str(now.queue, i->sub);
    n->seriesId = list_str(now.queue, i->seriesId);
    n->artist = list_str(now.queue, i->artist);
    n->imageId = list_str(now.queue, i->imageId);
    n->imageTag = list_str(now.queue, i->imageTag);
    n->year = i->year;
    n->runMs = i->runMs;
    n->index = i->index;
    n->parentIndex = i->parentIndex;
    return n;
}

/* Plays an entry. The queue is made of the entries of the same page: all titles of an album, or the episodes of the same season.
 * The start page and search results contain only some episodes, and maybe one of them twice. There an episode is played alone,
 * and the server is asked for the next one afterwards. */
static void play_item(struct Item *i, BOOL resume)
{
    struct ItemList *l;
    struct Item *k, *n;
    BOOL here;
    LONG start = resume ? i->posMs : 0;
    play_stop();
    list_free(now.queue);
    now.cur = NULL;
    if (!(now.queue = list_new())) return;
    now.music = i->type == IT_AUDIO;
    for (l = page->lists; l; l = l->next) {
        for (k = l->first; k && k != i; k = k->next) ;
        here = k != NULL; /* this shelf contains the entry */
        for (k = l->first; k; k = k->next) {
            if (k != i && !(now.music && k->type == IT_AUDIO && (here || !page->home)) &&
                !(page->whole && i->type == IT_EPISODE && k->type == IT_EPISODE && i->parentIndex == k->parentIndex && !strcmp(i->sub, k->sub)))
                continue;
            n = queue_add(k);
            if (k == i) now.cur = n;
        }
    }
    play_current(start);
}

static void play_neighbour(int dir)
{
    struct Item *i, *to = NULL;
    if (!now.queue || !now.cur) return;
    if (dir > 0) to = now.cur->next;
    else
        for (i = now.queue->first; i && i != now.cur; i = i->next) to = i;
    if (!to) { /* before the first title: start it again */
        if (dir > 0) return;
        to = now.cur;
    }
    play_stop();
    now.cur = to;
    play_current(0);
}

static void play_pause(void)
{
    if (!now.active) return;
    if (!now.music) {
        player_command(playerState == PS_PAUSED ? "PLAY" : "PAUSE");
        return;
    }
    now.paused = !now.paused;
    if (now.paused) {
        if (audioState == AU_PLAYING) { /* otherwise the place where it is going to start is already in now.pos */
            now.pos = audio_position();
            if (now.cur->runMs > 0 && now.pos > now.cur->runMs) now.pos = now.cur->runMs;
        }
        audio_stop();
        status1(S_P_PAUSED, now.cur->name);
    } else
        music_from(now.pos);
    if (now.reported) report(R_PROGRESS, now.pos);
}

/* jumps to another place, by a click on the progress bar */
void play_seek(LONG ms)
{
    char b[24];
    if (!now.active || gadOff[G_PAUSE]) return;
    if (now.cur->runMs > 0 && ms > now.cur->runMs - 1000) ms = now.cur->runMs - 1000;
    if (ms < 0) ms = 0;
    if (now.music) {
        now.pos = ms;
        skin_dirty(SK_PLAYER);
        if (!now.paused) music_from(ms);
    } else {
        fmt(b, sizeof b, "SEEK %ld", ms);
        player_command(b);
        if (playerState >= PS_PLAYING) { /* the bar shows the new place at once, not only after the next answer of the player */
            now.pos = playerPos = ms;
            skin_dirty(SK_PLAYER);
        }
    }
    if (now.reported) report(R_PROGRESS, ms);
}

static BOOL cfgChanged;

void settings_changed(void)
{
    cfgChanged = TRUE;
}

void change_volume(LONG step)
{
    char b[40];
    cfg.volume += step;
    if (cfg.volume < 0) cfg.volume = 0;
    if (cfg.volume > 100) cfg.volume = 100;
    audio_volume(cfg.volume);
    settings_changed();
    fmt(b, sizeof b, T(S_VOLUME), cfg.volume);
    status_hold(b);
}

/* ---- downloads ----
 * The process "ZEmby files" does them one after the other. This list knows which ones are waiting, to show and to cancel them. */
#define MAX_DOWNLOADS 300
static struct Req *files[MAX_DOWNLOADS];
static LONG fileCount;
static LONG cancelRound;                /* counts how often the user has cancelled all of them */

/* PROGDIR: means something else in every process, so the worker gets the real path */
static BOOL download_dir(char *out, LONG size)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old = me->pr_WindowPtr;
    BPTR l;
    BOOL ok = FALSE;
    me->pr_WindowPtr = (APTR)-1; /* no "Please insert volume ..." */
    if ((l = Lock((STRPTR)cfg.downloads, SHARED_LOCK))) {
        ok = NameFromLock(l, (STRPTR)out, size) != 0;
        UnLock(l);
    }
    me->pr_WindowPtr = old;
    return ok;
}

static BOOL download_add(struct Item *i, const char *drawer)
{
    struct Req *q;
    char n[200];
    if (fileCount >= MAX_DOWNLOADS) {
        fmt(n, sizeof n, T(S_D_MANY), (LONG)MAX_DOWNLOADS);
        status_fail(n, 0x300);
        return FALSE;
    }
    if (!(q = req_new(OP_DOWNLOAD, replyPort))) return FALSE;
    if (!download_dir(q->body, 300)) {
        fmt(n, sizeof n, T(S_D_NODIR), cfg.downloads);
        status_fail(n, 0x300);
        req_free(q);
        return FALSE;
    }
    n[0] = 0;
    if (i->type == IT_EPISODE) {
        if (i->sub[0] && !drawer[0]) fmt(n, sizeof n, "%s ", i->sub);
        if (i->index >= 0) fmt_add(n, sizeof n, "%ldx%02ld ", i->parentIndex < 0 ? 0 : i->parentIndex, i->index);
    } else if (i->type == IT_AUDIO) {
        if (drawer[0] && i->index > 0) { /* "2-01 Title": the first piece on the second disc */
            if (i->parentIndex > 1) fmt(n, sizeof n, "%ld-", i->parentIndex);
            fmt_add(n, sizeof n, "%02ld ", i->index);
        }
        else if (i->artist[0]) fmt(n, sizeof n, "%s - ", i->artist);
    }
    sadd(n, i->name, sizeof n);
    if (i->type == IT_MOVIE && i->year > 0) fmt_add(n, sizeof n, " (%ld)", i->year);
    clean_name(q->url, n, 110);
    if (!q->url[0]) scopy(q->url, i->id, 64);
    clean_name(q->session, drawer, 60);
    scopy(q->path, i->id, sizeof q->path);
    files[fileCount++] = q;
    send(&wFiles, q);
    skin_dirty(SK_SIDE | SK_STATUS);
    return TRUE;
}

static void download(struct Item *i)
{
    char b[260];
    if (!i || gadOff[G_DOWNLOAD]) return;
    if (i->type == IT_ALBUM || i->type == IT_SEASON) { /* first ask what is in it */
        struct Req *q = req_new(OP_LIST, replyPort);
        if (!q) return;
        item_path(i, q->path, sizeof q->path);
        if (i->type == IT_ALBUM && i->artist[0]) fmt(b, sizeof b, "%s - %s", i->artist, i->name);
        else fmt(b, sizeof b, i->sub[0] ? "%s - %s" : "%s%s", i->sub, i->name);
        clean_name(q->session, b, sizeof q->session); /* the drawer; the answer brings it back */
        q->serial = SERIAL_ALBUM;
        q->doneKB = cancelRound;
        send(&wLists, q);
    } else if (!download_add(i, ""))
        return;
    fmt(b, sizeof b, T(S_D_ADDED), i->name);
    status_hold(b);
}

static void album_arrived(struct Req *q)
{
    struct Item *i;
    if (q->doneKB != cancelRound) return; /* cancelled in the meantime */
    if (q->err != ERR_NONE) {
        status_error(q->err, q->status);
        return;
    }
    for (i = q->list ? q->list->first : NULL; i; i = i->next)
        if ((is_video(i) || i->type == IT_AUDIO) && !download_add(i, q->session)) break;
}

static void downloads_cancel(void)
{
    LONG k;
    cancelRound++;
    for (k = 0; k < fileCount; k++) files[k]->cancelled = TRUE; /* the worker sends them all back */
}

static void download_arrived(struct Req *q)
{
    LONG k;
    char b[260];
    for (k = 0; k < fileCount && files[k] != q; k++) ;
    if (k == fileCount) return;
    for (fileCount--; k < fileCount; k++) files[k] = files[k + 1];
    skin_dirty(SK_SIDE | SK_STATUS);
    if (q->err == ERR_NONE) {
        logmsg("saved: %s", q->info);
        fmt(b, sizeof b, T(S_D_DONE), q->info);
        status_hold(b);
    } else if (q->err == ERR_ABORT)
        status_hold(T(S_D_CANCELLED));
    else if (q->err == ERR_FILE) {
        status_hold(q->info);
        if (modern) skin_failure(q->info, 0x300);
    } else
        status_error(q->err, q->status);
}

LONG downloads_state(char *name, LONG size)
{
    struct Req *q;
    if (!fileCount) return -1;
    q = files[0];
    name[0] = 0;
    if (fileCount > 1) fmt(name, size, "%ldx ", fileCount);
    sadd(name, q->url, size);
    if (q->totalKB <= 0) return 0;
    return q->totalKB > 1000000 ? q->doneKB / (q->totalKB / 100) : q->doneKB * 100 / q->totalKB;
}

/* once per second */
static void downloads_tick(void)
{
    char n[130], b[200];
    LONG p;
    if (!fileCount) return;
    if (modern) {
        skin_dirty(SK_SIDE | SK_STATUS);
        return;
    }
    if (now.active || now_seconds() < statusHold) return;
    p = downloads_state(n, sizeof n);
    fmt(b, sizeof b, "%s: %ld %%  %s", T(S_DOWNLOAD), p, n);
    status(b);
}

/* TRUE if ZEmby may end */
static BOOL may_quit(void)
{
    static char text[200];
    char buttons[80];
    if (!fileCount) return TRUE;
    scopy(text, T(S_D_QUIT), sizeof text);
    fmt(buttons, sizeof buttons, "%s|%s", T(S_M_QUIT), T(S_D_GOON));
    return (BOOL)(message(text, buttons) != 0); /* also if there is no memory for the question */
}

/* the server has told how the film can be played */
static void playinfo_arrived(struct Req *q)
{
    if (!now.active || q->serial != now.serial) return;
    if (q->err != ERR_NONE) {
        now.active = FALSE;
        update_buttons();
        status_error(q->err, q->status);
        return;
    }
    scopy(now.session, q->session, sizeof now.session);
    scopy(now.source, q->source, sizeof now.source);
    now.transcoded = q->transcoded;
    if (!now.cur->runMs) now.cur->runMs = q->runMs;
    logmsg("play %s: %s, %s", now.cur->id, q->info, q->transcoded ? "converted" : "original");
    player_play(q->url, now.startMs, now.cur->runMs);
}

/* status line while something is played: "Playing: title   1:23 / 4:56" */
static void status_playing(void)
{
    static LONG shown;
    char a[20], b[20], t[300];
    if (now_seconds() < statusHold) {
        if (modern && now.pos / 1000 != shown) skin_dirty(SK_PLAYER); /* its bar and its time go on */
        shown = now.pos / 1000;
        return;
    }
    fmt_time(a, now.pos);
    fmt_time(b, now.cur->runMs);
    fmt(t, sizeof t, "%s   %s / %s", now.cur->name, a, b);
    status1(now.paused ? S_P_PAUSED : S_P_PLAYING, t);
}

static void play_next_or_end(void)
{
    char name[160];
    BOOL next = (BOOL)(now.cur->next && (now.music || cfg.autoNext));
    scopy(name, now.cur->name, sizeof name);
    play_finished(TRUE);
    if (next) {
        now.cur = now.cur->next;
        play_current(0);
        return;
    }
    if (now.music) audio_stop(); /* gives the sound hardware back to other programs */
    else if (cfg.autoNext && now.cur->type == IT_EPISODE && now.cur->seriesId[0]) {
        /* no further episode in the list (last one of the season, or started from "Continue watching"): ask the server */
        struct Req *q = req_new(OP_LIST, replyPort);
        if (q) {
            fmt(q->path, sizeof q->path, "/Shows/%s/Episodes?UserId=%s&StartItemId=%s&Limit=2", now.cur->seriesId, cfg.userId, now.cur->id);
            now.nextSerial = q->serial = ++serial;
            send(&wLists, q);
        }
    }
    status1(S_P_ENDED, name);
}

/* the answer: the episode that has just ended and the next one */
static void next_arrived(struct Req *q)
{
    struct Item *i = q->err == ERR_NONE && q->list ? q->list->first : NULL, *n;
    now.nextSerial = 0;
    if (now.active || !now.cur || !i || strcmp(i->id, now.cur->id) || !(i = i->next) || i->type != IT_EPISODE) return;
    if ((n = queue_add(i))) {
        now.cur = n;
        play_current(0);
    }
}

static void audio_tick(void)
{
    if (!now.active || !now.music || now.paused) return;
    switch (audioState) {
    case AU_BUFFERING: status(T(S_A_BUFFERING)); break;
    case AU_PLAYING:
        now.pos = audio_position();
        if (now.cur->runMs > 0 && now.pos > now.cur->runMs) now.pos = now.cur->runMs;
        if (!now.reported) {
            now.reported = TRUE;
            report(R_START, now.pos);
        } else if (now_seconds() - now.lastReport >= 10)
            report(R_PROGRESS, now.pos);
        status_playing();
        break;
    case AU_ENDED:
        now.pos = audio_position();
        if (now.reported && now.cur->runMs > 0 && now.pos < now.cur->runMs - 10000) { /* the connection has broken down */
            audio_stop();
            play_finished(FALSE);
            status_fail(T(S_E_BROKEN), ERR_CONNECT);
        } else
            play_next_or_end();
        break;
    case AU_ERROR: {
        LONG e = audioError;
        if (e == S_A_FAILED && now.reported && now.cur->runMs > 0 && now.pos >= now.cur->runMs - 2000) {
            play_next_or_end(); /* started so close to the end that there is no sound left */
            break;
        }
        audio_stop();
        play_finished(FALSE);
        status_fail(T(e ? e : S_A_FAILED), 0x100);
        break;
    }
    }
}

static void video_tick(ULONG sigs, BOOL second)
{
    int e = player_tick(sigs, second);
    if (!now.active || now.music) return;
    if (playerState >= PS_PLAYING || e == PE_ENDED || e == PE_STOPPED) now.pos = playerPos;
    now.paused = playerState == PS_PAUSED;
    switch (e) {
    case PE_STARTED:
        now.reported = TRUE;
        update_buttons(); /* only now it is known whether this player can pause */
        report(R_START, now.pos);
        break;
    case PE_PROGRESS: report(R_PROGRESS, now.pos); break;
    case PE_ENDED: play_next_or_end(); return;
    case PE_STOPPED:
        play_finished(FALSE);
        status1(S_P_ENDED, now.cur->name);
        return;
    case PE_FAILED:
        play_finished(FALSE);
        status_fail(playerError, 0x200);
        return;
    }
    if (playerState == PS_OPENING) status(T(S_P_OPENING));
    else if (playerState >= PS_PLAYING) status_playing();
}

/* ---- photos: in a window of their own ---- */
static void photo_close(void)
{
    if (photo.w) CloseWindow(photo.w);
    photo.w = NULL;
    image_free(photo.image);
    photo.image = NULL;
    photo.item = NULL;
}

static void photo_show(struct Item *i)
{
    struct Req *q;
    if (photo.loading || !(q = req_new(OP_IMAGE, replyPort))) return;
    fmt(q->path, sizeof q->path, "/Items/%s/Images/Primary?maxWidth=%ld&maxHeight=%ld&format=jpg&quality=90&tag=%s", i->id,
        scr->Width - scr->WBorLeft - scr->WBorRight, scr->Height - scr->BarHeight - 1 - scr->WBorTop - scr->Font->ta_YSize - 1 - scr->WBorBottom,
        i->imageTag);
    q->serial = SERIAL_PHOTO;
    photo.loading = TRUE;
    photo.item = i;
    status(T(S_LOADING));
    send(&wImages, q);
}

static void photo_arrived(struct Req *q)
{
    struct Picture *m = q->image;
    struct Item *i = photo.item;
    struct Item *k;
    struct ItemList *l;
    BOOL there = FALSE;
    static char title[128];
    photo.loading = FALSE;
    status_page();
    for (l = page ? page->lists : NULL; l; l = l->next) /* the page may be gone */
        for (k = l->first; k; k = k->next)
            if (k == i) there = TRUE;
    if (!m) {
        status_error(q->err, q->status);
        return;
    }
    photo_close();
    if (!there) return;
    photo.item = i;
    photo.image = m;
    q->image = NULL;
    scopy(title, i->name, sizeof title);
    photo.w = OpenWindowTags(NULL, WA_CustomScreen, (ULONG)scr, WA_Title, (ULONG)title, WA_InnerWidth, m->w, WA_InnerHeight, m->h, WA_Left,
                             (scr->Width - m->w) / 2 - scr->WBorLeft, WA_Top, scr->BarHeight + 1, WA_AutoAdjust, TRUE, WA_CloseGadget, TRUE,
                             WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_Activate, TRUE, WA_SmartRefresh, TRUE, WA_RMBTrap, TRUE, WA_IDCMP,
                             IDCMP_CLOSEWINDOW | IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS, TAG_DONE);
    if (photo.w) image_draw(m, photo.w->RPort, photo.w->BorderLeft, photo.w->BorderTop);
    else photo_close();
}

/* cursor keys and mouse button: next or previous photo; Esc: close */
static void photo_events(void)
{
    struct IntuiMessage *m;
    int go = 0;
    BOOL close = FALSE;
    struct Item *i;
    if (!photo.w) return;
    while ((m = (struct IntuiMessage *)GetMsg(photo.w->UserPort))) {
        if (m->Class == IDCMP_CLOSEWINDOW) close = TRUE;
        if (m->Class == IDCMP_MOUSEBUTTONS && m->Code == SELECTDOWN) go = 1;
        if (m->Class == IDCMP_RAWKEY) {
            if (m->Code == 0x45) close = TRUE;
            if (m->Code == 0x4E || m->Code == 0x4D || m->Code == 0x40) go = 1;
            if (m->Code == 0x4F || m->Code == 0x4C) go = -1;
        }
        ReplyMsg((struct Message *)m);
    }
    if (close) photo_close();
    else if (go && !photo.loading) {
        LONG n;
        for (n = page->sel + go; (i = page_item(page, n)) && i->type != IT_PHOTO; n += go) ;
        if (i) {
            select_line(n);
            photo_show(i);
        }
    }
}

/* ---- everything except the windows ---- */
static LONG timerMs = 1000;             /* the animations need the timer more often */

static void timer_start(void)
{
    timer->tr_node.io_Command = TR_ADDREQUEST;
    timer->tr_time.tv_secs = timerMs / 1000;
    timer->tr_time.tv_micro = timerMs % 1000 * 1000;
    SendIO((struct IORequest *)timer);
    timerRuns = TRUE;
}

/* The user has done something: the animations must not wait for the end of a long pause. */
static void timer_hurry(void)
{
    if (!modern || !timerRuns || timerMs < 100) return;
    AbortIO((struct IORequest *)timer);
    WaitIO((struct IORequest *)timer);
    timerMs = 40;
    timer_start();
}

static ULONG pump(ULONG also)
{
    static LONG lastSecond, paintMs;
    ULONG sigs;
    if (modern) {
        struct DateStamp a, b;
        DateStamp(&a);
        skin_paint();
        DateStamp(&b);
        paintMs = (b.ds_Tick - a.ds_Tick) * 20; /* rough, but sufficient */
    }
    sigs = Wait(also | 1UL << replyPort->mp_SigBit | 1UL << audioSig | 1UL << timerPort->mp_SigBit | player_signals() |
                      (photo.w ? 1UL << photo.w->UserPort->mp_SigBit : 0) | SIGBREAKF_CTRL_C);
    struct Req *q;
    BOOL second = FALSE;
    if (sigs & SIGBREAKF_CTRL_C) quit = TRUE;
    if (timerRuns && CheckIO((struct IORequest *)timer)) {
        WaitIO((struct IORequest *)timer);
        if (now_seconds() != lastSecond) {
            lastSecond = now_seconds();
            second = TRUE;
        }
        if (modern) {
            timerMs = skin_frame();
            if (timerMs < paintMs * 2) timerMs = paintMs * 2 > 500 ? 500 : paintMs * 2; /* a slow computer needs time for other things */
        }
        if (second) {
            shelves_tick();
            downloads_tick();
        }
        timer_start();
    }
    while ((q = (struct Req *)GetMsg(replyPort))) {
        if (q == dialogReq) { /* the server window is waiting for it and frees it */
            dialogReq = NULL;
            dialogAnswer = q;
            continue;
        }
        switch (q->op) {
        case OP_LIST:
            if (q->serial && q->serial == now.nextSerial) next_arrived(q);
            else if (q->serial == SERIAL_ALBUM) album_arrived(q);
            else if (!modern || !shelf_arrived(q)) page_arrived(q);
            break;
        case OP_PLAYINFO: playinfo_arrived(q); break;
        case OP_DOWNLOAD: download_arrived(q); break;
        case OP_POST: case OP_DELETE:
            if (q->serial == SERIAL_WATCHED && q->err != ERR_NONE) status_error(q->err, q->status); /* the next refresh shows the truth */
            break;
        case OP_IMAGE:
            if (q->serial == SERIAL_PHOTO) photo_arrived(q);
            else if (modern) {
                skin_image(q->path, q->image);
                q->image = NULL;
            } else image_arrived(q);
            break;
        case OP_CHECK:
            if (q->err == ERR_NONE) {
                scopy(serverName, q->info, sizeof serverName);
                status_page();
            }
            break;
        }
        req_free(q);
    }
    audio_tick();
    video_tick(sigs, second);
    photo_events();
    return sigs;
}

/* ---- settings windows ---- */
static struct Gadget *text_field(ULONG id, const char *text, LONG max, BOOL password)
{
    return (struct Gadget *)NewObject(STRING_GetClass(), NULL, GA_ID, id, GA_RelVerify, TRUE, GA_TabCycle, TRUE, STRINGA_TextVal, (ULONG)text,
                                      STRINGA_MaxChars, max, STRINGA_MinVisible, id == G_SEARCH ? 16 : 54, password ? STRINGA_HookType : TAG_IGNORE, SHK_PASSWORD,
                                      TAG_DONE);
}

static Object *label(int id)
{
    return NewObject(LABEL_GetClass(), NULL, LABEL_Text, (ULONG)T(id), TAG_DONE);
}

static struct Gadget *check_box(ULONG id, int text, BOOL on)
{
    return (struct Gadget *)NewObject(CHECKBOX_GetClass(), NULL, GA_ID, id, GA_RelVerify, TRUE, GA_TabCycle, TRUE, GA_Text, (ULONG)T(text),
                                      GA_Selected, on, CHECKBOX_TextPlace, PLACETEXT_RIGHT, TAG_DONE);
}

static struct Gadget *button(ULONG id, int text)
{
    return (struct Gadget *)NewObject(BUTTON_GetClass(), NULL, GA_ID, id, GA_RelVerify, TRUE, GA_TabCycle, TRUE, GA_Text, (ULONG)T(text), TAG_DONE);
}

static LONG number(struct Gadget *g, ULONG attr)
{
    ULONG v = 0;
    GetAttr(attr, (Object *)g, &v);
    return v;
}

static const char *text_of(struct Gadget *g)
{
    char *t = "";
    GetAttr(STRINGA_TextVal, (Object *)g, (ULONG *)&t);
    return t ? t : "";
}

static void set_text(struct Gadget *g, struct Window *w, ULONG attr, const char *t)
{
    SetGadgetAttrs(g, w, NULL, attr, (ULONG)t, TAG_DONE);
}

static void block_main(BOOL on)
{
    if (win) SetWindowPointer(win, on ? WA_BusyPointer : TAG_IGNORE, TRUE, TAG_DONE);
}

/* window.class knows no gadgets in the modern surface and would not let the window become smaller than it is */
static struct Window *open_window(void)
{
    struct Window *w = RA_OpenWindow(winObj);
    if (w && modern) WindowLimits(w, 520, 380, ~0, ~0);
    return w;
}

/* ignores what has been typed or clicked in the main window in the meantime */
static void flush_main(void)
{
    UWORD code;
    ULONG r;
    while (winObj && (r = RA_HandleInput(winObj, &code)) != WMHI_LASTMSG) {
        if ((r & WMHI_CLASSMASK) == WMHI_ICONIFY && RA_Iconify(winObj)) win = NULL;
        if ((r & WMHI_CLASSMASK) == WMHI_UNICONIFY && !(win = open_window())) quit = TRUE;
        if (modern) skin_dirty(SK_ALL);
    }
}

static void save_settings(void)
{
    if (!prefs_save()) status(T(S_E_SAVE));
}

/* Takes an address as it stands in a browser apart: "https://emby.example.org:8920/". FALSE: it contains a path, which ZEmby does
 * not support. c gets only the parts that are in the text. */
static BOOL parse_address(const char *t, struct Conn *c)
{
    const char *p;
    char *q;
    while (*t == ' ') t++;
    if ((p = strstr(t, "://"))) {
        BOOL s = (BOOL)(p > t && (p[-1] | 32) == 's');
        if (s != c->https && c->port == (c->https ? 8920 : 8096)) c->port = s ? 8920 : 8096;
        c->https = s;
        t = p + 3;
    }
    scopy(c->host, t, sizeof c->host);
    if ((q = strchr(c->host, ' '))) *q = 0;
    if ((q = strchr(c->host, '/'))) {
        if (q[1]) return FALSE;
        *q = 0;
    }
    if ((q = strchr(c->host, ':'))) {
        *q = 0;
        if (atol(q + 1) > 0 && atol(q + 1) < 65536) c->port = atol(q + 1);
    }
    return TRUE;
}

/* Address, user and password. The window stays open until the login has been successful. */
/* writes an address into the gadgets of the server window */
static void show_address(const struct Conn *c, struct Gadget *host, struct Gadget *port, struct Gadget *https, struct Window *w)
{
    char h[128];
    scopy(h, c->host, sizeof h);
    set_text(host, w, STRINGA_TextVal, h);
    SetGadgetAttrs(port, w, NULL, INTEGER_Number, c->port, TAG_DONE);
    SetGadgetAttrs(https, w, NULL, GA_Selected, c->https, TAG_DONE);
}

static void server_window(void)
{
    enum { HOST = 1, PORT, HTTPS, VERIFY, USER, PASS, FIND, CONNECT, CANCEL, INFO, LAST };
    struct Gadget *g[LAST];
    struct Window *w;
    struct Req *q, *waiting = NULL;
    struct Conn c;
    static char user[64];
    static char info[200];
    Object *o;
    struct Gadget *group = NULL;
    BOOL end = FALSE, success = FALSE;
    ULONG sig = 0, r;
    UWORD code;
    info[0] = 0;
    memset(g, 0, sizeof g);
    o = NewObject(WINDOW_GetClass(), NULL, WA_Title, (ULONG)T(S_W_SERVER), WA_PubScreen, (ULONG)scr, WA_Activate, TRUE, WA_CloseGadget, TRUE,
        WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_SizeGadget, TRUE, WINDOW_Position, WPOS_CENTERSCREEN, WINDOW_LockHeight, TRUE, WA_IDCMP,
        IDCMP_RAWKEY, WINDOW_ParentGroup, NewObject(LAYOUT_GetClass(), NULL, LAYOUT_Orientation, LAYOUT_ORIENT_VERT, LAYOUT_SpaceOuter, TRUE,
            LAYOUT_DeferLayout, TRUE,
            LAYOUT_AddChild, g[HOST] = text_field(HOST, cfg.host, 127, FALSE), CHILD_Label, label(S_L_HOST),
            LAYOUT_AddChild, g[PORT] = NewObject(INTEGER_GetClass(), NULL, GA_ID, PORT, GA_RelVerify, TRUE, GA_TabCycle, TRUE, INTEGER_Number,
                cfg.port, INTEGER_Minimum, 1, INTEGER_Maximum, 65535, INTEGER_MaxChars, 5, INTEGER_Arrows, FALSE, TAG_DONE),
            CHILD_Label, label(S_L_PORT),
            LAYOUT_AddChild, g[HTTPS] = check_box(HTTPS, S_L_HTTPS, cfg.https),
            LAYOUT_AddChild, g[VERIFY] = check_box(VERIFY, S_L_VERIFY, cfg.verify),
            LAYOUT_AddChild, g[USER] = text_field(USER, cfg.user, 63, FALSE), CHILD_Label, label(S_L_USER),
            LAYOUT_AddChild, g[PASS] = text_field(PASS, "", 100, TRUE), CHILD_Label, label(S_L_PASS),
            LAYOUT_AddChild, g[INFO] = NewObject(BUTTON_GetClass(), NULL, GA_ReadOnly, TRUE, BUTTON_BevelStyle, BVS_NONE, BUTTON_Transparent, TRUE,
                BUTTON_Justification, BCJ_LEFT, GA_Text, (ULONG) "", TAG_DONE),
            LAYOUT_AddChild, NewObject(LAYOUT_GetClass(), NULL, LAYOUT_EvenSize, TRUE,
                LAYOUT_AddChild, g[CONNECT] = button(CONNECT, S_L_CONNECT), LAYOUT_AddChild, g[FIND] = button(FIND, S_L_FIND),
                LAYOUT_AddChild, g[CANCEL] = button(CANCEL, S_L_CANCEL), TAG_DONE),
            CHILD_WeightedHeight, 0, TAG_DONE),
        TAG_DONE);
    if (!o || !(w = RA_OpenWindow(o))) {
        if (o) DisposeObject(o);
        return;
    }
    block_main(TRUE);
    GetAttr(WINDOW_SigMask, o, &sig);
    GetAttr(WINDOW_ParentGroup, o, (ULONG *)&group);
    ActivateLayoutGadget(group, w, NULL, (ULONG)g[!cfg.host[0] ? HOST : !cfg.user[0] ? USER : PASS]);
    while (!end && !quit) {
        pump(sig);
        if ((q = dialogAnswer)) { /* the answer to "find" or "connect" */
            BOOL login = (BOOL)(q->err == ERR_LOGIN), found = (BOOL)(q->err == ERR_NONE);
            dialogAnswer = waiting = NULL;
            if (q->op == OP_DISCOVER && q->err == ERR_NONE) {
                c = q->conn; /* the gadget copies the text */
                show_address(&c, g[HOST], g[PORT], g[HTTPS], w);
                fmt(info, sizeof info, T(S_L_FOUND), q->info);
            } else if (q->op == OP_DISCOVER)
                scopy(info, q->err == ERR_NOTCP ? err_text(q->err) : T(S_L_NOTFOUND), sizeof info);
            else if (q->err == ERR_NONE) { /* only now the settings are changed */
                play_stop(); /* first, so that the last position is reported to the old server */
                scopy(cfg.host, q->conn.host, sizeof cfg.host);
                cfg.port = q->conn.port;
                cfg.https = q->conn.https;
                cfg.verify = q->conn.verify;
                scopy(cfg.user, user, sizeof cfg.user);
                scopy(cfg.token, q->url, sizeof cfg.token);
                scopy(cfg.userId, q->source, sizeof cfg.userId);
                scopy(serverName, q->info, sizeof serverName);
                success = end = TRUE;
            } else {
                if (q->err == ERR_HTTP) fmt(info, sizeof info, T(S_E_HTTP), q->status);
                else scopy(info, err_text(q->err), sizeof info);
            }
            req_free(q);
            if (!end) {
                SetGadgetAttrs(g[CONNECT], w, NULL, GA_Disabled, FALSE, TAG_DONE);
                SetGadgetAttrs(g[FIND], w, NULL, GA_Disabled, FALSE, TAG_DONE);
                set_text(g[INFO], w, GA_Text, info);
                if (login) set_text(g[PASS], w, STRINGA_TextVal, "");
                ActivateLayoutGadget(group, w, NULL, (ULONG)g[login ? PASS : !found ? HOST : text_of(g[USER])[0] ? PASS : USER]); /* where something has to be typed */
            }
        }
        while ((r = RA_HandleInput(o, &code)) != WMHI_LASTMSG) {
            ULONG id = r & WMHI_GADGETMASK;
            if ((r & WMHI_CLASSMASK) == WMHI_CLOSEWINDOW || ((r & WMHI_CLASSMASK) == WMHI_RAWKEY && (r & WMHI_KEYMASK) == 0x45)) end = TRUE;
            if ((r & WMHI_CLASSMASK) != WMHI_GADGETUP) continue;
            if (id == HTTPS) { /* suggest the usual port */
                BOOL on = (BOOL)number(g[HTTPS], GA_Selected);
                LONG p = number(g[PORT], INTEGER_Number);
                if (on && p == 8096) SetGadgetAttrs(g[PORT], w, NULL, INTEGER_Number, 8920, TAG_DONE);
                if (!on && p == 8920) SetGadgetAttrs(g[PORT], w, NULL, INTEGER_Number, 8096, TAG_DONE);
            }
            if (id == CANCEL) end = TRUE;
            if ((id == FIND || id == CONNECT || (id == PASS && code != 9)) && !waiting && !end) {
                if (id != FIND && !text_of(g[HOST])[0]) continue;
                if (!(waiting = req_new(id == FIND ? OP_DISCOVER : OP_LOGIN, replyPort))) continue;
                if (id == FIND) scopy(info, T(S_L_FINDING), sizeof info);
                else {
                    memset(&c, 0, sizeof c); /* no token: we want a new one */
                    c.port = number(g[PORT], INTEGER_Number);
                    c.https = (BOOL)number(g[HTTPS], GA_Selected);
                    c.verify = (BOOL)number(g[VERIFY], GA_Selected);
                    if (!parse_address(text_of(g[HOST]), &c) || !c.host[0]) {
                        req_free(waiting);
                        waiting = NULL;
                        set_text(g[INFO], w, GA_Text, T(S_L_NOPATH));
                        continue;
                    }
                    show_address(&c, g[HOST], g[PORT], g[HTTPS], w);
                    waiting->conn = c;
                    scopy(user, text_of(g[USER]), sizeof user);
                    scopy(waiting->path, user, sizeof waiting->path);
                    scopy(waiting->body, text_of(g[PASS]), sizeof waiting->body);
                    fmt(info, sizeof info, T(S_CONNECTING), c.host);
                }
                dialogReq = waiting;
                SetGadgetAttrs(g[CONNECT], w, NULL, GA_Disabled, TRUE, TAG_DONE);
                SetGadgetAttrs(g[FIND], w, NULL, GA_Disabled, TRUE, TAG_DONE);
                set_text(g[INFO], w, GA_Text, info);
                send(&wLists, waiting);
            }
        }
    }
    DisposeObject(o);
    if (waiting) { /* cancelled while a request was on its way: pump() throws the answer away */
        waiting->cancelled = TRUE;
        dialogReq = NULL;
    }
    block_main(FALSE);
    flush_main();
    if (success) {
        wantServer = FALSE; /* an old request may have been refused in the meantime */
        save_settings();
        go_home();
    }
}

/* Kinora or another player, quality, music */
static void player_window(void)
{
    enum { WHICH = 1, KPATH, COMMAND, QUALITY, AUTONEXT, AHIUNIT, VOLUME, DOWNLOADS, LANGUAGE, SKIN, THEME, EFFECTS, SAVE, CANCEL, LAST };
    static const LONG rates[] = {0, 20, 10, 6, 4, 2};
    static char qtext[6][60];
    BOOL restart = FALSE;
    static STRPTR qlabels[7], plabels[3], llabels[12], slabels[4], tlabels[8];
    struct Gadget *g[LAST];
    struct Window *w;
    Object *o;
    LONG i, active = 0, language = 0;
    BOOL end = FALSE;
    ULONG sig = 0, r;
    UWORD code;
    memset(g, 0, sizeof g);
    for (i = 0; i < 6; i++) {
        fmt(qtext[i], sizeof qtext[i], T(i ? S_L_ALWAYS : S_L_ORIGINAL), rates[i]);
        qlabels[i] = qtext[i];
        if (cfg.transcode && cfg.bitrate == rates[i] * 1000) active = i;
    }
    llabels[0] = (STRPTR)T(S_L_AUTO); /* follows the Locale preferences */
    for (i = 0; i < 10 && lang_name(i); i++) {
        llabels[i + 1] = (STRPTR)lang_name(i);
        if (!strcmp(cfg.language, lang_code(i))) language = i + 1;
    }
    llabels[i + 1] = NULL;
    for (i = 0; i < 7 && skin_theme(i); i++) tlabels[i] = (STRPTR)skin_theme(i);
    tlabels[i] = NULL;
    slabels[0] = (STRPTR)T(S_L_AUTO);
    slabels[1] = (STRPTR)T(S_L_MODERN);
    slabels[2] = (STRPTR)T(S_L_CLASSIC);
    plabels[0] = (STRPTR)T(S_L_KINORA);
    plabels[1] = (STRPTR)T(S_L_OTHER);
    o = NewObject(WINDOW_GetClass(), NULL, WA_Title, (ULONG)T(S_W_PLAYER), WA_PubScreen, (ULONG)scr, WA_Activate, TRUE, WA_CloseGadget, TRUE,
        WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_SizeGadget, TRUE, WINDOW_Position, WPOS_CENTERSCREEN, WINDOW_LockHeight, TRUE, WA_IDCMP,
        IDCMP_RAWKEY, WINDOW_ParentGroup, NewObject(LAYOUT_GetClass(), NULL, LAYOUT_Orientation, LAYOUT_ORIENT_VERT, LAYOUT_SpaceOuter, TRUE,
            LAYOUT_DeferLayout, TRUE,
            LAYOUT_AddChild, g[WHICH] = NewObject(CHOOSER_GetClass(), NULL, GA_ID, WHICH, GA_RelVerify, TRUE, GA_TabCycle, TRUE, CHOOSER_PopUp, TRUE,
                CHOOSER_LabelArray, (ULONG)plabels, CHOOSER_Selected, cfg.player, TAG_DONE), CHILD_Label, label(S_L_VIDEO),
            LAYOUT_AddChild, g[KPATH] = NewObject(GETFILE_GetClass(), NULL, GA_ID, KPATH, GA_RelVerify, TRUE, GA_TabCycle, TRUE, GETFILE_TitleText,
                (ULONG) "Kinora", GETFILE_FullFile, (ULONG)cfg.kinora, GETFILE_RejectIcons, TRUE, TAG_DONE), CHILD_Label, label(S_L_KPATH),
            LAYOUT_AddChild, g[COMMAND] = text_field(COMMAND, cfg.command, 199, FALSE), CHILD_Label, label(S_L_COMMAND),
            LAYOUT_AddChild, g[QUALITY] = NewObject(CHOOSER_GetClass(), NULL, GA_ID, QUALITY, GA_RelVerify, TRUE, GA_TabCycle, TRUE, CHOOSER_PopUp,
                TRUE, CHOOSER_LabelArray, (ULONG)qlabels, CHOOSER_Selected, active, TAG_DONE), CHILD_Label, label(S_L_QUALITY),
            LAYOUT_AddChild, g[AUTONEXT] = check_box(AUTONEXT, S_L_AUTONEXT, cfg.autoNext),
            LAYOUT_AddChild, g[AHIUNIT] = NewObject(INTEGER_GetClass(), NULL, GA_ID, AHIUNIT, GA_RelVerify, TRUE, GA_TabCycle, TRUE, INTEGER_Number,
                cfg.ahiUnit, INTEGER_Minimum, 0, INTEGER_Maximum, 3, INTEGER_MaxChars, 2, INTEGER_Arrows, TRUE, TAG_DONE),
            CHILD_Label, label(S_L_AHI),
            LAYOUT_AddChild, g[VOLUME] = NewObject(INTEGER_GetClass(), NULL, GA_ID, VOLUME, GA_RelVerify, TRUE, GA_TabCycle, TRUE, INTEGER_Number,
                cfg.volume, INTEGER_Minimum, 0, INTEGER_Maximum, 100, INTEGER_MaxChars, 3, INTEGER_Arrows, TRUE, TAG_DONE),
            CHILD_Label, label(S_L_VOLUME),
            LAYOUT_AddChild, g[DOWNLOADS] = NewObject(GETFILE_GetClass(), NULL, GA_ID, DOWNLOADS, GA_RelVerify, TRUE, GA_TabCycle, TRUE,
                GETFILE_TitleText, (ULONG)T(S_DOWNLOAD), GETFILE_Drawer, (ULONG)cfg.downloads, GETFILE_DrawersOnly, TRUE, TAG_DONE),
            CHILD_Label, label(S_L_DOWNLOADS),
            LAYOUT_AddChild, g[LANGUAGE] = NewObject(CHOOSER_GetClass(), NULL, GA_ID, LANGUAGE, GA_RelVerify, TRUE, GA_TabCycle, TRUE,
                CHOOSER_PopUp, TRUE, CHOOSER_LabelArray, (ULONG)llabels, CHOOSER_Selected, language, TAG_DONE), CHILD_Label, label(S_L_LANGUAGE),
            LAYOUT_AddChild, g[SKIN] = NewObject(CHOOSER_GetClass(), NULL, GA_ID, SKIN, GA_RelVerify, TRUE, GA_TabCycle, TRUE, CHOOSER_PopUp, TRUE,
                CHOOSER_LabelArray, (ULONG)slabels, CHOOSER_Selected, cfg.skin, TAG_DONE), CHILD_Label, label(S_L_SKIN),
            LAYOUT_AddChild, g[THEME] = NewObject(CHOOSER_GetClass(), NULL, GA_ID, THEME, GA_RelVerify, TRUE, GA_TabCycle, TRUE, GA_Disabled, !modern,
                CHOOSER_PopUp, TRUE, CHOOSER_LabelArray, (ULONG)tlabels, CHOOSER_Selected, cfg.theme, TAG_DONE), CHILD_Label, label(S_L_THEME),
            LAYOUT_AddChild, g[EFFECTS] = check_box(EFFECTS, S_L_EFFECTS, cfg.effects),
            LAYOUT_AddChild, NewObject(LAYOUT_GetClass(), NULL, LAYOUT_EvenSize, TRUE, LAYOUT_AddChild, g[SAVE] = button(SAVE, S_L_SAVE),
                LAYOUT_AddChild, g[CANCEL] = button(CANCEL, S_L_CANCEL), TAG_DONE),
            CHILD_WeightedHeight, 0, TAG_DONE),
        TAG_DONE);
    if (!o || !(w = RA_OpenWindow(o))) {
        if (o) DisposeObject(o);
        return;
    }
    block_main(TRUE);
    GetAttr(WINDOW_SigMask, o, &sig);
    while (!end && !quit) {
        pump(sig);
        while ((r = RA_HandleInput(o, &code)) != WMHI_LASTMSG) {
            ULONG id = r & WMHI_GADGETMASK;
            if ((r & WMHI_CLASSMASK) == WMHI_CLOSEWINDOW || ((r & WMHI_CLASSMASK) == WMHI_RAWKEY && (r & WMHI_KEYMASK) == 0x45)) end = TRUE;
            if ((r & WMHI_CLASSMASK) != WMHI_GADGETUP) continue;
            if (id == KPATH || id == DOWNLOADS) DoMethod((Object *)g[id], GFILE_REQUEST, w);
            if (id == VOLUME) audio_volume(number(g[VOLUME], INTEGER_Number)); /* to be heard at once */
            if (id == CANCEL) end = TRUE;
            if (id == SAVE) {
                char *p = NULL;
                GetAttr(GETFILE_FullFile, (Object *)g[KPATH], (ULONG *)&p);
                if (p) scopy(cfg.kinora, p, sizeof cfg.kinora);
                p = NULL;
                GetAttr(GETFILE_Drawer, (Object *)g[DOWNLOADS], (ULONG *)&p);
                if (p) scopy(cfg.downloads, p[0] ? p : "PROGDIR:", sizeof cfg.downloads);
                scopy(cfg.command, text_of(g[COMMAND]), sizeof cfg.command);
                cfg.player = number(g[WHICH], CHOOSER_Selected);
                i = number(g[QUALITY], CHOOSER_Selected);
                if (i < 0 || i > 5) i = 0;
                cfg.transcode = i > 0;
                cfg.bitrate = rates[i] * 1000;
                cfg.autoNext = (BOOL)number(g[AUTONEXT], GA_Selected);
                cfg.ahiUnit = number(g[AHIUNIT], INTEGER_Number);
                cfg.volume = number(g[VOLUME], INTEGER_Number);
                i = number(g[LANGUAGE], CHOOSER_Selected);
                scopy(cfg.language, i > 0 ? lang_code(i - 1) : "", sizeof cfg.language); /* valid from the next start on */
                if (i != language || number(g[SKIN], CHOOSER_Selected) != cfg.skin) restart = TRUE;
                cfg.skin = number(g[SKIN], CHOOSER_Selected);
                if (modern) cfg.theme = number(g[THEME], CHOOSER_Selected);
                cfg.effects = (BOOL)number(g[EFFECTS], GA_Selected);
                skin_dirty(SK_ALL);
                save_settings();
                end = TRUE;
            }
        }
    }
    audio_volume(cfg.volume);
    DisposeObject(o);
    block_main(FALSE);
    flush_main();
    if (restart) status_hold(T(S_L_RESTART));
    update_buttons();
}

/* openurl.library (Aminet) opens web pages in the browser of the user. It is not part of AmigaOS and its headers are not part of
 * the NDK, so the only function we need is declared here: URL_OpenA(url, tags), offset -30. */
ULONG __URL_OpenA(__reg("a6") struct Library *, __reg("a0") const char *, __reg("a1") struct TagItem *) = "\tjsr\t-30(a6)";

/* Shows a text with buttons ("left|right") in the middle of our window. Returns 0 for the right button, 1 for the left one. */
static LONG message(char *b, const char *buttons)
{
    static struct EasyStruct es = {sizeof(struct EasyStruct), 0, ZEMBY_NAME, NULL, NULL};
    struct Window *w;
    LONG r = -2;
    es.es_TextFormat = "%s"; /* the text may contain a percent sign, for example in a path */
    es.es_GadgetFormat = (STRPTR)buttons;
    if ((w = BuildEasyRequestArgs(win, &es, 0, &b)) && w != (struct Window *)1) {
        if (win) {
            LONG x = win->LeftEdge + (win->Width - w->Width) / 2, y = win->TopEdge + (win->Height - w->Height) / 2;
            if (x + w->Width > scr->Width) x = scr->Width - w->Width;
            if (y + w->Height > scr->Height) y = scr->Height - w->Height;
            MoveWindow(w, (x < 0 ? 0 : x) - w->LeftEdge, (y < 0 ? 0 : y) - w->TopEdge);
        }
        while (r == -2 && !quit) { /* not EasyRequest(), because that would stop the music after the current title */
            pump(1UL << w->UserPort->mp_SigBit);
            r = SysReqHandler(w, NULL, FALSE);
        }
        FreeSysRequest(w);
    }
    flush_main();
    return r;
}

static void about(void)
{
    static char b[600], buttons[60];
    struct Library *openUrl = OpenLibrary("openurl.library", 1);
    LONG r;
    fmt(b, sizeof b, T(S_ABOUT), ZEMBY_NAME, ZEMBY_VERSION, ZEMBY_URL);
    fmt(buttons, sizeof buttons, openUrl ? "%s|%s" : "%s", T(openUrl ? S_WEB : S_OK), T(S_OK));
    r = message(b, buttons);
    if (openUrl) {
        if (r == 1) __URL_OpenA(openUrl, ZEMBY_URL, NULL);
        CloseLibrary(openUrl);
    }
}

/* Are Kinora, AmiSSL and AHI there and new enough? Asked at the start and after the settings have been changed. */
static void versions_check(void)
{
    static char text[1400], state[40];
    char buttons[80];
    check_versions(text, sizeof text, state, sizeof state);
    if (!strcmp(state, cfg.checked)) return; /* everything is fine, or the user knows it already */
    if (cfg.checked[0]) { /* something has changed: from now on messages are shown again */
        cfg.checked[0] = 0;
        settings_changed();
    }
    if (!state[0]) return;
    fmt(buttons, sizeof buttons, "%s|%s", T(S_C_HIDE), T(S_OK));
    if (message(text, buttons) == 1) {
        scopy(cfg.checked, state, sizeof cfg.checked);
        settings_changed();
    }
}

/* ---- main window ---- */
/* The window of the modern surface is empty: skin.c draws everything. */
static BOOL window_modern(void)
{
    LONG sw = scr->Width, sh = scr->Height - scr->BarHeight - 1;
    LONG ww = sw * 94 / 100, wh = sh * 94 / 100;
    if (ww > 1280) ww = sw * 80 / 100;
    if (wh > 860) wh = sh * 84 / 100;
    winObj = NewObject(WINDOW_GetClass(), NULL, WA_Title, (ULONG)ZEMBY_TITLE, WA_ScreenTitle, (ULONG)ZEMBY_TITLE " " ZEMBY_VERSION, WA_PubScreen,
        (ULONG)scr, WA_Activate, TRUE, WA_CloseGadget, TRUE, WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_SizeGadget, TRUE, WA_SizeBBottom, TRUE,
        WA_Width, ww, WA_Height, wh, WA_Left, (sw - ww) / 2, WA_Top, scr->BarHeight + 1 + (sh - wh) / 2,
        WA_SmartRefresh, TRUE, WA_ReportMouse, TRUE, WINDOW_IconifyGadget, TRUE, WINDOW_IconTitle,
        (ULONG)ZEMBY_NAME, WINDOW_AppPort, (ULONG)appPort, WINDOW_Icon, (ULONG)GetDiskObject("PROGDIR:" ZEMBY_NAME), WINDOW_MenuStrip, (ULONG)menu,
        WA_NewLookMenus, TRUE, WA_IDCMP, IDCMP_RAWKEY | IDCMP_NEWSIZE | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_ACTIVEWINDOW |
        IDCMP_INACTIVEWINDOW, TAG_DONE);
    if (!winObj) return FALSE;
    win = open_window();
    return (BOOL)(win != NULL);
}

static BOOL window_create(void)
{
    static struct ColumnInfo columns[] = {{55, NULL, CIF_WEIGHTED}, {32, NULL, CIF_WEIGHTED}, {13, NULL, CIF_WEIGHTED}, {-1, (STRPTR)~0UL, ~0UL}};
    static STRPTR iconTitle = ZEMBY_NAME;
    LONG sw = scr->Width, sh = scr->Height - scr->BarHeight - 1;
    LONG ww = sw > 1000 ? 860 : sw * 95 / 100, wh = sh > 700 ? 560 : sh * 95 / 100;
    columns[0].ci_Title = (STRPTR)T(S_COL_NAME);
    columns[1].ci_Title = (STRPTR)T(S_COL_INFO);
    columns[2].ci_Title = (STRPTR)T(S_COL_TIME);

    winObj = NewObject(WINDOW_GetClass(), NULL, WA_Title, (ULONG)ZEMBY_TITLE, WA_ScreenTitle, (ULONG)ZEMBY_TITLE " " ZEMBY_VERSION, WA_PubScreen, (ULONG)scr,
        WA_Activate, TRUE, WA_CloseGadget, TRUE, WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_SizeGadget, TRUE, WA_Width, ww, WA_Height, wh, WA_Left,
        (sw - ww) / 2, WA_Top, scr->BarHeight + 1 + (sh - wh) / 2, WINDOW_IconifyGadget, TRUE, WINDOW_IconTitle, (ULONG)iconTitle, WINDOW_AppPort, (ULONG)appPort,
        WINDOW_Icon, (ULONG)GetDiskObject("PROGDIR:" ZEMBY_NAME), WINDOW_MenuStrip, (ULONG)menu, WA_NewLookMenus, TRUE, WA_IDCMP,
        IDCMP_RAWKEY | IDCMP_NEWSIZE, WINDOW_ParentGroup, NewObject(LAYOUT_GetClass(), NULL, LAYOUT_Orientation, LAYOUT_ORIENT_VERT,
            LAYOUT_SpaceOuter, TRUE, LAYOUT_DeferLayout, TRUE,
            LAYOUT_AddChild, NewObject(LAYOUT_GetClass(), NULL,
                LAYOUT_AddChild, gad[G_BACK] = button(G_BACK, S_BACK), CHILD_WeightedWidth, 0,
                LAYOUT_AddChild, gad[G_HOME] = button(G_HOME, S_HOME), CHILD_WeightedWidth, 0,
                LAYOUT_AddChild, gad[G_SEARCH] = text_field(G_SEARCH, "", 100, FALSE), CHILD_Label, label(S_SEARCH), TAG_DONE),
            CHILD_WeightedHeight, 0,
            LAYOUT_AddChild, NewObject(LAYOUT_GetClass(), NULL,
                LAYOUT_AddChild, gad[G_LIST] = NewObject(LISTBROWSER_GetClass(), NULL, GA_ID, G_LIST, GA_RelVerify, TRUE, LISTBROWSER_Labels,
                    (ULONG)&nodes, LISTBROWSER_ColumnInfo, (ULONG)columns, LISTBROWSER_ColumnTitles, TRUE, LISTBROWSER_ShowSelected, TRUE,
                    LISTBROWSER_Separators, FALSE, LISTBROWSER_Spacing, 1, LISTBROWSER_AutoWheel, TRUE, LISTBROWSER_Striping, LBS_ROWS, TAG_DONE), CHILD_WeightedWidth, 60,
                LAYOUT_WeightBar, TRUE,
                LAYOUT_AddChild, detailGad = NewObject(SPACE_GetClass(), NULL, SPACE_BevelStyle, BVS_GROUP, SPACE_Transparent, TRUE, SPACE_MinWidth, 120,
                    SPACE_MinHeight, 80, SPACE_RenderHook, (ULONG)&detailHook, TAG_DONE), CHILD_WeightedWidth, 40, TAG_DONE),
            LAYOUT_AddChild, NewObject(LAYOUT_GetClass(), NULL,
                LAYOUT_AddChild, gad[G_PLAY] = button(G_PLAY, S_PLAY), LAYOUT_AddChild, gad[G_RESUME] = button(G_RESUME, S_RESUME),
                LAYOUT_AddChild, gad[G_WATCHED] = button(G_WATCHED, S_UNWATCHED), LAYOUT_AddChild, gad[G_PREV] = button(G_PREV, S_PREV),
                CHILD_WeightedWidth, 0, LAYOUT_AddChild, gad[G_PAUSE] = button(G_PAUSE, S_PAUSE), LAYOUT_AddChild, gad[G_STOP] = button(G_STOP, S_STOP),
                LAYOUT_AddChild, gad[G_NEXT] = button(G_NEXT, S_NEXT), CHILD_WeightedWidth, 0, TAG_DONE),
            CHILD_WeightedHeight, 0,
            LAYOUT_AddChild, gad[G_STATUS] = NewObject(BUTTON_GetClass(), NULL, GA_ReadOnly, TRUE, BUTTON_BevelStyle, BVS_NONE, BUTTON_Transparent, TRUE,
                BUTTON_Justification, BCJ_LEFT, GA_Text, (ULONG) "", TAG_DONE), CHILD_WeightedHeight, 0, TAG_DONE),
        TAG_DONE);
    if (!winObj) return FALSE;
    SetGadgetAttrs(gad[G_WATCHED], NULL, NULL, GA_Text, (ULONG)T(S_WATCHED), TAG_DONE);
    win = open_window();
    return (BOOL)(win != NULL);
}

static void menu_create(void)
{
    static struct NewMenu nm[] = {{NM_TITLE, NULL}, {NM_ITEM, NULL, "S", 0, 0, (APTR)M_SERVER}, {NM_ITEM, NULL, "P", 0, 0, (APTR)M_PLAYER},
                                  {NM_ITEM, NULL, "R", 0, 0, (APTR)M_REFRESH}, {NM_ITEM, NM_BARLABEL}, {NM_ITEM, NULL, "D", 0, 0, (APTR)M_DOWNLOAD},
                                  {NM_ITEM, NULL, NULL, 0, 0, (APTR)M_CANCEL}, {NM_ITEM, NM_BARLABEL}, {NM_ITEM, NULL, "?", 0, 0, (APTR)M_ABOUT},
                                  {NM_ITEM, NULL, "Q", 0, 0, (APTR)M_QUIT}, {NM_END}};
    APTR vi = GetVisualInfoA(scr, NULL);
    nm[0].nm_Label = (STRPTR)T(S_M_PROJECT);
    nm[1].nm_Label = (STRPTR)T(S_M_SERVER);
    nm[2].nm_Label = (STRPTR)T(S_M_PLAYER);
    nm[3].nm_Label = (STRPTR)T(S_M_REFRESH);
    nm[5].nm_Label = (STRPTR)T(S_DOWNLOAD);
    nm[6].nm_Label = (STRPTR)T(S_D_CANCEL);
    nm[8].nm_Label = (STRPTR)T(S_M_ABOUT);
    nm[9].nm_Label = (STRPTR)T(S_M_QUIT);
    if (vi && (menu = CreateMenusA(nm, NULL)) && !LayoutMenus(menu, vi, GTMN_NewLookMenus, TRUE, TAG_DONE)) {
        FreeMenus(menu);
        menu = NULL;
    }
    if (vi) FreeVisualInfo(vi);
}

static void refresh(void)
{
    if (!page || page->home) {
        go_home();
        return;
    }
    if (modern) {
        skin_failure(NULL, 0);
        skin_retry();
    }
    nodes_detach();
    lists_free(page->lists);
    page->lists = page->last = NULL;
    page->loaded = page->total = page->sel = 0;
    page_load();
    page_show();
}

void select_line(LONG n)
{
    if (!page || !page_item(page, n)) return;
    page->sel = n;
    page->touched = TRUE;
    if (modern) skin_reveal();
    else SetGadgetAttrs(gad[G_LIST], win, NULL, LISTBROWSER_Selected, n, LISTBROWSER_MakeVisible, n, TAG_DONE);
    detail_show();
    update_buttons();
}

static void toggle_watched(void)
{
    struct Item *i = selected();
    struct Req *q;
    if (!i || !(q = req_new(i->played ? OP_DELETE : OP_POST, replyPort))) return;
    fmt(q->path, sizeof q->path, "/Users/%s/PlayedItems/%s", cfg.userId, i->id);
    q->serial = SERIAL_WATCHED;
    send(&wLists, q);
    i->played = !i->played;
    i->posMs = 0;
    if (i->played) i->unplayed = 0;
    item_changed(i);
    update_buttons();
}

static void play_button(BOOL resume)
{
    struct Item *i = selected();
    if (!i) return;
    if (i->type == IT_ALBUM) {
        open_item(i);
        if (page) page->playFirst = TRUE;
    } else if (i->type == IT_PHOTO)
        photo_show(i);
    else
        play_item(i, resume);
}

static void menu_event(UWORD code)
{
    while (code != MENUNULL && menu) {
        struct MenuItem *m = ItemAddress(menu, code);
        if (!m) break;
        code = m->NextSelect;
        switch ((ULONG)GTMENUITEM_USERDATA(m)) {
        case M_SERVER: wantServer = TRUE; break;
        case M_PLAYER:
            player_window();
            versions_check();
            break;
        case M_REFRESH: refresh(); break;
        case M_DOWNLOAD: download(selected()); break;
        case M_CANCEL: downloads_cancel(); break;
        case M_ABOUT: about(); break;
        case M_QUIT:
            if (may_quit()) quit = TRUE;
            break;
        }
    }
}

/* what the buttons do */
void action(LONG g)
{
    if (gadOff[g]) return;
    switch (g) {
    case G_BACK: page_back(); break;
    case G_HOME: go_home(); break;
    case G_PLAY: play_button(FALSE); break;
    case G_RESUME: play_button(TRUE); break;
    case G_WATCHED: toggle_watched(); break;
    case G_DOWNLOAD: download(selected()); break;
    case G_ABORT: downloads_cancel(); break;
    case G_PREV: play_neighbour(-1); break;
    case G_NEXT: play_neighbour(1); break;
    case G_PAUSE: play_pause(); break;
    case G_STOP: play_stop(); break;
    }
}

static void key(UWORD code)
{
    ULONG qual = 0;
    LONG step;
    GetAttr(WINDOW_Qualifier, winObj, &qual);
    step = qual & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT) ? 10 : 1;
    switch (code) {
    case 0x4C: /* cursor up, with shift ten lines */
        if (page) select_line(page->sel - step < 0 ? 0 : page->sel - step);
        break;
    case 0x4D:
        if (page) {
            while (step > 1 && !page_item(page, page->sel + step)) step--;
            select_line(page->sel + step);
        }
        break;
    }
    if (qual & IEQUALIFIER_REPEAT) return; /* a key that is held down must not do the same again and again */
    switch (code) {
    case 0x43: case 0x44: case 0x4E: open_item(selected()); break; /* enter, return, cursor right */
    case 0x41: case 0x45: case 0x4F: page_back(); break;           /* backspace, esc, cursor left */
    case 0x40: play_pause(); break;                                /* space */
    }
}

static void window_events(void)
{
    ULONG r, v;
    UWORD code = 0;
    while (!quit && winObj && (r = RA_HandleInput(winObj, &code)) != WMHI_LASTMSG) {
        switch (r & WMHI_CLASSMASK) {
        case WMHI_CLOSEWINDOW:
            if (may_quit()) quit = TRUE;
            break;
        case WMHI_ICONIFY:
            if (RA_Iconify(winObj)) win = NULL;
            break;
        case WMHI_UNICONIFY:
            win = open_window();
            if (!win) quit = TRUE;
            if (modern) skin_dirty(SK_ALL);
            break;
        case WMHI_NEWSIZE: /* the cover may be larger or smaller now */
            if (modern) skin_dirty(SK_ALL);
            else detail_show();
            break;
        case WMHI_MENUPICK: menu_event(code); break;
        case WMHI_RAWKEY:
            if (modern) {
                struct InputEvent ie; /* which character is on this key? That depends on the keymap of the user. */
                ULONG q = 0;
                char c[4] = {0};
                GetAttr(WINDOW_Qualifier, winObj, &q);
                memset(&ie, 0, sizeof ie);
                ie.ie_Class = IECLASS_RAWKEY;
                ie.ie_Code = r & WMHI_KEYMASK;
                ie.ie_Qualifier = q;
                if ((q & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND)) || (r & 0x80) || MapRawKey(&ie, c, 4, NULL) != 1) c[0] = 0;
                timer_hurry();
                skin_key(r & WMHI_KEYMASK, c[0], (BOOL)((q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0), (BOOL)((q & IEQUALIFIER_REPEAT) != 0));
            } else
                key(r & WMHI_KEYMASK);
            break;
        case WMHI_GADGETUP:
            switch (r & WMHI_GADGETMASK) {
            case G_SEARCH:
                if (code != 9) search(); /* 9 = left with the tab key */
                break;
            case G_LIST:
                if (!page) break;
                v = number(gad[G_LIST], LISTBROWSER_Selected);
                if ((LONG)v >= 0 && v != page->sel) {
                    page->sel = v;
                    detail_show();
                    update_buttons();
                }
                if (number(gad[G_LIST], LISTBROWSER_RelEvent) & LBRE_DOUBLECLICK) open_item(selected());
                break;
            default: action(r & WMHI_GADGETMASK); break;
            }
            break;
        case WMHI_MOUSEBUTTONS:
        case WMHI_MOUSEMOVE:
            if (!modern || !win) break;
            timer_hurry();
            skin_mouse(win->MouseX - win->BorderLeft, win->MouseY - win->BorderTop, (BOOL)(code == SELECTDOWN),
                       (BOOL)((r & WMHI_CLASSMASK) == WMHI_MOUSEBUTTONS));
            break;
        }
    }
}

LONG gui_run(void)
{
    LONG rc = RETURN_FAIL;
    ULONG sig;
    struct Req *q;
    NewList(&nodes);
    InitSemaphore(&detail.sem);
    if (!libs_open()) goto end;
    if (!(scr = LockPubScreen(NULL)) || !(dri = GetScreenDrawInfo(scr))) goto end;
    image_open(scr);
    menu_create();
    if (!(replyPort = CreateMsgPort()) || !(appPort = CreateMsgPort()) || !(timerPort = CreateMsgPort())) goto end;
    if (!(timer = (struct timerequest *)CreateIORequest(timerPort, sizeof *timer))) goto end;
    if (OpenDevice(TIMERNAME, UNIT_VBLANK, (struct IORequest *)timer, 0)) goto end;
    if ((audioSig = AllocSignal(-1)) < 0 || !player_init()) goto end;
    if (!worker_start(&wLists, "ZEmby lists") || !worker_start(&wImages, "ZEmby pictures") || !worker_start(&wFiles, "ZEmby files")) goto end;
    if (!audio_start(FindTask(NULL), 1UL << audioSig)) goto end;
    modern = image_truecolor() && cfg.skin != SKIN_CLASSIC;
    if (modern) skin_open(scr->Width >= 1700);
    if (!(modern ? window_modern() : window_create())) goto end;
    timer_start();
    rc = RETURN_OK;

    go_home();
    if (!cfg.token[0]) wantServer = TRUE; /* the versions are checked after that */
    else if ((q = req_new(OP_CHECK, replyPort))) send(&wLists, q); /* only for the name of the server */
    if (!wantServer) versions_check();
    while (!quit) {
        if (wantServer) {
            wantServer = FALSE;
            server_window();
            versions_check();
            continue;
        }
        sig = 0;
        GetAttr(WINDOW_SigMask, winObj, &sig);
        pump(sig | 1UL << appPort->mp_SigBit);
        window_events();
    }
    shelves_cancel(); /* before the workers end and free the requests */
    play_stop(); /* the server learns the last position */
    status(T(S_QUITTING));
    if (modern) skin_paint();
    if (cfgChanged) prefs_save();

end:
    photo_close();
    if (win && player_must_wait()) {
        status(T(S_P_WAIT));
        if (modern) skin_paint();
    }
    player_exit(); /* first, as long as the window can still show what we are waiting for */
    audio_quit();
    downloads_cancel();
    if (replyPort) {
        worker_stop(&wFiles, replyPort);
        worker_stop(&wImages, replyPort);
        worker_stop(&wLists, replyPort);
    }
    pages_free();
    list_free(now.queue);
    image_free(detail.image);
    skin_exit();
    if (winObj) DisposeObject(winObj);
    winObj = NULL;
    win = NULL;
    if (menu) FreeMenus(menu);
    if (timerRuns) {
        AbortIO((struct IORequest *)timer);
        WaitIO((struct IORequest *)timer);
    }
    if (audioSig >= 0) FreeSignal(audioSig);
    if (timer) {
        if (timer->tr_node.io_Device) CloseDevice((struct IORequest *)timer);
        DeleteIORequest((struct IORequest *)timer);
    }
    if (timerPort) DeleteMsgPort(timerPort);
    if (appPort) DeleteMsgPort(appPort);
    if (replyPort) DeleteMsgPort(replyPort);
    image_close();
    if (dri) FreeScreenDrawInfo(scr, dri);
    if (scr) UnlockPubScreen(NULL, scr);
    libs_close();
    return rc;
}
