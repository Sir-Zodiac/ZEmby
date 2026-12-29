ZEmby ZEMBY_VERSION - THE Emby client
=============================
(c) 2026 The ZEmby authors          https://github.com/Sir-Zodiac/ZEmby

Unofficial client for the media server Emby: browse and play films, series,
music and photos. This program is not made by the makers of Emby.

REQUIREMENTS
  - AmigaOS 3.2, 68020 or better, a few MB of fast RAM
    (modern surface: 32 MB recommended)
  - graphics card recommended (e.g. PiStorm with Picasso96); AGA works, but
    the covers are coarsely dithered
  - TCP/IP stack (e.g. Roadshow) and an Emby server in the network
  - for films: Kinora 0.3 or later (needs a PiStorm with a Pi 4 or
    CM4), or another player that can open http addresses
  - for music: AHI
  - for films with Kinora (also without https) and for https: AmiSSL 6.1 or
    later (Aminet: util/libs/AmiSSL-v6-OS3.lha)

INSTALLATION
  Double click "Install". The Installer of AmigaOS asks where to make the
  drawer ZEmby (usually SYS:Utilities) and says whether something is missing
  for playing. To remove the program, delete the drawer ZEmby, its icon and
  ENVARC:ZEmby. Take care: downloads are in this drawer, too, unless another
  directory is set.

  Up to version 1.4.4 the program was called Zody. ZEmby takes over its
  settings; the drawer SYS:Utilities/Zody can be deleted.

FIRST START
  Enter the address of the server or click "Find server", then the user name
  and password of the Emby account. The password is not stored, only an access
  token. It is readable in ENVARC:ZEmby/settings and can be revoked on
  the server (dashboard, devices).
  The usual ports are 8096 for http and 8920 for https.
  http is fine at home. Over the internet please use https only.
  "Check certificate" is valid only for ZEmby; from 0.3 on, Kinora has its own
  setting for that (Settings, group Network).
  Addresses with a path (server/emby) are not supported.

CHECK AT THE START
  At every start ZEmby checks whether Kinora, AmiSSL and AHI are there and new
  enough, and says what is missing. "Do not show again" switches the message
  off until something changes.

USE
  A double click opens or plays an entry; a film that was begun continues where
  it was stopped. "Play" always starts at the beginning.

  With a graphics card ZEmby shows its modern surface, on AGA the classic one.
  To change it: Project / Settings, used from the next start on.

  Modern surface
  cursor keys          select, up/down with shift four rows
  return               open / play
  esc, backspace       back
  0 to 9               entries of the side bar
  /  or  ctrl-F        search
  P, C, W              play, continue, watched/unwatched
  D                    download
  space, S             pause, stop
  N, B                 next, previous title
  , and .              ten seconds back, thirty forward
  +, -                 volume of the music
  T                    next colour theme
  mouse wheel          scroll; above the player: volume of the music
  A click on the progress bar jumps to that position; the bar can also be
  dragged with the mouse.

  Classic surface
  cursor up/down       select, with shift ten lines
  return, cursor right    open / play
  esc, backspace, cursor left   back
  space                pause
  underlined letters   the buttons
  in the photo window  cursor or mouse click: next photo, esc: close

  Series and albums go on with the next episode or title. The server remembers
  position and "seen", so they are valid on all your devices.
  "Music" shows the albums. Songs without an album are found by the search.

DOWNLOAD
  "Download" (key D, Amiga-D or the menu) copies the original file of a film,
  an episode, a song or a photo to the hard disk; all titles of an album or a
  season go into a drawer of their own. The directory is set in Project /
  Settings, PROGDIR: is the drawer of ZEmby. Downloads run one after the other
  in the background; the cross in the box of the side bar or Project / Cancel
  downloads cancels all of them. Incomplete files end with ".part" and are
  deleted when the download is cancelled. Existing files are not overwritten.
  AmigaDOS cannot store files of 4 GB or more.

FILMS WITH KINORA
  Kinora 0.3 or later is necessary, older versions do not play over the
  network. For that Kinora needs AmiSSL 6.1 or later, with http, too.
  Always install Kinora with its own installation program and restart the
  Amiga after that. If Kinora says "The file could not be read", then
  LIBS:demuxer.library is still the old one (0.3 is necessary) or it is still
  in memory.
  Kinora is expected in SYS:Utilities/Kinora/Kinora; otherwise set the path in
  Project / Settings. ZEmby starts Kinora and controls it through its ARexx
  port. What Kinora cannot play (e.g. VP9, AV1) is converted to H.264 by the
  server. This costs computing power there; in the test it worked without
  Emby Premiere.
  Kinora is quit together with ZEmby if ZEmby has started it.
  The address of a film contains the access token. If a player remembers
  recently opened addresses, the token is stored there too.

ANOTHER PLAYER
  Choose "Other player" in Project / Settings and enter the command line. %u is
  replaced by the address, e.g. for MintVID
      SYS:Utilities/MintVID/mrplay --p96 "%u"
  ZEmby can then only estimate the position from the playing time, and
  "Continue" starts at the beginning.

LANGUAGE
  ZEmby follows the Locale preferences (German, otherwise English). A fixed
  language can be chosen in Project / Settings.

NOT INCLUDED
  live TV, choice of subtitles and audio tracks, editing playlists.

TESTED
  Tested in an emulator with AmigaOS 3.2 (AGA and graphics card) and Emby
  server 4.10.3. Kinora 0.3 was tested there only with films without a
  picture (sound, pause, jumps, position), because its video decoder needs the
  Raspberry Pi. Reports from real hardware are welcome:
  https://github.com/Sir-Zodiac/ZEmby/issues

TROUBLESHOOTING
  Quit the program and add the line LOG=RAM:ZEmby.log to
  ENVARC:ZEmby/settings. The log does not contain the access token.

LICENSE
  GNU GPL version 3 or later with an attribution requirement, see LICENSE and
  NOTICE. The commented source code is in the drawer "source"
  of the archive and on GitHub:
  https://github.com/Sir-Zodiac/ZEmby
  Picture decoder: stb_image by Sean Barrett (public domain).
  Fonts: JetBrains Mono and Press Start 2P (SIL Open Font License).
