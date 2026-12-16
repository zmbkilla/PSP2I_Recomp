<h1 align="center"> Phantasy Star Portable 2 Infinity Recomp</h1>

<p align="center">
   <img src="asset/Logo.png" alt="Icon">
</p>

A recompilation project for **Phantasy Star Portable 2 Infinity (PSP2i)**, bringing the game to a native PC environment while preserving the original game's functionality and feel.

## AI Disclosure

This project makes **heavy use of AI-assisted development, primarily Claude**, for code analysis, reverse engineering assistance, debugging, implementation, and development tooling.

AI-generated code and suggestions are reviewed, tested, and integrated as part of the development process.

## About

**PSP2I_Recomp** is a recompilation project for *Phantasy Star Portable 2 Infinity*.

The current goal is to produce a native PC build of the game while maintaining compatibility with the original game logic and improving the experience with modern PC features.

This project is based on the output of the PSP recompilation toolchain and ongoing community reverse-engineering efforts.

## Capabilities

Current capabilities include:

* Native Windows, Android, Mac Os and Linux (experimental) executable
* Direct3D 11 rendering
* OpenGL rendering
* Render scale, resolution, fullscreen and UI scale options
* Draw distance option
* SDL3 input support
* Keyboard and controller input, with rebindable keyboard/mouse keys
* Right-stick camera control, mouse camera, stick sensitivity and deadzone
* Circle/Cross swap
* Experimental 120 fps mode (display must support 120fps to show option)
* Interpolated 120 fps mode (game runs 60 fps while rendering is done at 120 fps)
* Optional 60 FPS mode
* Original 30 FPS mode
* FPS fixes for animations, movement and timers at 60 / 120 fps
* FPS counter
* Master, music and sound effect volume
* Font option
* Official website loading (shown in the game window)
* mod options
* Model extraction (glTF) and loading of replacement models
* Password for Adhoc rooms
* Joining Adhoc rooms mid session
* PSN-only missions playable in Adhoc
* Restart game from the menu
* plugin system using web assembly: one `.wasm` file for every platform, loaded and reloaded while the game runs, with its own settings page in the menu
* Setup scripts that download the tools and build the game from your own ISO: Windows and Android with `setup_recomp.bat`, Mac, Linux and Android with `setup_recomp.sh`. Downloaded tools stay in one folder and can be deleted at the end (published as a release for each commit)

> This project is actively being developed. Capabilities and compatibility may change as development progresses.


## Features not planned/supported

PSP2I is not planned to support:

* Infrastructure: requires porting over ppsspp code which is GPL licensed. May require a separate plugin which recomp currently supports


## Issues

Current issues include:

- 120 fps adds more bugs compared to the current 60 fps patch.
- interpolated 120 fps has mild rendering bugs (aside from 60 fps bugs)

## Building

### Requirements

- Windows
- Visual Studio with C++ development tools
- CMake
- Git
- An internet connection for the first CMake configure: it fetches SDL3, FFmpeg's ATRAC decoder sources, OpenH264's headers, bzip2 and the webview library (see [Licences](#licences))
- A legally obtained copy of *Phantasy Star Portable 2 Infinity*

### Build

Clone the repository and the `psprecomp` dependency:

```bash
git clone https://github.com/zmbkilla/PSP2I_Recomp.git
cd PSP2I_Recomp
git clone https://github.com/zmbkilla/psprecomp.git
```

Build `allegrexrecomp`:

```bash
cmake -S psprecomp -B psprecomp/build
cmake --build psprecomp/build --config Release --target allegrexrecomp
```

Generate the PSP2i recompilation code from the game's `EBOOT.BIN`:

```bash
cd port

../psprecomp/build/tools/allegrexrecomp/Release/allegrexrecomp.exe emit ../FinalBuild/EBOOT.BIN gen recomp --hooks hooks.txt --fixes fixes.txt --switches switches.txt --fps30 fps30.txt --siteload siteload.txt --hook-all

cd ..
```

Build the PSP2i executable:

```bash
cmake -S port -B port/build
cmake --build port/build --config Release --parallel --target psp2i
```

The resulting executable is:

```text
port/build/Release/psp2i.exe
```

The build puts `SDL3.dll`, `psp2i_atrac.dll` (the music decoder) and a `licenses/` folder next to the executable; place them next to executable. No FFmpeg DLLs are needed any more. Cisco's OpenH264 (movies) is not part of the build: the game downloads it from Cisco on first start, and it must not be bundled into archives you share.

### Optional Checks

The following commands can be used to verify that the expected PSP2i hooks are present:

```bash
grep -c "0x08D3F3B4\|0x08D3F418\|0x08D4C5C0\|0x08D3F470\|0x08D4C604\|0x08B8D840" port/hooks.txt
grep -c "hook_hang_fatal\|hook_game_report" port/host/gamelog.c
```

These commands only verify the source files and do not modify the project.

### Notes

The recompilation step requires a game `EBOOT.BIN` obtained from a legally owned copy of the game. The original game data is not included in this repository.

`allegrexrecomp` must be built before running the `emit` command because the `emit` step uses the generated `allegrexrecomp.exe`.

The `emit` command reads `FinalBuild/EBOOT.BIN` and generates the recompilation sources in `port/gen/`, which are then compiled as part of the `psp2i` target.



## Credits

### PSP Recompilation Project

This project builds upon the work and tooling provided by **psprecomp**, which makes the recompilation of PSP software possible.

### FFmpeg

The game's ATRAC3plus music is decoded by **FFmpeg**'s ATRAC decoder, built as its own DLL.

### PSP2i Community

Thanks to the **Phantasy Star Portable 2 Infinity community** for research and documentation of the game and providing mods like the fan translated patch. Thanks to Blade for the logo

## Licences

This project's own code (the port, its host code and build scripts) is under the
[MIT License](LICENSE). It covers this code only: not the game, whose files you
supply yourself and which are never in this repository.

The build contains or downloads the following. Each licence text is copied into `licenses/` next to the executable.

| Component | Licence | How it is used |
|---|---|---|
| [psprecomp](https://github.com/zmbkilla/psprecomp) | MIT | The recompiler and runtime, compiled in. Its [THIRD_PARTY.txt](https://github.com/zmbkilla/psprecomp/blob/main/THIRD_PARTY.txt) carries uOFW's MIT notice (the save-data cipher) and pspsdk's BSD notice (the savedata encryption steps, from Jim Paris and psp123's samples). |
| [SDL3](https://github.com/libsdl-org/SDL) | zlib | `SDL3.dll`: controllers and sound. |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg/tree/n5.1.4) release n5.1.4, `libavcodec/atrac*` | LGPL 2.1 or later | `psp2i_atrac.dll`, loaded at run time. Built from FFmpeg's own files (the build refuses any file without FFmpeg's LGPL notice) and this project's small compat layer, which is also LGPL 2.1 or later; it is built from its own repository, `psp2i_atrac` (next to `port/`). The DLL's complete source ships next to it as `licenses/psp2i_atrac-source.zip` (builds on its own); you may replace the DLL with your own build. |
| [OpenH264](https://github.com/cisco/openh264) 2.6.0 | BSD-2-Clause (headers); Cisco's binary licence (DLL) | Movies. Only the headers are used at build time; the game downloads Cisco's DLL from Cisco on first start (`openh264=off` in `psp2i_display.ini` turns this off). |
| [bzip2](https://sourceware.org/bzip2/) 1.0.8 | BSD-style | Compiled in, to unpack Cisco's download. |
| [webview](https://github.com/webview/webview) 0.12.0 | MIT | "Open website": the page in the game window. |
| [WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2) header 1.0.2903.40 | BSD-3-Clause | The same; the page is drawn by Windows' own Edge WebView2, nothing extra is shipped. |
| [WAMR](https://github.com/wasm-micro-runtime/wasm-micro-runtime) WAMR-2.4.6 | Apache-2.0 WITH LLVM-exception | Runs `.wasm` plugins, compiled in from `port/third_party/wamr`. Files changed for PSP2i are listed in `port/third_party/wamr/README_PSP2I.txt`. |
| Gradle wrapper (`port/android/gradlew*`) | Apache-2.0 | Android builds only. |

### References

Facts only (numbers, layouts, formats), no code copied; each use is cited where it is used:

- [pspsdk](https://github.com/pspdev/pspsdk) (BSD-style): PSP call names, structures and error codes; its savedata samples for the save encryption steps (code derived, notice kept).
- [uOFW](https://github.com/uofw/uofw) (MIT): firmware behaviour (ATRAC, the save-data cipher).
- [pspautotests](https://github.com/hrydgard/pspautotests): behaviour recorded on real hardware, cited only.
- Public specifications: MIPS32, Khronos OpenGL / OpenGL ES, S3TC, RFC 1951 (DEFLATE), ISO/IEC 13818-1 and 14496-10 (MPEG / H.264), FIPS-197, NIST SP 800-38A, RFC 4493, FIPS 180-4.

## Experimental Apple Silicon macOS build

A native SDL3/OpenGL build with FFmpeg movie decoding is available. See
[the macOS build instructions](port/macos/README.md) for dependencies, game-file
setup, controls, limitations, and decoder validation. Run `./build_macos.sh`
to build, then `./Launch-PSP2i.command` to play.
