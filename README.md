# Lion King Activity Center Revived

*[Leggi in italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![The map of the Pride Lands](docs/screenshot.png)

**Disney's Activity Center: The Lion King** (Disney Interactive, 1996), Italian version *Bottega dei giochi: Il Re
Leone*, running on Windows 10 and 11. It is a 16-bit Windows 3.1 program: 64-bit Windows cannot start it at all. This
project runs the unchanged `LKAC.EXE` in [otvdm (winevdm)](https://github.com/otya128/winevdm) and adds a `winmm.dll`
of its own that shows the game's 640x480 picture scaled to your monitor and plays its films. Everything runs from one
folder: no installer, no CD, no registry.

## Play

1. Download `Lion-King-Activity-Center-Revived.zip` from the [Releases](../../releases) page and unzip it to a folder
   you can write to (not Program Files).
2. Run `LionKingActivityCenter\LionKingActivityCenter.exe`.

You don't need to install anything, mount an image or have the CD. The game plays with the mouse; Alt+Enter switches
between full screen and a window. In the maze, and with the chalk and the magic brush, one click starts and another one
ends. Players, drawings and games are kept in the `LKAC` folder.

## What it fixes

- **16-bit program.** Windows 10 and 11 (64-bit) have no 16-bit subsystem. otvdm runs the game from its own folder
  (`otvdm\`), without installing itself; its Windows folder (`otvdm\WINDOWS`) is inside the game folder too.
- **Graphics.** The game draws 640x480 in the middle of a window covering the screen: today, a small picture in a black
  screen. Now that picture is scaled to the whole monitor (or to the window) by the graphics card, keeping 4:3, with
  crisp pixels and smooth edges (`Filter=sharp`), or bilinear, or plain pixels. The mouse is converted to match, and the
  game's cursors are enlarged with the picture.
- **Films.** Many animations use Gryphon's ARBC codec, a 16-bit driver that no Windows of today can load. This project
  has its own decoder, transparency included, given to the game only: nothing is registered in Windows.
- **Clicks on moving figures.** The game looks for the figure under the mouse in pictures of 1 to 24 bits a pixel; with
  today's 32 bits the answer was always "none", and Simba in the maze could not be picked up.
- **The year on the certificate.** It was 1900 plus the last two figures: 1926 for 2026.
- **The mouse in the maze.** The game keeps it inside the maze while Simba follows it; now it is set free when you go to
  another program.
- **Moving the folder.** The game writes full paths in its list of players and in every saved drawing. When the folder has
  been moved or renamed they are put right at the next start, so nothing is lost.
- **Fonts, a missing voice.** The game's two fonts are loaded for the game only. One voice has the wrong file extension on
  the disc ("do you want to save your work?") and is heard again.

## Settings

`LionKingActivityCenter.ini`, in the game folder:

| Section | Key | Values (default first) | Effect |
| --- | --- | --- | --- |
| `[Display]` | `Fullscreen` | `1`, `0` | full screen or window at start (Alt+Enter switches) |
| `[Display]` | `WindowScale` | `0`, `1`..`n` | window size: 640x480 times n, 0 = as large as fits |
| `[Display]` | `Filter` | `sharp`, `smooth`, `nearest` | scaling of the picture |
| `[Display]` | `IntegerScale` | `0`, `1` | scale by whole numbers only (black borders) |
| `[Display]` | `ScaleCursor` | `1`, `0` | enlarge the game's cursors |
| `[Display]` | `Renderer` | `gpu`, `gdi` | Direct3D 11, or GDI if the graphics card gives trouble |
| `[Debug]` | `LogLevel` | `1`, `0`, `2`, `3` | `LionKingActivityCenter_log.txt` next to the game: 0 none, 1 essential, 2-3 debug |

## Building

Needs Python 3, 7-Zip and Visual Studio 2022 with the C++ desktop tools, plus your own copy of the Italian disc as an
image in `iso\re leone.img` (or give its path with `--image`; .bin and .iso images work too).

```
build.bat                                   :: wrapper\build\Release: winmm.dll, LionKingActivityCenter.exe, deskrun.exe
python tools\build.py                       :: game\ from the disc image (downloads otvdm v0.9.0 once)
powershell -File tools\make_dist.ps1        :: dist\LionKingActivityCenter\ and the zip
```

`tools/build.py` reads the image directly (ISO 9660), adds otvdm (without its installer files), the Visual C++ runtime
otvdm needs, our DLL and launcher (with the disc's icon), and checks that nothing is missing.

## Testing

`tools/run_test.ps1` runs a copy of the game in `work\` on a hidden desktop of its own (`tools/deskrun.c`), at low
integrity and with a silent sound card: nothing is seen or heard, the real mouse is not touched, and the run is ended if
the game ever opens the real sound card. It saves frames of the picture to `shots\` and checks afterwards with
`tools/check_clean.py` that nothing changed in the registry or in the user's folders. `tools/arbc_check.py` compares the
ARBC decoder with ffmpeg's.

How the game and the port work, and the analysis behind them: [NOTES.md](NOTES.md).

## License

The code of this project is under the MIT license ([LICENSE](LICENSE)). otvdm (winevdm) is GPL-2.0, its source is at
<https://github.com/otya128/winevdm>. Disney's Activity Center: The Lion King and its data belong to their rights
holders; this repository contains none of them.

## Support

If this project is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
