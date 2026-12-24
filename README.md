# REDELBE_DOA6LR

Independent **REDELBE** port for **Dead or Alive 6 Last Round (`DOA6LR.exe`)** providing single-DLL (`dinput8.dll`) Layer2 modding, Material/Texture bridging, live hot-reload (`enabled_mods.ini`), an in-game ImGui overlay, FreeCam & HUD tools, persistent SoftBody physics controls, and external Python diagnostic tracers.

## Features
- **Layer2 Mod Loader**: Supports Costume, Hair, Face, Extra/Accessory, and Stage mods, including slot-agnostic cross-slot overrides in both Character Select Screen and Battle (P1 & P2).
- **Mat/Tex Bridge & ColorMask**: Handles added meshes, materials, and textures via `dok_patcher.hpp`, plus `_kidsmask.g1t` + `mod.ini` color variations, hybrid `Colors\XX_Name\` overrides, parallel BC1/BC7 (`0x59`/`0x5F`) color cache compression, and P1/P2 zero-restart live scratch editing via `color_mask.hpp`.
- **Live Hot-Reload**: Polls `REDELBE/enabled_mods.ini` so mods can be toggled from **CP Mod Manager** while running.
- **In-Game ImGui Overlay**: Collapsible menu covering Character/Extras/All Mods/Stages (with inline color dropdowns and a live **Color Editor** tab), **Physics** (`Main` / `Extra` groups across all 98 official `GetParams` fields with persistent `[RegionOverrides]` / `[ParamOverrides]` rules), **HUD & Camera** (including Mouse + Numpad FreeCam and Pose/Combo loader), and Settings.
- **Companion CLI Tracers** (`tools/`):
  - `camera_tracer.py` — live camera discovery & tagging
  - `layout_tracer.py` — UI layout/pane diffing & hiding
  - `motion_tracer.py` — motion DB & Photo Mode combo exporter
  - `physics_tracer.py` — SoftBody solver & parameter inspection

## Project Layout
```text
redelbe/           Core C/C++ DLL sources, Makefile, ImGui, Patches
eternity_common/   Minimal subset of shared utilities, crypto, RDB, and XML helpers
third_party/       Header-only BCn decoder (bcdec.h) & BC1/BC7 encoder (bc_enc.hpp)
dok_patcher.hpp    Material/texture patching & parallel color cache header
color_mask.hpp     ColorMask (_kidsmask.g1t + mod.ini) parser, synthesizer & INI writer
katana_types.hpp   Katana engine struct definitions
z_inflate.hpp      Deflate helper header
tools/             External Python tracer CLI tools & guides
build_single.bat   Convenience Windows build script
```

## Building
Requires **MSYS2 MinGW-w64** (`gcc`/`g++`, `make`), **MinHook** (`libminhook`), and **zlib** (`libz`):

```bat
build_single.bat
```

Output is written to `build\dinput8.dll`. To auto-deploy on build, set `DOA6LR_DIR` to your Dead or Alive 6 Last Round folder before running `build_single.bat`.

Alternatively, from MSYS2/MinGW shell inside `redelbe/`:
```sh
make -j12 dinput8.dll
```

## Companion App
- **CP Mod Manager** is maintained in its own repository (`CPModManager`).

## Support
[![Patreon](https://img.shields.io/badge/Patreon-F96854?style=for-the-badge&logo=patreon&logoColor=white)](https://www.patreon.com/c/Chempro)

## Disclaimer
Unofficial community project. Not affiliated with Koei Tecmo Games or Team NINJA.
