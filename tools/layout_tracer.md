# `layout_tracer.py` â€” Live Layout & Pane Tracer for DOA6LR

`layout_tracer.py` is a zero-overhead external CLI tool for inspecting, diffing, hiding, and tagging UI layouts and individual child panes in **Dead or Alive 6 Last Round (`DOA6LR.exe`)**.

It runs completely outside the game process via `ReadProcessMemory` / 1-byte `WriteProcessMemory` (layout visibility flag and pane flag bit `0x40` at `+0x104`), with zero FPS impact, zero mutex contention, and no ImGui polling.

## Requirements
- Windows with Python 3 (standard library only â€” no `pip` packages needed)
- `DOA6LR.exe` running

## Files Used
| File | Purpose |
| --- | --- |
| `REDELBE/hash_names.txt` | Optional hash â†’ readable name table for display |
| `REDELBE/redelbe_log*.txt` | Scanned automatically for additional hash names |
| `REDELBE/layout_snaps.json` | Saved screen snapshots (`snap` / `diff`) |
| `REDELBE/hud_lists.ini` | Saved `[keep]`, `[hide]`, `[black]`, and `[panes_hide]` rules used by `dinput8.dll` |

## Launch
```powershell
python "tools\layout_tracer.py"
```

## Quick Start Workflows

### 1. Find HUD Layouts Added by a Screen
1. On the **Main Menu**, type `snap main`.
2. Enter **Character Select** (or any screen), type `snap css`.
3. Type `diff main css` to list only hashes added on that screen.
4. Run `step diff main css` (single-step radar) or `bisect diff main css` (binary search in `log2(N)` steps) to tag each hash as **KEEP**, **HIDE**, or **BLACK**.
5. Type `save` (or `quit`, which restores modified bytes and saves `REDELBE/hud_lists.ini`).

### 2. Hide Specific Child Panes Inside a Shared Layout
Some layouts (like `0xbbf9987c` in CSS) contain both 3D character previews **and** UI overlays (nameplates / stat bars). Instead of hiding the whole layout:
1. Run `panes 0xbbf9987c` to list all child panes.
2. Run `bisectpanes 0xbbf9987c` (~7 steps for 106 panes) or `steppanes 0xbbf9987c [start]` to isolate the exact pane index(es).
3. Test directly with `hidepane 0xbbf9987c <idx>` / `showpane 0xbbf9987c <idx>`.
4. Save with `markpane 0xbbf9987c <i1> [i2...]` to write `[panes_hide]` in `REDELBE/hud_lists.ini`.

## Commands
### Listing & Snapshots
| Command | Description |
| --- | --- |
| `active` | List active (`b38=1`) layouts sorted by Z order |
| `all` | List all loaded layouts (including idle) |
| `snap <name>` | Save current active+visible layouts to `layout_snaps.json` (e.g. `snap main`, `snap css`) |
| `snaps` | List saved snapshots |
| `diff <a> <b>` | Show hashes added in snapshot `<b>` compared to `<a>` |
| `names` | Reload `hash_names.txt` and `redelbe_log*.txt` |

### Layout Radar & Binary Search
| Command | Description |
| --- | --- |
| `step` | Single-step hide active hashes (skips hashes tagged `KEEP`) |
| `step diff <a> <b>` | Single-step hide only hashes added in `<b>` vs `<a>` |
| `bisect` | Binary-search active hashes (skips `KEEP`) |
| `bisect diff <a> <b>` | Binary-search only hashes added in `<b>` vs `<a>` |

### Manual Layout Visibility & Tagging
| Command | Description |
| --- | --- |
| `hide <idx\|0xhex...>` | Temporarily hide one or more hashes |
| `show <idx\|0xhex...>` | Restore visibility for one or more hashes |
| `keep <idx\|0xhex>` | Tag hash as **KEEP** (never hide â€” e.g. characters/menus) |
| `markhide <idx\|0xhex>` | Tag hash as **HIDE** (HUD element) |
| `markblack <idx\|0xhex>` | Tag hash as **BLACK** (background/black-screen cutout) |

### Child Pane Inspection & Hiding
| Command | Description |
| --- | --- |
| `panes <hash>` | List all child panes inside a layout |
| `steppanes <hash> [start]` | Single-step hide panes inside a layout (toggles bit `0x40` at `[pane + 0x104]`) |
| `bisectpanes <hash>` | Binary-search visible panes inside a layout |
| `hidepane <hash> <i1> [i2..]` | Hide specific pane index(es) |
| `showpane <hash> <i1> [i2..]` | Show specific pane index(es) |
| `markpane <hash> <i1> [i2..]` | Save pane index(es) to `[panes_hide]` in `REDELBE/hud_lists.ini` |

### Session Management
| Command | Description |
| --- | --- |
| `restore` | Restore every byte/pane modified during the current session |
| `save` | Write `REDELBE/hud_lists.ini` |
| `quit` / `exit` / `q` | Restore modified bytes, save `hud_lists.ini`, and exit |

## Verified DOA6LR Notes
- **`0x16d94687` (`z=0x0000`)**: Stage/room backdrop (opt-in black screen cutout via `hide_bg_black`).
- **`0xbbf9987c` (106 panes)**: Shared CSS layout containing both 3D character previews and nameplates/stat bars â€” use pane hiding instead of hiding the whole layout.
- **`0xa37fad03`**: Hides CSS 3D character model.
- **`0xd006f918`**: Controller disconnected banner (`b3b=1`).
- **`0xe452d7df`**: `A OK / B Back` footer bar (18 panes).
- **`playout_object` RVA**: `0x5E0B8B8`.
