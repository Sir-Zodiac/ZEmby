/* ZEmby for AmigaOS
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Additional attribution term (GPL section 7b): see the file NOTICE.
 */
#ifndef ZEMBY_COMMON_H
#define ZEMBY_COMMON_H

#include <string.h>
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>

#define ZEMBY_NAME    "ZEmby"
#define ZEMBY_TITLE "ZEmby - THE Emby client"
#define ZEMBY_URL     "https://github.com/Sir-Zodiac/ZEmby"
#define ZEMBY_VERSION "1.4.6"
#define ZEMBY_DATE    "29.12.2026"
#define ZEMBY_BUILD_DAY 17894 /* days from 1.1.1978 to 29.12.2026 */
#define ZEMBY_DIR     "ENVARC:ZEmby"
#define OLD_DIR      "ENVARC:Zody" /* the program had this name up to version 1.4.4 */

/* ---- settings (prefs.c) ---- */
struct Settings {
    char host[128];
    LONG port;
    BOOL https, verify;
    char user[64];
    char userId[48];
    char token[80];      /* access token; the password itself is never stored */
    char deviceId[40];
    char language[8];    /* "" = automatic, "de", "en" */
    LONG player;         /* PLAYER_... */
    char kinora[160];    /* path of Kinora */
    char command[200];   /* command line of another player, %u = address */
    LONG bitrate;        /* kbit/s, 0 = original quality */
    BOOL transcode;      /* always let the server convert videos */
    BOOL autoNext;       /* play the next episode */
    LONG ahiUnit;
    LONG volume;         /* 0..100 */
    LONG skin;           /* SKIN_...: surface */
    LONG theme;          /* colours of the modern surface */
    BOOL effects;        /* its animations */
    char downloads[200]; /* directory for downloads */
    char log[100];
    char checked[40];    /* the message about missing versions that the user does not want to see again */
};
enum { SKIN_AUTO, SKIN_MODERN, SKIN_CLASSIC };
enum { PLAYER_KINORA, PLAYER_OTHER };
extern struct Settings cfg;
void prefs_load(void);
BOOL prefs_save(void);

/* ---- versions of Kinora, AmiSSL and AHI (check.c) ---- */
void check_versions(char *text, LONG size, char *state, LONG stateSize);
BOOL check_kinora(char *why, LONG size);

/* ---- errors ---- */
enum { ERR_NONE, ERR_NOTCP, ERR_NOSSL, ERR_CONNECT, ERR_CERT, ERR_HTTP, ERR_LOGIN, ERR_DATA, ERR_MEMORY, ERR_ABORT, ERR_FILE };

/* ---- media items ---- */
enum ItemType { IT_OTHER, IT_VIEW, IT_FOLDER, IT_MOVIE, IT_SERIES, IT_SEASON, IT_EPISODE, IT_ARTIST, IT_ALBUM, IT_AUDIO, IT_PHOTO,
                IT_VIDEO, IT_QUERY, IT_MORE };
struct Item {
    struct Item *next;
    LONG  type;                  /* IT_... */
    BOOL  folder, played, favorite;
    char *id, *name;
    char *seriesId;
    char *sub;                   /* series or album name, "" */
    char *artist;
    char *overview;
    char *collection;            /* kind of a view: movies, tvshows, music, ... */
    char *imageId, *imageTag;    /* "" = no picture */
    char *path;                  /* IT_QUERY: address of the list */
    LONG  posMs, runMs;          /* position to continue, running time (milliseconds) */
    LONG  year, index, parentIndex, unplayed;
};
struct ItemList {
    APTR  pool;
    struct Item *first;
    LONG  count;                 /* items in this list */
    LONG  total;                 /* items on the server */
    struct ItemList *next;       /* following part of a long list */
    const char *title;           /* only on the start page of the modern surface: heading of the shelf, */
    LONG  order, scroll;         /* its place, and the first entry that is visible */
};
struct ItemList *list_new(void);
void list_free(struct ItemList *l);
struct Item *list_add(struct ItemList *l);
char *list_str(struct ItemList *l, const char *s);

/* ---- pictures (image.c) ---- */
struct Picture {
    LONG  w, h;
    UBYTE rgb[1];                /* w * h * 3 bytes */
};
struct Picture *image_decode(const UBYTE *data, LONG len);
void image_free(struct Picture *i);
void image_draw(struct Picture *img, struct RastPort *rp, LONG x, LONG y);
BOOL image_open(struct Screen *s);   /* prepares drawing on this screen */
void image_close(void);
BOOL image_truecolor(void);          /* is it a graphics card with more than 256 colours? */
void image_copy(APTR pixels, LONG row, LONG sx, LONG sy, struct RastPort *rp, LONG x, LONG y, LONG w, LONG h);

/* ---- network (net.c): one context per process ---- */
struct Conn {                    /* which server, and who we are there; a copy of the settings for one request */
    char host[128];
    LONG port;
    BOOL https, verify;
    char userId[48], token[80];
};
void conn_from_settings(struct Conn *c);
struct Net;
void net_use(struct Net *n, const struct Conn *c, volatile BOOL *cancel, BOOL last); /* for the following requests */
extern volatile BOOL netStop;    /* the program is ending: give up everything that waits */
struct Net *net_open(LONG *err);
void net_close(struct Net *n);
struct Reply { char *data; LONG len, status; };
LONG net_request(struct Net *n, const char *method, const char *path, const char *body, const char *type, struct Reply *r);
LONG net_stream_open(struct Net *n, const char *path, LONG *status); /* leaves the connection open after the header */
LONG net_length(struct Net *n);  /* size of the content of this stream, -1 = unknown */
LONG net_stream_read(struct Net *n, void *buf, LONG size, ULONG *sigs, BOOL *timeout); /* 0 = end, -1 = error, -2 = signal */
void net_stream_close(struct Net *n);
BOOL net_discover(struct Net *n, struct Conn *found, char *name, LONG nameSize);
void url_encode(char *out, const char *in, LONG size);          /* Latin-1 -> UTF-8, percent encoded */

/* ---- background work (worker.c) ---- */
enum Op { OP_LOGIN, OP_CHECK, OP_LIST, OP_IMAGE, OP_PLAYINFO, OP_POST, OP_DELETE, OP_DISCOVER, OP_DOWNLOAD, OP_QUIT };
struct Req {
    struct Message msg;
    LONG  op, err, status;
    ULONG serial;                /* to recognize answers that nobody waits for any more */
    volatile BOOL cancelled;     /* set by the window: the answer is not needed any more */
    struct Conn conn;            /* the settings may change while a request is on its way */
    char  path[700];
    char  body[900];
    /* results */
    struct ItemList *list;
    struct Picture *image;
    char  url[900];              /* OP_PLAYINFO: address for the player */
    char  session[64], source[80];
    char  info[200];             /* OP_PLAYINFO: "H.264 1920x1080, AAC"; OP_LOGIN: server name */
    BOOL  transcoded;
    LONG  runMs;
    volatile LONG doneKB, totalKB; /* OP_DOWNLOAD: progress, may be read at any time */
};
struct Worker { struct Process *proc; struct MsgPort *port; };
BOOL worker_start(struct Worker *w, const char *name);
void worker_stop(struct Worker *w, struct MsgPort *reply);
struct Req *req_new(LONG op, struct MsgPort *reply);
void req_send(struct Worker *w, struct Req *r);
void req_free(struct Req *r);

/* ---- downloads (download.c) ---- */
LONG download_item(struct Net *n, struct Req *q);
void clean_name(char *out, const char *in, LONG size);

/* ---- music (audio.c) ---- */
enum { AU_STOPPED, AU_BUFFERING, AU_PLAYING, AU_ENDED, AU_ERROR };
BOOL audio_start(struct Task *notify, ULONG sig);
void audio_quit(void);
void audio_play(const char *itemId, const char *session, LONG startMs);
void audio_stop(void);
void audio_volume(LONG percent);
LONG audio_position(void);       /* milliseconds */
BOOL audio_samples(WORD *out, LONG n); /* what can be heard right now (mono), for the display */
extern volatile LONG audioState, audioError;

/* ---- video players (player.c) ---- */
enum { PS_IDLE, PS_STARTING, PS_OPENING, PS_PLAYING, PS_PAUSED };
enum { PE_NONE, PE_STARTED, PE_PROGRESS, PE_ENDED, PE_STOPPED, PE_FAILED };
BOOL player_init(void);
void player_exit(void);
ULONG player_signals(void);
void player_play(const char *url, LONG startMs, LONG runMs);
void player_stop(void);
void player_command(const char *c);
int  player_tick(ULONG sigs, BOOL second);   /* returns PE_... */
BOOL player_can_pause(void);
BOOL player_must_wait(void);                 /* player_exit() has to wait for the end of another program */
extern LONG playerState, playerPos;
extern char playerError[160];

/* ---- window (gui.c) ---- */
LONG gui_run(void);                          /* returns a RETURN_... code */

/* ---- helpers, language (util.c) ---- */
#include "lang_ids.h"
void lang_init(void);
void lang_exit(void);
const char *T(int id);
const char *lang_name(int i);                 /* NULL after the last language */
const char *lang_code(int i);
extern char langCode[4];
void fmt(char *out, LONG size, const char *f, ...);     /* %s, %ld, %lx only */
void fmt_add(char *out, LONG size, const char *f, ...); /* appends */
void scopy(char *d, const char *s, LONG size);
void sadd(char *d, const char *s, LONG size);
int  ieq(const char *a, const char *b);
void logmsg(const char *f, ...);
BOOL clock_is_set(void);
LONG now_seconds(void);
void fmt_time(char *out, LONG ms);           /* 1:23:45 */
const char *err_text(LONG err);

/* ---- JSON (json.c) ---- */
const char *json_get(const char *obj, const char *key);         /* value of a member or NULL */
const char *json_first(const char *arr);                        /* first element or NULL */
const char *json_next(const char *elem);                        /* next element or NULL */
void json_str(const char *v, char *out, LONG size);             /* as Latin-1; "" if it is no string */
LONG json_int(const char *v, LONG def);
LONG json_ticks(const char *v);                                 /* 100 ns units -> milliseconds */
BOOL json_bool(const char *v);
#endif
