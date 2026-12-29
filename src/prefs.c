/* ZEmby for AmigaOS - settings
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The settings are a text file with one KEY=VALUE per line in ENVARC:ZEmby/settings. The password is not in it: after
 * the login the server gives us an access token, and only this token is stored. It can be revoked on the server
 * (Dashboard / Devices).
 */
#include <stdlib.h>
#include "common.h"
#include "gui.h"

#define FILE_NAME ZEMBY_DIR "/settings"

struct Settings cfg = {"", 8096, FALSE, TRUE, "", "", "", "", "", PLAYER_KINORA, "SYS:Utilities/Kinora/Kinora", "", 0, FALSE, TRUE, 0, 100, SKIN_AUTO, 0, TRUE, "PROGDIR:", "", ""};

/* One table describes all settings; loading and saving only walk through it. */
enum { K_STR, K_LONG, K_BOOL };
static const struct { const char *key; int kind; APTR p; LONG size; } keys[] = {
    {"HOST", K_STR, cfg.host, sizeof cfg.host},          {"PORT", K_LONG, &cfg.port, 0},
    {"HTTPS", K_BOOL, &cfg.https, 0},                    {"VERIFY", K_BOOL, &cfg.verify, 0},
    {"USER", K_STR, cfg.user, sizeof cfg.user},          {"USERID", K_STR, cfg.userId, sizeof cfg.userId},
    {"TOKEN", K_STR, cfg.token, sizeof cfg.token},       {"DEVICEID", K_STR, cfg.deviceId, sizeof cfg.deviceId},
    {"LANGUAGE", K_STR, cfg.language, sizeof cfg.language}, {"PLAYER", K_LONG, &cfg.player, 0},
    {"KINORA", K_STR, cfg.kinora, sizeof cfg.kinora},    {"COMMAND", K_STR, cfg.command, sizeof cfg.command},
    {"BITRATE", K_LONG, &cfg.bitrate, 0},                {"TRANSCODE", K_BOOL, &cfg.transcode, 0},
    {"AUTONEXT", K_BOOL, &cfg.autoNext, 0},              {"AHIUNIT", K_LONG, &cfg.ahiUnit, 0},
    {"VOLUME", K_LONG, &cfg.volume, 0},                  {"SKIN", K_LONG, &cfg.skin, 0},
    {"THEME", K_LONG, &cfg.theme, 0},                    {"EFFECTS", K_BOOL, &cfg.effects, 0},
    {"DOWNLOADS", K_STR, cfg.downloads, sizeof cfg.downloads},
    {"LOG", K_STR, cfg.log, sizeof cfg.log},             {"CHECKED", K_STR, cfg.checked, sizeof cfg.checked},
};
#define NKEYS ((int)(sizeof keys / sizeof keys[0]))

void prefs_load(void)
{
    char line[300], *v;
    BPTR fh = Open(FILE_NAME, MODE_OLDFILE);
    int i;
    if (!fh) fh = Open(FILE_NAME ".new", MODE_OLDFILE); /* the computer was switched off while saving */
    if (!fh) fh = Open(OLD_DIR "/settings", MODE_OLDFILE); /* the settings of Zody go on being used; saving writes the new file */
    if (fh) {
        while (FGets(fh, line, sizeof line - 1)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!(v = strchr(line, '='))) continue;
            *v++ = 0;
            for (i = 0; i < NKEYS; i++)
                if (ieq(line, keys[i].key)) {
                    if (keys[i].kind == K_STR) scopy(keys[i].p, v, keys[i].size);
                    else if (keys[i].kind == K_LONG) *(LONG *)keys[i].p = atol(v);
                    else *(BOOL *)keys[i].p = (BOOL)(atol(v) != 0);
                }
        }
        Close(fh);
    }
    if (cfg.port < 1 || cfg.port > 65535) cfg.port = 8096;
    if (cfg.volume < 0 || cfg.volume > 100) cfg.volume = 100;
    if (!cfg.downloads[0]) strcpy(cfg.downloads, "PROGDIR:");
    if (cfg.skin < SKIN_AUTO || cfg.skin > SKIN_CLASSIC) cfg.skin = SKIN_AUTO;
    if (cfg.theme < 0 || !skin_theme(cfg.theme)) cfg.theme = 0;
    if (cfg.player != PLAYER_KINORA && cfg.player != PLAYER_OTHER) cfg.player = PLAYER_KINORA;
    if (cfg.ahiUnit < 0 || cfg.ahiUnit > 3) cfg.ahiUnit = 0;
    if (!cfg.deviceId[0]) { /* the server recognizes this Amiga by this number; it is made up once */
        struct DateStamp d;
        DateStamp(&d);
        fmt(cfg.deviceId, sizeof cfg.deviceId, "amiga-%lx%lx%lx", d.ds_Days, d.ds_Minute * 3000 + d.ds_Tick, (ULONG)FindTask(NULL));
    }
}

BOOL prefs_save(void)
{
    char line[300];
    BPTR fh, l;
    int i;
    BOOL ok = TRUE;
    if (!(l = Lock(ZEMBY_DIR, SHARED_LOCK))) l = CreateDir(ZEMBY_DIR);
    if (l) UnLock(l);
    /* write a new file first, so that a crash cannot destroy the old settings */
    if (!(fh = Open(FILE_NAME ".new", MODE_NEWFILE))) return FALSE;
    for (i = 0; i < NKEYS; i++) {
        if (keys[i].kind == K_STR) fmt(line, sizeof line, "%s=%s\n", keys[i].key, keys[i].p);
        else fmt(line, sizeof line, "%s=%ld\n", keys[i].key, keys[i].kind == K_LONG ? *(LONG *)keys[i].p : (LONG) * (BOOL *)keys[i].p);
        if (FPuts(fh, line) == -1) ok = FALSE;
    }
    if (!Close(fh)) ok = FALSE;
    if (ok) {
        DeleteFile(FILE_NAME);
        ok = Rename(FILE_NAME ".new", FILE_NAME);
    } else
        DeleteFile(FILE_NAME ".new");
    return ok;
}
