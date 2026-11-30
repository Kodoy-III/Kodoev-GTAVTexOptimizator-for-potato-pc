# GTA5Optimizer

**GTA5Optimizer** is an experimental native Windows utility for inspecting and processing Grand Theft Auto V RPF archives and YTD texture dictionaries.

It provides a small Win32 GUI and a command-line backend written in C++20. The project uses [ragekit](https://github.com/RatPrez/ragekit) for GTA V file-format support.

> **Status: early alpha.** The project is actively evolving. Back up your archives before using it, and test the output in your own game installation. It is not a complete replacement for OpenIV.

## Features

### HI Cleaner

- Scans RPF archives, including nested archives.
- Removes matching YTD resources whose names end in `+hi.ytd`, `+hidr.ytd`, or `+hifr.ytd`.
- Keeps unrelated resources and model files such as `_hi.ydr`.
- Supports preview/dry-run mode.
- Supports folder scans and selecting individual RPF files.

### Texture Optimizer

- Scans RPF archives and nested RPF contents for YTD resources.
- Resizes eligible textures using a configurable dimension threshold (default: 128 px).
- Preserves the original texture format where supported and rebuilds mip levels within the resized dimensions.
- Uses vector-aware filtering for textures identified as normal maps.
- Supports folder scans and selecting individual RPF files.

### YTD Tools

- Inspect texture dictionaries and report texture names, dimensions, formats, mip levels and data sizes.
- Export textures as DDS and PNG.
- Optimize a standalone YTD file or a YTD resource read from an RPF archive.

### RPF Tools

- List archive entries, including nested archive contents.
- Extract a selected entry or extract an archive to a directory.
- Replace a YTD resource inside an RPF archive and verify the rebuilt archive.

### Output safety

- The batch HI Cleaner and Texture Optimizer workflows do not modify source RPF archives.
- When the output folder is empty, rebuilt archives are written beside their source files.
- Existing output names are not overwritten; numbered names such as `archive_2.rpf` and `archive_3.rpf` are chosen instead.
- Folder-mode output preserves relative subfolder paths when a separate output directory is selected.

## Build on Windows

### Requirements

- Windows 10 or newer recommended.
- C++20 compiler. The project has been built with GCC from the MSYS2 UCRT64 environment.
- CMake 3.20 or newer.
- Ninja.
- Git, because CMake FetchContent downloads ragekit during configuration.

Install the CMake, Ninja, GCC and Git packages in the MSYS2 **UCRT64** environment, then open the UCRT64 terminal (or use a shell where those tools are on `PATH`).

### Configure and build

From the repository root:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
```

The executables are placed in `build/bin`:

- `GTA5OptimizerGUI.exe` — native Windows GUI.
- `GTA5Optimizer.exe` — command-line backend used by the GUI and available separately.
- `rk.exe` — ragekit command-line tool, built by the ragekit dependency.

Keep `GTA5Optimizer.exe` next to `GTA5OptimizerGUI.exe`; the GUI starts the backend from that directory.

## Notes and limitations

- The GUI is a native Win32 application and is only built on Windows.
- The project currently targets the RPF/YTD workflows implemented in the source. It does not edit every GTA V resource type.
- Support and behavior can vary with archive encryption, game edition and resource format. Unsupported or unsafe cases may fail instead of being rebuilt.
- Texture resizing can change visual quality. Review results in-game before replacing files in an active mod setup.
- This is an experimental project; there is no guarantee of compatibility with every GTA V build or every mod archive.

## Game files and privacy

This repository contains source code only. It does **not** include GTA V game files, game archives, textures, executables, `magic.dat`, ragekit key files or other game-derived data.

Use files from a copy of the game that you are legally entitled to access. Keep `magic.dat`, key material and personal game paths outside the repository. Do not commit game archives, generated output archives or private key files.

## Third-party dependency

At configure time, CMake fetches [ragekit](https://github.com/RatPrez/ragekit) at the pinned tag `v0.3.1`. ragekit is a separate project and is distributed under the MIT License; see its upstream repository for its license text and notices. Its transitive components retain their own licenses. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Project license

No license has been selected for GTA5Optimizer yet. Until a license is added, the source is publicly viewable on GitHub, but other people do not automatically receive permission to reuse, modify or redistribute it. Choose and add a license before describing the project as open source.

## Disclaimer

GTA5Optimizer is an independent community project and is not affiliated with, endorsed by, or sponsored by Rockstar Games or Take-Two Interactive. Grand Theft Auto, GTA V and RAGE are trademarks of their respective owners.
