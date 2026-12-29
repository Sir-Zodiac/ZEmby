/* ZEmby for AmigaOS - background work: requests to the server
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The window must react at any time, but the network may be slow. So the window never talks to the server itself. It sends a
 * "struct Req" as a message to a worker process, goes on, and gets the same structure back with the result in it:
 *
 *      window (gui.c)                               worker
 *      req_send(OP_LIST, "/Users/.../Items") --->   loads, reads the JSON, builds an ItemList
 *      Wait() ... GetMsg()                   <---   ReplyMsg()
 *
 * There are two workers: one for lists and commands, one for pictures. So a large picture never delays the next list.
 */
#include <dos/dostags.h>
#include <stdlib.h>
#include "common.h"

/* ---- lists: all texts of a list are in one memory pool and are freed together ---- */
struct ItemList *list_new(void)
{
    APTR pool = CreatePool(MEMF_ANY | MEMF_CLEAR, 16384, 8192);
    struct ItemList *l;
    if (!pool) return NULL;
    if (!(l = AllocPooled(pool, sizeof *l))) {
        DeletePool(pool);
        return NULL;
    }
    l->pool = pool;
    return l;
}

void list_free(struct ItemList *l)
{
    if (l) DeletePool(l->pool);
}

struct Item *list_add(struct ItemList *l)
{
    struct Item *i = AllocPooled(l->pool, sizeof *i), **p;
    if (!i) return NULL;
    i->id = i->name = i->seriesId = i->sub = i->artist = i->overview = i->collection = i->imageId = i->imageTag = i->path = "";
    for (p = &l->first; *p; p = &(*p)->next) ;
    *p = i;
    l->count++;
    return i;
}

char *list_str(struct ItemList *l, const char *s)
{
    char *p;
    LONG n = strlen(s) + 1;
    if (n == 1 || !(p = AllocPooled(l->pool, n))) return "";
    CopyMem((APTR)s, p, n);
    return p;
}

static LONG item_type(const char *t, BOOL folder)
{
    static const struct { const char *n; LONG t; } types[] = {
        {"Movie", IT_MOVIE},   {"Series", IT_SERIES},      {"Season", IT_SEASON}, {"Episode", IT_EPISODE}, {"MusicArtist", IT_ARTIST},
        {"MusicAlbum", IT_ALBUM}, {"Audio", IT_AUDIO},     {"Photo", IT_PHOTO},   {"Video", IT_VIDEO},     {"MusicVideo", IT_VIDEO},
        {"Trailer", IT_VIDEO}, {"CollectionFolder", IT_VIEW}, {"UserView", IT_VIEW}};
    int i;
    for (i = 0; i < (int)(sizeof types / sizeof types[0]); i++)
        if (!strcmp(t, types[i].n)) return types[i].t;
    return folder ? IT_FOLDER : IT_OTHER;
}

/* one element of "Items" -> struct Item; b is a work buffer of 4096 bytes */
static BOOL read_item(struct ItemList *l, const char *e, char *b)
{
    struct Item *i = list_add(l);
    const char *u = json_get(e, "UserData"), *v;
    if (!i) return FALSE;
/* TEXT: names, at most 200 characters. ID: identifiers go into addresses, so their length must be limited too. */
#define STR(field, key, size) (json_str(json_get(e, key), b, size), i->field = list_str(l, b))
#define TEXT(field, key) STR(field, key, 200)
#define ID(field, key) STR(field, key, 64)
    ID(id, "Id");
    ID(seriesId, "SeriesId");
    TEXT(name, "Name");
    TEXT(sub, "SeriesName");
    if (!i->sub[0]) TEXT(sub, "Album");
    TEXT(artist, "AlbumArtist");
    STR(overview, "Overview", 4096);
    ID(collection, "CollectionType");
    i->folder = json_bool(json_get(e, "IsFolder"));
    json_str(json_get(e, "Type"), b, 64);
    i->type = item_type(b, i->folder);
    if (i->type == IT_ARTIST) i->folder = TRUE;
    i->runMs = json_ticks(json_get(e, "RunTimeTicks"));
    i->year = json_int(json_get(e, "ProductionYear"), 0);
    i->index = json_int(json_get(e, "IndexNumber"), -1);
    i->parentIndex = json_int(json_get(e, "ParentIndexNumber"), -1);
    i->posMs = json_ticks(json_get(u, "PlaybackPositionTicks"));
    i->played = json_bool(json_get(u, "Played"));
    i->favorite = json_bool(json_get(u, "IsFavorite"));
    i->unplayed = json_int(json_get(u, "UnplayedItemCount"), 0);
    /* picture: its own one, or the one of the album or the series */
    json_str(json_get(json_get(e, "ImageTags"), "Primary"), b, 64);
    if (b[0]) {
        i->imageTag = list_str(l, b);
        i->imageId = i->id;
    } else if ((v = json_get(e, "PrimaryImageTag")) && *v == '"') {
        ID(imageTag, "PrimaryImageTag");
        ID(imageId, "PrimaryImageItemId");
    } else if ((v = json_get(e, "AlbumPrimaryImageTag")) && *v == '"') {
        ID(imageTag, "AlbumPrimaryImageTag");
        ID(imageId, "AlbumId");
    } else if ((v = json_get(e, "SeriesPrimaryImageTag")) && *v == '"') {
        ID(imageTag, "SeriesPrimaryImageTag");
        ID(imageId, "SeriesId");
    }
#undef STR
#undef TEXT
#undef ID
    return TRUE;
}

/* ---- requests ---- */
static LONG check(LONG err, struct Reply *r)
{
    if (err != ERR_NONE) return err;
    if (r->status == 401) return ERR_LOGIN;
    return r->status >= 200 && r->status < 300 ? ERR_NONE : ERR_HTTP;
}

static LONG get(struct Net *n, const char *path, struct Reply *r)
{
    return check(net_request(n, "GET", path, NULL, NULL, r), r);
}

static void done(struct Reply *r)
{
    if (r->data) FreeVec(r->data);
    r->data = NULL;
}

/* puts a Latin-1 text into JSON: quotation marks escaped, UTF-8 */
static void json_quote(char *o, const char *s, LONG size)
{
    char *end = o + size - 4;
    *o++ = '"';
    for (; *s && o < end; s++) {
        UBYTE c = *s;
        if (c == '"' || c == '\\') *o++ = '\\';
        if (c >= 0x80) {
            *o++ = 0xC0 | c >> 6;
            c = 0x80 | (c & 63);
        }
        *o++ = c;
    }
    *o++ = '"';
    *o = 0;
}

static LONG server_name(struct Net *n, char *name, LONG size)
{
    struct Reply r;
    LONG err = get(n, "/System/Info/Public", &r);
    if (err == ERR_NONE) {
        json_str(json_get(r.data, "ServerName"), name, size);
        if (!name[0]) err = ERR_DATA;
    }
    done(&r);
    return err == ERR_HTTP ? ERR_DATA : err;
}

/* path = user name, body = password. Results: info = server name, url = token, source = user id */
static LONG login(struct Net *n, struct Req *q)
{
    struct Reply r;
    char *b;
    LONG err = server_name(n, q->info, sizeof q->info);
    if (err != ERR_NONE) return err;
    if (!(b = AllocVec(1024, MEMF_ANY | MEMF_CLEAR))) return ERR_MEMORY;
    strcpy(b, "{\"Username\":");
    json_quote(b + strlen(b), q->path, 400);
    strcat(b, ",\"Pw\":");
    json_quote(b + strlen(b), q->body, 400);
    strcat(b, "}");
    err = check(net_request(n, "POST", "/Users/AuthenticateByName", b, NULL, &r), &r);
    memset(b, 0, 1024); /* do not leave the password in memory */
    memset(q->body, 0, sizeof q->body);
    FreeVec(b);
    if (err == ERR_NONE) {
        json_str(json_get(r.data, "AccessToken"), q->url, 80);
        json_str(json_get(json_get(r.data, "User"), "Id"), q->source, 48);
        if (!q->url[0] || !q->source[0]) err = ERR_DATA;
    } else if (err == ERR_HTTP)
        err = ERR_LOGIN;
    done(&r);
    return err;
}

static LONG load_list(struct Net *n, struct Req *q)
{
    struct Reply r;
    const char *e;
    char *b;
    LONG err = get(n, q->path, &r);
    if (err == ERR_NONE) {
        /* most answers are {"Items":[...],"TotalRecordCount":n}, "recently added" is only the array */
        const char *items = json_get(r.data, "Items");
        if (!items && r.data[0] == '[') items = r.data;
        if (!items) err = ERR_DATA;
        else if (!(q->list = list_new()) || !(b = AllocVec(4096, MEMF_ANY))) err = ERR_MEMORY;
        else {
            for (e = json_first(items); e; e = json_next(e))
                if (!read_item(q->list, e, b)) break;
            q->list->total = json_int(json_get(r.data, "TotalRecordCount"), q->list->count);
            if (q->list->total < q->list->count) q->list->total = q->list->count;
            FreeVec(b);
        }
    }
    done(&r);
    return err;
}

/* What Kinora can play (see its manual). The server compares every film with this list and decides whether it sends the
 * original file or converts it to H.264. The other players get the same list. The older codecs (MPEG-2, MPEG-4 ASP, ...) are not
 * decoded by the hardware but by the processor, so they are accepted only up to about the size of a DVD. */
static const char profile[] =
    "{\"DeviceProfile\":{\"Name\":\"ZEmby Amiga\",\"MaxStreamingBitrate\":%ld,\"MaxStaticBitrate\":%ld,\"DirectPlayProfiles\":[{\"Type\":"
    "\"Video\",\"Container\":\"mkv,webm,mp4,m4v,mov,ts,m2ts,mpegts,mpg,mpeg,vob,avi\",\"VideoCodec\":\"h264,hevc,h265,mpeg1video,mpeg2video,"
    "mpeg4,msmpeg4v3,h263,theora\",\"AudioCodec\":\"aac,ac3,eac3,dts,dca,truehd,mp3,mp2,opus,vorbis,flac,pcm_s16le,pcm_s24le,alac\"}],"
    "\"TranscodingProfiles\":[{\"Type\":\"Video\",\"Container\":\"ts\",\"Protocol\":\"hls\",\"VideoCodec\":\"h264\",\"AudioCodec\":\"aac,mp3\","
    "\"Context\":\"Streaming\",\"MaxAudioChannels\":\"2\",\"MinSegments\":1,\"BreakOnNonKeyFrames\":true}],\"CodecProfiles\":[{\"Type\":\"Video\","
    "\"Codec\":\"h264\",\"Conditions\":[{\"Condition\":\"LessThanEqual\",\"Property\":\"Width\",\"Value\":\"1920\"},{\"Condition\":"
    "\"LessThanEqual\",\"Property\":\"VideoBitDepth\",\"Value\":\"8\"}]},{\"Type\":\"Video\",\"Codec\":\"hevc,h265\",\"Conditions\":[{"
    "\"Condition\":\"LessThanEqual\",\"Property\":\"VideoBitDepth\",\"Value\":\"10\"}]},{\"Type\":\"Video\",\"Codec\":\"hevc,h265\","
    "\"ApplyConditions\":[{\"Condition\":\"GreaterThanEqual\",\"Property\":\"VideoBitDepth\",\"Value\":\"9\"}],\"Conditions\":[{\"Condition\":"
    "\"LessThanEqual\",\"Property\":\"Width\",\"Value\":\"1920\"}]},{\"Type\":\"Video\",\"Codec\":\"mpeg1video,mpeg2video,mpeg4,"
    "msmpeg4v3,h263,theora\",\"Conditions\":[{\"Condition\":\"LessThanEqual\",\"Property\":\"Width\",\"Value\":\"1024\"}]}],"
    "\"SubtitleProfiles\":[{\"Format\":\"srt\",\"Method\":\"Embed\"},{\"Format\":"
    "\"subrip\",\"Method\":\"Embed\"},{\"Format\":\"ass\",\"Method\":\"Embed\"},{\"Format\":\"ssa\",\"Method\":\"Embed\"}]}}";

/* path = item id. Asks the server how the film can be played; results: url, session, source, info, transcoded. */
static LONG play_info(struct Net *n, struct Req *q)
{
    struct Reply r;
    const char *m, *s;
    char *b, codec[24], tmp[800];
    LONG err, rate = cfg.bitrate > 0 ? cfg.bitrate * 1000 : 200000000;
    if (!(b = AllocVec(sizeof profile + 400, MEMF_ANY))) return ERR_MEMORY;
    fmt(b, sizeof profile + 400, profile, rate, rate);
    fmt(tmp, sizeof tmp, "/Items/%s/PlaybackInfo?UserId=%s&StartTimeTicks=0&IsPlayback=true&AutoOpenLiveStream=true&MaxStreamingBitrate=%ld%s", q->path,
        q->conn.userId, rate, cfg.transcode ? "&EnableDirectPlay=false&EnableDirectStream=false" : "");
    err = check(net_request(n, "POST", tmp, b, NULL, &r), &r);
    FreeVec(b);
    if (err == ERR_NONE) {
        m = json_first(json_get(r.data, "MediaSources"));
        json_str(json_get(r.data, "PlaySessionId"), q->session, sizeof q->session);
        json_str(json_get(m, "Id"), q->source, sizeof q->source);
        q->runMs = json_ticks(json_get(m, "RunTimeTicks"));
        tmp[0] = 0;
        q->transcoded = FALSE;
        if (!cfg.transcode && json_bool(json_get(m, "SupportsDirectStream"))) json_str(json_get(m, "DirectStreamUrl"), tmp, sizeof tmp);
        if (!tmp[0]) {
            json_str(json_get(m, "TranscodingUrl"), tmp, sizeof tmp);
            q->transcoded = TRUE;
        }
        if (!m || !tmp[0]) err = ERR_HTTP;
        else fmt(q->url, sizeof q->url, "%s://%s:%ld/emby%s", q->conn.https ? "https" : "http", q->conn.host, q->conn.port, tmp);
        for (s = json_first(json_get(m, "MediaStreams")); s; s = json_next(s)) { /* "H264 1920x1080, AAC" */
            json_str(json_get(s, "Type"), tmp, 20);
            json_str(json_get(s, "Codec"), codec, sizeof codec);
            if (!strcmp(tmp, "Video") && !q->info[0])
                fmt(q->info, sizeof q->info, "%s %ldx%ld", codec, json_int(json_get(s, "Width"), 0), json_int(json_get(s, "Height"), 0));
            else if (!strcmp(tmp, "Audio") && !strchr(q->info, ',')) {
                sadd(q->info, ", ", sizeof q->info);
                sadd(q->info, codec, sizeof q->info);
            }
        }
    }
    done(&r);
    return err;
}

static void work(struct Net *n, struct Req *q)
{
    struct Reply r;
    r.data = NULL;
    r.status = 0;
    switch (q->op) {
    case OP_LOGIN: q->err = login(n, q); break;
    case OP_CHECK: /* is the stored token still valid? */
        if ((q->err = server_name(n, q->info, sizeof q->info)) == ERR_NONE) {
            fmt(q->path, sizeof q->path, "/Users/%s", q->conn.userId);
            q->err = get(n, q->path, &r);
        }
        break;
    case OP_LIST: q->err = load_list(n, q); break;
    case OP_IMAGE:
        if ((q->err = get(n, q->path, &r)) == ERR_NONE && !(q->image = image_decode((UBYTE *)r.data, r.len))) q->err = ERR_DATA;
        break;
    case OP_PLAYINFO: q->err = play_info(n, q); break;
    case OP_POST: q->err = check(net_request(n, "POST", q->path, q->body, NULL, &r), &r); break;
    case OP_DELETE: q->err = check(net_request(n, "DELETE", q->path, NULL, NULL, &r), &r); break;
    case OP_DOWNLOAD: q->err = download_item(n, q); break;
    case OP_DISCOVER: q->err = net_discover(n, &q->conn, q->info, sizeof q->info) ? ERR_NONE : ERR_CONNECT; break;
    }
    if (r.status) q->status = r.status;
    done(&r);
    if (q->err != ERR_NONE && q->cancelled) q->err = ERR_ABORT; /* not "The server cannot be reached" */
    if (q->err != ERR_NONE) logmsg("request %ld failed: error %ld, HTTP %ld, %s", q->op, q->err, q->status, q->op == OP_LOGIN ? "login" : q->path);
}

/* ---- the worker process ---- */
static struct MsgPort *startPort;
static struct Task *startTask;

static void worker_entry(void)
{
    struct MsgPort *port = CreateMsgPort();
    struct Net *n = NULL;
    struct Req *q = NULL;
    BOOL run = port != NULL;
    startPort = port;
    Signal(startTask, SIGF_SINGLE); /* now worker_start() goes on */
    while (run) {
        WaitPort(port);
        while ((q = (struct Req *)GetMsg(port))) {
            if (q->op == OP_QUIT) {
                run = FALSE;
                break;
            }
            q->err = ERR_NONE;
            /* While the program is ending, only the last position is still reported. */
            BOOL last = (BOOL)!strcmp(q->path, "/Sessions/Playing/Stopped");
            if (q->cancelled || (netStop && !last)) {
                q->err = ERR_ABORT;
                ReplyMsg(&q->msg);
                continue;
            }
            if (!n) n = net_open(&q->err); /* tried again each time: the user may start the TCP/IP stack later */
            if (n) {
                net_use(n, &q->conn, &q->cancelled, last);
                work(n, q);
            }
            ReplyMsg(&q->msg);
        }
    }
    net_close(n);
    if (port) DeleteMsgPort(port);
    /* The main program frees our code as soon as it gets the last message back. Forbid() keeps it from running until this
     * process has really ended; the system lifts it then. */
    Forbid();
    if (q) ReplyMsg(&q->msg);
}

/* The stack is large, because AmiSSL and the picture decoder need it. NP_WindowPtr = -1: no "Please insert volume ..." */
BOOL worker_start(struct Worker *w, const char *name)
{
    startTask = FindTask(NULL);
    startPort = NULL;
    SetSignal(0, SIGF_SINGLE);
    w->proc = CreateNewProcTags(NP_Entry, (ULONG)worker_entry, NP_Name, (ULONG)name, NP_StackSize, 262144, NP_WindowPtr, -1L, TAG_DONE);
    if (!w->proc) return FALSE;
    Wait(SIGF_SINGLE);
    w->port = startPort;
    return (BOOL)(w->port != NULL);
}

/* Ends a worker. Normally that takes a moment. If the network hangs, the worker is interrupted: CTRL-C ends every function of
 * the TCP/IP stack that is waiting. */
void worker_stop(struct Worker *w, struct MsgPort *reply)
{
    struct Req *q;
    struct Message *m = NULL;
    LONG i;
    if (!w->port || !(q = req_new(OP_QUIT, reply))) return;
    PutMsg(w->port, &q->msg);
    for (i = 1; m != &q->msg; i++) {
        while ((m = GetMsg(reply)) && m != &q->msg) req_free((struct Req *)m); /* answers that were still on their way */
        if (m) break;
        if (i % 50 == 0) { /* every five seconds; the process still exists, because it has not answered yet */
            netStop = TRUE;
            Signal((struct Task *)w->proc, SIGBREAKF_CTRL_C);
        }
        Delay(5);
    }
    req_free(q);
    w->port = NULL;
}

struct Req *req_new(LONG op, struct MsgPort *reply)
{
    struct Req *q = AllocVec(sizeof *q, MEMF_PUBLIC | MEMF_CLEAR);
    if (!q) return NULL;
    q->op = op;
    q->msg.mn_Node.ln_Type = NT_MESSAGE;
    q->msg.mn_Length = sizeof *q;
    q->msg.mn_ReplyPort = reply;
    conn_from_settings(&q->conn);
    return q;
}

void req_send(struct Worker *w, struct Req *q)
{
    PutMsg(w->port, &q->msg);
}

void req_free(struct Req *q)
{
    if (!q) return;
    list_free(q->list);
    image_free(q->image);
    FreeVec(q);
}
