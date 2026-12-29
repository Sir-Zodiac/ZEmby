/* ZEmby for AmigaOS - downloads
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copies the original file of a film, a song or a photo from the server to a disk. This runs in a process of its own (see
 * worker.c), so browsing and playing go on meanwhile. Several downloads wait in its message port and are done one after the other.
 *
 * The file is written as "name.part" and gets its real name only when it is complete. So nobody can take one half of a film for the
 * whole one. Sizes are counted in KB, because a film may be larger than the 4 GB that fit into 32 bits.
 */
#include "common.h"

#define CHUNK 65536                 /* written at once; many small pieces would be slow */
#define KB_LIMIT 4194303            /* AmigaDOS counts the position in a file with 32 bits: a little less than 4 GB */

/* a number of any length from the JSON text, as KB and the bytes that remain */
static void big_number(const char *p, LONG *kb, LONG *rest)
{
    *kb = *rest = 0;
    for (; p && *p >= '0' && *p <= '9'; p++) {
        LONG r = *rest * 10 + *p - '0';
        if (*kb > 200000000) return; /* larger than 190 TB: nonsense */
        *kb = *kb * 10 + r / 1024;
        *rest = r % 1024;
    }
}

/* the ending of the original file, with its dot; the kind of the container if there is none */
static void extension(const char *item, const char *source, char *ext, LONG size)
{
    char path[600];
    char *s, *dot = NULL;
    LONG i;
    json_str(json_get(source ? source : item, "Path"), path, sizeof path);
    for (s = path; *s; s++) {
        if (*s == '.') dot = s;
        if (*s == '/' || *s == '\\') dot = NULL;
    }
    if (!dot || strlen(dot) < 2 || strlen(dot) > 6) {
        path[0] = '.';
        json_str(json_get(source ? source : item, "Container"), path + 1, 20);
        dot = path;
    }
    for (i = 0; dot[i] && i < size - 1; i++) {
        char c = dot[i];
        if (i && !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break; /* "mov,mp4,m4a" */
        ext[i] = c;
    }
    ext[i > 1 ? i : 0] = 0;
}

/* letters that have a meaning in path names and patterns are replaced */
void clean_name(char *d, const char *s, LONG size)
{
    char *start = d;
    while (*s == ' ' || *s == '.') s++;
    for (; *s && size > 1; s++, size--) {
        UBYTE c = *s;
        *d++ = c < 32 || (c >= 127 && c < 160) || strchr("/:\\", c) ? '-' : strchr("\"*?#|<>;~%`()[]", c) ? (c == '(' || c == ')' ? c : '_') : c;
    }
    while (d > start && d[-1] == ' ') d--;
    *d = 0;
}

/* is there enough room? A handler that does not know (the RAM disk) says 0. */
static BOOL room_for(BPTR dir, LONG kb)
{
    struct InfoData *i = AllocDosObject(DOS_FIB, NULL); /* any block that is aligned and large enough: a FileInfoBlock has 260 bytes */
    BOOL ok = TRUE;
    if (i && Info(dir, i)) {
        ULONG free = i->id_NumBlocks - i->id_NumBlocksUsed, per = i->id_BytesPerBlock;
        if (free > 0 && per >= 512) {
            free = per >= 1024 ? (free > 0x7FFFFFFF / (per / 1024) ? 0x7FFFFFFF : free * (per / 1024)) : free / 2;
            ok = (ULONG)kb < free;
        }
    }
    if (i) FreeDosObject(DOS_FIB, i);
    return ok;
}

/* Opens "name.part" in this directory. Some file systems cut names after 30 characters; then the name is made shorter, so that it
 * keeps its ending. The beginning may be the same for all episodes of a series, so a part of the id follows it. Results: the paths of the unfinished and of the finished file. */
static BPTR open_part(const char *dir, const char *name, const char *id, const char *ext, char *part, char *file, LONG size, BOOL *exists)
{
    static const LONG limits[] = {100, 30};
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    BPTR fh = 0, l;
    LONG k;
    *exists = FALSE;
    for (k = 0; k < 2 && fib && !fh; k++) {
        char n[120];
        BOOL same;
        LONG room = limits[k] - 5 - strlen(ext), l2 = strlen(id);
        if (k && (LONG)strlen(name) > room) {
            if (l2 > 5) id += l2 - 5, l2 = 5; /* the last letters are the ones that differ */
            scopy(n, name, room - l2); /* one letter less, for the "~" */
            sadd(n, "~", sizeof n);
            sadd(n, id, sizeof n);
        } else
            scopy(n, name, room + 1);
        sadd(n, ext, sizeof n);
        scopy(file, dir, size);
        if (!AddPart((STRPTR)file, (STRPTR)n, size)) break;
        if ((l = Lock((STRPTR)file, SHARED_LOCK))) {
            UnLock(l);
            *exists = TRUE;
            break;
        }
        sadd(n, ".part", sizeof n);
        scopy(part, dir, size);
        if (!AddPart((STRPTR)part, (STRPTR)n, size)) break;
        if (!(fh = Open((STRPTR)part, MODE_NEWFILE))) continue;
        same = (BOOL)(!ExamineFH(fh, fib) || !strcmp((char *)fib->fib_FileName, n));
        if (!same && !k) { /* the name has been cut off */
            Close(fh);
            fh = 0;
            DeleteFile((STRPTR)part);
        }
    }
    if (fib) FreeDosObject(DOS_FIB, fib);
    return fh;
}

static LONG explain(struct Req *q, int id, const char *arg)
{
    fmt(q->info, sizeof q->info, T(id), arg);
    return ERR_FILE;
}

static LONG disk_error(struct Req *q, LONG code)
{
    char t[90];
    if (!Fault(code, NULL, (STRPTR)t, sizeof t)) fmt(t, sizeof t, "%ld", code);
    return explain(q, S_D_DISK, t);
}

/* path = id of the item, body = directory (without PROGDIR:, which would be another one here), session = name of a drawer in it or
 * "", url = name of the file without its ending. The progress stands in doneKB and totalKB. Results: err; info = the finished file, or
 * with ERR_FILE a text that explains the error. */
LONG download_item(struct Net *n, struct Req *q)
{
    struct Reply r;
    const char *source, *v;
    char ext[12], dir[400], *part = NULL, *file, *buf;
    LONG err, kb, rest, bytes = 0, fill = 0, got = 1, code = 0;
    BPTR lock, fh = 0;
    BOOL exists, timeout;
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    r.data = NULL;
    r.status = 0;

    /* ---- how large is it, and what kind of file? ---- */
    fmt(dir, sizeof dir, "/Users/%s/Items/%s?Fields=MediaSources,CanDownload,Size", q->conn.userId, q->path);
    err = net_request(n, "GET", dir, NULL, NULL, &r);
    q->status = r.status;
    if (err == ERR_NONE && r.status != 200) err = r.status == 401 ? ERR_LOGIN : ERR_HTTP;
    if (err != ERR_NONE) {
        if (r.data) FreeVec(r.data);
        return err;
    }
    source = json_first(json_get(r.data, "MediaSources"));
    extension(r.data, source, ext, sizeof ext);
    if (!(v = json_get(source, "Size"))) v = json_get(r.data, "Size");
    big_number(v, &kb, &rest);
    v = json_get(r.data, "CanDownload");
    exists = (BOOL)(v && !json_bool(v));
    FreeVec(r.data);
    if (exists) return explain(q, S_D_FORBIDDEN, "");
    if (kb >= KB_LIMIT) return explain(q, S_D_BIG, "");
    q->totalKB = kb;

    /* ---- where to? ---- */
    scopy(dir, q->body, sizeof dir);
    if (q->session[0]) {
        AddPart((STRPTR)dir, (STRPTR)q->session, sizeof dir);
        if ((lock = Lock((STRPTR)dir, SHARED_LOCK)) || (lock = CreateDir((STRPTR)dir))) UnLock(lock);
    }
    if (!(lock = Lock((STRPTR)dir, SHARED_LOCK))) return explain(q, S_D_NODIR, dir);
    exists = room_for(lock, kb);
    UnLock(lock);
    if (!exists) return explain(q, S_D_FULL, dir);
    if (!(part = AllocVec(1200 + CHUNK, MEMF_ANY))) return ERR_MEMORY;
    file = part + 600;
    buf = part + 1200;
    if (!(fh = open_part(dir, q->url, q->path, ext, part, file, 600, &exists))) {
        code = IoErr();
        err = exists ? explain(q, S_D_EXISTS, FilePart((STRPTR)file)) : disk_error(q, code);
        FreeVec(part);
        return err;
    }

    /* ---- copy ---- */
    {
        char path[120];
        fmt(path, sizeof path, "/Items/%s/Download", q->path);
        err = net_stream_open(n, path, &q->status);
        if (err == ERR_NONE && kb + rest == 0 && (code = net_length(n)) > 0) { /* the item did not tell its size, but the answer does */
            q->totalKB = kb = code / 1024;
            rest = code % 1024;
        }
    }
    while (err == ERR_NONE && got > 0) {
        ULONG sigs = 0;
        if (q->cancelled || netStop) {
            err = ERR_ABORT;
            break;
        }
        got = net_stream_read(n, buf + fill, CHUNK - fill, &sigs, &timeout);
        if (got > 0) fill += got;
        if (fill == CHUNK || (got <= 0 && fill)) {
            if (Write(fh, buf, fill) != fill) {
                code = IoErr();
                err = disk_error(q, code);
            }
            bytes += fill; /* never more than 1023 + CHUNK */
            q->doneKB += bytes / 1024;
            bytes %= 1024;
            fill = 0;
        }
    }
    net_stream_close(n);
    if (err == ERR_NONE && (got < 0 || (kb + rest > 0 && (q->doneKB != kb || bytes != rest)))) err = q->cancelled ? ERR_ABORT : explain(q, S_E_BROKEN, "");
    if (!Close(fh) && err == ERR_NONE) {
        code = IoErr();
        err = disk_error(q, code);
    }
    if (err == ERR_NONE && !Rename((STRPTR)part, (STRPTR)file)) {
        code = IoErr();
        err = disk_error(q, code);
    }
    if (err == ERR_NONE) scopy(q->info, file, sizeof q->info);
    else DeleteFile((STRPTR)part);
    FreeVec(part);
    return err;
}
