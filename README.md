# Nax-Birthright

Direct3D 12 presentation bridge, launcher, and private disc preparation tools for **Birthright: The Gorgon's Alliance (1997)** built on top of the [Birthright Preservation Patch](https://github.com/birthrightnet/BirP) (`1.4.2.45810`).

This repository contains no original game files, no copyrighted assets, and no pre-linked game executables. You supply your own Birthright CD image and the Preservation Patch 1.4.2 installer, and the scripts prepare and link a private local copy on your machine.

## Current Status

Playable on Windows 11 with Preservation Patch `1.4.2.45810` and Direct3D 12 presentation. Verified in playtesting across a battle victory, adventure movement, combat, and inventory, campaign turn advancement and save/load after restarting, menus, advisors, map zoom, and display controls. Full campaigns and adventures still need broader playtesting.

## How It Works

Birthright's patched Windows engine (`WINBR.EXE`) is already native 32-bit x86 Windows code, so no CPU emulation or DOS translation is needed.

1. `tools/disc.py` and `tools/prepare_birthright.py` read a plain ISO or single-track MODE1/2352 BIN/CUE image without mounting it, extract the official 1.4 update and the Preservation Patch from the supplied installer, apply their file mappings in order, and enable the patch's local CD data mode inside `gamedata\birthright`.
2. `tools/link_birthright.py` verifies the SHA-256 fingerprint of the prepared `WINBR.EXE` and writes a private copy (`build\birthright\BirthrightEngine.exe`) whose `GDI32.dll` import table entry is redirected to `NXGDI.dll`. The original disc image, installer, and prepared `WINBR.EXE` are left untouched.
3. `games/birthright/bridge.cpp` (`NXGDI.dll`) intercepts Birthright's palette and WinG/GDI blitting calls, blits indexed 8-bit surfaces into a 32-bit RGBA framebuffer (`games/birthright/framebuffer.h`), forwards unrelated GDI calls back to `GDI32.dll`, and presents frames through the Direct3D 12 shader pipeline (`runtime/presenter.cpp`).
4. The bridge maps mouse positions through the letterboxed/scaled picture (`games/birthright/input.h`), updates native coordinates before button handling, preserves quick clicks across destructive polls, yields during the engine's frame-timing wait, and waits for window messages while inactive to cut idle CPU usage without altering the native game clock. Both the linker and the bridge verify the executable's SHA-256 hash before enabling address-specific input and timing hooks.

## Requirements

- Windows 10 or Windows 11 (x64) with a Direct3D 12 GPU
- Visual Studio Build Tools with the C++ x86/x64 desktop toolset
- Python 3
- Your own Birthright CD image (`.iso` or `.cue`/`.bin`) and the Preservation Patch `1.4.2.45810` installer (`Birthrt-Preservation-Patch-1.4.2.45810.exe`)

## Preparing and Building

Prepare the private game folder from your CD image and the Preservation Patch installer:

```powershell
.\prepare-birthright.ps1 -Disc "C:\Games\Birthright\disc.cue" -Patch "C:\Games\Birthright\Birthrt-Preservation-Patch-1.4.2.45810.exe"
```

The first run downloads a checksum-verified copy of `innounp` to unpack the installer without executing it, or you can pass `-Unpacker` to use an existing copy. Preparation refuses a non-empty destination and publishes `gamedata\birthright` only after all steps succeed.

Build the Direct3D 12 bridge, launcher, and private engine executable:

```powershell
.\build.ps1
```

To run the unit tests without requiring game data:

```powershell
.\build.ps1 -Tests
python -m unittest discover -s tests -p "test_*.py" -v
```

## Running and Controls

Start `build\birthright\Birthright.exe`. By default, the launcher uses the `game\` folder next to the executable (when `game\BRSETUP.CFG` exists), then `Birthright.ini`, then `..\..\gamedata\birthright`.

- `--data <folder>`: Override the prepared game data folder.
- `--filter sharp|smooth|crt|clarity`: Choose the initial picture filter.
- `F11`: Cycle all four picture filters and save the selection in `nax-picture.ini`.
- `F12`: Save an uncompressed PNG screenshot in the private game folder.
- `Alt+Enter` or `--fullscreen`: Toggle or start in borderless fullscreen.

Use the Preservation Patch's in-game Screen options for resolution presets. Oversized windows fit the monitor's work area, and switching presets while fullscreen keeps the fullscreen layout. The patch's mouse wheel support remains active.

## Project Layout

| Path | Purpose |
| :--- | :--- |
| `games/birthright/` | Direct3D 12 GDI bridge (`bridge.cpp`, `naxgdi.def`), framebuffer blitter (`framebuffer.h`), input mapping (`input.h`), and launcher (`launcher.cpp`). |
| `runtime/` | Direct3D 12 presentation pipeline (`presenter.h`, `presenter.cpp`) and uncompressed PNG writer (`png.h`). |
| `tools/` | ISO/BIN+CUE reader (`disc.py`), private game folder preparation (`prepare_birthright.py`), and PE import linker (`link_birthright.py`). |
| `tests/` | Python tests for disc reading, preparation, and linking (`test_birthright.py`), plus C++ unit tests for blitting and input (`cpp/test_birthright.cpp`). |
| `installer/` | Inno Setup 7 script (`Nax-Birthright.iss`) for packaging the local build. |

## Credits

Built on top of the [Birthright Preservation Patch (BirP)](https://github.com/birthrightnet/BirP) project. See their repository for the 1.4.2 engine fixes and credits.

## License

This repository is licensed under the Nax Source-Available License 1.0. See [LICENSE](LICENSE) and [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).
