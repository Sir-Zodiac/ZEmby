/* ZEmby for AmigaOS - small helpers, language, log
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "common.h"
#include <libraries/locale.h>
#include <proto/locale.h>

struct LocaleBase *LocaleBase;
static struct Locale *loc;
char langCode[4] = "en";
static int lang;

/* ---- strings ----
 * RawDoFmt() of exec.library is the printf() of the operating system. For every character it calls a small routine that has to
 * store it. Ours stops at the end of the buffer, so a long title from the server can never write over other data.
 * It is used instead of snprintf(), because several processes may call it at the same time.
 * ATTENTION: numbers must always be written as %ld or %lx. */
struct Out { char *p, *end; };

static void putch(__reg("d0") char c, __reg("a3") struct Out *o)
{
    if (o->p < o->end) *o->p++ = c;
}

static void format(char *out, LONG size, const char *f, APTR args)
{
    struct Out o;
    o.p = out;
    o.end = out + size - 1;
    RawDoFmt((STRPTR)f, args, (void (*)())putch, &o);
    *o.p = 0; /* if everything did not fit, the final 0 is still missing */
}

void fmt(char *out, LONG size, const char *f, ...)
{
    if (size > 0) format(out, size, f, (APTR)(&f + 1));
}

/* appends to the text that is already in the buffer; size is the total size of the buffer */
void fmt_add(char *out, LONG size, const char *f, ...)
{
    LONG l = strlen(out);
    if (l < size) format(out + l, size - l, f, (APTR)(&f + 1));
}

/* like strcpy(), but never writes more than size bytes including the final 0 */
void scopy(char *d, const char *s, LONG size)
{
    while (--size > 0 && *s) *d++ = *s++;
    *d = 0;
}

/* appends s to d; size is the total size of d */
void sadd(char *d, const char *s, LONG size)
{
    LONG l = strlen(d);
    if (l < size) scopy(d + l, s, size - l);
}

/* compares without upper/lower case (ASCII is enough here: keys, codecs, kinds) */
int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}

/* Many Amigas have no battery backed clock. A date before the day this program was compiled is certainly wrong. */
BOOL clock_is_set(void)
{
    struct DateStamp d;
    DateStamp(&d);
    return (BOOL)(d.ds_Days >= ZEMBY_BUILD_DAY - 1);
}

/* seconds since 1.1.1978 */
LONG now_seconds(void)
{
    struct DateStamp d;
    DateStamp(&d);
    return d.ds_Days * 86400 + d.ds_Minute * 60 + d.ds_Tick / TICKS_PER_SECOND;
}

/* "1:23:45"; out needs 16 bytes */
void fmt_time(char *out, LONG ms)
{
    LONG s = ms / 1000;
    if (s < 0) s = 0;
    if (s >= 3600) fmt(out, 16, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    else fmt(out, 16, "%ld:%02ld", s / 60, s % 60);
}

/* Writes a line to the log file. Several processes write to it, so every line opens and closes the file. The access token
 * must never be passed to this function. */
void logmsg(const char *f, ...)
{
    char line[1200];
    BPTR fh;
    if (!cfg.log[0]) return;
    format(line, sizeof line, f, (APTR)(&f + 1));
    if ((fh = Open(cfg.log, MODE_READWRITE))) {
        Seek(fh, 0, OFFSET_END);
        Write(fh, line, strlen(line));
        Write(fh, "\n", 1);
        Close(fh);
    }
}

/* ---- language: English and the files in the drawer "lang", see tools/make_lang.py ---- */
static const struct { const char *code, *name; const char *t[S_COUNT]; } langs[] = {
#include "lang_data.h"
};
#define NLANG ((int)(sizeof langs / sizeof langs[0]))

const char *T(int id)
{
    return langs[lang].t[id];
}

/* for the settings window */
const char *lang_name(int i)
{
    return i < NLANG ? langs[i].name : NULL;
}

const char *lang_code(int i)
{
    return langs[i].code;
}

static BOOL set_lang(const char *n)
{
    int i;
    char b[24], *p;
    scopy(b, n, sizeof b);
    if ((p = strchr(b, '.'))) *p = 0; /* "deutsch.language" */
    for (i = 0; i < NLANG; i++)
        if (ieq(b, langs[i].code) || ieq(b, langs[i].name)) {
            lang = i;
            scopy(langCode, langs[i].code, sizeof langCode);
            return TRUE;
        }
    return FALSE;
}

/* setting LANGUAGE, otherwise the first language in the Locale preferences that we know, otherwise English */
void lang_init(void)
{
    int i;
    if ((LocaleBase = (struct LocaleBase *)OpenLibrary("locale.library", 38))) loc = OpenLocale(NULL);
    if (cfg.language[0] && set_lang(cfg.language)) return;
    if (loc)
        for (i = 0; i < 10 && loc->loc_PrefLanguages[i]; i++)
            if (set_lang(loc->loc_PrefLanguages[i])) return;
}

void lang_exit(void)
{
    if (loc) CloseLocale(loc);
    if (LocaleBase) CloseLibrary((struct Library *)LocaleBase);
    loc = NULL;
    LocaleBase = NULL;
}

const char *err_text(LONG err)
{
    switch (err) {
    case ERR_NOTCP: return T(S_E_NOTCP);
    case ERR_NOSSL: return T(S_E_NOSSL);
    case ERR_CERT: return T(S_E_CERT);
    case ERR_LOGIN: return T(S_E_LOGIN);
    case ERR_DATA: return T(S_E_DATA);
    case ERR_MEMORY: return T(S_E_MEMORY);
    default: return T(S_E_CONNECT);
    }
}
