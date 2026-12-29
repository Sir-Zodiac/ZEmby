/* ZEmby for AmigaOS - program start
 * Copyright (c) 2026 The ZEmby authors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * An overview of the source files:
 *
 *      gui.c      the window, lists, playing            - this process
 *      worker.c   requests to the Emby server            - two processes in the background
 *      audio.c    music through ahi.device               - one process in the background
 *      player.c   starts and controls the video player
 *      net.c      http and https    json.c  reads the answers    image.c  covers    prefs.c  settings    util.c  texts
 */
#include "common.h"

const char version[] = "$VER: " ZEMBY_NAME " " ZEMBY_VERSION " (" ZEMBY_DATE ") THE Emby client";
size_t __stack = 65536; /* the start code of vbcc provides this stack; the covers and ReAction need more than 4 KB */

int main(int argc, char **argv)
{
    LONG rc;
    prefs_load();
    lang_init();
    rc = gui_run();
    lang_exit();
    return rc;
}
