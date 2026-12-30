# ZEmby - Manual

## First start

At the first start ZEmby asks for the server. Enter its address (e.g. `192.168.0.10` or
`https://emby.example.org`; addresses with a path like `server/emby` are not supported) or click **Find server**. Then enter user name and password of your Emby account.

| Field | Meaning |
|---|---|
| Port | usually 8096 for http and 8920 for https |
| Encrypted (https) | necessary if the server is reached over the internet; at home http is sufficient |
| Check certificate | switch it off only if your own server uses a self-made certificate; valid only for ZEmby, Kinora has its own setting for that from version 0.3 on (Settings, group Network) |

The password is not stored, only an access token of the server. It is readable in `ENVARC:ZEmby/settings` and can be revoked
on the server (dashboard, devices).

![Server](screenshots/server.png)

## Check at the start

At every start and after changes of the settings, ZEmby checks whether everything for playing is there and new enough:

| What | At least | What for |
|---|---|---|
| Kinora | 0.3 | films; not checked if another player is chosen |
| `demuxer.library` (a part of Kinora) | 0.3 | reads the films; with an old one, Kinora says "The file could not be read" |
| AmiSSL | 6.1 | films with Kinora (also without https) and https |
| AHI | 4 | music and the sound of the films |

If something is missing or too old, ZEmby names it together with the version it has found. **Do not show again** switches the
message off until something changes.

## Two surfaces

With a graphics card (15 bit colour or more) ZEmby draws its **modern** surface: a wall of covers, a side bar, the
description on the right and the player at the bottom. On AGA it shows the **classic** one with a list and buttons. The
classic surface can also be chosen for the graphics card in **Project / Settings**; it is used from the next start on.

The modern surface needs about 6 MB of memory and at most one eighth of the free memory (2 to 16 MB) for the covers.

![Start page](screenshots/home.png)

## Use

A double click opens or plays an entry. A film that was begun continues at the saved position; **Play** always starts at the
beginning, **Continue** at the saved position.

### Modern surface

| Key | Effect |
|---|---|
| Cursor keys | select; up / down with shift four rows, in song lists left / right jump ten lines |
| Return | open or play |
| Esc, backspace | back |
| 0 to 9 | entries of the side bar |
| `/` or Ctrl-F | search |
| P / C / W | play / continue / watched or unwatched |
| D | download |
| Space, S | pause, stop |
| N / B | next / previous title |
| , / . | ten seconds back / thirty forward |
| + / - | volume of the music |
| T | next colour theme |

The mouse wheel scrolls; above the player it changes the volume of the music. A click on the progress bar jumps to that
position; the bar can also be dragged with the mouse. The arrows beside a row show more entries.

There are four colour themes: Copper, Phosphor, Kickstart and Daylight. ZEmby remembers the chosen theme.
Scroller and stars can be switched off with
**Animations**. While a film is playing they rest anyway, so that the computing time belongs to the player.

![Colour theme Phosphor](screenshots/theme-phosphor.png)

### Classic surface

| Key | Effect |
|---|---|
| Cursor up / down | select, with shift ten lines |
| Return, cursor right | open or play |
| Esc, backspace, cursor left | back |
| Space | pause |
| underlined letters | the buttons |

The keys have no effect while the search field is active.

### Both surfaces

In the photo window, cursor keys and mouse click show the next photo, Esc closes it.

- **Watched / Unwatched** changes the mark on the server.
- After an episode, the next one follows automatically, also from the next season (can be switched off), after a song the next one of
  the list.
- The rows of the start page are renewed after a film and when you return to the start page.
- If a cover could not be loaded, ZEmby tries again after a minute, with **Project / Refresh** at once.
- Of long lists, the first 300 entries are loaded; **More ...** at the end loads the next ones.

## Downloads

**Download** (key D, menu **Project / Download** or Amiga-D) copies the original file of the selected film, episode, song or photo to
the hard disk. All titles of an album or a season go into a drawer of their own.

- The directory is set in **Project / Settings**, "Downloads to". `PROGDIR:` is the drawer of ZEmby.
- Several downloads run one after the other in the background. The box in the side bar shows the progress; the cross in it or
  **Project / Cancel downloads** cancels all of them.
- As long as a file is not complete, its name ends with `.part`. Cancelled downloads are deleted and not resumed. Existing files
  are not overwritten. On disks that allow only 30 letters for a name, long names are shortened and get a part of their number on
  the server.
- Most Amiga filesystems cannot store files of more than 2 or 4GB. The server must allow the user to download.

## Films with Kinora

Kinora **0.3 or later** is necessary; older versions do not play over the network. For that Kinora also needs **AmiSSL 6.1
or later**, even if the server is used without https. Always install Kinora with its own installation program and restart the
Amiga after that: it brings libraries, and an old one may still be in memory.

ZEmby expects [Kinora](https://github.com/rondoval/kinora) in `SYS:Utilities/Kinora/Kinora`. If it is somewhere else, set the
path in **Project / Settings**. ZEmby starts Kinora when it is needed and quits it at the end if it has started it.

Kinora gets the address of the film on the server and loads it while playing. The address contains the access token; if a
player remembers recently opened addresses, the token is stored there too.

**Quality:** With "Original", the server converts only what Kinora cannot play (e.g. VP9 or AV1). The other levels always
convert to H.264, which is useful for slow connections. Converting costs computing power on the server; in the test it worked
without Emby Premiere.

## Another player

Choose "Other player" in **Project / Settings** and enter its command line. `%u` is replaced by the address, for example for
MintVID:

    SYS:Utilities/MintVID/mrplay --p96 "%u"

ZEmby can then only estimate the position from the playing time, and "Continue" starts at the beginning.

![Settings](screenshots/settings.png)

## Music

**Music** shows the albums. Songs without an album are found by the search.

ZEmby plays music itself through AHI. The server converts every format to CD quality. AHI unit and volume are in
**Project / Settings**.

## Language

ZEmby follows the Locale preferences: German or, for all other languages, English. A fixed language can be chosen in
**Project / Settings**; it is used from the next start on. The installation asks for its language; the language of the system is
preselected.

## Not included

Live TV, choice of subtitles and audio tracks, editing playlists.

## Troubleshooting

| Message | Remedy |
|---|---|
| No TCP/IP stack is running | start Roadshow (or another stack), then **Project / Refresh** |
| The server cannot be reached | check address, port and https |
| The certificate of the server is not valid | check the clock; for your own certificate switch off "Check certificate" |
| The sound cannot be played | install AHI and choose a mode in the AHI preferences |
| The film cannot be opened | Are Kinora 0.3 and AmiSSL 6.1 or later installed? With your own certificate, in Kinora: Settings, group Network |
| Kinora: "The file could not be read" | `LIBS:demuxer.library` is older than 0.3, or the old one is still in memory: install Kinora 0.3 completely, restart the Amiga |
| The player cannot be started | check the path in **Project / Settings** |

For a log file, quit ZEmby and add the line `LOG=RAM:ZEmby.log` to `ENVARC:ZEmby/settings`. The log does not contain the access
token.
