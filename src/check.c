/* ZEmby for AmigaOS - are the programs and libraries for playing installed, and are they new enough?
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ZEmby itself starts without them, but then films or music do not play, and the reason would be hard to find:
 *
 *      Kinora 0.3     older versions play files only and take the address of a film for the name of a disk ("http:")
 *      demuxer.library 0.3   a part of Kinora that reads the films. Kinora does not look at its version: with an old one, it says
 *                     "The file could not be read" for every address
 *      AmiSSL 6.1     Kinora needs it for everything that comes over the network, ZEmby for https
 *      AHI 4          plays the music and the sound of the films
 *
 * Versions are handled as one number: version * 65536 + revision, so that they can be compared.
 */
#include <devices/ahi.h>
#include <exec/execbase.h>
#include <dos/dosextens.h>
#include "common.h"

#define VER(v, r) ((LONG)(v) << 16 | (r))
#define NEED_KINORA VER(0, 3)
#define NEED_DEMUXER VER(0, 3)
#define NEED_AMISSL VER(6, 1)
#define V_MISSING (-1)
#define V_UNKNOWN (-2)              /* the file exists, but it does not say its version */

/* No program can be recognized by its name alone. AmigaOS programs contain a text like "$VER: Kinora 0.3 (16.12.2026)". It is
 * searched for in the whole file, piece by piece; the pieces overlap, because the text may lie on the border of two. */
#define PIECE 32768
#define OVERLAP 80
static LONG search_version(BPTR fh, const char *name)
{
    char mark[60], *b = AllocVec(OVERLAP + PIECE + 1, MEMF_ANY), *p, *e;
    LONG n, keep = 0, len, v = V_UNKNOWN;
    BOOL last = FALSE;
    if (!b) return V_UNKNOWN;
    fmt(mark, sizeof mark, "$VER: %s ", name);
    len = strlen(mark);
    while (v == V_UNKNOWN && !last && (n = Read(fh, b + keep, PIECE)) >= 0) {
        last = n < PIECE;
        n += keep;
        b[n] = 0;
        for (p = b, e = b + n - len; p <= e; p++)
            if (*p == '$' && !strncmp(p, mark, len)) {
                char *q = p + len;
                LONG major = 0, minor = 0;
                if (b + n - q < 24 && !last) break; /* the number may be cut off: it is complete in the next piece */
                if (*q < '0' || *q > '9') continue;
                while (*q >= '0' && *q <= '9') major = major * 10 + *q++ - '0';
                if (*q == '.')
                    for (q++; *q >= '0' && *q <= '9'; q++) minor = minor * 10 + *q - '0';
                v = VER(major, minor);
                break;
            }
        keep = n < OVERLAP ? n : OVERLAP;
        memmove(b, b + n - keep, keep);
    }
    FreeVec(b);
    return v;
}

static LONG file_version(const char *path, const char *name)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old = me->pr_WindowPtr;
    BPTR fh;
    LONG v = V_MISSING;
    me->pr_WindowPtr = (APTR)-1; /* no "Please insert volume ..." */
    if ((fh = Open((STRPTR)path, MODE_OLDFILE))) {
        v = search_version(fh, name);
        Close(fh);
    }
    me->pr_WindowPtr = old;
    return v;
}

/* the version of a library that is in memory, V_MISSING if it is not */
static LONG memory_version(const char *name, BOOL remove)
{
    struct Library *l;
    LONG v = V_MISSING;
    Forbid(); /* it must not disappear meanwhile */
    if ((l = (struct Library *)FindName(&SysBase->LibList, (STRPTR)name))) {
        v = VER(l->lib_Version, l->lib_Revision);
        if (remove && l->lib_OpenCnt == 0) RemLibrary(l); /* nobody uses it: the system does the same when memory is short */
    }
    Permit();
    return v;
}

/* The library that would be used now. One that is in memory counts, even if there is a newer file: that happens after an update
 * without a restart. If nobody uses the old one any more, it is removed, and the new one takes its place. */
static LONG library_version(const char *name, LONG need, BOOL *restart)
{
    char path[60];
    LONG memory = memory_version(name, FALSE), file;
    *restart = FALSE;
    if (memory >= need) return memory;
    fmt(path, sizeof path, "LIBS:%s", name);
    file = file_version(path, name);
    if (memory == V_MISSING) return file;
    if (file < need) return memory;
    memory_version(name, TRUE);
    if ((memory = memory_version(name, FALSE)) == V_MISSING) return file;
    *restart = TRUE;
    return memory;
}

static BOOL ahi_there(void)
{
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *r = port ? (struct AHIRequest *)CreateIORequest(port, sizeof *r) : NULL;
    BOOL ok = TRUE; /* without memory nothing can be said */
    if (r) {
        r->ahir_Version = 4;
        ok = OpenDevice(AHINAME, AHI_NO_UNIT, (struct IORequest *)r, 0) == 0; /* only the device, not the sound hardware */
        if (ok) CloseDevice((struct IORequest *)r);
        DeleteIORequest((struct IORequest *)r);
    }
    if (port) DeleteMsgPort(port);
    return ok;
}

static void number(char *out, LONG size, LONG v)
{
    fmt(out, size, "%ld.%ld", v >> 16, v & 0xFFFF);
}

/* Just before a film: can this Kinora play from a server? If not, "why" gets one sentence. */
BOOL check_kinora(char *why, LONG size)
{
    char found[24];
    BOOL restart;
    LONG v = file_version(cfg.kinora, "Kinora");
    if (v >= 0 && v < NEED_KINORA) {
        number(found, sizeof found, v);
        fmt(why, size, T(S_P_OLD), found);
        return FALSE;
    }
    v = library_version("demuxer.library", NEED_DEMUXER, &restart);
    if (v >= 0 && v < NEED_DEMUXER) {
        number(found, sizeof found, v);
        fmt(why, size, T(restart ? S_P_RESTART : S_P_DEMUXER), found);
        return FALSE;
    }
    return TRUE;
}

/* Collects everything that is missing or too old in "text" (empty: everything is fine). "state" gets a short form of it: as long
 * as it does not change, a message that the user has switched off is not shown again. */
void check_versions(char *text, LONG size, char *state, LONG stateSize)
{
    char found[24], line[400];
    LONG kinora = 0, ssl = 0, demuxer = 0;
    BOOL ahi = TRUE, restart;
    text[0] = state[0] = 0;
#define ADD(s) (text[0] ? sadd(text, "\n\n", size) : (void)0, sadd(text, s, size))
    if (cfg.player == PLAYER_KINORA) {
        kinora = file_version(cfg.kinora, "Kinora");
        if (kinora == V_MISSING) {
            fmt(line, sizeof line, T(S_C_KINORA_NO), cfg.kinora);
            ADD(line);
        } else if (kinora >= 0 && kinora < NEED_KINORA) {
            number(found, sizeof found, kinora);
            fmt(line, sizeof line, T(S_C_KINORA_OLD), found);
            ADD(line);
        } else {
            kinora = 0;
            demuxer = library_version("demuxer.library", NEED_DEMUXER, &restart);
            if (demuxer == V_MISSING) ADD(T(S_C_DEMUXER_NO));
            else if (demuxer >= 0 && demuxer < NEED_DEMUXER) {
                number(found, sizeof found, demuxer);
                fmt(line, sizeof line, T(restart ? S_C_RESTART : S_C_DEMUXER_OLD), "demuxer.library", found);
                ADD(line);
            } else
                demuxer = 0;
        }
    }
    if (cfg.player == PLAYER_KINORA || cfg.https) {
        ssl = library_version("amisslmaster.library", NEED_AMISSL, &restart);
        if (ssl == V_MISSING) ADD(T(S_C_SSL_NO));
        else if (ssl >= 0 && ssl < NEED_AMISSL) {
            number(found, sizeof found, ssl);
            fmt(line, sizeof line, T(restart ? S_C_RESTART : S_C_SSL_OLD), "AmiSSL", found);
            ADD(line);
        } else
            ssl = 0;
    }
    if (!(ahi = ahi_there())) ADD(T(S_C_AHI_NO));
#undef ADD
    if (text[0]) fmt(state, stateSize, "%lx-%lx-%lx-%ld", kinora, demuxer, ssl, (LONG)ahi);
    logmsg("versions: Kinora %lx, demuxer.library %lx, AmiSSL %lx, AHI %ld (0, 0, 0, 1 = fine)", kinora, demuxer, ssl, (LONG)ahi);
}
