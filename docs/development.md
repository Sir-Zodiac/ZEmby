# ZEmby - Development

The program is written in C and commented in detail. Start with [`src/main.c`](../src/main.c).

## Source files

| File | Content |
|---|---|
| `src/gui.c` | Window, lists, playback, settings windows, main loop, classic surface (ReAction) |
| `src/skin.c` | Modern surface: layout, themes, effects, keys and mouse |
| `src/gfx.c` | Draws boxes, pictures and text in memory and copies them to the window |
| `src/worker.c` | Three background processes that talk to the server; Emby requests and answers |
| `src/download.c` | Copies a file from the server to the disk |
| `src/net.c` | http and https, streams, finding a server |
| `src/audio.c` | Music process with ahi.device |
| `src/player.c` | Starts and controls Kinora or another player |
| `src/check.c` | Checks the versions of Kinora, its demuxer.library, AmiSSL and AHI |
| `src/image.c`, `src/stb_image.h` | Covers and photos |
| `src/json.c` | Reads the answers of the server |
| `src/prefs.c`, `src/util.c` | Settings, texts, helpers |
| `lang/` | Texts in UTF-8; `tools/make_lang.py` turns them into `src/lang_*.h` |
| `fonts/`, `tools/make_font.py` | Fonts; the tool turns them and the icons into `src/font_*.h` |
| `pkg/` | Files for the archive: script for the Installer of AmigaOS and the manual |
| `tools/` | Language converter, icons, LhA packer (Python) |
| `test/` | Stand-in for Kinora |

## How it works

```
 window (gui.c) ---- struct Req ----> worker "lists"    ---> Emby server   lists, commands, reports
       |        ---- struct Req ----> worker "pictures" ---> Emby server   covers, photos
       |        ---- struct Req ----> worker "files"    ---> Emby server   downloads ---> disk
       |        ---- order + signal -> music process    ---> Emby server   samples ---> ahi.device
       |
       +------- ARexx: OPEN, SEEK, STATUS, CLOSE -----> Kinora ---> Emby server   film
```

- The window never waits for the network. A request goes to a worker as a message and comes back with the result.
- Each process has its own `struct Net` with its own bases of bsdsocket.library and AmiSSL.
- Films: `POST /Items/{id}/PlaybackInfo` with a profile of what Kinora can play; the server answers with the address of the
  original file or of a converted stream (HLS). ZEmby passes it to Kinora, asks for the position every two seconds and reports
  it to `/Sessions/Playing`.
- The modern surface is a 32 bit picture in memory. Only the parts that have changed (head, side bar, player, ...) are drawn
  again and copied to the window with `WritePixelArray` of cybergraphics.library.
- The start page consists of shelves. They are loaded again only if it stays visible for a moment, and requests that nobody
  waits for any more are cancelled, so that the wanted list comes first.
- Covers are kept in memory up to a limit; those not used for the longest time go first.
- The spectrum is calculated from the samples that are playing at the moment, with an integer FFT.
- Music: `/Audio/{id}/stream.wav` delivers 16 bit samples, which only have to be byte-swapped for the 68k.
  Every start, jump and continuation gets a session id of its own: for a known one, the server goes on with the old conversion
  from its old beginning.
- Downloads: `/Items/{id}/Download` delivers the original file. Sizes are counted in KB, because a film may be larger than 32 bits.
- Times are milliseconds. Emby uses 100 ns units; the last four digits are cut off or appended as text, so 32 bits suffice.

The Emby interface is described on [dev.emby.media](https://dev.emby.media).

## Adding a language

1. Copy `lang/en.txt` to `lang/<code>.txt` and translate it. `NAME=` is the name of the language as AmigaOS writes it (e.g.
   `Français`): it is shown in the settings and compared with the Locale preferences. Missing lines appear in English. The
   characters are limited to Latin-1. The build finds the file by itself.
2. In `pkg/Install`, copy the procedure `P_ENGLISH`, translate it and add it to the choice of languages below.

## Building

The program is cross compiled, e.g. on Linux:

1. Install [vbcc](http://www.compilers.de/vbcc.html) with the target `m68k-amigaos`, the NDK 3.2 (Aminet:
   `dev/misc/NDK3.2.lha`), the AmiSSL 6 SDK (Aminet: `util/libs/AmiSSL-v6-SDK.lha`) and the AHI developer files (Aminet:
   `dev/misc/ahidev_4.18.lha`).
2. `VBCC=/path/vbcc NDK=/path/ndk AMISSL_SDK=/path/AmiSSL/Developer AHI_SDK=/path/AHI/Developer ./build.sh` creates
   `bin/ZEmby`. The first build draws the fonts and needs the Python packages Pillow, fonttools and brotli.
3. `python3 package.py 1.4.6` creates the archive in `build/`.

The optimizer level is deliberately only `-O=1`: the higher levels of vbcc produced wrong code for the picture decoder.

## Testing

- **Emulator:** FS-UAE with an A1200 configuration, `bsdsocket_library = 1` and, for the graphics card, `graphics_card =
  uaegfx`. The Amiga then reaches a server on the same computer as `127.0.0.1`. An own licence of AmigaOS 3.2 is required.
- **Server:** any Emby server on Linux, Windows or a NAS.
- **Kinora** 0.3 runs in the emulator and plays films with sound only (e.g. an MKV without a picture), because its video decoder needs
  the Raspberry Pi. For everything else [`test/kinora_stub.c`](../test/kinora_stub.c) provides its ARexx port, simulates the
  position and logs the commands to `RAM:kinora.log`; the files that change its behaviour are described in its header. Compile it like this and put it in the place of Kinora:
  `vc +aos68k -c99 -cpu=68020 -O=1 -D__USE_SYSBASE -I$NDK/Include_H test/kinora_stub.c -lamiga -o Kinora`
