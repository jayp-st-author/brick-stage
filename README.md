<img src="art/logo.png" alt="" width="200" align="right">

# Brick Stage

An unofficial port of **LEGO Rock Band** for Nintendo DS to **Android** and **Windows**. The game's own code is translated
ahead of time and runs natively, so there is no emulator. Menus, Tour, note charts, scoring and saves are the original
game's. The port adds widescreen, song packs from your other games, local multiplayer, a song editor and community songs.

> **You need your own games.** Brick Stage contains no cartridge image, song, chart, video or artwork, and it does not
> start without your copy of LEGO Rock Band. Please don't ask for game files here.

## What you need

| Game | For | File |
| --- | --- | --- |
| LEGO Rock Band (DS, USA or Europe) | **Required** | An unmodified `.nds` image of your cartridge |
| Rock Band 3 (DS, USA) | 25 more songs | The `.nds`, or a `.zip` with it |
| Rock Band Unplugged (PSP) | 41 more songs | A readable export, see below |
| Rock Band Unplugged DLC | 6 more songs | A readable export, see below |

Put the files in one folder, then choose it in the game under **Options → Port settings → Songs → Add songs**. The same page
shows which games are ready and which are missing.

**About Unplugged.** The music on the PSP disc and in the DLC is encrypted, and Brick Stage does not decrypt it. A disc image
alone is therefore not enough: the page will say that readable files are needed. It accepts a folder with one subfolder
per song that already holds readable AT3 stems and the song's chart, or a finished `.bricksongs` pack.

## Install

**Android 12 or later, 64-bit.** Install the APK from [Releases](../../releases). On a handheld with two screens the game uses both.
With one screen the two panels appear side by side.

**Windows 10 or later.** Unzip the Windows build from [Releases](../../releases) and start `BrickStage.exe`. Your games can also sit beside it.

| DS | Windows keyboard | Controller |
| --- | --- | --- |
| D-pad | Arrow keys | D-pad |
| A / B | X / Z | A / B |
| X / Y | S / A | X / Y |
| L / R, switch instrument | Q / W | L1 / R1 |
| Start / Select | Enter / Shift | Start / Select |
| Stylus | Mouse | Lower screen |

On Windows, **F11** is fullscreen and **F10** gives the lower screen its own window. Everything else is inside the game, under
**Options → Port settings**. Back (Android) or Esc (Windows) pauses.

## Sync

**Options → Port settings → Sync** measures your setup with the game's own notes. Follow the steps with the speakers or headphones,
screen and controller you play with. The result moves the music, notes and hit timing to match. It does not widen the timing
window, so scores stay comparable. Each audio output, such as speakers or Bluetooth headphones, keeps its own setting.

## Extra songs and achievements

- Extra songs appear in Quickplay next to the originals. Their scores live in a separate `.extra` file, so the normal `.sav`
  still works on a real cartridge.
- **RetroAchievements** works with extra songs installed. Only the original songs count towards it. It pauses while an extra,
  edited or custom song is played.
- Extra songs have 30 achievements of their own, kept on your device.

## Make and share songs

**Port settings → Edit songs** opens the song editor. Start from your own audio file or from an extra song, place notes for the four
instruments, try them, and play the result in Quickplay.

The [song library](docs/community-songs.md) is part of this project's page. Uploading needs a GitHub account, and every song is
reviewed before it is published. Only share music you made or are allowed to share. For anything else share the chart alone, and
players add their own audio. The [song format](docs/song-format.md) is plain text.

## Build it

The build translates the game code from **your** cartridge image. A build supports the regions you give it: USA, Europe or both.
Generated code never belongs in this repository.

You need Windows, PowerShell 7.4, Python 3.11, CMake and Ninja, plus

- for Windows: MinGW-w64 (`g++` and `windres` on `PATH`),
- for Android: JDK 17, the Android SDK (platform 35, build tools 36.0.0) and NDK r27d, found through `JAVA_HOME`, `ANDROID_HOME` and
  `ANDROID_NDK_HOME`.

```powershell
.\build-windows.ps1 -Rom 'LEGO Rock Band (Europe).nds' -UsRom 'LEGO Rock Band (USA).nds'
.\build.ps1 -Rom 'LEGO Rock Band (Europe).nds' -UsRom 'LEGO Rock Band (USA).nds'
.\tests\run.ps1 -Rom 'LEGO Rock Band (Europe).nds'
```

Output goes to `.work/build`, or to the folder in `BRICKSTAGE_WORK`.

| Path | Contents |
| --- | --- |
| `recompile.py` | Turns the ARM code into C++ and adds the port's hooks |
| `native/` | Runtime, 3D and sound, in-game pages, sync, achievements, editor |
| `native/import/` | Reads songs from your other games |
| `site/`, `server/`, `songs/` | The song library page, its upload service and the published songs |

## License and credits

The code written for this project is under the [MIT License](LICENSE). It does not cover the games, or code and data generated from
them.

- [rcheevos](https://github.com/RetroAchievements/rcheevos) by RetroAchievements, MIT
- AT3 decoder from FFmpeg through [PPSSPP](https://github.com/hrydgard/ppsspp), LGPL 2.1 or later, in `third_party/at3`
- [stb_vorbis](https://github.com/nothings/stb) and [dr_libs](https://github.com/mackron/dr_libs), public domain or MIT, in `third_party/decoders`

Brick Stage is a fan project. It is not affiliated with or endorsed by the LEGO Group, Harmonix, Warner Bros., Nintendo or Sony. All
names belong to their owners.
