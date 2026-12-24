"""
Live External Soft-Body Physics Tracer v3 for DOA6LR.exe
(companion to layout_tracer.py and camera_tracer.py).

Connects to REDELBE's in-process physics_uncensor IPC block
(REDELBE/phys_ipc.txt, magic "DPHSTRC1", v2 — 11,968 bytes) and directly reads/writes
KTGL::SoftBody (+0x000..+0x5bc) and its live 3D node lattice buffer ([+0x2d0], stride 0x1c0)
via ReadProcessMemory / WriteProcessMemory.

Zero dependencies (pure Python 3 stdlib). Zero game restarts.

=== Fast Discovery Commands (NEW in v3) ===
  autoprobe <slot> [mult] [--zero] [--impulse] [--all] [--wait MS]
      Automatically perturbs every SoftBody parameter, measures actual numeric
      response across ALL lattice nodes (+0x30 pos, +0x50 vel, +0x100 squish)
      and the spring oscillator (+0x540..+0x554), restores everything, and
      prints a ranked impact leaderboard (POSE / SQUISH / OSC / VEL / DEAD).
  bisect <slot> [mult] [--impulse] [--all]
      Binary-search group-testing across candidate offsets (O(log N)) to isolate
      responsive parameters rapidly while skipping dead halves.
  contacts [slot]
      Reads the live SoftNode lattice buffer ([+0x2d0]) in one syscall, shows
      squished node counts, bit flags (bit7/bit9/pinned), centroids, and prints
      an ASCII 2D grid heatmap of Loop 1 squish (+0x100) per breast region.
  nodes <slot> [active|squish|all] [limit]
      Inspect individual SoftNode entries (gx,gy,gz, flags, weight, sq, pos, vel, nrm).
  delta <slot> [dur_s]
      Zero-write high-rate mutation classifier: categorizes every dword in +0x000..+0x5bc
      as OSCILLATING, MONOTONE, BIT_FLIP, or STATIC so you know what the solver overwrites.
  bounce <slot> [vx vy vz] [dur_s]
      Injects a velocity impulse into +0x54c..+0x554, samples at ~100 Hz, computes
      peak disp, frequency (Hz), per-frame damping retention, settling time, and
      draws an ASCII sparkline waveform (works on 100% idle poses like Tina in CSS).
  record <slot> <dur_s> [csv_name]
      Captures live oscillator + node telemetry time-series to REDELBE/<csv_name>.
  compare <slot1> <slot2>
      Side-by-side diff of all 86 GetParams + header + gravity between 2 live slots.
  savechar <tag> <slot> / diffchar <tag1> <tag2> / chars
      Save & diff JSON physics profiles across characters/costumes (REDELBE/phys_profiles/).

=== Classic Commands (Kept Compatible) ===
  status                              - Hook health, branches A/B/C, detour hits, values
  list [all]                          - Active KTGL::SoftBody regions & roles
  watch [slot]                        - Flicker-free ANSI live monitor with peak tracker
  inspect <slot> [all|nonzero|params] - Inspect struct floats (or just the 86 GetParams)
  dump <slot> [filename]              - Full struct + node summary dump -> REDELBE/
  snap <name> [slot] / diff <a> <b>   - In-memory 0x5c0-byte snapshot diff
  step [pulse_pct]                    - Interactive region scale radar (negative allowed)
  scanparams <slot> [mult]            - Manual one-by-one parameter stepper
  tag <region_id> <role>              - Save role -> REDELBE/physics_rules.ini [Regions]
  tagoff <hex_off> <label>            - Save offset label -> physics_rules.ini [Offsets]
  rules                               - Print REDELBE/physics_rules.ini
  int <pct> / damp <pct> / dampraw <f>- Global scale / damping / raw retention (unlocked)
  scale <slot> <pct> / clearscales    - Per-slot Loop 1 scale override
  poke <slot|all> <hex_off> <float>   - Write float (saved by DLL for restore)
  pokew <slot|all> <hex_off> <u32>    - Write uint32/hex (saved by DLL for restore)
  restore                             - Restore all poked values and overrides
  sweep <int|dampraw|off:0xHEX> <a> <b> <step> [delay_s] [slot]
  breasts <0|1> / uncensor <0|1> / save / reload / reset / q
"""

import configparser
import csv
import ctypes
import ctypes.wintypes as wt
import json
import math
import msvcrt
import os
import struct
import sys
import time

def _detect_game_dir() -> str:
    env_dir = os.environ.get("DOA6LR_DIR", "").strip()
    if env_dir and os.path.isdir(env_dir):
        return env_dir
    try:
        import re, winreg
        for hive, sub, val in (
            (winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath"),
        ):
            try:
                with winreg.OpenKey(hive, sub) as k:
                    root, _ = winreg.QueryValueEx(k, val)
            except OSError:
                continue
            libs = [root]
            vdf = os.path.join(root, "steamapps", "libraryfolders.vdf")
            if os.path.isfile(vdf):
                txt = open(vdf, "r", encoding="utf-8", errors="ignore").read()
                libs += [m.replace("\\\\", "\\") for m in re.findall(r'"path"\s+"([^"]+)"', txt)]
            for lib in libs:
                cand = os.path.join(lib, "steamapps", "common", "Dead or Alive 6 Last Round")
                if os.path.isfile(os.path.join(cand, "DOA6LR.exe")):
                    return cand
    except Exception:
        pass
    return ""

GAME_DIR = _detect_game_dir()
REDELBE_DIR = os.path.join(GAME_DIR, "REDELBE") if GAME_DIR else ""
IPC_TXT_PATH = os.path.join(REDELBE_DIR, "phys_ipc.txt")
RULES_PATH = os.path.join(REDELBE_DIR, "physics_rules.ini")
PROFILES_DIR = os.path.join(REDELBE_DIR, "phys_profiles")

PROCESS_VM_READ = 0x0010
PROCESS_VM_WRITE = 0x0020
PROCESS_VM_OPERATION = 0x0008
PROCESS_QUERY_INFORMATION = 0x0400

CMD_SET_INTENSITY_PCT = 1
CMD_SET_DAMP_PCT = 2
CMD_SET_DAMP_RAW = 3
CMD_SET_BREASTS_ONLY = 4
CMD_SET_UNCENSOR = 5
CMD_SET_REGION_ROLE = 6
CMD_SET_REGION_SCALE = 7
CMD_CLEAR_SCALES = 8
CMD_POKE_FLOAT = 9
CMD_RESTORE_POKES = 10
CMD_SAVE_INI = 11
CMD_RELOAD_RULES = 12
CMD_RESET_STATS = 13
CMD_POKE_U32 = 14

MAX_SLOTS = 64
TRACKED_COUNT = 28
SOFT_STRUCT_SIZE = 0x5C0
NODE_STRIDE = 0x1C0
MAX_NODES_SAFE = 4096

G1M_REGION_LABELS = {
    0: "Breast_0",
    1: "Breast_1",
    2: "L_Butt_Up",
    3: "R_Butt_Up",
    4: "L_Butt_Lo",
    5: "R_Butt_Lo",
    6: "Ext_6",
    7: "Ext_7",
}

# All 86 official KTGL::SoftBody::GetParams (0x35B3AE0) definitions:
# (softbody_off, param_off, group, name, hint)
SOFT_PARAM_DEFS = [
    # Group 0: Core Solver & Limits (13)
    (0x318, 0x004, 0, "substep_dt",      "Simulation substep dt (0.01667=60Hz, *60 fps ratio; 0x35b1dec/0x35bd316)"),
    (0x31C, 0x000, 0, "mirror_lr_sign",  "Side symmetry sign (<0 -> -1, >=0 -> +1; 0x35b1c2a/0x35bdbd9/0x35be442/0x35bec7d)"),
    (0x320, 0x00C, 0, "node_restore_k",  "Stage2 BrC (rest-pos)*k*[node+0x15c]*blend -> vel (0x35b7ec7)"),
    (0x324, 0x008, 0, "soft_ret_gain",   "Stage2 BrC arg to softness curve 0x35b3a50(soft, v) (0x35b7e19)"),
    (0x328, 0x014, 0, "node_wt_floor",   "Weight floor max([node+0xf8], v) unless flag bit5 (0x35c064e)"),
    (0x32C, 0x01C, 0, "max_squish_cm",   "Max inward squish depth limit in cm (0x35b2290/0x35b229a)"),
    (0x330, 0x020, 0, "max_step_cm",     "Max displacement delta per frame in cm (0x35b22be/0x35b839f)"),
    (0x334, 0x024, 0, "node_mass_k0",    "v*[node+0x160] (*0.9 if flag); also mode table [+0x308] (0x35ac770/0x35ad259)"),
    (0x338, 0x028, 0, "node_mass_k1",    "v*[node+0x164]*dt; also mode table [+0x308] (0x35ac77a/0x35ad2bf; Tina=1000)"),
    (0x33C, 0x02C, 0, "soft_resp_k2",    "v*[+0x468] softness blend -> 0x35acb10 (0x35ac755/0x35ad3e7)"),
    (0x434, 0x10C, 0, "squish_amp",      "Loop 1 squish dot-product multiplier (0x35b227b)"),
    (0x3D0, 0x120, 0, "lattice_gain",    "Multiplies [rbx+0x100] into Loop 2 clamp [0..1] (0x35b23d2)"),
    (0x454, 0x164, 0, "osc_blend_max",   "Clamped min(v, 1.0) in Loop 2 oscillator setup (0x35b1e1a)"),
    # Group 1: Secondary Osc, Pose & Limits Lo (+0x340..+0x388) (19)
    (0x340, 0x0B0, 1, "pose_vec_gain",   "Multiplies [r9+0x10c] into row-2 pose transform (0x35ad5a8)"),
    (0x344, 0x0B4, 1, "pose_amp_gain",   "|[r9+0x10c]|*v + [r9+0x108] clamped pose blend (0x35ad525)"),
    (0x348, 0x0B8, 1, "pose_vel_gain",   "Multiplies [r9+0xa4] velocity coupling (0x35acffe)"),
    (0x34C, 0x128, 1, "pose_rad_thresh", "Squared threshold v*v in 0x35ac2e0 helper (0x35ac3e3)"),
    (0x350, 0x038, 1, "unused_350",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x038]"),
    (0x354, 0x03C, 1, "unused_354",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x03c]"),
    (0x358, 0x040, 1, "unused_358",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x040]"),
    (0x35C, 0x044, 1, "osc_damping_k",   "2D osc velocity drag term, *dt_ratio (0x35bd357/0x35bedb6)"),
    (0x360, 0x048, 1, "osc_retention",   "2D osc retention -> softness curve 0x35b3a50 (0x35bd34c/0x35bee4d)"),
    (0x364, 0x04C, 1, "osc_drive_x",     "2D osc X acceleration/torque scale (0x35bd4c6/0x35be74d)"),
    (0x368, 0x050, 1, "osc_drive_y",     "2D osc Y acceleration/torque scale (0x35bd511/0x35be745)"),
    (0x36C, 0x054, 1, "rot_deg_pos",     "Positive-side tilt angle in deg (*-pi/180; 0x35ac046)"),
    (0x370, 0x058, 1, "rot_deg_neg",     "Negative-side tilt angle in deg (*-pi/180; 0x35ac050)"),
    (0x374, 0x05C, 1, "lim_lo_x",        "Dynamic osc limit X base (scaled 1+2*w; 0x35bdbe6/0x35bdd33)"),
    (0x378, 0x060, 1, "lim_lo_y",        "Dynamic osc limit Y base (scaled 1+0.1*w; 0x35bdbef/0x35bdd47)"),
    (0x37C, 0x064, 1, "shift_y_pos",     "Positive-side Y offset added to [rdi+0x4] (0x35ac1fe)"),
    (0x380, 0x068, 1, "shift_y_neg",     "Negative-side Y offset added to [rdi+0x4] (0x35ac208)"),
    (0x384, 0x06C, 1, "lim_lo_z",        "Dynamic osc limit Z base (scaled 1+0.5*w; 0x35bdbfb/0x35bdd13)"),
    (0x388, 0x070, 1, "lim_lo_w",        "Dynamic osc limit W base (scaled 1+0.5*w; 0x35bdc07/0x35bdcfd)"),
    # Group 2: Limits Hi, Sway Boost & Blend (+0x38C..+0x3E0) (21)
    (0x38C, 0x074, 2, "unused_38c",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x074]"),
    (0x390, 0x078, 2, "unused_390",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x078]"),
    (0x394, 0x07C, 2, "lim_hi_x",        "Dynamic osc limit X max(v, lim_lo_x) (0x35bdc38)"),
    (0x398, 0x080, 2, "lim_hi_y",        "Dynamic osc limit Y max(v, lim_lo_y) (0x35bdce0)"),
    (0x39C, 0x084, 2, "lim_hi_z",        "Dynamic osc limit Z max(v, lim_lo_z) (0x35bdc9b)"),
    (0x3A0, 0x088, 2, "lim_hi_w",        "Dynamic osc limit W max(v, lim_lo_w) (0x35bdcf5)"),
    (0x3A4, 0x08C, 2, "osc_mag_gain",    "Squared gain v*v in 2D osc energy check (0x35be8ee)"),
    (0x3A8, 0x090, 2, "osc_z_bias",      "Added directly to clamped [-1..1] blend (0x35be023)"),
    (0x3AC, 0x094, 2, "pose_scale",      "Master multiplier for pose_x_mul & pose_y_mul (0x35ac005)"),
    (0x3B0, 0x098, 2, "pose_x_mul",      "pose_scale * v in 0x35abfe0 (0x35ac015)"),
    (0x3B4, 0x09C, 2, "pose_y_mul",      "pose_scale * v in 0x35abfe0 (0x35ac021)"),
    (0x3B8, 0x0A0, 2, "sway_v_thresh",   "Speed threshold |vy| < v gating sway boost (0x35be821)"),
    (0x3BC, 0x0A4, 2, "sway_deadzone",   "Deadzone |osc_y| - (0.5*v+1)*dz (0x35be859)"),
    (0x3C0, 0x0A8, 2, "sway_boost_k",    "Adds (|vx|+|vy|)*(1-v)^2*k to X vel (0x35be899)"),
    (0x3C4, 0x0AC, 2, "vel_scale_max",   "lerp(1, max(1,v), sqrt(clamp(0.8-|z|))) scaling 3D impulse (0x35be8bb)"),
    (0x3C8, 0x118, 2, "slerp_base",      "Base transform slerp weight clamped [0..1] (0x35be45a)"),
    (0x3CC, 0x11C, 2, "y_vel_couple",    "Cross-axis (|x|+1)*y*k*0.5 velocity coupling (0x35bf05a)"),
    (0x3D4, 0x124, 2, "coll_radius",     "Sphere collision radius (dist^2 < r^2; 0x35bebbd)"),
    (0x3D8, 0x12C, 2, "slerp_dyn_3d8",   "t=(1-v)+v*min(1.5*sqrt(1-[+0x128]),1) slerp blend (0x35b916f)"),
    (0x3DC, 0x130, 2, "blend_dyn_gain",  "Dynamic slerp gain & +0.133*v*s^2 damp; set at 0x2d81723 (0x35be472/0x35bee9b)"),
    (0x3E0, 0x134, 2, "coll_fade",       "Sphere falloff 1 - clamp(r-dist,0,v)/v (0x35bebf9)"),
    # Group 3: 3D Lattice Matrix & Deform (+0x3E4..+0x43C) (22)
    (0x3E4, 0x0BC, 3, "lat_wt_x",        "Lattice weight X -> [rbp+0x08] (0x35b2415)"),
    (0x3E8, 0x0C0, 3, "lat_wt_y",        "Lattice weight Y -> [rbp+0x00] (0x35b2422)"),
    (0x3EC, 0x0C4, 3, "lat_wt_z",        "Lattice weight Z -> [rbp+0x20] (0x35b2443)"),
    (0x3F0, 0x0C8, 3, "lat_disp_mul",    "Loop 2 displacement multiplier (0x35b2b23/0x35b2b92/0x35b2bce)"),
    (0x3F4, 0x0CC, 3, "lat_bias_flip",   "Flipped (1-v) if [rbx+0x1e]&1 (0x35b2668)"),
    (0x3F8, 0x0D0, 3, "lat_ref_a",       "Lattice ref A -> [rbp+0x160] (0x35b2686)"),
    (0x3FC, 0x0D4, 3, "lat_ref_b",       "Lattice ref B -> [rbp+0x164] (0x35b2696)"),
    (0x400, 0x0D8, 3, "deform_m00",      "3x3 deform matrix [0,0] (0x35b24cf)"),
    (0x404, 0x0DC, 3, "deform_m01",      "3x3 deform matrix [0,1] (0x35b24ed)"),
    (0x408, 0x0E0, 3, "deform_m02",      "3x3 deform matrix [0,2] (0x35b255a)"),
    (0x40C, 0x0E4, 3, "deform_m10",      "3x3 deform matrix [1,0] (0x35b24d6)"),
    (0x410, 0x0E8, 3, "deform_m11",      "3x3 deform matrix [1,1] (0x35b2504)"),
    (0x414, 0x0EC, 3, "deform_m12",      "3x3 deform matrix [1,2] (0x35b2522)"),
    (0x418, 0x0F0, 3, "deform_m20",      "3x3 deform matrix [2,0] (0x35b24e2)"),
    (0x41C, 0x0F4, 3, "deform_m21",      "3x3 deform matrix [2,1] (0x35b250c)"),
    (0x420, 0x0F8, 3, "deform_m22",      "3x3 deform matrix [2,2] (0x35b2573)"),
    (0x424, 0x0FC, 3, "lat_wt_thresh",   "Node weight threshold -> [rbp+0x168] (0x35b23f6)"),
    (0x428, 0x100, 3, "post_scale_x",    "Post-solve scale X, clamped <=1 (0x35b0f44)"),
    (0x42C, 0x104, 3, "post_scale_y",    "Post-solve scale Y (0x35b0f54)"),
    (0x430, 0x108, 3, "post_scale_z",    "Post-solve scale Z (0x35b0f88)"),
    (0x438, 0x110, 3, "falloff_lo",      "Smoothstep divisor lower (0x35b27e0)"),
    (0x43C, 0x114, 3, "falloff_hi",      "Smoothstep divisor upper (0x35b278f)"),
    # Group 4: Extended Solver, Softness, Collision, Globals & Int/Flag Fields (23)
    (0x440, 0x158, 4, "col_radius_440",  "Collision radius/gain 0.0999*ext; auto-syncs +0x444=r^2 (0x35bb4e8)"),
    (0x448, 0x15C, 4, "vel_clamp_mag",   "Max node velocity mag; auto-syncs +0x44c=mag^2 (0x35bb504)"),
    (0x450, 0x160, 4, "iter_count[INT]", "[INT] Loop iteration count — do NOT edit as float (0x35ba81e)"),
    (0x458, 0x168, 4, "unused_458",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x168]"),
    (0x45C, 0x16C, 4, "unused_45c",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x16c]"),
    (0x460, 0x170, 4, "lin_vel_scale",   "Scales min(2*|v|, 10.0) vector in 0x35ab820 (0x35abca4)"),
    (0x464, 0x174, 4, "unused_464",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x174]"),
    (0x468, 0x178, 4, "softness_blend",  "Master softness curve (0x35b3a50, BrA 0x35b9cdc, Stage2 0x35b7e07)"),
    (0x03C, 0x17C, 4, "mode_0to4[INT]",  "[INT] Clamped 0..4 in SetParams — do NOT edit as float (0x35bb56a)"),
    (0x46C, 0x138, 4, "flag_b20[FLAG]",  "[FLAG] !=0 sets SoftBody+0x1c bit20 — do NOT edit as float (0x35bb6b3)"),
    (0x470, 0x13C, 4, "tilt_gate_470",   "Compared vs 0 in Update node position pass (0x35b8f17/0x35b957a)"),
    (0x474, 0x140, 4, "bra_mode[ENUM]",  "[ENUM] Branch A mode 0/1/2 (caller 0x28343c5 sets 2) — do NOT edit as float"),
    (0x478, 0x144, 4, "imp_gain_478",    "Scales sqrt impulse into [+0x558] (0x35b983e)"),
    (0x47C, 0x148, 4, "imp_bias_47c",    "Offset added to signed dist before sqrt impulse (0x35b978d)"),
    (0x480, 0x14C, 4, "osc_enable_gate", "Enable gate (>0 enables oscillator path; 0x35b1cf4/0x35b2922/0x35b9f66)"),
    (0x484, 0x150, 4, "clamp_max1_484",  "Clamped <=1.0 in Loop 2 setup (0x35b26a6)"),
    (0x488, 0x154, 4, "unused_488",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x154]"),
    (0x48C, 0x180, 4, "stage_glob_0",    "Copied to global 0x5cffe00 when +0x1c bit0 set (0x35aeef7)"),
    (0x490, 0x184, 4, "stage_glob_1",    "Copied to global 0x5cffe18 when +0x1c bit0 set (0x35aef0a)"),
    (0x494, 0x188, 4, "stage_glob_2",    "Copied to global 0x5cffe34 when +0x1c bit0 set (0x35aef1a)"),
    (0x498, 0x18C, 4, "stage_glob_3",    "Copied to global 0x5cffe4c when +0x1c bit0 set (0x35aef2a)"),
    (0x49C, 0x190, 4, "stage_glob_4",    "Copied to global 0x5cffe68 when +0x1c bit0 set (0x35aef3a)"),
    (0x4A0, 0x194, 4, "stage_glob_5",    "Copied to global 0x5cffe80 when +0x1c bit0 set (0x35aef4a)"),
]

EXTRA_OFFSET_NOTES = {
    0x18: "region_id(u32)",
    0x1C: "flags(u32)",
    0x24: "num_nodes_24(u32)",
    0x2C: "num_nodes_2c(u32)",
    0x40: "param_count(u32)",
    0x44: "grid_dims_10bit(u32)",
    0xD0: "force_acc_x",
    0xD4: "force_acc_y",
    0xD8: "force_acc_z",
    0xDC: "force_acc_w",
    0x100: "osc2d_pos_x",
    0x104: "osc2d_pos_y",
    0x108: "osc2d_vel_x",
    0x10C: "osc2d_vel_y",
    0x140: "smooth_x",
    0x144: "smooth_y",
    0x2D0: "nodes_ptr(u64, stride 0x1c0)",
    0x2E8: "loop1_idx_map_ptr(u64)",
    0x444: "col_radius_sq (0x35b693a)",
    0x44C: "vel_clamp_sq (0x35b8329/0x35bbc69)",
    0x468: "softness_blend (0x35b3a54/0x35bd585/0x35bdbb3)",
    0x4A4: "frame_accel_mag (0x35b86c0)",
    0x4B0: "frame_accel_x (0x35b86de)",
    0x4B4: "frame_accel_y (0x35b86f9)",
    0x4B8: "frame_accel_z (0x35b8711)",
    0x4BC: "frame_accel_w (0x35b8729)",
    0x540: "osc_pos_x",
    0x544: "osc_pos_y",
    0x548: "osc_pos_z",
    0x54C: "osc_vel_x",
    0x550: "osc_vel_y",
    0x554: "osc_vel_z",
    0x558: "imp_accum (0x35b9850/0x35beee8)",
}

PARAM_BY_OFF = {d[0]: d for d in SOFT_PARAM_DEFS}
EXTRA_PROBE_OFFS = (0x4A4, 0x4B0, 0x4B4, 0x4B8, 0x4BC)
GROUP_NAMES = {0: "Core", 1: "BlkA", 2: "BlkB", 3: "Lat3D", 4: "Ext"}

ROLE_NAMES = {0: "auto", 1: "BREAST", 2: "BUTT", 3: "OTHER", 4: "IGN"}
ROLE_MAP = {
    "auto": 0, "a": 0,
    "breast": 1, "b": 1, "boob": 1,
    "butt": 2, "u": 2, "hip": 2,
    "other": 3, "o": 3,
    "ignore": 4, "ign": 4, "i": 4,
}
BRANCH_NAMES = {0: "A:9ae0", 1: "B:f340", 2: "C:fbf0"}
SPARK_CHARS = " .:-=+*#%@"

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.OpenProcess.restype = wt.HANDLE
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.ReadProcessMemory.argtypes = [
    wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)
]
k32.ReadProcessMemory.restype = wt.BOOL
k32.WriteProcessMemory.argtypes = [
    wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p,
    ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)
]
k32.WriteProcessMemory.restype = wt.BOOL


class PhysIpcSlot(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("ptr", ctypes.c_uint64),
        ("total_hits", ctypes.c_uint64),
        ("last_seen_ms", ctypes.c_uint64),
        ("region_id", ctypes.c_uint32),
        ("region_idx", ctypes.c_int32),
        ("flags", ctypes.c_uint32),
        ("num_nodes_24", ctypes.c_uint32),
        ("num_nodes_2c", ctypes.c_uint32),
        ("branch", ctypes.c_uint32),
        ("hits_per_sec", ctypes.c_uint32),
        ("role", ctypes.c_uint32),
        ("active_flag", ctypes.c_uint32),
        ("applied_scale", ctypes.c_float),
        ("vel_mag", ctypes.c_float),
        ("disp_mag", ctypes.c_float),
        ("tracked", ctypes.c_float * TRACKED_COUNT),
    ]


class PhysIpcBlock(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("magic", ctypes.c_char * 8),
        ("version", ctypes.c_uint32),
        ("slot_count", ctypes.c_uint32),
        ("seq", ctypes.c_uint32),
        ("uncensor_ok", ctypes.c_uint32),
        ("intensity_ok", ctypes.c_uint32),
        ("damp_ok", ctypes.c_uint32),
        ("update_hook_ok", ctypes.c_uint32),
        ("pad0", ctypes.c_uint32),
        ("exe_base", ctypes.c_uint64),
        ("uncensor_rva", ctypes.c_uint64),
        ("damp_rva", ctypes.c_uint64),
        ("intensity_rva", ctypes.c_uint64),
        ("update_rva", ctypes.c_uint64),
        ("branch_a_hits", ctypes.c_uint64),
        ("branch_b_hits", ctypes.c_uint64),
        ("branch_c_hits", ctypes.c_uint64),
        ("detour_total_hits", ctypes.c_uint64),
        ("detour_lt2_hits", ctypes.c_uint64),
        ("detour_ge2_hits", ctypes.c_uint64),
        ("cur_intensity_pct", ctypes.c_float),
        ("cur_damp_pct", ctypes.c_float),
        ("cur_damp_raw", ctypes.c_float),
        ("orig_damp_raw", ctypes.c_float),
        ("cur_breasts_only", ctypes.c_uint32),
        ("cur_uncensor", ctypes.c_uint32),
        ("active_pokes", ctypes.c_uint32),
        ("pad1", ctypes.c_uint32),
        ("cmd_seq", ctypes.c_uint32),
        ("cmd_ack", ctypes.c_uint32),
        ("cmd_type", ctypes.c_uint32),
        ("cmd_arg_i", ctypes.c_int32),
        ("cmd_arg_i2", ctypes.c_int32),
        ("cmd_arg_u", ctypes.c_uint32),
        ("cmd_arg_f", ctypes.c_float),
        ("pad2", ctypes.c_uint32),
        ("slots", PhysIpcSlot * MAX_SLOTS),
    ]


def decode_flags(flags):
    bits = [f"b{b}" for b in (0, 1, 2, 4, 7, 8, 9, 10, 13, 14, 15, 16, 19) if (flags >> b) & 1]
    return ",".join(bits) if bits else "-"


def load_offset_tags():
    tags = dict(EXTRA_OFFSET_NOTES)
    for off, poff, grp, name, hint in SOFT_PARAM_DEFS:
        tags[off] = f"{name} [{GROUP_NAMES[grp]} p+0x{poff:03x}]"
    if os.path.exists(RULES_PATH):
        cp = configparser.ConfigParser()
        cp.read(RULES_PATH, encoding="utf-8")
        if cp.has_section("Offsets"):
            for k, v in cp.items("Offsets"):
                try:
                    tags[int(k, 0)] = v
                except ValueError:
                    pass
    return tags


def save_offset_tag(off, label):
    cp = configparser.ConfigParser()
    if os.path.exists(RULES_PATH):
        cp.read(RULES_PATH, encoding="utf-8")
    if not cp.has_section("Offsets"):
        cp.add_section("Offsets")
    cp.set("Offsets", f"0x{off:03x}", label)
    os.makedirs(REDELBE_DIR, exist_ok=True)
    with open(RULES_PATH, "w", encoding="utf-8") as f:
        cp.write(f)


def is_sane_float(v):
    return math.isfinite(v) and 1e-6 < abs(v) < 1e5


def vec_mag(v):
    return math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])


def sparkline(values, width=64):
    if not values:
        return ""
    if len(values) > width:
        step = len(values) / width
        sampled = [max(values[int(i * step):max(int(i * step) + 1, int((i + 1) * step))]) for i in range(width)]
    else:
        sampled = list(values)
    lo = min(sampled)
    hi = max(sampled)
    span = hi - lo
    if span < 1e-12:
        return SPARK_CHARS[0] * len(sampled)
    out = []
    for v in sampled:
        idx = int(((v - lo) / span) * (len(SPARK_CHARS) - 1))
        out.append(SPARK_CHARS[max(0, min(len(SPARK_CHARS) - 1, idx))])
    return "".join(out)


def check_abort_key():
    if msvcrt.kbhit():
        ch = msvcrt.getwch()
        if ch in (" ", "q", "Q", "\x1b"):
            return True
    return False


def unpack_nodes(raw, count):
    """Unpack SoftNode array (stride 0x1c0) from raw bytes into compact tuples."""
    nodes = []
    unpack_f3 = struct.Struct("<3f").unpack_from
    unpack_u2 = struct.Struct("<2I").unpack_from
    unpack_f2 = struct.Struct("<2f").unpack_from
    unpack_f1 = struct.Struct("<f").unpack_from
    for i in range(count):
        base = i * NODE_STRIDE
        pos = unpack_f3(raw, base + 0x30)
        vel = unpack_f3(raw, base + 0x50)
        nrm = unpack_f3(raw, base + 0x70)
        flags, grid_raw = unpack_u2(raw, base + 0xEC)
        prev_sq, sq = unpack_f2(raw, base + 0xFC)
        weight = unpack_f1(raw, base + 0x15C)[0]
        gx = grid_raw & 0x3FF
        gy = (grid_raw >> 10) & 0x3FF
        gz = (grid_raw >> 20) & 0x3FF
        nodes.append((i, gx, gy, gz, flags, weight, prev_sq, sq, pos, vel, nrm))
    return nodes


def compute_node_diff(base_nodes, cur_nodes):
    n = min(len(base_nodes), len(cur_nodes))
    if n == 0:
        return (0.0, 0.0, 0.0, 0.0, 0.0, 0)
    max_dp = 0.0
    sum_dp2 = 0.0
    max_dv = 0.0
    max_dsq = 0.0
    sum_dsq2 = 0.0
    moved = 0
    for i in range(n):
        bp = base_nodes[i][8]
        cp = cur_nodes[i][8]
        dx, dy, dz = cp[0] - bp[0], cp[1] - bp[1], cp[2] - bp[2]
        dp2 = dx * dx + dy * dy + dz * dz
        if dp2 > 1e-10:
            moved += 1
        dp = math.sqrt(dp2)
        if dp > max_dp:
            max_dp = dp
        sum_dp2 += dp2

        bv = base_nodes[i][9]
        cv = cur_nodes[i][9]
        dv = math.sqrt((cv[0] - bv[0]) ** 2 + (cv[1] - bv[1]) ** 2 + (cv[2] - bv[2]) ** 2)
        if dv > max_dv:
            max_dv = dv

        dsq = abs(cur_nodes[i][7] - base_nodes[i][7])
        if dsq > max_dsq:
            max_dsq = dsq
        sum_dsq2 += dsq * dsq
        if dp <= 1e-5 and (dsq > 1e-5 or dv > 1e-5):
            moved += 1
    return (max_dp, math.sqrt(sum_dp2 / n), max_dv, max_dsq, math.sqrt(sum_dsq2 / n), moved)


class PhysicsTracer:
    def __init__(self):
        self.handle = None
        self.pid = 0
        self.addr = 0
        self.snaps = {}  # name -> (slot_idx, ptr, bytes)

    def connect(self):
        if not os.path.exists(IPC_TXT_PATH):
            print(f"[!] Missing {IPC_TXT_PATH}. Launch DOA6LR.exe with dinput8.dll first.")
            return False
        info = {}
        with open(IPC_TXT_PATH, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                line = line.strip()
                if "=" in line:
                    k, v = line.split("=", 1)
                    info[k.strip()] = v.strip()
        pid = int(info.get("pid", "0"))
        addr = int(info.get("addr", "0"), 0)
        sz = int(info.get("size", "0"))
        if sz != ctypes.sizeof(PhysIpcBlock):
            print(f"[!] Struct size mismatch: DLL={sz} vs Python={ctypes.sizeof(PhysIpcBlock)}.")
            return False
        h = k32.OpenProcess(
            PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
            False, pid
        )
        if not h:
            print(f"[!] OpenProcess({pid}) failed (err={ctypes.get_last_error()}). Is DOA6LR.exe running?")
            return False
        self.handle = h
        self.pid = pid
        self.addr = addr
        blk = self.read_block()
        if not blk or blk.magic != b"DPHSTRC1":
            print(f"[!] Magic mismatch at 0x{addr:x}.")
            self.close()
            return False
        print(f"[+] Connected to DOA6LR PID {pid} @ PhysIpcBlock 0x{addr:x} (v{blk.version}, base=0x{blk.exe_base:x})")
        return True

    def close(self):
        if self.handle:
            k32.CloseHandle(self.handle)
            self.handle = None

    def read_block(self):
        buf = PhysIpcBlock()
        n = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(self.handle, ctypes.c_void_p(self.addr), ctypes.byref(buf), ctypes.sizeof(buf), ctypes.byref(n))
        return buf if (ok and n.value == ctypes.sizeof(buf)) else None

    def read_bytes(self, remote_addr, size):
        if not remote_addr or size <= 0:
            return None
        buf = (ctypes.c_ubyte * size)()
        n = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(self.handle, ctypes.c_void_p(remote_addr), buf, size, ctypes.byref(n))
        return bytes(buf) if (ok and n.value == size) else None

    def write_bytes(self, remote_addr, data):
        if not remote_addr or not data:
            return False
        buf = (ctypes.c_ubyte * len(data)).from_buffer_copy(data)
        n = ctypes.c_size_t(0)
        ok = k32.WriteProcessMemory(self.handle, ctypes.c_void_p(remote_addr), buf, len(data), ctypes.byref(n))
        return bool(ok and n.value == len(data))

    def read_float(self, remote_addr):
        raw = self.read_bytes(remote_addr, 4)
        return struct.unpack("<f", raw)[0] if raw else None

    def write_float(self, remote_addr, val):
        if not math.isfinite(val):
            return False
        return self.write_bytes(remote_addr, struct.pack("<f", float(val)))

    def read_osc(self, ptr):
        raw = self.read_bytes(ptr + 0x540, 24)
        if not raw:
            return None
        vals = struct.unpack("<6f", raw)
        return (vals[:3], vals[3:])

    def write_osc_vel(self, ptr, vx, vy, vz):
        return self.write_bytes(ptr + 0x54C, struct.pack("<3f", float(vx), float(vy), float(vz)))

    def write_osc_full(self, ptr, pos, vel):
        return self.write_bytes(ptr + 0x540, struct.pack("<6f", pos[0], pos[1], pos[2], vel[0], vel[1], vel[2]))

    def read_slot_meta(self, slot_idx):
        blk = self.read_block()
        if not blk or not (0 <= slot_idx < blk.slot_count):
            return None
        s = blk.slots[slot_idx]
        if not s.active_flag or not s.ptr:
            return None
        return s

    def read_nodes(self, ptr, read_loop1_map=False):
        hdr = self.read_bytes(ptr, 0x300)
        if not hdr:
            return None
        n24 = struct.unpack_from("<I", hdr, 0x24)[0]
        n2c = struct.unpack_from("<I", hdr, 0x2C)[0]
        grid_raw = struct.unpack_from("<I", hdr, 0x44)[0]
        nodes_ptr = struct.unpack_from("<Q", hdr, 0x2D0)[0]
        map_ptr = struct.unpack_from("<Q", hdr, 0x2E8)[0]
        if not nodes_ptr or n24 == 0 or n24 > MAX_NODES_SAFE:
            return None
        raw = self.read_bytes(nodes_ptr, n24 * NODE_STRIDE)
        if not raw:
            return None
        nodes = unpack_nodes(raw, n24)
        loop1_set = None
        if read_loop1_map and map_ptr and 0 < n2c <= MAX_NODES_SAFE:
            mraw = self.read_bytes(map_ptr, n2c * 4)
            if mraw:
                loop1_set = set(struct.unpack_from(f"<{n2c}i", mraw, 0))
        dims = (grid_raw & 0x3FF, (grid_raw >> 10) & 0x3FF, (grid_raw >> 20) & 0x3FF)
        return {"n24": n24, "n2c": n2c, "dims": dims, "nodes_ptr": nodes_ptr, "nodes": nodes, "loop1_set": loop1_set}

    def send_cmd(self, cmd_type, arg_i=0, arg_i2=0, arg_u=0, arg_f=0.0, wait_ms=600):
        blk = self.read_block()
        if not blk:
            print("[!] Failed to read IPC block.")
            return False
        new_seq = (blk.cmd_seq + 1) & 0xFFFFFFFF
        base = self.addr
        payload = struct.pack("<IiiIfI", cmd_type, int(arg_i), int(arg_i2), int(arg_u), float(arg_f), 0)
        if not self.write_bytes(base + PhysIpcBlock.cmd_type.offset, payload):
            print(f"[!] WriteProcessMemory failed (err={ctypes.get_last_error()})")
            return False
        if not self.write_bytes(base + PhysIpcBlock.cmd_seq.offset, struct.pack("<I", new_seq)):
            print(f"[!] WriteProcessMemory(cmd_seq) failed (err={ctypes.get_last_error()})")
            return False
        deadline = time.monotonic() + (wait_ms / 1000.0)
        while time.monotonic() < deadline:
            cur = self.read_block()
            if cur and cur.cmd_ack == new_seq:
                return True
            time.sleep(0.01)
        print("[i] Command queued (waiting for next SoftBody::Update tick on a live character).")
        return True

    def active_slots(self, blk, show_all=False):
        return [
            (i, blk.slots[i])
            for i in range(blk.slot_count)
            if blk.slots[i].ptr and (show_all or blk.slots[i].active_flag)
        ]


def print_status(blk):
    ok = lambda v: "OK" if v else "OFF"
    print(f"Hooks: uncensor={ok(blk.uncensor_ok)} (0x{blk.uncensor_rva:x}) | "
          f"intensity={ok(blk.intensity_ok)} (0x{blk.intensity_rva:x}) | "
          f"damp={ok(blk.damp_ok)} (0x{blk.damp_rva:x}) | "
          f"update={ok(blk.update_hook_ok)} (0x{blk.update_rva:x})")
    print(f"Branches: A(bit13/9ae0)={blk.branch_a_hits}  B(!0x18000/f340)={blk.branch_b_hits}  C(0x18000/fbf0)={blk.branch_c_hits}")
    print(f"Detour 0x35b22e0: total={blk.detour_total_hits}  (id<2: {blk.detour_lt2_hits}, id>=2: {blk.detour_ge2_hits})")
    print(f"State: scale={blk.cur_intensity_pct:.1f}%  damp={blk.cur_damp_pct:.1f}%  "
          f"damp_raw={blk.cur_damp_raw:.5f} (orig {blk.orig_damp_raw:.5f})  "
          f"breasts_only={bool(blk.cur_breasts_only)}  uncensor={bool(blk.cur_uncensor)}  pokes={blk.active_pokes}")


def print_list(tr, show_all=False):
    blk = tr.read_block()
    if not blk:
        print("[!] Read failed.")
        return
    print_status(blk)
    items = tr.active_slots(blk, show_all=show_all)
    if not items:
        print("  (No active KTGL::SoftBody regions yet. Enter Wardrobe, CSS, or Match.)")
        return
    print(f"\n{'Slot':>4} {'ID':>3} {'Region':<10} {'Flags':>10} {'Bits':<16} {'N24/N2c':>8} {'Branch':>6} {'HPS':>4} {'Scale':>7} {'Vel':>8} {'Disp':>8} {'Role':>6}  Ptr")
    print("-" * 124)
    for idx, s in items:
        gname = G1M_REGION_LABELS.get(s.region_id, f"Ext_{s.region_id}")
        bn = BRANCH_NAMES.get(s.branch, str(s.branch))
        rn = ROLE_NAMES.get(s.role, str(s.role))
        mark = "" if s.active_flag else " [stale]"
        print(f"{idx:4d} {s.region_id:3d} {gname:<10} 0x{s.flags:08x} {decode_flags(s.flags):<16} "
              f"{s.num_nodes_24:3d}/{s.num_nodes_2c:<4d} {bn:>6} {s.hits_per_sec:4d} "
              f"{s.applied_scale*100:6.0f}% {s.vel_mag:8.4f} {s.disp_mag:8.4f} {rn:>6}  0x{s.ptr:x}{mark}")


# ---------------------------------------------------------------------------
# v3 Fast Discovery Engines
# ---------------------------------------------------------------------------

def render_squish_heatmap(nd):
    nodes = nd["nodes"]
    dims = nd["dims"]
    # Pick the two axes with largest span
    axes = sorted([(dims[0], 0, "X"), (dims[1], 1, "Y"), (dims[2], 2, "Z")], reverse=True)
    (_, ax_u, lbl_u), (_, ax_v, lbl_v) = axes[0], axes[1]
    u_vals = sorted({n[1 + ax_u] for n in nodes})
    v_vals = sorted({n[1 + ax_v] for n in nodes})
    if len(u_vals) <= 1 or len(v_vals) <= 1:
        return None
    cells = {}
    for n in nodes:
        key = (n[1 + ax_u], n[1 + ax_v])
        sq = n[7]
        pin = (n[4] & 0x10001) != 0
        prev = cells.get(key)
        if prev is None or abs(sq) > abs(prev[0]):
            cells[key] = (sq, pin)

    def sym(cell):
        if cell is None:
            return " "
        sq, pin = cell
        a = abs(sq)
        if sq > 1e-5:
            return "!"
        if a < 1e-6:
            return "p" if pin else "."
        if a < 1e-3:
            return ":"
        if a < 5e-3:
            return "-"
        if a < 1e-2:
            return "+"
        if a < 3e-2:
            return "*"
        if a < 6e-2:
            return "#"
        return "@"

    lines = [f"  Squish (+0x100) heatmap [{lbl_u} horiz x {lbl_v} vert, max|sq| over depth]:  (.=0, :-+*#@=deeper inward, !=outward, p=pinned)"]
    for v in reversed(v_vals):
        row = "".join(sym(cells.get((u, v))) for u in u_vals)
        lines.append(f"  {lbl_v}={v:2d} | {row}")
    return "\n".join(lines)


def contacts_cmd(tr, only_slot=None):
    blk = tr.read_block()
    if not blk:
        print("[!] Read failed.")
        return
    items = tr.active_slots(blk, show_all=False)
    if only_slot is not None:
        items = [(i, s) for i, s in items if i == only_slot]
    if not items:
        print("[!] No matching active SoftBody slots.")
        return
    print(f"{'Slot':>4} {'ID':>3} {'Grid':<11} {'N24/N2c':>8} {'Sq>0':>5} {'MinSq':>9} {'MaxSq':>9} {'b7/b9/pin':>11} {'Centroid(x,y,z)':<25} {'MaxVel':>8}")
    print("-" * 112)
    detailed = []
    for idx, s in items:
        nd = tr.read_nodes(s.ptr, read_loop1_map=True)
        if not nd:
            print(f"{idx:4d} {s.region_id:3d} (failed to read node buffer)")
            continue
        nodes = nd["nodes"]
        n = len(nodes)
        sq_vals = [x[7] for x in nodes]
        sq_active = sum(1 for v in sq_vals if abs(v) > 1e-6)
        b7 = sum(1 for x in nodes if (x[4] >> 7) & 1)
        b9 = sum(1 for x in nodes if (x[4] >> 9) & 1)
        pin = sum(1 for x in nodes if x[4] & 0x10001)
        cx = sum(x[8][0] for x in nodes) / n
        cy = sum(x[8][1] for x in nodes) / n
        cz = sum(x[8][2] for x in nodes) / n
        mv = max(vec_mag(x[9]) for x in nodes)
        gstr = f"{nd['dims'][0]}x{nd['dims'][1]}x{nd['dims'][2]}"
        print(f"{idx:4d} {s.region_id:3d} {gstr:<11} {nd['n24']:3d}/{nd['n2c']:<4d} {sq_active:5d} "
              f"{min(sq_vals):9.5f} {max(sq_vals):9.5f} {b7:3d}/{b9:3d}/{pin:<3d} "
              f"({cx:6.3f},{cy:6.3f},{cz:6.3f}) {mv:8.5f}")
        if only_slot is not None or sq_active > 0:
            detailed.append((idx, s, nd))
    for idx, s, nd in detailed:
        print(f"\nSlot {idx} (id={s.region_id}, ptr=0x{s.ptr:x}, nodes_ptr=0x{nd['nodes_ptr']:x}):")
        if nd["loop1_set"] is not None:
            print(f"  Loop1 index map entries: {len(nd['loop1_set'])} / {nd['n24']}")
        hm = render_squish_heatmap(nd)
        if hm:
            print(hm)


def nodes_cmd(tr, slot_idx, filt="active", limit=40):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    nd = tr.read_nodes(s.ptr, read_loop1_map=True)
    if not nd:
        print("[!] Failed to read node buffer.")
        return
    l1 = nd["loop1_set"] or set()
    print(f"Slot {slot_idx} (id={s.region_id}) dims={nd['dims']} nodes={nd['n24']} loop1={nd['n2c']} filter={filt}")
    print(f"{'Idx':>4} {'Grid':<9} {'L1':>2} {'Flags':>10} {'Wt':>6} {'PrevSq':>9} {'Sq':>9} {'Pos(x,y,z)':<25} {'VelMag':>8} {'Nrm(x,y,z)'}")
    shown = 0
    for n in nd["nodes"]:
        idx, gx, gy, gz, fl, wt_v, psq, sq, pos, vel, nrm = n
        vm = vec_mag(vel)
        if filt == "squish" and abs(sq) <= 1e-6 and abs(psq) <= 1e-6:
            continue
        if filt == "active" and (fl & 0x10001) != 0:
            continue
        print(f"{idx:4d} ({gx:2d},{gy:2d},{gz:1d}) {'Y' if idx in l1 else '.':>2} 0x{fl:08x} {wt_v:6.3f} "
              f"{psq:9.5f} {sq:9.5f} ({pos[0]:6.3f},{pos[1]:6.3f},{pos[2]:6.3f}) {vm:8.5f} "
              f"({nrm[0]:5.2f},{nrm[1]:5.2f},{nrm[2]:5.2f})")
        shown += 1
        if shown >= limit:
            print(f"  ... (capped at {limit}; pass limit arg to show more)")
            break


def collect_candidates(raw, include_zero=False, scan_all=False):
    cands = []
    seen = set()
    if not scan_all:
        for off, poff, grp, name, hint in SOFT_PARAM_DEFS:
            fv = struct.unpack_from("<f", raw, off)[0]
            if not math.isfinite(fv):
                continue
            if include_zero or abs(fv) > 1e-6:
                cands.append((off, fv, name, GROUP_NAMES[grp]))
                seen.add(off)
        for off in EXTRA_PROBE_OFFS:
            fv = struct.unpack_from("<f", raw, off)[0]
            if math.isfinite(fv) and (include_zero or abs(fv) > 1e-6):
                cands.append((off, fv, EXTRA_OFFSET_NOTES.get(off, f"off_{off:x}"), "Ext"))
                seen.add(off)
    else:
        for off in range(0x318, 0x5BC, 4):
            if 0x540 <= off <= 0x554:
                continue
            if off in seen:
                continue
            fv = struct.unpack_from("<f", raw, off)[0]
            if is_sane_float(fv) and abs(fv) <= 500.0:
                d = PARAM_BY_OFF.get(off)
                name = d[3] if d else EXTRA_OFFSET_NOTES.get(off, f"off_{off:03x}")
                grp = GROUP_NAMES[d[2]] if d else "Raw"
                cands.append((off, fv, name, grp))
    return cands


def measure_response(tr, ptr, base_nodes, base_osc, wait_ms=90, do_impulse=False, imp_vy=0.5):
    if do_impulse:
        tr.write_osc_vel(ptr, base_osc[1][0], base_osc[1][1] + imp_vy, base_osc[1][2])
    time.sleep(max(0.03, wait_ms / 1000.0))
    cur_nd = tr.read_nodes(ptr)
    cur_osc = tr.read_osc(ptr)
    if not cur_nd or not cur_osc:
        return None
    max_dp, rms_dp, max_dv, max_dsq, rms_dsq, moved = compute_node_diff(base_nodes, cur_nd["nodes"])
    d_opos = vec_mag((cur_osc[0][0] - base_osc[0][0], cur_osc[0][1] - base_osc[0][1], cur_osc[0][2] - base_osc[0][2]))
    d_ovel = vec_mag((cur_osc[1][0] - base_osc[1][0], cur_osc[1][1] - base_osc[1][1], cur_osc[1][2] - base_osc[1][2]))
    score = max_dp + max_dsq + d_opos * 0.5 + d_ovel * 0.1 + max_dv * 0.1
    return {
        "score": score,
        "max_dp": max_dp,
        "rms_dp": rms_dp,
        "max_dv": max_dv,
        "max_dsq": max_dsq,
        "d_opos": d_opos,
        "d_ovel": d_ovel,
        "moved": moved,
    }


def classify_response(m, thresh=1e-4):
    tags = []
    if m["max_dp"] > thresh:
        tags.append("POSE")
    if m["max_dsq"] > thresh:
        tags.append("SQUISH")
    if m["d_opos"] > thresh or m["d_ovel"] > thresh:
        tags.append("OSC")
    if m["max_dv"] > thresh:
        tags.append("VEL")
    return "+".join(tags) if tags else "DEAD"


def autoprobe_cmd(tr, slot_idx, mult=2.5, include_zero=False, do_impulse=False, scan_all=False, wait_ms=90):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    ptr = s.ptr
    raw = tr.read_bytes(ptr, SOFT_STRUCT_SIZE)
    if not raw:
        print("[!] Failed to read SoftBody struct.")
        return
    cands = collect_candidates(raw, include_zero=include_zero, scan_all=scan_all)
    if not cands:
        print("[!] No candidate floats found.")
        return

    print(f"\n--- AUTOPROBE slot {slot_idx} (id={s.region_id}, ptr=0x{ptr:x}) ---")
    print(f"Candidates: {len(cands)} | mult={mult:g} | zero={include_zero} | impulse={do_impulse} | wait={wait_ms}ms")
    print("Space / q / Ctrl+C aborts safely and restores all original values.", flush=True)

    # Measure baseline noise floor first (zero writes)
    base_nd = tr.read_nodes(ptr)
    base_osc = tr.read_osc(ptr)
    if not base_nd or not base_osc:
        print("[!] Failed to read baseline node/oscillator state.")
        return
    noise = measure_response(tr, ptr, base_nd["nodes"], base_osc, wait_ms=wait_ms, do_impulse=do_impulse)
    if not noise:
        print("[!] Baseline measurement failed.")
        return
    if do_impulse:
        tr.write_osc_full(ptr, base_osc[0], base_osc[1])
        time.sleep(0.06)

    noise_floor = max(1e-4, noise["score"] * 2.5)
    print(f"Baseline noise: score={noise['score']:.5f} (dPos={noise['max_dp']:.5f}, dSq={noise['max_dsq']:.5f}, dOsc={noise['d_opos']:.5f}) -> thresh={noise_floor:.5f}")

    results = []
    orig_map = {off: orig for off, orig, _, _ in cands}
    try:
        for i, (off, orig, name, grp) in enumerate(cands, 1):
            if check_abort_key():
                print("\n[aborted by user]")
                break
            if not do_impulse:
                base_nd = tr.read_nodes(ptr)
                base_osc = tr.read_osc(ptr)
            else:
                tr.write_osc_full(ptr, base_osc[0], base_osc[1])
                time.sleep(0.04)
                base_nd = tr.read_nodes(ptr)
                base_osc = tr.read_osc(ptr)
            if not base_nd or not base_osc:
                break

            test_v = (orig * mult) if abs(orig) > 1e-6 else 0.1
            tr.write_float(ptr + off, test_v)
            m = measure_response(tr, ptr, base_nd["nodes"], base_osc, wait_ms=wait_ms, do_impulse=do_impulse)
            tr.write_float(ptr + off, orig)
            if do_impulse:
                tr.write_osc_full(ptr, base_osc[0], base_osc[1])
            time.sleep(0.03)
            if not m:
                continue

            delta_score = m["score"] - noise["score"]
            cls = classify_response(m, thresh=max(1e-4, noise_floor * 0.4))
            results.append((delta_score, off, grp, name, orig, test_v, cls, m))
            mark = f" <-- {cls}" if delta_score > noise_floor * 0.4 else ""
            print(f"  [{i:3d}/{len(cands)}] +0x{off:03x} {name:<15} dScore={delta_score:+9.5f} dPos={m['max_dp']:.5f} dSq={m['max_dsq']:.5f} dOsc={m['d_opos']:.5f}{mark}", flush=True)
    except KeyboardInterrupt:
        print("\n[interrupted]")
    finally:
        for off, orig in orig_map.items():
            tr.write_float(ptr + off, orig)
        tr.write_osc_full(ptr, base_osc[0], base_osc[1])
        print("[+] Restored all probed parameters and oscillator state.")

    results.sort(key=lambda r: r[0], reverse=True)
    active = [r for r in results if r[0] > noise_floor * 0.4]
    lines = [
        f"\n=== AUTOPROBE LEADERBOARD ({len(active)} responsive / {len(results)} tested) ===",
        f"{'Off':<6} {'Grp':<6} {'Name':<16} {'Orig':>10} {'Test':>10} {'dScore':>10} {'MaxDP':>9} {'MaxDSq':>9} {'dOscP':>9} {'Moved':>5}  Kind",
        "-" * 114,
    ]
    for dscore, off, grp, name, orig, test_v, cls, m in results[:40]:
        if dscore <= 1e-6 and len(active) > 0 and cls == "DEAD":
            continue
        lines.append(
            f"0x{off:03x} {grp:<6} {name:<16} {orig:10.4f} {test_v:10.4f} {dscore:+10.5f} "
            f"{m['max_dp']:9.5f} {m['max_dsq']:9.5f} {m['d_opos']:9.5f} {m['moved']:5d}  {cls}"
        )
    report = "\n".join(lines)
    print(report)
    os.makedirs(REDELBE_DIR, exist_ok=True)
    outp = os.path.join(REDELBE_DIR, f"phys_autoprobe_slot{slot_idx}.txt")
    with open(outp, "w", encoding="utf-8") as f:
        f.write(report + "\n")
    print(f"[+] Saved report -> {outp}")


def bisect_cmd(tr, slot_idx, mult=2.5, do_impulse=False, scan_all=False, wait_ms=90):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    ptr = s.ptr
    raw = tr.read_bytes(ptr, SOFT_STRUCT_SIZE)
    if not raw:
        return
    cands = collect_candidates(raw, include_zero=False, scan_all=scan_all)
    if not cands:
        print("[!] No non-zero candidate floats.")
        return
    orig_map = {off: orig for off, orig, _, _ in cands}
    base_nd = tr.read_nodes(ptr)
    base_osc = tr.read_osc(ptr)
    if not base_nd or not base_osc:
        return
    noise = measure_response(tr, ptr, base_nd["nodes"], base_osc, wait_ms=wait_ms, do_impulse=do_impulse)
    if do_impulse:
        tr.write_osc_full(ptr, base_osc[0], base_osc[1])
        time.sleep(0.05)
    thresh = max(3e-4, noise["score"] * 3.0)
    print(f"--- BISECT slot {slot_idx}: {len(cands)} candidates (mult={mult:g}, thresh={thresh:.5f}) ---")
    found = []
    steps = [0]

    def probe_group(group, depth=0):
        if check_abort_key() or not group:
            return
        steps[0] += 1
        b_nd = tr.read_nodes(ptr)
        b_osc = tr.read_osc(ptr)
        if not b_nd or not b_osc:
            return
        for off, orig, _, _ in group:
            tr.write_float(ptr + off, orig * mult)
        m = measure_response(tr, ptr, b_nd["nodes"], b_osc, wait_ms=wait_ms, do_impulse=do_impulse)
        for off, orig, _, _ in group:
            tr.write_float(ptr + off, orig)
        if do_impulse:
            tr.write_osc_full(ptr, b_osc[0], b_osc[1])
        time.sleep(0.03)
        if not m:
            return
        dscore = m["score"] - noise["score"]
        indent = "  " * depth
        if dscore <= thresh:
            print(f"{indent}[step {steps[0]:2d}] batch({len(group):2d}) 0x{group[0][0]:03x}..0x{group[-1][0]:03x} -> SKIP (d={dscore:+.5f})", flush=True)
            return
        if len(group) == 1:
            off, orig, name, grp = group[0]
            cls = classify_response(m, thresh=thresh * 0.5)
            print(f"{indent}[step {steps[0]:2d}] HIT +0x{off:03x} {name} (orig={orig:.4f}) d={dscore:+.5f} [{cls}]", flush=True)
            found.append((off, name, dscore, cls))
            return
        print(f"{indent}[step {steps[0]:2d}] batch({len(group):2d}) 0x{group[0][0]:03x}..0x{group[-1][0]:03x} -> HOT (d={dscore:+.5f}), splitting...", flush=True)
        mid = len(group) // 2
        probe_group(group[:mid], depth + 1)
        probe_group(group[mid:], depth + 1)

    try:
        probe_group(cands)
    except KeyboardInterrupt:
        print("\n[interrupted]")
    finally:
        for off, orig in orig_map.items():
            tr.write_float(ptr + off, orig)
        tr.write_osc_full(ptr, base_osc[0], base_osc[1])
        print(f"[+] Done in {steps[0]} probe(s). Found {len(found)} hot offset(s). Restored all originals.")


def delta_cmd(tr, slot_idx, dur_s=1.5):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    ptr = s.ptr
    print(f"Sampling SoftBody+0x000..+0x5bc (ZERO writes) for {dur_s:.2f}s...", flush=True)
    samples = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur_s:
        raw = tr.read_bytes(ptr, SOFT_STRUCT_SIZE)
        if not raw:
            break
        samples.append(raw)
        time.sleep(0.01)
    if len(samples) < 3:
        print("[!] Too few samples.")
        return
    tags = load_offset_tags()
    n_s = len(samples)
    static_cnt = 0
    rows = []
    for off in range(0, SOFT_STRUCT_SIZE, 4):
        uvals = [struct.unpack_from("<I", b, off)[0] for b in samples]
        uniq = len(set(uvals))
        if uniq == 1:
            static_cnt += 1
            continue
        fvals = [struct.unpack_from("<f", b, off)[0] for b in samples]
        all_fin = all(math.isfinite(x) and abs(x) < 1e6 for x in fvals)
        if all_fin:
            reversals = 0
            last_dir = 0
            for i in range(1, len(fvals)):
                dv = fvals[i] - fvals[i - 1]
                if abs(dv) < 1e-6:
                    continue
                d = 1 if dv > 0 else -1
                if last_dir and d != last_dir:
                    reversals += 1
                last_dir = d
            span = max(fvals) - min(fvals)
            kind = "OSC" if reversals >= 2 else ("MONO" if span > 1e-5 else "NOISE")
            rows.append((kind, off, uniq, min(fvals), max(fvals), span, reversals, tags.get(off, "")))
        else:
            rows.append(("BITS/PTR", off, uniq, uvals[0], uvals[-1], 0.0, 0, tags.get(off, "")))
    print(f"Captured {n_s} samples ({n_s/dur_s:.0f} Hz) | STATIC: {static_cnt} dwords | CHANGING: {len(rows)} dwords\n")
    print(f"{'Kind':<9} {'Off':<6} {'Uniq':>4} {'Min/Start':>13} {'Max/End':>13} {'Span':>11} {'Rev':>3}  Label")
    print("-" * 92)
    for kind, off, uniq, lo, hi, span, rev, lbl in rows:
        if kind == "BITS/PTR":
            print(f"{kind:<9} 0x{off:03x} {uniq:4d} 0x{int(lo):08x}    0x{int(hi):08x}    {'-':>11} {rev:3d}  {lbl}")
        else:
            print(f"{kind:<9} 0x{off:03x} {uniq:4d} {lo:13.5f} {hi:13.5f} {span:11.5f} {rev:3d}  {lbl}")


def bounce_cmd(tr, slot_idx, vx=0.0, vy=0.5, vz=0.0, dur_s=1.5):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    ptr = s.ptr
    base_nd = tr.read_nodes(ptr)
    base_osc = tr.read_osc(ptr)
    if not base_nd or not base_osc:
        print("[!] Failed to read baseline state.")
        return
    print(f"Injecting impulse ({vx:+.3f}, {vy:+.3f}, {vz:+.3f}) into slot {slot_idx} (id={s.region_id}, ptr=0x{ptr:x}) and sampling {dur_s:.2f}s...", flush=True)
    tr.write_osc_vel(ptr, base_osc[1][0] + vx, base_osc[1][1] + vy, base_osc[1][2] + vz)
    trace = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur_s:
        t = time.monotonic() - t0
        osc = tr.read_osc(ptr)
        nd = tr.read_nodes(ptr)
        if not osc or not nd:
            break
        max_dp, rms_dp, max_dv, max_dsq, _, _ = compute_node_diff(base_nd["nodes"], nd["nodes"])
        trace.append((t, osc[0], osc[1], max_dp, max_dsq))
        time.sleep(0.008)
    if len(trace) < 5:
        print("[!] Too few samples.")
        return

    mags = [vec_mag(x[1]) for x in trace]
    dps = [x[3] for x in trace]
    peak_osc = max(mags)
    peak_idx = mags.index(peak_osc)
    peak_dp = max(dps)
    peak_dsq = max(x[4] for x in trace)

    # Dominant axis
    ax_max = [max(abs(x[1][a] - base_osc[0][a]) for x in trace) for a in range(3)]
    dom_ax = ("X", "Y", "Z")[ax_max.index(max(ax_max))]
    dom_sig = [x[1][ax_max.index(max(ax_max))] - base_osc[0][ax_max.index(max(ax_max))] for x in trace]

    # Zero-crossing frequency estimate
    zcross = 0
    for i in range(1, len(dom_sig)):
        if (dom_sig[i - 1] < 0 <= dom_sig[i]) or (dom_sig[i - 1] > 0 >= dom_sig[i]):
            zcross += 1
    freq_hz = (zcross / 2.0) / max(1e-3, trace[-1][0])

    # Settling time (below 10% of peak after peak)
    settle_ms = trace[-1][0] * 1000.0
    if peak_osc > 1e-6:
        for i in range(len(mags) - 1, peak_idx, -1):
            if mags[i] > peak_osc * 0.10:
                settle_ms = trace[min(i + 1, len(trace) - 1)][0] * 1000.0
                break

    # Log-decrement per-frame (60Hz) retention estimate from velocity decay
    vmags = [vec_mag(x[2]) for x in trace]
    ret_est = None
    if vmags[0] > 1e-4:
        for x in trace:
            if x[0] >= 0.15 and vec_mag(x[2]) > 1e-5:
                dt_frames = x[0] * 60.0
                ret_est = (vec_mag(x[2]) / vmags[0]) ** (1.0 / dt_frames)
                break

    print(f"\nSamples: {len(trace)} ({len(trace)/trace[-1][0]:.0f} Hz)")
    print(f"Peak |osc_pos|: {peak_osc:.5f} (axis={dom_ax}, X={ax_max[0]:.5f} Y={ax_max[1]:.5f} Z={ax_max[2]:.5f})")
    print(f"Peak node disp: {peak_dp:.5f}   Peak node squish delta: {peak_dsq:.5f}")
    print(f"Est. freq: {freq_hz:.2f} Hz   Settle (10%): {settle_ms:.0f} ms   "
          + (f"Est. 60Hz retention: {ret_est:.4f}" if ret_est is not None else "Retention: n/a"))
    print(f"OscMag : [{sparkline(mags, 60)}]")
    print(f"NodeDP : [{sparkline(dps, 60)}]")


def record_cmd(tr, slot_idx, dur_s=3.0, fname=None):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print("[!] Invalid or inactive slot.")
        return
    ptr = s.ptr
    base_nd = tr.read_nodes(ptr)
    if not base_nd:
        return
    outp = os.path.join(REDELBE_DIR, fname or f"phys_trace_slot{slot_idx}.csv")
    os.makedirs(REDELBE_DIR, exist_ok=True)
    print(f"Recording slot {slot_idx} for {dur_s:.2f}s -> {outp} ...", flush=True)
    rows = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < dur_s:
        t = time.monotonic() - t0
        osc = tr.read_osc(ptr)
        nd = tr.read_nodes(ptr)
        if not osc or not nd:
            break
        max_dp, rms_dp, max_dv, max_dsq, _, _ = compute_node_diff(base_nd["nodes"], nd["nodes"])
        rows.append((t, osc[0][0], osc[0][1], osc[0][2], osc[1][0], osc[1][1], osc[1][2], max_dp, rms_dp, max_dv, max_dsq))
        time.sleep(0.01)
    with open(outp, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["t_s", "osc_px", "osc_py", "osc_pz", "osc_vx", "osc_vy", "osc_vz", "node_max_dp", "node_rms_dp", "node_max_dv", "node_max_dsq"])
        w.writerows(rows)
    print(f"[+] Saved {len(rows)} samples -> {outp}")


def build_profile(tr, slot_idx):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        return None
    raw = tr.read_bytes(s.ptr, SOFT_STRUCT_SIZE)
    if not raw:
        return None
    grid_raw = struct.unpack_from("<I", raw, 0x44)[0]
    params = {}
    for off, poff, grp, name, _ in SOFT_PARAM_DEFS:
        params[f"0x{off:03x}"] = {"name": name, "grp": GROUP_NAMES[grp], "val": struct.unpack_from("<f", raw, off)[0]}
    for off in EXTRA_PROBE_OFFS:
        params[f"0x{off:03x}"] = {"name": EXTRA_OFFSET_NOTES[off].split()[0], "grp": "Grav", "val": struct.unpack_from("<f", raw, off)[0]}
    return {
        "slot": slot_idx,
        "region_id": int(s.region_id),
        "flags": f"0x{s.flags:08x}",
        "n24": int(s.num_nodes_24),
        "n2c": int(s.num_nodes_2c),
        "grid": [grid_raw & 0x3FF, (grid_raw >> 10) & 0x3FF, (grid_raw >> 20) & 0x3FF],
        "branch": BRANCH_NAMES.get(s.branch, str(s.branch)),
        "params": params,
    }


def print_profile_diff(p1, l1, p2, l2):
    print(f"Comparing '{l1}' (id={p1['region_id']}, flags={p1['flags']}, n={p1['n24']}/{p1['n2c']}, grid={p1['grid']}) "
          f"vs '{l2}' (id={p2['region_id']}, flags={p2['flags']}, n={p2['n24']}/{p2['n2c']}, grid={p2['grid']}):")
    diffs = 0
    for k in sorted(p1["params"].keys(), key=lambda x: int(x, 16)):
        v1 = p1["params"][k]["val"]
        v2 = p2["params"][k]["val"]
        if abs(v1 - v2) <= 1e-6:
            continue
        meta = p1["params"][k]
        print(f"  {k} [{meta['grp']:<5}] {meta['name']:<15}: {v1:11.5f} -> {v2:11.5f}  (delta {v2-v1:+.5f})")
        diffs += 1
    print(f"({diffs} differing parameter(s) out of {len(p1['params'])})")


def compare_cmd(tr, s1, s2):
    p1 = build_profile(tr, s1)
    p2 = build_profile(tr, s2)
    if not p1 or not p2:
        print("[!] One or both slots are invalid/inactive.")
        return
    print_profile_diff(p1, f"slot{s1}", p2, f"slot{s2}")


def savechar_cmd(tr, tag, slot_idx):
    prof = build_profile(tr, slot_idx)
    if not prof:
        print("[!] Slot invalid/inactive.")
        return
    os.makedirs(PROFILES_DIR, exist_ok=True)
    outp = os.path.join(PROFILES_DIR, f"{tag}.json")
    with open(outp, "w", encoding="utf-8") as f:
        json.dump(prof, f, indent=2)
    print(f"[+] Saved profile '{tag}' -> {outp}")


def diffchar_cmd(tag1, tag2):
    p1_path = os.path.join(PROFILES_DIR, f"{tag1}.json")
    p2_path = os.path.join(PROFILES_DIR, f"{tag2}.json")
    if not os.path.exists(p1_path) or not os.path.exists(p2_path):
        print(f"[!] Profile missing in {PROFILES_DIR}")
        return
    with open(p1_path, "r", encoding="utf-8") as f:
        p1 = json.load(f)
    with open(p2_path, "r", encoding="utf-8") as f:
        p2 = json.load(f)
    print_profile_diff(p1, tag1, p2, tag2)


def chars_cmd():
    if not os.path.isdir(PROFILES_DIR):
        print(f"(No profiles saved yet in {PROFILES_DIR})")
        return
    files = sorted(f for f in os.listdir(PROFILES_DIR) if f.endswith(".json"))
    print("Saved profiles:" if files else "(empty)")
    for fn in files:
        print(f"  {fn[:-5]}")


# ---------------------------------------------------------------------------
# Classic Inspection, Watch, Radar, Poke, Sweep
# ---------------------------------------------------------------------------

def format_inspect(tr, slot_idx, mode="nonzero"):
    blk = tr.read_block()
    if not blk or not (0 <= slot_idx < blk.slot_count):
        return None
    s = blk.slots[slot_idx]
    if not s.ptr:
        return None
    raw = tr.read_bytes(s.ptr, SOFT_STRUCT_SIZE)
    if not raw:
        return None
    tags = load_offset_tags()
    grid_raw = struct.unpack_from("<I", raw, 0x44)[0]
    gx, gy, gz = grid_raw & 0x3FF, (grid_raw >> 10) & 0x3FF, (grid_raw >> 20) & 0x3FF
    gname = G1M_REGION_LABELS.get(s.region_id, f"Ext_{s.region_id}")
    lines = [
        f"Slot {slot_idx}: ptr=0x{s.ptr:x} id={s.region_id} ({gname}) idx={s.region_idx} "
        f"flags=0x{s.flags:08x} [{decode_flags(s.flags)}] grid=({gx},{gy},{gz}) "
        f"n24={s.num_nodes_24} n2c={s.num_nodes_2c} branch={BRANCH_NAMES.get(s.branch,'?')} "
        f"hps={s.hits_per_sec} role={ROLE_NAMES.get(s.role,'?')} scale={s.applied_scale*100:.1f}%",
    ]
    if mode == "params":
        lines.append("\nAll 86 KTGL::SoftBody::GetParams fields + Gravity:")
        for off, poff, grp, name, hint in SOFT_PARAM_DEFS:
            fv = struct.unpack_from("<f", raw, off)[0]
            lines.append(f"  +0x{off:03x} [{GROUP_NAMES[grp]:<5}] {name:<15} {fv:13.5f}  (p+0x{poff:03x}) {hint}")
        for off in EXTRA_PROBE_OFFS:
            fv = struct.unpack_from("<f", raw, off)[0]
            lines.append(f"  +0x{off:03x} [Grav ] {EXTRA_OFFSET_NOTES[off]:<30} {fv:13.5f}")
        return "\n".join(lines)

    lines.append(f"\nFloats ({mode}) in +0x318..+0x5bc (plus +0x0d0..+0x10c):")
    ranges = list(range(0x0D0, 0x110, 4)) + list(range(0x318, 0x5BC, 4))
    for off in ranges:
        fv = struct.unpack_from("<f", raw, off)[0]
        uv = struct.unpack_from("<I", raw, off)[0]
        if mode == "nonzero" and uv == 0:
            continue
        if mode == "nonzero" and not is_sane_float(fv) and off not in tags:
            continue
        note = tags.get(off, "")
        fstr = f"{fv:13.5f}" if math.isfinite(fv) else f"{'NaN/Inf':>13}"
        lines.append(f"  +0x{off:03x}: {fstr}  (0x{uv:08x})  {note}")
    return "\n".join(lines)


def watch_slots(tr, only_slot=None):
    print("\x1b[2J\x1b[H", end="", flush=True)
    peaks = {}
    try:
        while True:
            blk = tr.read_block()
            if not blk:
                print("\n[!] Lost connection.")
                return
            lines = ["\x1b[H"]
            lines.append("Watching live SoftBody motion (Ctrl+C to stop)...")
            ok = lambda v: "OK" if v else "OFF"
            lines.append(f"Hooks: unc={ok(blk.uncensor_ok)} int={ok(blk.intensity_ok)} damp={ok(blk.damp_ok)} upd={ok(blk.update_hook_ok)} | "
                         f"A={blk.branch_a_hits} B={blk.branch_b_hits} C={blk.branch_c_hits} | L1={blk.detour_total_hits} | raw={blk.cur_damp_raw:.4f}\x1b[K")
            items = tr.active_slots(blk, show_all=False)
            if only_slot is not None:
                items = [(i, s) for i, s in items if i == only_slot]
            lines.append(f"\n{'Slot':>4} {'ID':>3} {'Region':<10} {'Branch':>6} {'HPS':>4} {'Scale':>7} {'Vel':>9} {'PkVel':>9} {'Disp':>9} {'PkDisp':>9} {'amp434':>8} {'lim32c':>8} {'Role':>6}\x1b[K")
            for i, s in items:
                pv, pd = peaks.get(i, (0.0, 0.0))
                pv, pd = max(pv, s.vel_mag), max(pd, s.disp_mag)
                peaks[i] = (pv, pd)
                gname = G1M_REGION_LABELS.get(s.region_id, f"Ext_{s.region_id}")
                lines.append(f"{i:4d} {s.region_id:3d} {gname:<10} {BRANCH_NAMES.get(s.branch,'?'):>6} {s.hits_per_sec:4d} "
                             f"{s.applied_scale*100:6.0f}% {s.vel_mag:9.5f} {pv:9.5f} {s.disp_mag:9.5f} {pd:9.5f} "
                             f"{s.tracked[19]:8.4f} {s.tracked[6]:8.4f} {ROLE_NAMES.get(s.role,'?'):>6}\x1b[K")
            lines.append("\x1b[J")
            sys.stdout.write("\n".join(lines))
            sys.stdout.flush()
            time.sleep(0.12)
    except KeyboardInterrupt:
        print("\nPeak motion summary:")
        for i, (pv, pd) in sorted(peaks.items()):
            print(f"  slot {i:2d}: peak_vel={pv:.5f}  peak_disp={pd:.5f}")


def step_mode(tr, pulse_pct=-200.0):
    blk = tr.read_block()
    if not blk:
        return
    items = tr.active_slots(blk, show_all=False)
    if not items:
        print("[!] No active SoftBody regions.")
        return
    pos = 0
    cur_pulse = pulse_pct
    print(f"\n--- STEP RADAR ({len(items)} active regions, pulse={cur_pulse:.0f}%) ---")
    print("Keys: ]/Enter/n next | [/p prev | - flip | 0=0% | =+400% | _=-200% | b=BREAST u=BUTT o=OTHER i=IGN a=AUTO | r=clear | q=quit")
    try:
        while True:
            slot_idx, s = items[pos]
            gname = G1M_REGION_LABELS.get(s.region_id, f"Ext_{s.region_id}")
            tr.send_cmd(CMD_CLEAR_SCALES)
            tr.send_cmd(CMD_SET_REGION_SCALE, arg_i=slot_idx, arg_f=cur_pulse)
            print(f"[{pos+1}/{len(items)}] slot={slot_idx} id={s.region_id} ({gname}) flags=0x{s.flags:08x} "
                  f"br={BRANCH_NAMES.get(s.branch,'?')} role={ROLE_NAMES.get(s.role,'?')} -> PULSE {cur_pulse:.0f}%", flush=True)
            ch = msvcrt.getwch().lower()
            if ch in ("]", "n", "\r"):
                pos = (pos + 1) % len(items)
            elif ch in ("[", "p"):
                pos = (pos - 1) % len(items)
            elif ch == "-":
                cur_pulse = -cur_pulse if cur_pulse != 0.0 else -200.0
            elif ch == "0":
                cur_pulse = 0.0
            elif ch in ("=", "+"):
                cur_pulse = 400.0
            elif ch == "_":
                cur_pulse = -200.0
            elif ch in ROLE_MAP:
                role = ROLE_MAP[ch]
                tr.send_cmd(CMD_SET_REGION_ROLE, arg_i=s.region_id, arg_i2=role)
                print(f"  -> Tagged id={s.region_id} as {ROLE_NAMES[role]}")
                blk2 = tr.read_block()
                if blk2:
                    items = tr.active_slots(blk2, show_all=False) or items
                    pos = min(pos, len(items) - 1)
            elif ch == "r":
                tr.send_cmd(CMD_CLEAR_SCALES)
                print("  -> Cleared overrides.")
            elif ch == "q":
                break
    finally:
        tr.send_cmd(CMD_CLEAR_SCALES)
        print("Restored all region scales.")


def scan_params_mode(tr, slot_idx, mult=3.0):
    s = tr.read_slot_meta(slot_idx)
    if not s:
        print(f"[!] Slot {slot_idx} is invalid or inactive.")
        return
    raw = tr.read_bytes(s.ptr, SOFT_STRUCT_SIZE)
    if not raw:
        return
    tags = load_offset_tags()
    cands = collect_candidates(raw, include_zero=False, scan_all=False)
    if not cands:
        print("[!] No candidate floats.")
        return
    print(f"\n--- PARAM SCANNER slot {slot_idx} ({len(cands)} floats, mult={mult}) ---")
    print("Keys: ]/Enter/n next | [/p prev | 0=zero | -=negate | m=mult | t=tag | r=restore | q=quit")
    pos = 0
    cur_mult = mult
    try:
        while True:
            tr.send_cmd(CMD_RESTORE_POKES)
            off, orig_v, name, grp = cands[pos]
            test_v = orig_v * cur_mult
            tr.send_cmd(CMD_POKE_FLOAT, arg_i=slot_idx, arg_u=off, arg_f=test_v)
            note = tags.get(off, name)
            print(f"[{pos+1:2d}/{len(cands)}] +0x{off:03x} [{grp:<5}] orig={orig_v:10.5f} -> test={test_v:10.5f} (x{cur_mult:g})  {note}", flush=True)
            ch = msvcrt.getwch().lower()
            if ch in ("]", "n", "\r"):
                pos = (pos + 1) % len(cands)
            elif ch in ("[", "p"):
                pos = (pos - 1) % len(cands)
            elif ch == "0":
                cur_mult = 0.0
            elif ch == "-":
                cur_mult = -cur_mult if cur_mult != 0.0 else -1.0
            elif ch == "m":
                tr.send_cmd(CMD_RESTORE_POKES)
                try:
                    cur_mult = float(input("  New multiplier: ").strip())
                except ValueError:
                    print("  [!] Invalid number.")
            elif ch == "t":
                tr.send_cmd(CMD_RESTORE_POKES)
                label = input(f"  Label for +0x{off:03x}: ").strip()
                if label:
                    save_offset_tag(off, label)
                    tags[off] = label
                    print(f"  -> Saved +0x{off:03x} = {label}")
            elif ch == "r":
                cur_mult = mult
                tr.send_cmd(CMD_RESTORE_POKES)
            elif ch == "q":
                break
    finally:
        tr.send_cmd(CMD_RESTORE_POKES)
        print("Restored all poked floats.")


def snap_cmd(tr, name, slot_idx=None):
    blk = tr.read_block()
    if not blk:
        return
    if slot_idx is None:
        items = tr.active_slots(blk, show_all=False)
        if not items:
            print("[!] No active slots.")
            return
        slot_idx = items[0][0]
    s = blk.slots[slot_idx]
    if not s.ptr:
        print(f"[!] Slot {slot_idx} empty.")
        return
    raw = tr.read_bytes(s.ptr, SOFT_STRUCT_SIZE)
    if not raw:
        return
    tr.snaps[name] = (slot_idx, s.ptr, raw)
    print(f"Saved snapshot '{name}' (slot {slot_idx}, ptr=0x{s.ptr:x}, {len(raw)} bytes).")


def diff_cmd(tr, n1, n2):
    if n1 not in tr.snaps or n2 not in tr.snaps:
        print(f"[!] Missing snapshot. Available: {list(tr.snaps.keys())}")
        return
    s1, p1, b1 = tr.snaps[n1]
    s2, p2, b2 = tr.snaps[n2]
    tags = load_offset_tags()
    print(f"Diff '{n1}' (slot {s1} @ 0x{p1:x}) vs '{n2}' (slot {s2} @ 0x{p2:x}):")
    cnt = 0
    for off in range(0, SOFT_STRUCT_SIZE, 4):
        u1 = struct.unpack_from("<I", b1, off)[0]
        u2 = struct.unpack_from("<I", b2, off)[0]
        if u1 == u2:
            continue
        f1 = struct.unpack_from("<f", b1, off)[0]
        f2 = struct.unpack_from("<f", b2, off)[0]
        note = tags.get(off, "")
        if math.isfinite(f1) and math.isfinite(f2) and abs(f1) < 1e6 and abs(f2) < 1e6:
            print(f"  +0x{off:03x}: {f1:12.5f} -> {f2:12.5f}  (delta {f2-f1:+.5f})  {note}")
        else:
            print(f"  +0x{off:03x}: 0x{u1:08x} -> 0x{u2:08x}  {note}")
        cnt += 1
    print(f"({cnt} changed dword(s))")


def sweep_cmd(tr, mode, start, end, step, delay_s=0.6, slot_idx=-1):
    if step == 0:
        print("[!] Step cannot be 0.")
        return
    if (end > start and step < 0) or (end < start and step > 0):
        step = -step
    print(f"Sweeping {mode}: {start} -> {end} (step {step}, delay {delay_s}s). Space/Ctrl+C stops.")
    val = start
    try:
        while (step > 0 and val <= end + 1e-6) or (step < 0 and val >= end - 1e-6):
            if check_abort_key():
                print(f"\n[paused at {val:.5f}]")
                break
            if mode == "int":
                tr.send_cmd(CMD_SET_INTENSITY_PCT, arg_f=val)
            elif mode == "dampraw":
                tr.send_cmd(CMD_SET_DAMP_RAW, arg_f=val)
            else:
                off = int(mode.split(":", 1)[1], 0)
                tr.send_cmd(CMD_POKE_FLOAT, arg_i=slot_idx, arg_u=off, arg_f=val)
            blk = tr.read_block()
            det = blk.detour_total_hits if blk else 0
            print(f"  {mode} = {val:10.5f}   (detour_hits={det})", flush=True)
            time.sleep(delay_s)
            val += step
    except KeyboardInterrupt:
        print(f"\n[stopped at {val:.5f}]")


def show_rules():
    if not os.path.exists(RULES_PATH):
        print(f"(No {RULES_PATH} yet.)")
        return
    with open(RULES_PATH, "r", encoding="utf-8", errors="ignore") as f:
        print(f.read().strip() or "(empty)")


def parse_wait_flag(args, default_ms=90):
    wait_ms = default_ms
    rest = []
    i = 0
    while i < len(args):
        if args[i] == "--wait" and i + 1 < len(args):
            wait_ms = int(args[i + 1])
            i += 2
        else:
            rest.append(args[i])
            i += 1
    return rest, wait_ms


def run_command(tr, line):
    parts = line.strip().split()
    if not parts:
        return True
    cmd = parts[0].lower()
    args = parts[1:]

    if cmd in ("q", "quit", "exit"):
        return False
    elif cmd in ("h", "help", "?"):
        print(__doc__)
    elif cmd == "status":
        blk = tr.read_block()
        if blk:
            print_status(blk)
    elif cmd == "list":
        print_list(tr, show_all=(len(args) > 0 and args[0].lower() == "all"))
    elif cmd == "watch":
        watch_slots(tr, int(args[0]) if args else None)
    elif cmd == "contacts":
        contacts_cmd(tr, int(args[0]) if args else None)
    elif cmd == "nodes":
        if not args:
            print("Usage: nodes <slot> [active|squish|all] [limit]")
        else:
            filt = args[1].lower() if len(args) >= 2 else "active"
            lim = int(args[2]) if len(args) >= 3 else 40
            nodes_cmd(tr, int(args[0]), filt, lim)
    elif cmd == "autoprobe":
        if not args:
            print("Usage: autoprobe <slot> [mult] [--zero] [--impulse] [--all] [--wait MS]")
        else:
            args2, wait_ms = parse_wait_flag(args)
            flags = {a.lower() for a in args2 if a.startswith("--")}
            pos = [a for a in args2 if not a.startswith("--")]
            slot = int(pos[0])
            mult = float(pos[1]) if len(pos) >= 2 else 2.5
            autoprobe_cmd(tr, slot, mult, "--zero" in flags, "--impulse" in flags, "--all" in flags, wait_ms)
    elif cmd == "bisect":
        if not args:
            print("Usage: bisect <slot> [mult] [--impulse] [--all] [--wait MS]")
        else:
            args2, wait_ms = parse_wait_flag(args)
            flags = {a.lower() for a in args2 if a.startswith("--")}
            pos = [a for a in args2 if not a.startswith("--")]
            slot = int(pos[0])
            mult = float(pos[1]) if len(pos) >= 2 else 2.5
            bisect_cmd(tr, slot, mult, "--impulse" in flags, "--all" in flags, wait_ms)
    elif cmd == "delta":
        if not args:
            print("Usage: delta <slot> [dur_s]")
        else:
            delta_cmd(tr, int(args[0]), float(args[1]) if len(args) >= 2 else 1.5)
    elif cmd == "bounce":
        if not args:
            print("Usage: bounce <slot> [vx vy vz] [dur_s]")
        else:
            slot = int(args[0])
            if len(args) >= 4:
                vx, vy, vz = float(args[1]), float(args[2]), float(args[3])
                dur = float(args[4]) if len(args) >= 5 else 1.5
            else:
                vx, vy, vz = 0.0, 0.5, 0.0
                dur = float(args[1]) if len(args) >= 2 else 1.5
            bounce_cmd(tr, slot, vx, vy, vz, dur)
    elif cmd == "record":
        if len(args) < 2:
            print("Usage: record <slot> <dur_s> [csv_name]")
        else:
            record_cmd(tr, int(args[0]), float(args[1]), args[2] if len(args) >= 3 else None)
    elif cmd == "compare":
        if len(args) < 2:
            print("Usage: compare <slot1> <slot2>")
        else:
            compare_cmd(tr, int(args[0]), int(args[1]))
    elif cmd == "savechar":
        if len(args) < 2:
            print("Usage: savechar <tag> <slot>")
        else:
            savechar_cmd(tr, args[0], int(args[1]))
    elif cmd == "diffchar":
        if len(args) < 2:
            print("Usage: diffchar <tag1> <tag2>")
        else:
            diffchar_cmd(args[0], args[1])
    elif cmd == "chars":
        chars_cmd()
    elif cmd == "inspect":
        if not args:
            print("Usage: inspect <slot> [all|nonzero|params]")
        else:
            mode = args[1].lower() if len(args) >= 2 else "nonzero"
            txt = format_inspect(tr, int(args[0]), mode)
            print(txt if txt else "[!] Slot invalid or empty.")
    elif cmd == "dump":
        if not args:
            print("Usage: dump <slot> [filename]")
        else:
            slot = int(args[0])
            fname = args[1] if len(args) >= 2 else f"phys_dump_slot{slot}.txt"
            outp = os.path.join(REDELBE_DIR, fname)
            txt = format_inspect(tr, slot, "all")
            if not txt:
                print("[!] Slot invalid or empty.")
            else:
                with open(outp, "w", encoding="utf-8") as f:
                    f.write(txt + "\n")
                print(f"Saved dump -> {outp}")
    elif cmd == "snap":
        if not args:
            print("Usage: snap <name> [slot]")
        else:
            snap_cmd(tr, args[0], int(args[1]) if len(args) >= 2 else None)
    elif cmd == "diff":
        if len(args) < 2:
            print("Usage: diff <name1> <name2>")
        else:
            diff_cmd(tr, args[0], args[1])
    elif cmd == "scanparams":
        if not args:
            print("Usage: scanparams <slot> [mult]")
        else:
            scan_params_mode(tr, int(args[0]), float(args[1]) if len(args) >= 2 else 3.0)
    elif cmd == "step":
        step_mode(tr, float(args[0]) if args else -200.0)
    elif cmd == "tag":
        if len(args) < 2 or args[1].lower() not in ROLE_MAP:
            print("Usage: tag <region_id> <breast|butt|other|ignore|auto>")
        else:
            rid = int(args[0])
            role = ROLE_MAP[args[1].lower()]
            tr.send_cmd(CMD_SET_REGION_ROLE, arg_i=rid, arg_i2=role)
            print(f"Tagged region id={rid} ({G1M_REGION_LABELS.get(rid,'Ext')}) -> {ROLE_NAMES[role]}")
    elif cmd == "tagoff":
        if len(args) < 2:
            print("Usage: tagoff <hex_off> <label>")
        else:
            off = int(args[0], 0)
            label = " ".join(args[1:])
            save_offset_tag(off, label)
            print(f"Tagged +0x{off:03x} -> {label}")
    elif cmd == "rules":
        show_rules()
    elif cmd in ("int", "intensity"):
        if not args:
            print("Usage: int <pct>")
        else:
            v = float(args[0])
            tr.send_cmd(CMD_SET_INTENSITY_PCT, arg_f=v)
            print(f"SOFT Loop 1 scale set to {v:.2f}%")
    elif cmd == "damp":
        if not args:
            print("Usage: damp <pct>")
        else:
            v = float(args[0])
            tr.send_cmd(CMD_SET_DAMP_PCT, arg_f=v)
            blk = tr.read_block()
            if blk:
                print(f"Damping set to {v:.2f}% -> raw={blk.cur_damp_raw:.5f}")
    elif cmd == "dampraw":
        if not args:
            print("Usage: dampraw <float>")
        else:
            v = float(args[0])
            if v >= 1.0:
                print(f"[!] Warning: raw retention {v:.4f} >= 1.0 can diverge!")
            tr.send_cmd(CMD_SET_DAMP_RAW, arg_f=v)
            print(f"Raw retention set to {v:.5f}")
    elif cmd == "scale":
        if len(args) < 2:
            print("Usage: scale <slot> <pct>")
        else:
            tr.send_cmd(CMD_SET_REGION_SCALE, arg_i=int(args[0]), arg_f=float(args[1]))
            print(f"Slot {args[0]} overridden to {args[1]}%")
    elif cmd == "clearscales":
        tr.send_cmd(CMD_CLEAR_SCALES)
        print("Cleared per-slot overrides.")
    elif cmd == "poke":
        if len(args) < 3:
            print("Usage: poke <slot|all> <hex_offset> <float>")
        else:
            slot = -1 if args[0].lower() == "all" else int(args[0])
            off = int(args[1], 0)
            val = float(args[2])
            tr.send_cmd(CMD_POKE_FLOAT, arg_i=slot, arg_u=off, arg_f=val)
            print(f"Poked float slot={args[0]} +0x{off:03x} = {val}")
    elif cmd == "pokew":
        if len(args) < 3:
            print("Usage: pokew <slot|all> <hex_offset> <hex_u32>")
        else:
            slot = -1 if args[0].lower() == "all" else int(args[0])
            off = int(args[1], 0)
            uval = int(args[2], 0) & 0xFFFFFFFF
            sval = struct.unpack("<i", struct.pack("<I", uval))[0]
            tr.send_cmd(CMD_POKE_U32, arg_i=slot, arg_u=off, arg_i2=sval)
            print(f"Poked u32 slot={args[0]} +0x{off:03x} = 0x{uval:08x}")
    elif cmd == "restore":
        tr.send_cmd(CMD_RESTORE_POKES)
        print("Restored all poked values & per-slot overrides.")
    elif cmd == "sweep":
        if len(args) < 4:
            print("Usage: sweep <int|dampraw|off:0xHEX> <start> <end> <step> [delay_s] [slot]")
        else:
            m = args[0].lower()
            if m.startswith("int"):
                m = "int"
            elif m != "dampraw" and not m.startswith("off:"):
                print("Mode must be int, dampraw, or off:0xHEX")
                return True
            delay = float(args[4]) if len(args) >= 5 else 0.6
            slot = int(args[5]) if len(args) >= 6 else -1
            sweep_cmd(tr, m, float(args[1]), float(args[2]), float(args[3]), delay, slot)
    elif cmd == "breasts":
        if not args:
            print("Usage: breasts <0|1>")
        else:
            tr.send_cmd(CMD_SET_BREASTS_ONLY, arg_i=int(args[0]))
            print(f"breasts_only = {bool(int(args[0]))}")
    elif cmd == "uncensor":
        if not args:
            print("Usage: uncensor <0|1>")
        else:
            tr.send_cmd(CMD_SET_UNCENSOR, arg_i=int(args[0]))
            print(f"uncensor_loli_blow = {bool(int(args[0]))}")
    elif cmd == "save":
        tr.send_cmd(CMD_SAVE_INI)
        print("Saved settings to REDELBE/REDELBE.ini")
    elif cmd == "reload":
        tr.send_cmd(CMD_RELOAD_RULES)
        print("Reloaded REDELBE/physics_rules.ini")
    elif cmd == "reset":
        tr.send_cmd(CMD_RESET_STATS)
        print("Reset stats and cleared stale slots.")
    else:
        print(f"Unknown command: {cmd} (type 'help')")
    return True


def main():
    tr = PhysicsTracer()
    if not tr.connect():
        sys.exit(1)
    interactive = len(sys.argv) <= 1
    try:
        if not interactive:
            run_command(tr, " ".join(sys.argv[1:]))
            return
        print("Physics Tracer v3 ready. Try: list | contacts | autoprobe <slot> --impulse | bisect <slot> | bounce <slot> | delta <slot> | compare <s> <s> | help")
        while True:
            try:
                line = input("phys> ")
            except EOFError:
                break
            if not run_command(tr, line):
                break
    finally:
        # Only auto-restore on interactive exit; one-shot commands (int/poke/etc.) persist.
        if interactive:
            tr.send_cmd(CMD_CLEAR_SCALES, wait_ms=100)
            tr.send_cmd(CMD_RESTORE_POKES, wait_ms=100)
        tr.close()


if __name__ == "__main__":
    main()
