# `motion_tracer.py` — Offline & Live Animation Analyzer for DOA6LR

Companion CLI tool to `layout_tracer.py`, `camera_tracer.py`, and `physics_tracer.py`.
Runs outside the game process (zero FPS overhead, read-only `ReadProcessMemory` in live mode).

## What DOA6LR's Menu Animation System Actually Does
1. Every animation entry in `CE1CommonResource.motor.kidssingletondb.kidsobjdb` (`0x285CB0C3`) is a
   `SequentialPlayer` (`0x11A85121`) with:
   - `ActionID` (`0x7fb88531` / `0x05d92acc`, copied to `obj_20+0x28` and `slot+0x140` at runtime)
   - `AnimationDataObjectNameHashArray` (`0x9e1e3953`):
     - `0x34f2ec8b` (`Animation::Data::Model::G1A`) -> **BODY** (`B`, 20,152 entries)
     - `0x7bdd07f3` (`Animation::Util::BlendPlayer`) -> **FACE** (`F`, 1,075 entries)
   - `DopeSheetObjectNameHashArray` (`0xe1773a02`): optional camera curve (`0xadc35ba3`) for CHRSEL/WIN/LOSE.
2. `ModelDisplay::UpdateSlot` (`0x22E20B0`) looks up `slot+0x138 ? slot+0x138 : slot+0x130`, extracts its
   numeric **`ActionID`** into `slot+0x140`, and calls `0x2D5F130(mp->obj_58, ActionID)` to pick an index
   in `mp->obj_58`'s sorted binary-search table (`+0x60` values, `+0x68` keys, `+0x70` count, `+0x40` hashes).
3. **Why `TIN00001_TIN`..`TIN00006_TIN` triggered Tina's facial expressions across characters:**
   49 numeric `ActionID`s (including `0..6`) collide between `BODY` (`TIN00001_TIN`, `id=1`) and
   `FACE` (`TIN_FACIAL_001_DAMAGE_A`, `id=1`). Because `obj_58` is keyed by numeric `ActionID`, passing
   any character's `00000..00006` triggers the loaded character's matching facial animation ID.

## Offline Commands (game closed or running)
```powershell
python tools\motion_tracer.py db stats
python tools\motion_tracer.py db export
python tools\motion_tracer.py db char TIN all
python tools\motion_tracer.py db char TIN body
python tools\motion_tracer.py db char TIN face
python tools\motion_tracer.py db id 1
python tools\motion_tracer.py db find CHRSEL
```
`db export` writes `REDELBE\motion_db.txt` (tab-separated enriched DB read automatically by `REDELBE++`).

## Photo Mode / Combo Database Commands (`archive\archive_00.lnk`)
```powershell
python tools\motion_tracer.py pm stats
python tools\motion_tracer.py pm char TIN
python tools\motion_tracer.py pm char TIN Strikes
python tools\motion_tracer.py pm export
python tools\motion_tracer.py pm live
python tools\motion_tracer.py pm body 0 [filter]
python tools\motion_tracer.py pm face 0 [filter]
python tools\motion_tracer.py pm trace
```
- Parses `archive\archive_00.lnk` (`K300`, 2,478 entries):
  - `idx=126..660`: 34 `AC_*` name `tdpack`s (`sub[0]` fighter tag, `sub[1]` common names, `sub[2]` fighter names).
  - `idx=1176..1210` (excl. `1177`): 34 46-part battle-data `tdpack`s (`p[13]`/`p[14]` map `ac_id` -> `ActionID`, `p[23]` holds combo chains via `tag==2`, `p[42]` holds the curated Photo Mode move list at stride `0xD0`).
  - `idx=1032`: `CHRSEL` table (`+0x2650`/`+0x26d4`/`+0x2758`/`+0x27dc` — 32/32 Body & Face `7000`/`7001` hashes).
  - Paired battle packs use `(common_cnt, char_cnt)` plus `p[14]` `ActionID` overlap tie-breaking (`HTM`/`JAN`).
- Resolves `.g1a` durations (`_A2G0400`, `fps` at `+0x0C`, `frames` at `+0x10`) from `fdata_package\root.rdb` in pkg/offset order.
- `pm export` writes `REDELBE\move_combos.txt`:
  `Char\tCatID\tCatName\tCmd\tAcName\tSteps(seq_hex:frames:name|...)`
- `pm live` (read-only) inspects `PhotoModeMgr` (`RVA 0x5E63390`: `+0x47E5` active, `+0x47E6` sub_flag, `+0x47B4..+0x47E3`, `+0x09AA`, `+0x0CC8`) alongside `ModelDisplayMgr` slots 0/1.

## Live Commands (game running, read-only)
```powershell
python tools\motion_tracer.py live status
python tools\motion_tracer.py live obj58 0
python tools\motion_tracer.py live tree 0 TIN
python tools\motion_tracer.py live watch 0
python tools\motion_tracer.py live dump 0
```
- `live obj58 [0|1]` prints every `(ActionID -> idx -> hash)` actually present in `mp->obj_58`!
- `live tree [0|1] [filter]` walks the entire `res_mgr+0x2E8` B-tree (no 1024-node cap) using the
  pointer saved by REDELBE++ to `REDELBE\motion_res_mgr.txt` when the menu is open.
- `live dump [0|1]` writes both `obj58` and `res_mgr` results to `REDELBE\motion_live_dump.txt`.
