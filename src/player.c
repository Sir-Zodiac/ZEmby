/* ZEmby for AmigaOS - video players
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Films are shown by another program. The best one for a PiStorm is Kinora: it decodes H.264 and H.265 with the hardware of
 * the Raspberry Pi, opens http and https addresses itself and can be remote controlled.
 *
 * KINORA has an ARexx port, a mailbox with the name "KINORA" for text commands. We use these:
 *
 *      OPEN <address>   opens a film; the answer comes when it is open: "0", or an error number and the reason
 *      SEEK <ms>        jumps to a position (to continue where the user stopped last time)
 *      STATUS           "PLAYING 61000 300000 ...": state, position and length in milliseconds, ..., error number
 *      PLAYLIST         the films in its list, the current one marked with "*"
 *      CLOSE            closes the film
 *
 * The position is reported to the server, so that a film can be continued on any other device.
 *
 * Nothing here waits. player_tick() is called for every signal and once per second and does the next step.
 *
 * ANOTHER PLAYER is simply started with the address on its command line. It cannot tell us the position, so we count the
 * time until it ends.
 */
#include <dos/dostags.h>
#include <rexx/errors.h>
#include <rexx/storage.h>
#include <proto/rexxsyslib.h>
#include <stdlib.h>
#include "common.h"

#define KINORA_PORT "KINORA"
#define PLAYER_NAME "ZEmby player"

LONG playerState, playerPos;
char playerError[160];
struct RxsLib *RexxSysBase;

static struct MsgPort *replyPort;
static LONG pending;               /* commands Kinora has not answered yet */
static BOOL statusSent;
static LONG waited;                /* seconds in the current state */
static LONG startPos, runTime, startedAt;
static char address[900], childCmd[1200];
static struct Task *mainTask;
static BYTE childSig = -1;
static volatile BOOL childRuns;    /* a program started by us is running */
static volatile LONG childResult;
static BOOL childKinora;           /* it is Kinora */
static BOOL kinora;                /* the current film is played by Kinora */
static BOOL startLater;            /* the previous player has not ended yet */
static LONG event;                 /* result of the next player_tick() */

BOOL player_init(void)
{
    RexxSysBase = (struct RxsLib *)OpenLibrary("rexxsyslib.library", 36);
    replyPort = CreateMsgPort();
    childSig = AllocSignal(-1);
    mainTask = FindTask(NULL);
    return (BOOL)(replyPort && childSig >= 0);
}

ULONG player_signals(void)
{
    return 1UL << replyPort->mp_SigBit | 1UL << childSig;
}

/* sends a text command to the port of Kinora; FALSE if there is no such port */
static BOOL rexx_send(const char *cmd)
{
    struct RexxMsg *m;
    struct MsgPort *p;
    if (!RexxSysBase || !(m = CreateRexxMsg(replyPort, NULL, NULL))) return FALSE;
    if ((m->rm_Args[0] = CreateArgstring((STRPTR)cmd, strlen(cmd)))) {
        m->rm_Action = RXCOMM | RXFF_RESULT;
        Forbid(); /* the port must not disappear between FindPort() and PutMsg() */
        if ((p = FindPort(KINORA_PORT))) PutMsg(p, (struct Message *)m);
        Permit();
        if (p) {
            pending++;
            return TRUE;
        }
        DeleteArgstring(m->rm_Args[0]);
    }
    DeleteRexxMsg(m);
    return FALSE;
}

/* ---- starting a program: System() waits for its end, so a small process of our own does that ---- */
static void child_entry(void)
{
    BPTR in = Open("NIL:", MODE_OLDFILE), out = Open("NIL:", MODE_NEWFILE);
    childResult = SystemTags(childCmd, SYS_Input, in, SYS_Output, out, NP_StackSize, 262144, NP_Name, (ULONG)PLAYER_NAME, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
    Forbid();
    childRuns = FALSE;
    Signal(mainTask, 1UL << childSig);
}

static BOOL child_start(void)
{
    childKinora = kinora;
    childRuns = TRUE;
    if (!CreateNewProcTags(NP_Entry, (ULONG)child_entry, NP_Name, (ULONG) "ZEmby launcher", NP_StackSize, 16384, NP_CopyVars, TRUE,
                            NP_CommandName, (ULONG) "ZEmby launcher", NP_Cli, TRUE, TAG_DONE))
        childRuns = FALSE;
    return childRuns;
}

static void fail(const char *text, const char *arg)
{
    fmt(playerError, sizeof playerError, text, arg);
    playerState = PS_IDLE;
    event = PE_FAILED;
}

/* asks another player to end, like CTRL-C in a Shell */
static void signal_child(void)
{
    struct Task *t;
    Forbid();
    if ((t = FindTask(PLAYER_NAME))) Signal(t, SIGBREAKF_CTRL_C);
    Permit();
}

static void open_film(void)
{
    char *c = AllocVec(1000, MEMF_ANY);
    if (!c) return;
    fmt(c, 1000, "OPEN %s", address);
    if (rexx_send(c)) {
        playerState = PS_OPENING;
        waited = 0;
    } else
        fail(T(S_P_NOPORT), "");
    FreeVec(c);
}

static BOOL kinora_runs(void)
{
    BOOL runs;
    Forbid();
    runs = FindPort(KINORA_PORT) != NULL;
    Permit();
    return runs;
}

/* starts the program; player_play() has prepared everything */
static void start_program(void)
{
    BPTR l;
    char *u;
    startLater = FALSE;
    if (kinora) {
        char why[160];
        if (!check_kinora(why, sizeof why)) { /* it could not open the address, and its own message would not help */
            fail("%s", why);
            return;
        }
        if (kinora_runs()) {
            open_film();
            return;
        }
        if (!(l = Lock(cfg.kinora, SHARED_LOCK))) {
            fail(T(S_P_NOTFOUND), cfg.kinora);
            return;
        }
        UnLock(l);
        fmt(childCmd, sizeof childCmd, "\"%s\"", cfg.kinora);
        if (!child_start()) fail(T(S_P_NOTFOUND), cfg.kinora);
        return; /* player_tick() waits for the port */
    }
    /* another player: %u in the command line is replaced by the address */
    if (!cfg.command[0]) {
        fail(T(S_P_NOTFOUND), "?");
        return;
    }
    if ((u = strstr(cfg.command, "%u"))) {
        scopy(childCmd, cfg.command, u - cfg.command + 1);
        sadd(childCmd, address, sizeof childCmd);
        sadd(childCmd, u + 2, sizeof childCmd);
    } else
        fmt(childCmd, sizeof childCmd, "%s \"%s\"", cfg.command, address);
    if (!child_start()) {
        fail(T(S_P_NOTFOUND), cfg.command);
        return;
    }
    startedAt = now_seconds();
    playerState = PS_PLAYING;
    waited = 0;
    event = PE_STARTED;
}

/* begins to play; the result comes later from player_tick() */
void player_play(const char *url, LONG startMs, LONG runMs)
{
    scopy(address, url, sizeof address);
    kinora = cfg.player == PLAYER_KINORA;
    startPos = playerPos = kinora ? startMs : 0; /* another player always begins at the start */
    runTime = runMs;
    waited = 0;
    event = PE_NONE;
    statusSent = FALSE;
    startedAt = now_seconds();
    playerState = PS_STARTING;
    /* Is the program we started last time still running, and is it not a Kinora that can open the next film? Then its end has to
     * be waited for; player_tick() goes on. */
    startLater = childRuns && !(kinora && childKinora);
    if (startLater) {
        if (childKinora) rexx_send("QUIT");
        else signal_child();
    } else if (kinora && childRuns && !kinora_runs())
        ; /* it is just starting: player_tick() waits for its port */
    else
        start_program();
}

BOOL player_can_pause(void)
{
    return kinora;
}

BOOL player_must_wait(void)
{
    return childRuns;
}

void player_stop(void)
{
    if (playerState == PS_IDLE) return;
    if (kinora) rexx_send("CLOSE");
    else signal_child();
    startLater = FALSE;
    event = PE_NONE; /* the caller knows that he has stopped it; the next film must not get this event */
    playerState = PS_IDLE;
}

void player_command(const char *c)
{
    if (kinora && playerState >= PS_PLAYING) rexx_send(c);
}

/* evaluates an answer of Kinora */
static void answer(const char *cmd, LONG rc, const char *res)
{
    if (!strncmp(cmd, "OPEN", 4)) {
        if (playerState != PS_OPENING || strcmp(cmd + 5, address)) return; /* the answer belongs to an earlier film */
        if (rc == RC_WARN) { /* the user has opened another film in the meantime */
            playerState = PS_IDLE;
            event = PE_STOPPED;
        } else if (rc != 0 || res[0] != '0') {
            while (*res == '-' || (*res >= '0' && *res <= '9') || *res == ' ') res++;
            fail(T(S_P_FAILED), *res ? res : T(S_P_NOREASON)); /* since version 0.3 there is always a reason */
        } else {
            char b[40];
            playerState = PS_PLAYING;
            event = PE_STARTED;
            if (startPos > 0) {
                fmt(b, sizeof b, "SEEK %ld", startPos);
                rexx_send(b);
            }
        }
    } else if (!strncmp(cmd, "STATUS", 6)) {
        char state[16];
        LONG pos, length, i, error = 0;
        char *p;
        statusSent = FALSE;
        if (playerState < PS_PLAYING || rc != 0) return;
        for (i = 0; i < 15 && res[i] && res[i] != ' '; i++) state[i] = res[i];
        state[i] = 0;
        pos = strtol(res + i, &p, 10);
        length = strtol(p, &p, 10);
        for (i = 0; i < 5; i++) error = strtol(p, &p, 10); /* width, height, shown, dropped, error */
        /* Has the user opened another film in Kinora? Its position must not be reported for ours. */
        if (runTime > 0 && length > 0 && strcmp(state, "EMPTY") && abs(length - runTime) > runTime / 20 + 5000) {
            playerState = PS_IDLE;
            event = PE_STOPPED;
        } else if (!strcmp(state, "EMPTY")) {
            playerState = PS_IDLE;
            event = PE_STOPPED;
        } else if (!strcmp(state, "ENDED")) {
            /* When the network breaks down, Kinora also reports "ended", with an error number. Then the film has not been
             * watched to its end. */
            BOOL early = (BOOL)(error != 0 || (runTime > 0 && pos < runTime - runTime / 10 - 5000));
            playerPos = early || runTime <= 0 ? pos : runTime;
            playerState = PS_IDLE;
            if (early) {
                scopy(playerError, T(S_E_BROKEN), sizeof playerError);
                event = PE_FAILED;
            } else
                event = PE_ENDED;
        } else {
            LONG s = !strcmp(state, "PAUSED") ? PS_PAUSED : PS_PLAYING;
            /* right after the start the jump to the saved position may not have been done yet */
            if (pos > 0 && !(startPos > 0 && pos < startPos - 30000 && waited < 15)) playerPos = pos;
            if (s != playerState) event = PE_PROGRESS;
            playerState = s;
        }
    } else if (!strncmp(cmd, "PLAYLIST", 8)) {
        /* One line per film, the current one begins with "* ". The user can open another film in Kinora itself; its position must
         * not be stored for ours. */
        const char *l = res;
        LONG n = strlen(address);
        if (playerState < PS_PLAYING || rc != 0) return;
        while (l && *l && *l != '*') l = (l = strchr(l, '\n')) ? l + 1 : NULL;
        if (l && *l == '*' && (strncmp(l + 2, address, n) || (l[n + 2] != '\n' && l[n + 2] != '\t' && l[n + 2]))) {
            playerState = PS_IDLE;
            event = PE_STOPPED;
        }
    }
}

int player_tick(ULONG sigs, BOOL second)
{
    struct RexxMsg *m;
    int e;
    while ((m = (struct RexxMsg *)GetMsg(replyPort))) {
        pending--;
        if (m->rm_Args[0]) {
            answer((char *)m->rm_Args[0], m->rm_Result1, m->rm_Result1 == 0 && m->rm_Result2 ? (char *)m->rm_Result2 : "");
            if (m->rm_Result1 == 0 && m->rm_Result2) DeleteArgstring((UBYTE *)m->rm_Result2);
            DeleteArgstring(m->rm_Args[0]);
        }
        DeleteRexxMsg(m);
    }
    if (sigs & 1UL << childSig && !childRuns) { /* the program we started has ended */
        if (startLater && playerState == PS_STARTING) start_program();
        else if (playerState == PS_STARTING) fail(T(S_P_NOTFOUND), kinora ? cfg.kinora : cfg.command);
        else if (playerState != PS_IDLE) {
            BOOL quick = !kinora && now_seconds() - startedAt < 4;
            if (quick && childResult != 0) fail(T(S_P_NOTFOUND), cfg.command);
            else {
                playerState = PS_IDLE;
                event = runTime > 0 && playerPos > runTime - runTime / 20 ? PE_ENDED : PE_STOPPED;
            }
        }
    }
    if (second && playerState != PS_IDLE) {
        waited++;
        if (playerState == PS_STARTING) {
            if (startLater) {
                if (waited > 15) fail(T(S_P_BUSY), "");
            } else if (kinora_runs()) open_film();
            else if (waited > 30) fail(T(S_P_NOPORT), "");
        } else if (playerState >= PS_PLAYING) {
            if (!kinora) {
                playerPos = startPos + (now_seconds() - startedAt) * 1000;
                if (runTime > 0 && playerPos > runTime) playerPos = runTime;
            } else if (!statusSent && !(waited & 1)) {
                statusSent = TRUE;
                if (!rexx_send("STATUS")) { /* Kinora has been quit */
                    playerState = PS_IDLE;
                    event = PE_STOPPED;
                }
            }
            if (kinora && waited % 10 == 5) rexx_send("PLAYLIST");
            if (!event && waited % 10 == 0) event = PE_PROGRESS;
        }
    }
    e = event;
    event = PE_NONE;
    return e;
}

/* takes the answers out of our port without looking at them */
static void drain(void)
{
    struct RexxMsg *m;
    while ((m = (struct RexxMsg *)GetMsg(replyPort))) {
        pending--;
        if (m->rm_Result1 == 0 && m->rm_Result2) DeleteArgstring((UBYTE *)m->rm_Result2);
        if (m->rm_Args[0]) DeleteArgstring(m->rm_Args[0]);
        DeleteRexxMsg(m);
    }
}

void player_exit(void)
{
    LONG n = 0;
    if (replyPort) {
        /* A player we started ends together with us: its launcher process uses our code and must be gone first. A Kinora that was
         * already running before stays open. */
        while (childRuns) {
            if (n++ % 10 == 0) {
                if (childKinora) rexx_send("QUIT"); /* no port yet, because it is just starting: tried again after two seconds */
                if (!childKinora || n > 50) signal_child();
            }
            Delay(10);
            drain();
        }
        while (pending > 0) { /* an answer must not arrive after the port has gone */
            WaitPort(replyPort);
            drain();
        }
        DeleteMsgPort(replyPort);
        replyPort = NULL;
    }
    if (childSig >= 0) FreeSignal(childSig);
    if (RexxSysBase) CloseLibrary((struct Library *)RexxSysBase);
}
