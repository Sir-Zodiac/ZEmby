/* ZEmby for AmigaOS - music
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Music is played by this program itself. The server converts every format (FLAC, MP3, AAC, ...) to plain samples in CD quality,
 * so nothing has to be decoded here. They are played through ahi.device.
 *
 * An own process does this work, so that the sound does not stutter while the window is busy:
 *
 *      network --> [buffer][buffer][buffer] ... --> ahi.device
 *
 * There are BUFFERS buffers of half a second each. One is always being played, the next one is already handed over to AHI
 * ("double buffering"), the others are the reserve for short breaks in the network.
 */
#include <dos/dostags.h>
#include <devices/ahi.h>
#include <stdlib.h>
#include "common.h"

#define RATE     44100
#define FRAME    4                      /* bytes: 2 channels with 16 bits each */
#define BUFSIZE  (RATE / 2 * FRAME)     /* half a second */
#define BUFFERS  16
#define PREFILL  3                      /* start playing when so many buffers are full */

volatile LONG audioState, audioError;

/* orders from the window; protected with Forbid(), announced with the signal CTRL-D */
static struct { LONG count; BOOL play, quit; char id[64], session[64]; LONG start; struct Conn conn; } order;
static LONG seen;                       /* number of the order the process is working on */
static struct Process *proc;
static struct Task *notifyTask;
static ULONG notifySig;
static volatile LONG basePos, playedMs, chunkStart; /* for audio_position(), in milliseconds and 1/50 seconds */
static volatile LONG volumePercent = 100;
static const UBYTE * volatile heard;     /* the buffer that is being played */

static LONG ticks(void)
{
    struct DateStamp d;
    DateStamp(&d);
    return (d.ds_Days & 7) * 4320000 + d.ds_Minute * 3000 + d.ds_Tick;
}

static void set_state(LONG s)
{
    if (audioState == s || order.count != seen) return; /* a newer order is waiting: this state is out of date */
    audioState = s;
    Signal(notifyTask, notifySig);
}

/* position in milliseconds: everything played so far plus the time since the current buffer began */
LONG audio_position(void)
{
    LONG p = basePos + playedMs;
    if (audioState == AU_PLAYING) {
        LONG e = (ticks() - chunkStart) * 20;
        p += e < 0 ? 0 : e > 500 ? 500 : e;
    }
    return p;
}

/* Copies the samples that are being played at this moment, both channels added: for the spectrum display. */
BOOL audio_samples(WORD *out, LONG n)
{
    const WORD *s = (const WORD *)heard;
    LONG e = (ticks() - chunkStart) * (RATE / 50), i;
    if (!s || audioState != AU_PLAYING) return FALSE;
    if (e < 0) e = 0;
    if (e > BUFSIZE / FRAME - n) e = BUFSIZE / FRAME - n;
    for (i = 0, s += e * 2; i < n; i++, s += 2) out[i] = (s[0] + s[1]) >> 1;
    return TRUE;
}

struct Slot { struct AHIRequest *req; LONG buf; BOOL busy; };

/* The samples of a WAV file have the low byte first, the 68k expects the high byte first. */
static void swap_bytes(UBYTE *p, LONG n)
{
    for (; n > 1; n -= 2, p += 2) {
        UBYTE t = p[0];
        p[0] = p[1];
        p[1] = t;
    }
}

static void music_entry(void)
{
    struct MsgPort *port = CreateMsgPort();
    struct Slot slot[2];
    struct Net *n = NULL;
    UBYTE *mem = AllocVec(BUFSIZE * BUFFERS, MEMF_PUBLIC), *head = NULL;
    LONG len[BUFFERS], fill = 0, fillPos = 0, play = 0, full = 0, headLen = 0, unit = 0, err, status, i;
    BOOL device = FALSE, stream = FALSE, end = FALSE, started = FALSE, header = FALSE, quit = FALSE, broken = FALSE;
    struct Conn conn;
    ULONG psig = port ? 1UL << port->mp_SigBit : 0;

    memset(slot, 0, sizeof slot);
    head = AllocVec(4096, MEMF_ANY);
    while (!quit) {
        ULONG sigs = SIGBREAKF_CTRL_D | psig;
        BOOL timeout;

        /* ---- new order? ---- */
        if (order.count != seen) {
            char path[500];
            BOOL play_;
            for (i = 0; i < 2; i++) /* stop the sound */
                if (slot[i].busy) {
                    AbortIO((struct IORequest *)slot[i].req);
                    WaitIO((struct IORequest *)slot[i].req);
                    slot[i].busy = FALSE;
                }
            if (stream) net_stream_close(n);
            stream = end = started = header = broken = FALSE;
            heard = NULL;
            fill = fillPos = play = full = headLen = 0;
            Forbid();
            seen = order.count;
            quit = order.quit;
            play_ = order.play;
            basePos = order.start;
            playedMs = 0;
            conn = order.conn;
            fmt(path, sizeof path, "/Audio/%s/stream.wav?AudioCodec=pcm_s16le&AudioSampleRate=44100&MaxAudioChannels=2&AudioChannels=2&StartTimeTicks=%ld0000"
                      "&DeviceId=%s&UserId=%s&PlaySessionId=%s", order.id, order.start, cfg.deviceId, order.conn.userId, order.session);
            Permit();
            if (quit) break;
            if (!play_) {
                if (device) { /* give the sound hardware back to other programs */
                    CloseDevice((struct IORequest *)slot[0].req);
                    device = FALSE;
                }
                set_state(AU_STOPPED);
                continue;
            }
            audioError = 0;
            set_state(AU_BUFFERING);
            if (device && unit != cfg.ahiUnit) { /* the setting has been changed */
                CloseDevice((struct IORequest *)slot[0].req);
                device = FALSE;
            }
            if (!device && port && mem && head) {
                unit = cfg.ahiUnit;
                if (!slot[0].req) slot[0].req = (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest));
                if (slot[0].req) {
                    slot[0].req->ahir_Version = 4;
                    device = OpenDevice(AHINAME, unit, (struct IORequest *)slot[0].req, 0) == 0;
                }
                if (device && !slot[1].req && (slot[1].req = AllocVec(sizeof(struct AHIRequest), MEMF_PUBLIC)))
                    CopyMem(slot[0].req, slot[1].req, sizeof(struct AHIRequest)); /* the second request is a copy of the first one */
                else if (device && slot[1].req)
                    CopyMem(slot[0].req, slot[1].req, sizeof(struct AHIRequest));
            }
            if (!device || !slot[1].req) {
                audioError = S_A_NOAHI;
                set_state(AU_ERROR);
                continue;
            }
            if (!n) n = net_open(&err);
            if (n) net_use(n, &conn, NULL, FALSE);
            err = n ? net_stream_open(n, path, &status) : ERR_NOTCP;
            if (err != ERR_NONE) {
                logmsg("music: error %ld", err);
                audioError = S_A_FAILED;
                set_state(AU_ERROR);
                continue;
            }
            stream = TRUE;
        }

        /* ---- buffers that have been played ---- */
        for (i = 0; i < 2; i++)
            if (slot[i].busy && CheckIO((struct IORequest *)slot[i].req)) {
                WaitIO((struct IORequest *)slot[i].req);
                slot[i].busy = FALSE;
                playedMs += len[slot[i].buf] / FRAME * 10 / (RATE / 100); /* 500 for a full buffer */
                chunkStart = ticks();
                heard = slot[!i].busy ? mem + slot[!i].buf * BUFSIZE : NULL;
                full--;
                if (((struct IORequest *)slot[i].req)->io_Error) broken = TRUE;
            }

        if (broken) { /* AHI refuses to play, for example because another program uses the sound hardware */
            broken = end = started = FALSE;
            full = 0;
            if (stream) net_stream_close(n);
            stream = FALSE;
            for (i = 0; i < 2; i++)
                if (slot[i].busy) {
                    AbortIO((struct IORequest *)slot[i].req);
                    WaitIO((struct IORequest *)slot[i].req);
                    slot[i].busy = FALSE;
                }
            logmsg("music: AHI reports an error");
            audioError = S_A_NOAHI;
            set_state(AU_ERROR);
        }

        /* ---- hand over the next buffers ---- */
        if (full >= PREFILL || (end && full)) started = TRUE;
        if (started)
            for (i = 0; i < 2; i++) {
                LONG queued = slot[0].busy + slot[1].busy;
                struct AHIRequest *r = slot[i].req;
                if (slot[i].busy || full <= queued) continue;
                r->ahir_Std.io_Message.mn_Node.ln_Pri = 0;
                r->ahir_Std.io_Command = CMD_WRITE;
                r->ahir_Std.io_Data = mem + play * BUFSIZE;
                r->ahir_Std.io_Length = len[play];
                r->ahir_Std.io_Offset = 0;
                r->ahir_Type = AHIST_S16S;
                r->ahir_Frequency = RATE;
                r->ahir_Volume = volumePercent * 0x10000 / 100;
                r->ahir_Position = 0x8000; /* centre */
                r->ahir_Link = slot[!i].busy ? slot[!i].req : NULL; /* begin exactly when the other one ends */
                slot[i].buf = play;
                slot[i].busy = TRUE;
                if (!queued) {
                    chunkStart = ticks();
                    heard = mem + play * BUFSIZE;
                }
                play = (play + 1) % BUFFERS;
                SendIO((struct IORequest *)r);
                set_state(AU_PLAYING);
            }
        if (started && !slot[0].busy && !slot[1].busy && !full) {
            if (end) { /* everything has been played */
                started = FALSE;
                end = FALSE;
                set_state(AU_ENDED);
            } else if (stream) { /* the network was too slow: collect some buffers again */
                started = FALSE;
                set_state(AU_BUFFERING);
            }
        }

        /* ---- wait: for data if there is room, otherwise only for the sound ---- */
        if (stream && !end && full < BUFFERS - 1) {
            LONG got;
            UBYTE *to = header ? mem + fill * BUFSIZE + fillPos : head + headLen;
            LONG room = header ? BUFSIZE - fillPos : 4096 - headLen;
            got = net_stream_read(n, to, room, &sigs, &timeout);
            if (got == -2) {
                if (sigs & SIGBREAKF_CTRL_D) SetSignal(0, 0);
                continue;
            }
            if (got > 0 && !header) { /* skip the WAV header: the samples begin behind "data" and a length */
                headLen += got;
                for (i = 12; i + 8 <= headLen; i++)
                    if (!memcmp(head + i, "data", 4)) break;
                if (i + 8 <= headLen) {
                    header = TRUE;
                    fillPos = headLen - i - 8;
                    CopyMem(head + i + 8, mem + fill * BUFSIZE, fillPos);
                } else if (headLen >= 4096)
                    got = -1;
            } else if (got > 0)
                fillPos += got;
            if (header && (fillPos == BUFSIZE || (got <= 0 && fillPos >= FRAME))) { /* a buffer is full, or the piece is over */
                len[fill] = fillPos & ~(FRAME - 1);
                swap_bytes(mem + fill * BUFSIZE, len[fill]);
                fill = (fill + 1) % BUFFERS;
                fillPos = 0;
                full++;
            }
            if (got <= 0) {
                net_stream_close(n);
                stream = FALSE;
                end = TRUE;
                if (!full && !slot[0].busy && !slot[1].busy) {
                    end = FALSE;
                    audioError = S_A_FAILED;
                    set_state(AU_ERROR);
                }
            }
        } else
            Wait(sigs);
    }
    if (device) CloseDevice((struct IORequest *)slot[0].req);
    if (slot[1].req) FreeVec(slot[1].req);
    if (slot[0].req) DeleteIORequest((struct IORequest *)slot[0].req);
    net_close(n);
    heard = NULL;
    if (head) FreeVec(head);
    if (mem) FreeVec(mem);
    if (port) DeleteMsgPort(port);
    Forbid(); /* until this process has ended, see worker.c */
    proc = NULL;
    Signal(notifyTask, notifySig);
}

BOOL audio_start(struct Task *notify, ULONG sig)
{
    notifyTask = notify;
    notifySig = sig;
    volumePercent = cfg.volume;
    proc = CreateNewProcTags(NP_Entry, (ULONG)music_entry, NP_Name, (ULONG) "ZEmby music", NP_StackSize, 262144, NP_Priority, 5,
                             NP_WindowPtr, -1L, TAG_DONE);
    return (BOOL)(proc != NULL);
}

static void give_order(BOOL play, BOOL quit, const char *id, const char *session, LONG start)
{
    Forbid();
    order.play = play;
    order.quit = quit;
    if (id) {
        scopy(order.id, id, sizeof order.id);
        scopy(order.session, session, sizeof order.session);
    }
    order.start = start;
    conn_from_settings(&order.conn);
    order.count++;
    audioState = play ? AU_BUFFERING : AU_STOPPED;
    if (proc) Signal((struct Task *)proc, SIGBREAKF_CTRL_D);
    Permit();
}

/* session: a name for this playback, made up by us; the server ends the conversion with it */
void audio_play(const char *id, const char *session, LONG startMs)
{
    give_order(TRUE, FALSE, id, session, startMs);
}

void audio_stop(void)
{
    give_order(FALSE, FALSE, NULL, NULL, 0);
}

void audio_volume(LONG percent) /* takes effect with the next buffer, i.e. within a second */
{
    volumePercent = percent;
}

void audio_quit(void)
{
    LONG i;
    if (!proc) return;
    give_order(FALSE, TRUE, NULL, NULL, 0);
    for (i = 1; proc; i++) {
        if (i % 50 == 0) { /* the network hangs: interrupt it, see worker_stop() */
            netStop = TRUE;
            Forbid();
            if (proc) Signal((struct Task *)proc, SIGBREAKF_CTRL_C);
            Permit();
        }
        Delay(5);
    }
}
