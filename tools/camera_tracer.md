# `camera_tracer.py` â€” Live Camera Tracer for DOA6LR

`camera_tracer.py` is a lightweight external CLI tool for discovering, testing, and tagging `KTGL::Camera` instances in **Dead or Alive 6 Last Round (`DOA6LR.exe`)** while the game is running â€” zero game restarts, zero FPS overhead, stdlib-only Python.

It communicates directly with `REDELBE_DOA6LR`'s in-process `camera_tool.cpp` IPC block (`CamIpcBlock`, magic `"DCAMTRC1"`) using `ReadProcessMemory` / `WriteProcessMemory`.

## Requirements
- Windows with Python 3 (standard library only â€” no `pip` packages needed)
- `DOA6LR.exe` running with `REDELBE_DOA6LR`'s `dinput8.dll` (writes `REDELBE/cam_ipc.txt` on startup)

## Files Used
| File | Purpose |
| --- | --- |
| `REDELBE/cam_ipc.txt` | Handshake file written by `dinput8.dll` (`pid=...`, `addr=0x...`) |
| `REDELBE/cam_rules.ini` | Saved caller-RVA roles (`[Roles]`, e.g. `0x307900a = main`) |
| `REDELBE/cam_dump.txt` | Offline fallback preview when `DOA6LR.exe` is not running |

## Launch
```powershell
python "tools\camera_tracer.py"
```

If `DOA6LR.exe` is started after the tracer, type `reconnect`.

## Quick Start: Find a Screen's Camera in 5 Seconds
1. Open the target screen (Character Select, Wardrobe, Stage Select, Battle, etc.).
2. Run `camera_tracer.py`.
3. Type `step` to enter **Camera Step Radar**.
4. Press `]` (or `Enter` / `n`) to nudge one camera at a time (`0.55x` zoom + `+28Â°` yaw). The previous camera is automatically restored.
5. When the right viewport moves, tag it:
   - `m` â†’ **MAIN** (character / primary camera; saves to `REDELBE/cam_rules.ini`, reloads live, and selects it)
   - `b` â†’ **BG** (background / skybox camera)
   - `i` â†’ **IGNORE**
6. Press `q` to exit step mode (restores any active nudge).

## Commands
### Inspection
| Command | Description |
| --- | --- |
| `list [all]` | Show active cameras from the last 3s (or `all` cached slots) with role, caller RVA, hit rate, flags (`P`/`O` persp/ortho, `R` reversed-Z), aspect, FOV, distance, and eye coordinates |
| `watch [idx]` | Live 10 Hz readout of `eye`, `at`, `fov`, `dist`, and hit rate (`Ctrl+C` to stop) |
| `rules` | Print saved rules from `REDELBE/cam_rules.ini` |
| `reconnect` | Re-read `REDELBE/cam_ipc.txt` and attach to a running `DOA6LR.exe` |
| `help` | Show inline command reference |
| `q` / `quit` / `exit` | Restore any active nudge and exit |

### Discovery & Tagging
| Command | Description |
| --- | --- |
| `step` | Single-step radar (sorted by `hits_per_sec` descending). Keys: `]`/`Enter`/`n` next, `[`/`p` prev, `m` MAIN, `b` BG, `i` IGNORE, `r` restore, `q` quit |
| `mark <idx> <main\|bg\|ignore\|auto>` | Save slot `<idx>`'s `caller_rva` role to `REDELBE/cam_rules.ini` and reload live in `dinput8.dll` |

### Live FreeCam Control
| Command | Description |
| --- | --- |
| `use <idx\|auto>` | Switch FreeCam target to a specific slot index or back to `auto` |
| `on` / `off` | Enable or disable FreeCam live (`off` restores the original pose) |
| `lock <0\|1>` | Toggle `Lock Base Camera` (`1` = freeze base pose; `0` = live offset over animated camera) |
| `recapture` | Re-capture the baseline camera pose |
| `reset` | Reset all FreeCam offsets to default |
| `yaw <deg>` | Set Orbit Yaw (auto-enables FreeCam) |
| `pitch <deg>` | Set Orbit Pitch (`-89..89`) |
| `roll <deg>` | Set Roll / Dutch angle |
| `zoom <scale>` | Set Zoom Scale multiplier (e.g. `zoom 0.5`) |
| `zoff <val>` | Set Zoom Offset in scene units (centimeters in DOA6LR) |
| `pan <x> <y> <z>` | Set camera-relative Pan offsets |
| `fov <deg>` | Override vertical FOV in degrees |

## Verified DOA6LR Notes
- **`0x307900a` (`main`)**: Left **and** Right Character Select cameras (plus other menus like Wardrobe), reversed-Z (`flags=0x2`), split viewport `aspect=0.8889`, portrait lens `fovY=20Â°`, scene units in centimeters (`dist â‰ˆ 214`).
- **`0x3073303`**: Far background / dummy camera (`eye=(8000, 3000, 15000)`, `aspect=1.7778`, `fovY=45Â°`).
- **Hooks**: `KTGL::Camera::Update` (`0x15f9110`) and `KTGL::Camera::UpdateViewOnly` (`0x15f9ef0`).
- **In-game hotkeys**: `F4` toggles FreeCam, `F3` toggles mouse/keyboard capture, `Home`/`R` resets offsets, `F5` toggles Hide HUD.
