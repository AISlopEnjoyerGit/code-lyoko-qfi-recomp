# Code Lyoko: Quest for Infinity, on PC

Unofficial native port of the Wii game for Windows, Linux and macOS, made by static recompilation: the game's own code, translated to
C++ and compiled for your PC. It is not an emulator with a game inside, and **there is nothing of the game in this
repository or its downloads**. The setup makes everything on your PC from your own disc.

[En español, más abajo](#en-español)

## Play

You need your own copy of the **European** Wii game (`RLKPFK`), as `.wbfs`, `.iso`, `.rvz`, `.wia`, `.gcz`, `.ciso` or an
extracted folder.

**With [RecompLauncher](https://recomplauncher.com):** install the game from its catalog, choose your copy and press Play.

**Without it:**

1. Download the file for your system from [Releases](../../releases/latest).
   - **Windows:** unpack the whole zip in a folder of your own and open `CodeLyoko.exe`. Windows may warn that the program is unknown.
   - **Linux:** make the AppImage executable and open it. Nothing has to be installed, only the Vulkan driver of your graphics card.
   - **macOS:** `macos-arm64` is for Apple Silicon and `macos-x86_64` for Intel. Unpack the zip and open `Code Lyoko.app`. macOS will not open it the
     first time: go to System Settings, Privacy & Security, and press *Open Anyway*. The game is compiled with Apple's command line
     tools; if your Mac does not have them, macOS offers to install them.
2. Choose your copy. The HD textures are made too unless you switch them off, and on Windows it offers DLSS or FSR.
3. Wait until it is made. From then on, the same program starts the game at once.

None of the programs is signed. The source of everything they do is here.

| | Windows | Linux | macOS |
| --- | --- | --- | --- |
| System | 10 or 11, 64 bits | glibc 2.35 or newer (Ubuntu 22.04, SteamOS 3.5, Fedora 36...) | 13 or newer |
| Processor | With AVX2 | With AVX2 | Apple Silicon or Intel |
| Graphics | Direct3D 12 or Vulkan | Vulkan | Metal |
| Disk | 5 GB, and 1.4 GB more for the HD textures | the same | the same |

## What it has

- 60 frames per second at the resolution of your screen, with real widescreen: more of the world to the sides, nothing stretched. Life and points sit in the corners.
- Smooth cinematics: the 60 Hz ones on the disc repeat every sixth picture, so the port plays the 25 fps originals at their own pace.
- Its own menu (`F10`, `Esc` or both sticks pressed), in English, Spanish, French and Italian.
- Direct3D 12 and Vulkan on Windows, Vulkan on Linux, Metal on macOS.
- HD textures: an AI upscaler enlarges the textures of *your* disc on your graphics card, and they can be switched on and off while you play.
- On Windows with Direct3D 12, NVIDIA DLSS, DLAA and Frame Generation on GeForce RTX, or AMD FSR and its Frame Generation on any recent card.
  AMD's files pick the version: FSR 4 on the Radeon cards it supports, FSR 3.1 on the rest. The files of NVIDIA and AMD are downloaded from
  them only if you ask for it, during the setup or later in the game's menu. Neither company makes them for Linux or macOS.
- DualSense, DualShock 4 and Xbox controllers, with vibration. The Wii Remote's gestures are on the sticks and buttons, or on the
  motion sensors of a PlayStation controller, which the menu can switch off. Keyboard and mouse, with keys that can be changed.
  Odd's wall-to-wall jump climbs automatically while holding Power (`C`), Jump or Swing (toggleable under Controls).
- Shaders compiled before the first start, so that the game does not stop for them later.

## How far it has been tested

**Windows** was tested on one PC (Windows 11, GeForce RTX 5060 Ti). A script started 36 missions, bosses and the Skid included, and played about a minute and a
half of each with random input, with Direct3D 12 and with Vulkan, without a crash. **The game has not been finished from beginning to end yet**, and it has not been
tried on AMD or Intel graphics cards, so the FSR 4 of Radeon cards has not been seen working either.

**Linux** was tested without a graphics card, with Vulkan drawn by the processor: the setup from a disc image on a bare Debian 12, the menus, the first
cinematic and the first mission. It has not been tried on a real graphics card nor on a Steam Deck.

**macOS** was only tried on GitHub's machines, where the game may not be: the setup, the compiler and a small program of our own that draws through
the same path. **Nobody has played it on a Mac yet.**

If something fails, open an [issue](../../issues) with the newest folder of `user/Logs`.

## Files

Everything the game writes is in one folder: `recompdata`, next to the program, on Windows; `~/.local/share/CodeLyokoQFI` on Linux;
`~/Library/Application Support/CodeLyokoQFI` on macOS; or where RecompLauncher keeps it.

| | |
| --- | --- |
| `user/NAND` | saves |
| `user/Config.toml` | settings |
| `user/HDTextures` | HD textures |
| `disc` | your copy, unpacked |

To update, unpack the new version over the old one, or replace the AppImage or the app. The game is made again from `disc`.

The program lists what it can do from the command line with `--help`.

## Build it

See [docs/building.md](docs/building.md).

## Credits and license

[GPL-3.0](LICENSE). This port stands on:

- [Dreambound](https://github.com/ExpansionPak/Dreambound), the recompilation of Kirby's Return to Dream Land, and
  [WiiCompiled](https://github.com/patchzyy/Wiicompiled), the one of Mario Kart Wii: the translator and the runtime this is a modified version of.
- [Aurora](https://github.com/encounter/aurora), which draws the Wii's graphics, and [Dolphin](https://dolphin-emu.org), whose research and data make all this possible.
- [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN), for the HD textures, and [nod](https://github.com/encounter/nod), to read discs.

The rest is in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). This port was written with the help of an AI coding agent.

Not affiliated with, nor endorsed by, the owners of Code Lyoko, the game's authors and publisher, or Nintendo. Code Lyoko and its names belong to
their owners.

## En español

Port nativo y no oficial del juego de Wii para Windows, Linux y macOS, hecho por recompilación estática. **Aquí no hay nada del juego**: se crea en tu PC a
partir de tu propio disco.

1. Necesitas tu copia del juego **europeo** de Wii (`RLKPFK`): `.wbfs`, `.iso`, `.rvz`, `.wia`, `.gcz`, `.ciso` o una carpeta extraída.
2. Con [RecompLauncher](https://recomplauncher.com), instálalo desde su catálogo. Sin él, descarga el archivo de tu sistema de
   [Releases](../../releases/latest):
   - **Windows:** descomprime todo el zip en una carpeta tuya y abre `CodeLyoko.exe`.
   - **Linux:** da permiso de ejecución al AppImage y ábrelo. Solo hace falta el controlador Vulkan de tu tarjeta gráfica.
   - **macOS:** `macos-arm64` es para Apple Silicon y `macos-x86_64` para Intel. Descomprime el zip y abre `Code Lyoko.app`. La primera vez macOS no
     te dejará: ve a Ajustes del Sistema, Privacidad y seguridad, y pulsa *Abrir igualmente*. Si a tu Mac le faltan las herramientas de línea de
     comandos de Apple, macOS te ofrecerá instalarlas.
3. Elige tu copia y espera a que se cree. Solo ocurre la primera vez. También se crean las texturas HD, si no las desactivas, y en Windows
   ofrece DLSS o FSR. Todo eso se puede añadir más tarde en el menú del juego.

En el juego, `F10`, `Esc` o pulsar los dos sticks abre el menú: idioma, imagen, texturas HD, DLSS y FSR, controles (incluido el salto entre paredes automático de Odd) y sonido.

La versión de Windows se ha probado en un solo PC. Un programa ha arrancado 36 misiones, con jefes y Skid, y ha jugado cerca de minuto y medio de cada una, con
Direct3D 12 y con Vulkan, sin cierres. Nadie ha terminado todavía el juego de principio a fin con este port, ni lo ha probado en tarjetas AMD o
Intel. La de Linux se ha probado sin tarjeta gráfica, dibujando con el procesador: instalación, menús, primera cinemática y primera misión. La de
macOS solo se ha probado en las máquinas de GitHub, donde el juego no puede estar: **nadie ha jugado todavía en un Mac**.

Si algo falla, abre un [issue](../../issues) con la carpeta más reciente de `user/Logs`.
