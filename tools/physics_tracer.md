# DOA6LR Physics Tracer v3 (`physics_tracer.py`)

Fast automated external CLI analyzer for `KTGL::SoftBody` (`SOFT`) physics in `DOA6LR.exe`.
Pure Python 3 stdlib (zero extra packages). Connects to REDELBE's `DPHSTRC1` v2 IPC block (`REDELBE\phys_ipc.txt`) and reads/writes both `SoftBody` (`+0x000..+0x5bc`) and the live 3D node lattice buffer (`[+0x2d0]`, stride `0x1c0`).

## Launch
```powershell
python "tools\physics_tracer.py"
```
One-shot commands work directly (and no longer wipe out `int`/`poke` changes on exit):
```powershell
python "tools\physics_tracer.py" contacts
```

## New Fast Discovery Techniques (v3)
| Command | Technique | Why It Is Much Faster |
|---|---|---|
| `autoprobe <slot> [mult] [--zero] [--impulse] [--all] [--wait MS]` | Automated perturbation + numeric response sweep | Perturbs every `GetParams` field + gravity (`+0x4a4/+0x4b0..+0x4bc`), measures exact `Î”node_pos`, `Î”node_vel`, `Î”node_squish`, and `Î”osc` across all lattice nodes, auto-restores everything, and ranks responders (`POSE / SQUISH / OSC / VEL / DEAD`). Saves `REDELBE\phys_autoprobe_slot<N>.txt`. |
| `bisect <slot> [mult] [--impulse] [--all] [--wait MS]` | Binary-search group testing (`O(log N)`) | Perturbs half the candidate parameters at once and skips dead halves immediately, isolating live parameters in a handful of steps. |
| `contacts [slot]` | Single-syscall lattice snapshot + ASCII heatmap | Reads all 205 nodes at `[+0x2d0]` in one call, reports squished counts (`+0x100 != 0`), bit7/bit9/pinned flags, centroids, and plots a 2D ASCII squish heatmap per grid. |
| `nodes <slot> [active\|squish\|all] [limit]` | Node-level inspection | Lists exact `(gx,gy,gz)`, Loop 1 membership, flags, weight, `prev_sq`, `sq`, `pos`, `vel`, and normal vectors. |
| `delta <slot> [dur_s]` | Zero-write mutation classifier | Samples `0x5c0` bytes at ~100 Hz with no writes and labels every dword `OSCILLATING`, `MONO`, `NOISE`, `BITS/PTR`, or `STATIC`. |
| `bounce <slot> [vx vy vz] [dur_s]` | Impulse response + sparkline fit | Injects velocity directly into `+0x54c..+0x554`, samples ~100 Hz, computes peak displacement, dominant axis, frequency (Hz), settling time, estimated 60 Hz damping retention, and plots an ASCII sparkline (works on idle CSS poses). |
| `record <slot> <dur_s> [csv]` | Time-series capture | Writes oscillator + node response CSV to `REDELBE\<csv>`. |
| `compare <s1> <s2>` / `savechar` / `diffchar` / `chars` | Cross-region & cross-character diff | Compares all 86 `GetParams` + header + gravity side-by-side between two live slots or saved JSON profiles (`REDELBE\phys_profiles\`). |

## Recommended Fast Workflow
1. `list` â†’ find active `slot` IDs.
2. `contacts` â†’ immediately see which region has Loop 1 contact squish (`+0x100 != 0`), node flags, and centroids.
3. `delta <slot> 1.5` â†’ separate engine-written runtime state from static config floats.
4. `bounce <slot>` â†’ verify oscillator-to-lattice response, frequency, and damping retention even on idle characters.
5. `autoprobe <slot> 2.5 --impulse` (or `bisect <slot> 2.5 --impulse`) â†’ get a ranked leaderboard of every parameter that actually moves the breast.
6. `compare 4 5` or `savechar kas 4` / `savechar tin 4` / `diffchar kas tin` â†’ see exact differences between breasts or costumes.

## Classic Commands (Preserved)
- `status`, `list [all]`, `watch [slot]` (flicker-free ANSI refresh)
- `inspect <slot> [all|nonzero|params]`, `dump <slot> [file]`
- `snap <name> [slot]`, `diff <a> <b>`
- `step [pulse_pct]`, `scanparams <slot> [mult]`
- `tag <region_id> <role>`, `tagoff <hex_off> <label>`, `rules`
- `int <pct>`, `damp <pct>`, `dampraw <float>`, `scale <slot> <pct>`, `clearscales`
- `poke <slot|all> <hex_off> <float>`, `pokew <slot|all> <hex_off> <u32>`, `restore`
- `sweep <int|dampraw|off:0xHEX> <a> <b> <step> [delay_s] [slot]`
- `breasts <0|1>`, `uncensor <0|1>`, `save`, `reload`, `reset`, `q`
