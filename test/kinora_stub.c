/* ZEmby - stand-in for Kinora, only for tests
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Kinora needs the hardware of a Raspberry Pi and does not run in an emulator. This program provides the same ARexx port with
 * the commands ZEmby uses. It shows nothing, but it counts the time like a player and logs all commands to RAM:kinora.log.
 *
 *   RAM:kinora.length   length of the "film" in milliseconds (one number, must fit the real film); otherwise the length is
 *                       reported as unknown and the film never ends
 *   RAM:kinora.fail     if this file exists, every film is refused
 *   RAM:kinora.broken   if this file exists, the film ends with an error, as after a breakdown of the network
 *   RAM:kinora.other    if this file exists, PLAYLIST names another film, as if the user had opened one
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <exec/types.h>
#include <dos/dos.h>
#include <rexx/storage.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/rexxsyslib.h>

struct RxsLib *RexxSysBase;

static enum { EMPTY, PAUSED, PLAYING } state;
static LONG base, since, length = -1; /* position at the time "since", all in milliseconds */
static char film[1000];

static LONG now(void)
{
    struct DateStamp d;
    DateStamp(&d);
    return ((d.ds_Days & 3) * 4320000 + d.ds_Minute * 3000 + d.ds_Tick) * 20;
}

static LONG position(void)
{
    LONG p = base + (state == PLAYING ? now() - since : 0);
    return length >= 0 && p > length ? length : p;
}

static void note(const char *s)
{
    BPTR f = Open("RAM:kinora.log", MODE_READWRITE);
    if (!f) return;
    Seek(f, 0, OFFSET_END);
    FPuts(f, (STRPTR)s);
    FPuts(f, "\n");
    Close(f);
}

static BOOL exists(const char *name)
{
    BPTR l = Lock((STRPTR)name, SHARED_LOCK);
    if (l) UnLock(l);
    return (BOOL)(l != 0);
}

/* carries out a command and writes the answer; FALSE = quit */
static BOOL command(const char *c, char *answer)
{
    strcpy(answer, "0");
    if (strncmp(c, "STATUS", 6) && strncmp(c, "PLAYLIST", 8)) note(c);
    if (!strncmp(c, "OPEN", 4)) {
        Delay(75); /* opening takes a while */
        if (exists("RAM:kinora.fail")) strcpy(answer, "-7 This film cannot be decoded");
        else {
            strncpy(film, c + 5, sizeof film - 1);
            base = 0;
            since = now();
            state = PLAYING;
        }
    } else if (!strncmp(c, "SEEK", 4)) {
        base = atol(c + 5);
        since = now();
    } else if (!strcmp(c, "PAUSE")) {
        base = position();
        state = PAUSED;
    } else if (!strcmp(c, "PLAY")) {
        since = now();
        state = PLAYING;
    } else if (!strcmp(c, "CLOSE") || !strcmp(c, "STOP")) {
        base = 0;
        state = EMPTY;
    } else if (!strncmp(c, "STATUS", 6)) {
        LONG p = position();
        if (state == EMPTY) strcpy(answer, "EMPTY 0 -1 0 0 0 0 0 0 0");
        else {
            BOOL broken = exists("RAM:kinora.broken");
            sprintf(answer, "%s %ld %ld 1280 720 100 0 %d 0 0",
                    state == PAUSED ? "PAUSED" : broken || (length >= 0 && p >= length) ? "ENDED" : "PLAYING", (long)p, (long)length,
                    broken ? -8 : 0);
        }
    } else if (!strcmp(c, "PLAYLIST")) {
        sprintf(answer, "%c %s\n", state == EMPTY ? '-' : '*', exists("RAM:kinora.other") ? "Work:Another film.mkv" : film);
    } else if (!strcmp(c, "QUIT"))
        return FALSE;
    return TRUE;
}

int main(void)
{
    struct MsgPort *port;
    struct RexxMsg *m;
    BOOL run = TRUE;
    static char answer[1100];
    FILE *f = fopen("RAM:kinora.length", "r");
    if (f) {
        int n;
        if (fscanf(f, "%d", &n) == 1) length = n;
        fclose(f);
    }
    if (!(RexxSysBase = (struct RxsLib *)OpenLibrary("rexxsyslib.library", 36)) || !(port = CreateMsgPort())) return RETURN_FAIL;
    Delay(100); /* the real program does not have its port at once either */
    port->mp_Node.ln_Name = "KINORA";
    AddPort(port);
    note("started");
    while (run) {
        if (Wait(1UL << port->mp_SigBit | SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) run = FALSE;
        while ((m = (struct RexxMsg *)GetMsg(port))) {
            if (!command((char *)m->rm_Args[0], answer)) run = FALSE;
            m->rm_Result1 = 0;
            m->rm_Result2 = m->rm_Action & RXFF_RESULT ? (LONG)CreateArgstring((STRPTR)answer, strlen(answer)) : 0;
            ReplyMsg((struct Message *)m);
        }
    }
    Forbid(); /* no new message between the last look and the removal of the port */
    RemPort(port);
    while ((m = (struct RexxMsg *)GetMsg(port))) {
        m->rm_Result1 = 20;
        m->rm_Result2 = 0;
        ReplyMsg((struct Message *)m);
    }
    Permit();
    DeleteMsgPort(port);
    CloseLibrary((struct Library *)RexxSysBase);
    note("ended");
    return 0;
}
