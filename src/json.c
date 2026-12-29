/* ZEmby for AmigaOS - reading JSON
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Emby answers in JSON, e.g. {"Items":[{"Name":"Film","Id":"18","IsFolder":false}],"TotalRecordCount":1}
 *
 * The text is not converted into a tree. A "value" is simply a pointer to the place in the text where it begins:
 *
 *      items = json_get(text, "Items");
 *      for (e = json_first(items); e; e = json_next(e))
 *          json_str(json_get(e, "Name"), name, sizeof name);
 *
 * This needs no memory at all, and the answers are small enough for reading them several times. All functions accept
 * NULL ("does not exist") and stop at the end of the text, also if it is damaged.
 */
#include <stdlib.h>
#include "common.h"

static const char *space(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

/* p points to a quotation mark; returns the place behind the closing one */
static const char *skip_string(const char *p)
{
    for (p++; *p && *p != '"'; p++)
        if (*p == '\\' && p[1]) p++;
    return *p ? p + 1 : p;
}

/* skips a complete value, also a nested object or array */
static const char *skip_value(const char *p)
{
    LONG depth = 0;
    p = space(p);
    if (*p == '"') return skip_string(p);
    if (*p != '{' && *p != '[') {
        while (*p && *p != ',' && *p != '}' && *p != ']') p++;
        return p;
    }
    while (*p) {
        if (*p == '"') {
            p = skip_string(p);
            continue;
        }
        if (*p == '{' || *p == '[') depth++;
        if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
        p++;
    }
    return p;
}

const char *json_get(const char *obj, const char *key)
{
    LONG n = strlen(key);
    const char *p, *k;
    if (!obj) return NULL;
    p = space(obj);
    if (*p != '{') return NULL;
    p = space(p + 1);
    while (*p == '"') {
        k = p + 1;
        p = space(skip_string(p));
        if (*p != ':') return NULL;
        p = space(p + 1);
        if (!strncmp(k, key, n) && k[n] == '"') return *p ? p : NULL;
        p = space(skip_value(p));
        if (*p != ',') return NULL;
        p = space(p + 1);
    }
    return NULL;
}

const char *json_first(const char *arr)
{
    if (!arr) return NULL;
    arr = space(arr);
    if (*arr != '[') return NULL;
    arr = space(arr + 1);
    return *arr && *arr != ']' ? arr : NULL;
}

const char *json_next(const char *elem)
{
    if (!elem) return NULL;
    elem = space(skip_value(elem));
    if (*elem != ',') return NULL;
    elem = space(elem + 1);
    return *elem ? elem : NULL;
}

/* ---- texts ----
 * JSON uses UTF-8, the Amiga Latin-1. Letters that do not exist there lose their accents, typographic quotes and dashes
 * become simple ones, emoji are left out. */
static const char latinA[] = /* U+0100 .. U+017F */
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

static char *put(char *o, char *end, const char *s)
{
    while (*s && o < end) *o++ = *s++;
    return o;
}

static char *put_unicode(char *o, char *end, ULONG c)
{
    char b[2];
    if (c < 32) c = ' ';
    if (c >= 0x80 && c < 0xA0) return o;
    if (c >= 0x100 && c < 0x180) c = latinA[c - 0x100];
    if (c < 0x100) {
        if (c == 0xAD) return o; /* soft hyphen */
        b[0] = c;
        b[1] = 0;
        return put(o, end, b);
    }
    switch (c) {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return put(o, end, "'");
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return put(o, end, "\"");
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return put(o, end, "-");
    case 0x2026: return put(o, end, "...");
    case 0x2022: return put(o, end, "\xB7");
    case 0x20AC: return put(o, end, "EUR");
    case 0x2122: return put(o, end, "TM");
    }
    if (c >= 0x2000 && c <= 0x200A || c == 0x202F || c == 0x3000 || c == 0x2028 || c == 0x2029) return put(o, end, " ");
    if (c >= 0x200B && c <= 0x200F || c >= 0x300 && c <= 0x36F || c == 0xFEFF || c >= 0x2190 && c <= 0x2BFF || c >= 0xFE00) return o;
    return put(o, end, "?");
}

static ULONG hex4(const char *p)
{
    ULONG v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        int c = p[i];
        if (c >= '0' && c <= '9') c -= '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f') c = (c | 32) - 'a' + 10;
        else return 0xFFFFFFFF;
        v = v << 4 | c;
    }
    return v;
}

void json_str(const char *v, char *out, LONG size)
{
    char *o = out, *end = out + size - 1;
    if (v && *v == '"')
        for (v++; *v && *v != '"' && o < end;) {
            ULONG c = (UBYTE)*v++;
            if (c == '\\') {
                c = (UBYTE)*v;
                if (!c) break;
                v++;
                if (c == 'u') {
                    if ((c = hex4(v)) == 0xFFFFFFFF) continue;
                    v += 4;
                    if (c >= 0xD800 && c < 0xE000) continue; /* emoji and rare scripts: two such units, both left out */
                } else if (c == 'n' || c == 'r' || c == 't' || c == 'b' || c == 'f')
                    c = ' ';
            } else if (c >= 0xC2 && c < 0xE0 && (v[0] & 0xC0) == 0x80)
                c = (c & 31) << 6 | (*v++ & 63);
            else if (c >= 0xE0 && c < 0xF0 && (v[0] & 0xC0) == 0x80 && (v[1] & 0xC0) == 0x80) {
                c = (c & 15) << 12 | (v[0] & 63) << 6 | (v[1] & 63);
                v += 2;
            } else if (c >= 0xF0 && (v[0] & 0xC0) == 0x80 && (v[1] & 0xC0) == 0x80 && (v[2] & 0xC0) == 0x80) {
                v += 3;
                continue;
            }
            o = put_unicode(o, end, c);
        }
    *o = 0;
}

LONG json_int(const char *v, LONG def)
{
    return v && (*v == '-' || (*v >= '0' && *v <= '9')) ? atol(v) : def;
}

/* Emby counts time in "ticks" of 100 ns. Two hours are 72000000000 - too much for 32 bits. Leaving out the last four digits
 * gives milliseconds, and they fit (up to 24 days). */
LONG json_ticks(const char *v)
{
    LONG n = 0, i, r = 0;
    if (!v) return 0;
    while (v[n] >= '0' && v[n] <= '9') n++;
    if (n > 13) return 0;
    for (i = 0; i < n - 4; i++) r = r * 10 + v[i] - '0';
    return r;
}

BOOL json_bool(const char *v)
{
    return (BOOL)(v && *v == 't');
}
