/* ZEmby for AmigaOS - what the two surfaces share
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * gui.c contains the logic (pages, playing, main loop) and the classic surface made of ReAction gadgets.
 * skin.c draws the modern surface. It only shows the data declared here and calls the functions declared here.
 */
#ifndef ZEMBY_GUI_H
#define ZEMBY_GUI_H

struct Page {
    struct Page *up;                    /* the page the user came from */
    char title[128];
    char path[700];                     /* address of the list, without StartIndex */
    struct ItemList *lists, *last;      /* the entries, in one or more parts */
    LONG loaded, total, sel;            /* number of entries, number on the server, selected line */
    ULONG serial;                       /* number of the request that belongs to this page */
    BOOL home, season, loading, playFirst;
    BOOL whole;                         /* the contents of a folder; FALSE: found somewhere in the library (search, start page) */
    /* only for the modern surface: */
    struct ItemList *queries;           /* start page: "continue watching", "next episodes", "recently added" */
    ULONG shelfSerial[3];               /* start page: requests for the contents of these three */
    struct Req *shelfReq[3];            /* the requests themselves as long as they are on their way */
    LONG stale;                         /* start page: seconds until the shelves are loaded again, 0 = they are up to date */
    BOOL touched;                       /* the user has selected something */
    ULONG number;                       /* every page gets its own */
    LONG scroll;                        /* position in pixels */
};

struct Now {
    struct ItemList *queue;             /* a copy, because the user may leave the page */
    struct Item *cur;
    BOOL music, active, paused, reported, transcoded;
    LONG startMs, pos, lastReport;
    ULONG serial, nextSerial;           /* requests for the address of the film and for the next episode */
    char session[64], source[80];
};

enum { G_BACK = 1, G_HOME, G_SEARCH, G_LIST, G_PLAY, G_RESUME, G_WATCHED, G_PREV, G_PAUSE, G_STOP, G_NEXT, G_DOWNLOAD, G_ABORT, G_STATUS, G_COUNT };

/* ---- gui.c ---- */
extern struct Page *page;               /* the page being shown */
extern struct Now now;                  /* what is being played */
extern struct Window *win;              /* NULL while the program is an icon */
extern BOOL gadOff[G_COUNT];            /* actions that are not possible at the moment */
extern char serverName[80];
struct Item *page_item(struct Page *p, LONG n);
struct Item *selected(void);
void item_name(struct Item *i, char *b, LONG size);
void item_info(struct Item *i, char *b, LONG size);
BOOL is_video(struct Item *i);
void select_line(LONG n);
void open_item(struct Item *i);
void action(LONG gadget);               /* the same as a click on this button */
void search_for(const char *t);
void play_seek(LONG ms);
void change_volume(LONG step);
LONG downloads_state(char *name, LONG size); /* percent of the current download; -1 = there is none; name = "3x title" */
BOOL request_image(const char *path);   /* the picture comes back with skin_image() */
void page_root(void);                   /* back to the start page */
void settings_changed(void);            /* they are saved when the program ends */

/* ---- skin.c ---- */
enum { SK_HEAD = 1, SK_PATH = 2, SK_SIDE = 4, SK_CONTENT = 8, SK_DETAIL = 16, SK_PLAYER = 32, SK_STATUS = 64, SK_ALL = 127 };
void skin_open(LONG large);
void skin_exit(void);
void skin_dirty(LONG parts);            /* these parts have to be drawn again */
void skin_page(void);                   /* another page or a new list */
void skin_reveal(void);                 /* the selection has been moved: scroll to it */
void skin_status(const char *t);
void skin_failure(const char *t, LONG code); /* a message that cannot be overlooked; NULL = away with it */
void skin_image(const char *path, struct Picture *m); /* m = NULL: there is none */
void skin_retry(void);                  /* tries the covers again that could not be loaded */
void skin_paint(void);                  /* draws everything that is out of date */
LONG skin_frame(void);                  /* next step of the animations; returns the time until the following one in ms */
void skin_key(UWORD raw, char ascii, BOOL shift, BOOL repeat);
void skin_mouse(LONG x, LONG y, BOOL down, BOOL click);
BOOL skin_typing(void);                 /* is the search field active? */
const char *skin_theme(LONG n);         /* names of the colour themes, NULL after the last one */
#endif
