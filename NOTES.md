# Lion King Activity Center Revived: notes

## The original

- CloneCD image (`re leone.img`), one MODE1/2352 data track, no audio tracks. Italian only: *Bottega
  dei giochi: Il Re Leone*. The game lies loose on the disc.
- `LKAC.EXE` is a **16-bit Windows 3.1 (NE)** program written with MFC, with `LKACDATA.DLL` (resources) and
  `GRYPHMIX.DLL` (sound mixer over waveOut). Films are played by MCI (`open movie\intro.avi alias movie wait`).
- The setup copied the program to `C:\DISNEY\LKAC`, installed Video for Windows, the ARBC codec (`ARBC.DRV`, 16-bit) and
  two fonts (`FAJM____.TTF`, `HYENRG__.TTF`, the second one compressed with SZDD on the disc).
- `SOUNDS\XRTV115A.DEI` is a WAV with the wrong extension; the program asks for `XRTV115A.WAV` (tools/build.py renames it).
- Scenes: `IMAGES\<scene>\ACTIVITY.INF`. Ids seen: 1300 map, 1950 MUSIC, 2000 CERTIFIC, 2100 HIDNANIM, 2470 CHOOSE.
  From the map four places (LOBBY1..4) lead to: SPELL, MATCH (then the certificate), two hidden animations; ART
  (MAGICPIC, DOT2DOT, STAMPS, COLRBOOK, chalk), ACHI, PUZZLE; MAZE, MEMORY (against Ed, Nala, Simba, a friend or oneself),
  MUSIC; the six films.
- Saves: `LKAC.INI` in the Windows folder (here `otvdm\WINDOWS`) lists the players; each one has a folder in `LKAC\`.
  `Directory=` there and the `*.art` files (text: one path a line) hold full short paths: `follow_folder()` in `system.c`
  puts them right before the program starts, when the game's folder has been moved.
- Dot-to-dot (`IMAGES\DOT2DOT\DOTS\*.DOT`): a count (word), then x, y, label x, label y for each dot. Only half-done
  pictures are resumed: the original logic.
- Voices are synchronous: clicks wait for the end of the sentence, in the original too.

## The port

- `otvdm\` is otvdm (winevdm) v0.9.0. Our `winmm.dll` in its folder is loaded in place of the system's, passes winmm on to
  it, and hooks the imports of otvdm's modules and of Windows' `mciavi32.dll` and `msvfw32.dll`.
- **Picture** (`screen.c`, `present.c`): the game's window covers the screen, with alpha 0; our view above it shows the
  640x480 in its middle, scaled. Mouse messages are posted again to the game's child window under the point. The game's
  untitled dialogs are drawn into the picture; Windows' own ones (printing) stay as they are.
- **Films** (`video.c`): ARBC decoder in the process; Cinepak and Microsoft RLE are still in Windows. Windows' AVI player
  is unloaded after each film and may come back at the same address: `hook_new_modules()` hooks it again each time.
- **Repairs of the program in memory** (`system.c`, when otvdm maps `LKAC.EXE`; the file is not touched). The whole view is
  given back read-only: with pages of different protection VirtualQuery splits the region and otvdm fails at start.
  - The search for the figure under the mouse handles DIBs of 1 to 24 bits a pixel; it is given 24 for 32-bit screens.
  - The year: `year % 100 + 1900` in four places, so 1926 for 2026; the division's result is no longer used.
- `ClipCursor` (the maze) is one for the whole Windows session: the area is converted to the view and released when the
  player goes to another program.
- `TEMP` and `TMP` are `otvdm\WINDOWS\TEMP` for the game: nothing is written outside its folder.

## Tests

`tools/run_test.ps1` runs the game on a hidden desktop. Lessons:

- The mouse area and the sound card are shared by all desktops, hidden ones too. In tests ClipCursor and SetCursorPos are
  never passed to Windows, waves go to a clock without a sound card, and `deskrun.c` ends a run that opens an audio session.
- What looks after the real mouse area only watches it: when it set it free it disturbed other games open on the screen.
- All scenes were seen working: sign-in, map, the four lobbies, every activity, the certificate, saving and
  resuming, window and full screen, the GDI renderer. Printing was followed up to Windows' dialog, not on paper.
