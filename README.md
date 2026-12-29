# ZEmby

Browse and play your [Emby](https://emby.media) library on the **Amiga** (AmigaOS 3.2): films, series, music and photos.

![Start page](docs/screenshots/home.png)

| | |
|---|---|
| ![Films](docs/screenshots/films.png) | ![Series](docs/screenshots/series.png) |
| *Films* | *Episodes of a season* |
| ![Music](docs/screenshots/music.png) | ![Settings](docs/screenshots/settings.png) |
| *An album is playing, a film is being downloaded* | *Settings* |
| ![Colour theme Phosphor](docs/screenshots/theme-phosphor.png) | ![Colour theme Kickstart](docs/screenshots/theme-kickstart.png) |
| *Colour theme "Phosphor"* | *Colour theme "Kickstart"* |
| ![AGA, 640 x 256](docs/screenshots/aga.png) | |
| *Classic surface on AGA, 640 x 256, 4 colours* | |

*The media in the screenshots are test files made for this project.*

> Developed for an Amiga 1200 with PiStorm. So far tested with AmigaOS 3.2 in an emulated Amiga 1200
> (AGA and graphics card) and Emby server 4.10.3. Kinora 0.3 was tested there only with films without a picture (sound, pause, jumps,
> position), because its video decoder needs the hardware of a Raspberry Pi. Reports from real hardware are
> [welcome](https://github.com/Sir-Zodiac/ZEmby/issues).

ZEmby is an unofficial client. It is not made, supported or approved by the makers of Emby.

## Features

- **Modern surface** for graphics cards: wall of covers, player bar, mouse wheel, everything also by keyboard - with sine
  scroller, star field, copper colours, a spectrum of the real music and four colour themes. No MUI needed.
- **Classic surface** with the standard gadgets of AmigaOS 3.2 for AGA or for those who prefer it
- Films, series, music and photos with covers and descriptions; search; "Continue watching", "Next episodes",
  "Recently added"
- **Films** are shown by [Kinora](https://github.com/rondoval/kinora), which decodes H.264 and H.265 with the
  hardware of a PiStorm. ZEmby starts it, controls it through its ARexx port and continues at the saved position. Other
  players that can open http addresses can be used too.
- What Kinora cannot play is converted by the server
- **Music**, sorted by albums, is played by ZEmby itself through AHI; the server decodes all formats
- **Download** films, episodes, songs and photos, also whole albums and seasons, in the background while you go on browsing
- Position and "watched" are stored on the server and are valid on all your devices
- The next episode or the next song follows automatically
- http and **https** (TLS via AmiSSL, certificates are checked); finds the server in the local network
- Checks at the start whether Kinora, AmiSSL and AHI are installed and new enough
- The password is not stored, only an access token that can be revoked on the server
- English and German, follows the Locale preferences or your choice

## Requirements

| | |
|---|---|
| System | AmigaOS 3.2, 68020 or better, a few MB of fast RAM (modern surface: 32 MB recommended); graphics card recommended, AGA works |
| Network | TCP/IP stack with `bsdsocket.library`, e.g. Roadshow; an Emby server |
| Films | Kinora 0.3 or later (PiStorm with a Raspberry Pi 4 or CM4) or another player |
| Music | AHI (Aminet: `driver/audio/ahiusr_4.18.lha`) |
| Kinora, https | AmiSSL 6.1 or later (Aminet: `util/libs/AmiSSL-v6-OS3.lha`); Kinora needs it for every film, with http, too |

## Installation

1. Download the `.lha` archive from the [releases](https://github.com/Sir-Zodiac/ZEmby/releases) and unpack it.
2. Double click the icon **Install**. It is a script for the Installer of AmigaOS 3.2, asks for the language and a directory
   (usually `SYS:Utilities`) and says whether something is missing for playing.
3. Start ZEmby, enter the address of the server or click *Find server*, then user name and password.

To remove it, delete the drawer `ZEmby` with its icon and `ENVARC:ZEmby`. Downloads are in this drawer, too, unless you have
chosen another directory for them.

Up to version 1.4.4 the program was called **Zody**. ZEmby takes over its settings; the drawer `SYS:Utilities/Zody` can be deleted.

## Documentation

- [Manual](docs/manual.md)
- [Development](docs/development.md): how the program works, building, testing
- [Changelog](CHANGELOG.md)

## License

[GNU GPL v3](LICENSE) or later with an additional attribution term, see [NOTICE](NOTICE).
Copyright (c) 2026 The ZEmby authors

Picture decoder: [stb_image](https://github.com/nothings/stb) by Sean Barrett (public domain). Fonts:
[JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) and Press Start 2P (SIL Open Font License, see `fonts/`). Emby is a trademark of its
owner.
