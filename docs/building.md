# Building

## How it works

1. `translator/` (C#) reads `sys/main.dol` of the game and writes the same program in C++: 6468 functions, in `generated/`.
   `projects/lyoko-rlkpfk/` tells it where each function starts and which ones the runtime replaces.
2. `runtime/` (C++) is the console: memory, threads, disc, saves, sound, controllers, video. `lyoko_*.cpp` is what this game needs of its own:
   widescreen, gestures, menu, HD textures, HUD kept out of DLSS.
3. `aurora-main/` turns the Wii's graphics commands into Direct3D 12 or Vulkan, through Dawn.
4. `setup/` (C#) is the program a player opens. Its pages are in `Window.cs`; the window is drawn with GDI+ on Windows (`*.Windows.cs`) and with SDL
   and Skia elsewhere (`Window.Sdl.cs`, `Canvas.Skia.cs`). It contains the translator. A release carries the runtime compiled and a compiler (a small part of
   llvm-mingw on Windows, of clang and glibc on Linux, Apple's own on macOS), so a player's PC only translates and compiles the game's own code, and links.

`generated/` and `game-lyoko/` come from the disc. They are ignored by git and must never be published.

## For development on Windows

Windows 10 or 11, and in `PATH`:

- [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (`ucrt-x86_64`)
- CMake and Ninja
- .NET SDK 8
- Python 3.10 or newer, with Pillow only if you want to draw the icon again

And a `tools` folder next to this repository (or anywhere, with `--tools`):

- `cppwinrt/include`: the headers `cppwinrt.exe -in local -out include` makes, from the
  [Microsoft.Windows.CppWinRT](https://www.nuget.org/packages/Microsoft.Windows.CppWinRT) package

Unpack your disc with [nodtool](https://github.com/encounter/nod/releases) (`nodtool extract game.wbfs disc`), then:

```
python build.py --dol ../disc/sys/main.dol
```

The first build downloads Dawn, SDL and other libraries at fixed versions. The program is `build-windows/WiiCompiled.exe`. To run it, put it in a
folder with the contents of `Game` of a release, and give it the unpacked disc in `[paths] dvd_root` of its `Config.toml`.

## Linux and macOS

`packaging/ci/unix.sh` does everything: it translates, compiles and leaves the AppImage or the zip with the app in `dist`.

```
bash packaging/ci/unix.sh 1.2.3 owner/name ../disc/sys/main.dol
```

- Linux: on Ubuntu 22.04, so that it runs with glibc 2.35. `packaging/linux/setup-ubuntu.sh` installs what it needs.
- macOS: Xcode 26 or newer (for `std::jthread`), Ninja and .NET SDK 8. Players only need Apple's command line tools.

Without the last argument it uses a small program written for this instead of the game's (`packaging/ci/test_program.py`), and then tries the package with it.
That is what `.github/workflows/unix.yml` does on GitHub's machines. Nothing of the game goes into a package, so those are the ones released.

## A release for Windows

```
python packaging/package.py --version 1.2.3 --repo owner/name --nodtool ../tools/nodtool.exe --upscaler ../tools/realesrgan
```

`--upscaler` is [realesrgan-ncnn-vulkan](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0) unpacked. The script leaves the zip in `../dist`. Before that it
looks inside every file for pieces of `main.dol`, for translated code and for the name of the user of this PC, and stops if it finds any.

`recomplauncher.json` describes the release to [RecompLauncher](https://github.com/elripalda/RecompLauncher).

## Testing without playing

- `--replay file.dbreplay --replay-speed 0` plays recorded input as fast as it can. `LYOKO_LEVEL=level:variant:character` picks the next mission.
- `LYOKO_MENU=frame` opens the menu at that frame and goes through its pages.
- `LYOKO_LOG_LONG=ms` names the frames that took longer. `LYOKO_PACE_LOG=1` reports the frame limiter, late frames and silence.
- `LYOKO_REALTIME_FROM=frame` goes on at real speed from there, `LYOKO_REALTIME_SPEED=0.5` at half of it.
