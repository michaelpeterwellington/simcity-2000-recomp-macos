# SimCity 2000, recompiled for Apple silicon

This builds a native arm64 Mac app from your own copy of SimCity 2000 Special Edition (Windows 95, 1996). It translates the machine code in `SIMCITY.EXE` to C, compiles that, and links it with a Mac replacement for the Windows functions the game calls. It uses no emulator and no Wine.

**No part of the game is in this repository.** You need your own disc or disc image. Don't share the app it builds or the contents of `build/` and `game/`: they contain the game, which is copyrighted.

## Build it

You need a Mac with Apple silicon, Apple's command line tools, and two libraries:

```bash
xcode-select --install
```

```bash
brew install sdl3 freetype
```

Then run this with the path to your disc image:

```bash
./build.sh ~/Downloads/SimCity2000.iso
```

You can also give it a folder holding the Windows 95 version of the game (`WIN95/SC2K` on the disc). It downloads the recompiler from GitHub and two Python packages, and leaves `build/app/SimCity 2000.app`.

Only one `SIMCITY.EXE` is supported, and `build.sh` checks for it (SHA-256 `f7a51b62…6e5bb`). The DOS, Windows 3.1 and 1995 versions won't work.

## Play

- The first start copies the game to `~/Library/Application Support/SimCity 2000/game`. Saved cities go in its `CITIES` folder unless you pick another place.
- Cmd works as Ctrl did. Ctrl-click is a right click.
- Movies aren't supported. The game starts at the Maxis Presents picture, without the opening movie.
- If the game crashes, it leaves `last crash.txt` in `~/Library/Application Support/SimCity 2000`.
- Printing isn't supported, and the Urban Renewal Kit isn't included.

## Bugs of the original that are fixed

These are ported from [sc2kfix](https://github.com/sc2kfix/sc2kfix), which documents them:

- Bonds take the credit rating into account, and the city's value is worked out correctly.
- Rail and highway connections to neighbours are counted after loading a city.
- Cancelling the Quit dialog no longer leaves the game marked as quitting.
- Removed signs are cleared, and cancelling the sign dialog leaves nothing behind.
- The Maxis Presents picture, the signs' font, and the city centre marker on the Land Value map.
- "Add All Inventions" in the debug menu works.

One more isn't from sc2kfix: the toolbar could crash the game if it lost the mouse while a button was down.

Set `SC2K_NOFIXES=1` to run without the ones in `src/fixes.c`. sc2kfix has many more fixes that aren't here. This project isn't connected to sc2kfix; please don't report its problems there.

## How it works

| | |
|---|---|
| `patch.py` | small code patches, made before translating |
| `make lift` | translates the EXE to C in `build/gen`, with pcrecomp |
| `src/user.c`, `src/ctrl.c` | windows, messages, dialogs and controls |
| `src/gdi.c` | drawing, bitmaps, palettes and text |
| `src/main.c`, `src/mac.m` | the Mac window, input, sound, music, menus and file dialogs |
| `src/fixes.c` | game functions replaced with fixed ones |
| `package.sh` | makes the app |
| `run.sh` | runs the game without a window from a script of clicks, for tests |

## Credits

- [pcrecomp](https://github.com/sp00nznet/pcrecomp) and [simcity2000](https://github.com/sp00nznet/simcity2000) by sp00nz (MIT): the recompiler, and its setup for this game.
- [sc2kfix](https://github.com/sc2kfix/sc2kfix) by the OpenCity Foundation (MIT): the bug fixes.

Their licences are in `LICENSES/`. The Mac code here was written with Claude. SimCity 2000 is © Maxis / Electronic Arts, who have nothing to do with this project.

## Licence

The code in this repository is under the MIT licence, in `LICENSE`. That doesn't cover SimCity 2000 itself, or anything built from it.
