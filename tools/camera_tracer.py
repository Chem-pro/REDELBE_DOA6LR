"""
Live external Camera Tracer for DOA6LR.exe (companion to layout_tracer.py).
Connects directly to REDELBE's in-process camera_tool IPC block (written to
REDELBE/cam_ipc.txt) using ReadProcessMemory / WriteProcessMemory.

Zero game restarts, zero FPS overhead, instant camera identification!

Commands:
  list [all]             - Show active cameras (or all cached slots)
  watch [idx]            - Live readout of camera(s) (Ctrl+C to stop)
  step                   - Single-step radar: `]`/`[` nudges 1 camera at a time!
                           Mark [m]=MAIN, [b]=BG, [i]=IGNORE, [r]=restore, [q]=quit
  use <idx|auto>         - Switch FreeCam target camera slot live
  on / off               - Enable / disable FreeCam live
  lock <0|1>             - Toggle Lock Base Camera
  reset                  - Reset FreeCam offsets to default
  recapture              - Re-capture baseline pose
  yaw/pitch/roll/zoom/fov <val> - Adjust FreeCam live (auto-enables FreeCam)
  pan <x> <y> <z>        - Set pan offsets live
  mark <idx> <main|bg|ignore|auto> - Save caller_rva role to REDELBE/cam_rules.ini
  rules                  - Show saved REDELBE/cam_rules.ini rules
  q / quit               - Exit tracer (restores any active nudge)
"""

import ctypes
import ctypes.wintypes as wt
import math
import msvcrt
import os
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
IPC_TXT_PATH = os.path.join(REDELBE_DIR, "cam_ipc.txt")
RULES_PATH = os.path.join(REDELBE_DIR, "cam_rules.ini")
DUMP_PATH = os.path.join(REDELBE_DIR, "cam_dump.txt")

PROCESS_VM_READ = 0x0010
PROCESS_VM_WRITE = 0x0020
PROCESS_VM_OPERATION = 0x0008
PROCESS_QUERY_INFORMATION = 0x0400

CMD_SET_ENABLED = 1
CMD_SET_SLOT = 2
CMD_SET_OFFSETS = 3
CMD_RESET = 4
CMD_NUDGE_SLOT = 5
CMD_STOP_NUDGE = 6
CMD_SET_LOCK_BASE = 7
CMD_RECAPTURE = 8
CMD_RELOAD_RULES = 9

ROLE_NAMES = {0: "-", 1: "MAIN", 2: "BG", 3: "IGN"}
ROLE_MAP = {"auto": 0, "main": 1, "bg": 2, "background": 2, "ignore": 3, "ign": 3, "skip": 3}

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.GetTickCount64.restype = ctypes.c_uint64
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.OpenProcess.restype = wt.HANDLE
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.ReadProcessMemory.restype = wt.BOOL
k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.WriteProcessMemory.restype = wt.BOOL


class CamIpcSlot(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("ptr", ctypes.c_uint64),
        ("caller_rva", ctypes.c_uint64),
        ("total_hits", ctypes.c_uint64),
        ("last_seen_ms", ctypes.c_uint64),
        ("hits_per_sec", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("from_view_only", ctypes.c_uint32),
        ("active_flag", ctypes.c_uint32),
        ("eye", ctypes.c_float * 3),
        ("at", ctypes.c_float * 3),
        ("up", ctypes.c_float * 3),
        ("fov_deg", ctypes.c_float),
        ("aspect", ctypes.c_float),
        ("near_clip", ctypes.c_float),
        ("far_clip", ctypes.c_float),
        ("roll_deg", ctypes.c_float),
        ("role", ctypes.c_uint32),
        ("pad", ctypes.c_uint32),
    ]


class CamIpcBlock(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("magic", ctypes.c_char * 8),
        ("version", ctypes.c_uint32),
        ("slot_count", ctypes.c_uint32),
        ("seq", ctypes.c_uint32),
        ("hook_update_ok", ctypes.c_uint32),
        ("hook_view_ok", ctypes.c_uint32),
        ("pad0", ctypes.c_uint32),
        ("hook_update_rva", ctypes.c_uint64),
        ("hook_view_rva", ctypes.c_uint64),
        ("active_cam_ptr", ctypes.c_uint64),
        ("auto_cam_idx", ctypes.c_int32),
        ("enabled", ctypes.c_uint32),
        ("lock_base", ctypes.c_uint32),
        ("selected_slot", ctypes.c_int32),
        ("cmd_seq", ctypes.c_uint32),
        ("cmd_ack", ctypes.c_uint32),
        ("cmd_type", ctypes.c_uint32),
        ("cmd_arg_i", ctypes.c_int32),
        ("cmd_yaw_deg", ctypes.c_float),
        ("cmd_pitch_deg", ctypes.c_float),
        ("cmd_roll_deg", ctypes.c_float),
        ("cmd_zoom_scale", ctypes.c_float),
        ("cmd_zoom_offset", ctypes.c_float),
        ("cmd_pan_x", ctypes.c_float),
        ("cmd_pan_y", ctypes.c_float),
        ("cmd_pan_z", ctypes.c_float),
        ("cmd_override_fov", ctypes.c_uint32),
        ("cmd_fov_deg", ctypes.c_float),
        ("cur_yaw_deg", ctypes.c_float),
        ("cur_pitch_deg", ctypes.c_float),
        ("cur_roll_deg", ctypes.c_float),
        ("cur_zoom_scale", ctypes.c_float),
        ("cur_zoom_offset", ctypes.c_float),
        ("cur_pan_x", ctypes.c_float),
        ("cur_pan_y", ctypes.c_float),
        ("cur_pan_z", ctypes.c_float),
        ("cur_override_fov", ctypes.c_uint32),
        ("cur_fov_deg", ctypes.c_float),
        ("cur_base_dist", ctypes.c_float),
        ("nudge_slot", ctypes.c_int32),
        ("nudge_yaw_deg", ctypes.c_float),
        ("nudge_zoom_scale", ctypes.c_float),
        ("nudge_fov_add_deg", ctypes.c_float),
        ("slots", CamIpcSlot * 16),
    ]


class CamConn:
    def __init__(self):
        self.h = None
        self.pid = 0
        self.addr = 0

    def close(self):
        if self.h:
            k32.CloseHandle(self.h)
            self.h = None

    def connect(self):
        if not os.path.exists(IPC_TXT_PATH):
            return False, f"Missing {IPC_TXT_PATH} — launch DOA6LR with updated dinput8.dll first."
        pid, addr = 0, 0
        with open(IPC_TXT_PATH, "r", encoding="utf-8", errors="ignore") as f:
            for ln in f:
                ln = ln.strip()
                if ln.startswith("pid="):
                    pid = int(ln.split("=", 1)[1], 0)
                elif ln.startswith("addr="):
                    addr = int(ln.split("=", 1)[1], 0)
        if not pid or not addr:
            return False, "Invalid cam_ipc.txt contents."
        h = k32.OpenProcess(
            PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
            False, pid
        )
        if not h:
            return False, f"OpenProcess({pid}) failed (err={ctypes.get_last_error()}). Is DOA6LR running?"
        self.close()
        self.h = h
        self.pid = pid
        self.addr = addr
        blk = self.read()
        if not blk or blk.magic != b"DCAMTRC1":
            return False, "IPC magic mismatch (stale cam_ipc.txt?)."
        return True, f"Connected to DOA6LR.exe PID={pid} IPC=0x{addr:x}"

    def read(self):
        if not self.h:
            return None
        blk = CamIpcBlock()
        n = ctypes.c_size_t(0)
        if not k32.ReadProcessMemory(self.h, ctypes.c_void_p(self.addr), ctypes.byref(blk), ctypes.sizeof(blk), ctypes.byref(n)):
            return None
        return blk

    def _write_field(self, field_name, value_obj):
        off = getattr(CamIpcBlock, field_name).offset
        n = ctypes.c_size_t(0)
        k32.WriteProcessMemory(
            self.h, ctypes.c_void_p(self.addr + off),
            ctypes.byref(value_obj), ctypes.sizeof(value_obj), ctypes.byref(n)
        )

    def send_cmd(self, cmd_type, arg_i=0, yaw=0.0, pitch=0.0, roll=0.0,
                 zoom_scale=1.0, zoom_offset=0.0, pan_x=0.0, pan_y=0.0, pan_z=0.0,
                 override_fov=0, fov_deg=20.0):
        blk = self.read()
        if not blk:
            return False
        self._write_field("cmd_type", ctypes.c_uint32(cmd_type))
        self._write_field("cmd_arg_i", ctypes.c_int32(arg_i))
        self._write_field("cmd_yaw_deg", ctypes.c_float(yaw))
        self._write_field("cmd_pitch_deg", ctypes.c_float(pitch))
        self._write_field("cmd_roll_deg", ctypes.c_float(roll))
        self._write_field("cmd_zoom_scale", ctypes.c_float(zoom_scale))
        self._write_field("cmd_zoom_offset", ctypes.c_float(zoom_offset))
        self._write_field("cmd_pan_x", ctypes.c_float(pan_x))
        self._write_field("cmd_pan_y", ctypes.c_float(pan_y))
        self._write_field("cmd_pan_z", ctypes.c_float(pan_z))
        self._write_field("cmd_override_fov", ctypes.c_uint32(1 if override_fov else 0))
        self._write_field("cmd_fov_deg", ctypes.c_float(fov_deg))
        new_seq = (blk.cmd_seq + 1) & 0xFFFFFFFF
        if new_seq == blk.cmd_ack:
            new_seq = (new_seq + 1) & 0xFFFFFFFF
        self._write_field("cmd_seq", ctypes.c_uint32(new_seq))
        return True


def load_rules():
    roles = {}
    if not os.path.exists(RULES_PATH):
        return roles
    sec = ""
    with open(RULES_PATH, "r", encoding="utf-8", errors="ignore") as f:
        for ln in f:
            t = ln.strip()
            if not t or t[0] in ";#":
                continue
            if t.startswith("[") and t.endswith("]"):
                sec = t[1:-1].strip().lower()
                continue
            if sec != "roles" or "=" not in t:
                continue
            k, v = t.split("=", 1)
            try:
                rva = int(k.strip(), 0)
            except ValueError:
                continue
            v = v.strip().lower()
            if v in ("main", "bg", "ignore"):
                roles[rva] = v
    return roles


def save_rule(rva, role_str):
    roles = load_rules()
    if role_str == "auto":
        roles.pop(rva, None)
    else:
        roles[rva] = role_str
    os.makedirs(REDELBE_DIR, exist_ok=True)
    with open(RULES_PATH, "w", encoding="utf-8") as f:
        f.write("; Managed by tools/camera_tracer.py — reloaded by DOA6LR dinput8.dll\n")
        f.write("[Roles]\n")
        for k in sorted(roles.keys()):
            f.write(f"0x{k:x} = {roles[k]}\n")
    return roles


def slot_dist(s):
    dx = s.at[0] - s.eye[0]
    dy = s.at[1] - s.eye[1]
    dz = s.at[2] - s.eye[2]
    return math.sqrt(dx * dx + dy * dy + dz * dz)


def print_cameras(blk, show_all=False):
    now_ms = k32.GetTickCount64()
    print(
        f"FreeCam={'ON' if blk.enabled else 'OFF'} | Target={'Auto' if blk.selected_slot < 0 else f'#{blk.selected_slot}'} "
        f"(auto=#{blk.auto_cam_idx}) | LockBase={blk.lock_base} | dist={blk.cur_base_dist:.1f} | "
        f"upd={blk.hook_update_ok} view={blk.hook_view_ok}"
    )
    print(
        f"{'Idx':>3} {'Role':4} {'Caller':>10} {'Rate':>6} {'Flg':>4} {'Asp':>6} {'FOV':>5} "
        f"{'Dist':>8} {'Eye (x, y, z)':>28} {'Age':>7}"
    )
    shown = 0
    for i in range(16):
        s = blk.slots[i]
        if not s.active_flag or not s.ptr:
            continue
        age = max(0, now_ms - s.last_seen_ms)
        if not show_all and age > 3000:
            continue
        tag = "*" if i == blk.auto_cam_idx else " "
        role = ROLE_NAMES.get(s.role, "-")
        kind = "O" if (s.flags & 1) else "P"
        rz = "R" if (s.flags & 2) else "-"
        age_s = f"{age}ms" if age < 10000 else f"{age/1000:.0f}s"
        eye_s = f"({s.eye[0]:.1f},{s.eye[1]:.1f},{s.eye[2]:.1f})"
        print(
            f"{i:2d}{tag} {role:4} 0x{s.caller_rva:08x} {s.hits_per_sec:4d}/s {kind}{rz} "
            f"{s.aspect:6.3f} {s.fov_deg:5.1f} {slot_dist(s):8.1f} {eye_s:>28} {age_s:>7}"
        )
        shown += 1
    if shown == 0:
        print("  (no active cameras in last 3s — try `list all`)")


def run_step_mode(conn):
    blk = conn.read()
    if not blk:
        print("Not connected.")
        return
    now_ms = k32.GetTickCount64()
    cands = []
    for i in range(16):
        s = blk.slots[i]
        if s.active_flag and s.ptr and max(0, now_ms - s.last_seen_ms) <= 3000:
            cands.append(i)
    if not cands:
        print("No active cameras seen in last 3s.")
        return
    # Sort by hits_per_sec descending so the real camera is right near index 0!
    cands.sort(key=lambda i: blk.slots[i].hits_per_sec, reverse=True)
    if blk.enabled:
        conn.send_cmd(CMD_SET_ENABLED, arg_i=0)
        time.sleep(0.08)

    pos = 0
    print("\n--- CAMERA STEP RADAR ---")
    print("Keys: ]/Enter/n = next | [/p = prev | m = mark MAIN | b = mark BG | i = mark IGNORE | r = restore | q = quit")
    print("Each step zooms one camera to 0.55x + yaw +28 deg so the affected viewport pops immediately.\n")

    def apply_cur():
        idx = cands[pos]
        s = conn.read().slots[idx]
        conn.send_cmd(CMD_NUDGE_SLOT, arg_i=idx, yaw=28.0, zoom_scale=0.55, fov_deg=0.0)
        print(
            f"NUDGING ({pos+1}/{len(cands)}): Cam #{idx} caller=0x{s.caller_rva:08x} "
            f"{s.hits_per_sec}/s asp={s.aspect:.3f} fov={s.fov_deg:.1f} dist={slot_dist(s):.1f} "
            f"eye=({s.eye[0]:.1f},{s.eye[1]:.1f},{s.eye[2]:.1f})"
        )

    apply_cur()
    try:
        while True:
            ch = msvcrt.getch()
            if ch in (b"\x00", b"\xe0"):
                msvcrt.getch()
                continue
            k = ch.decode("ascii", "ignore").lower()
            if k in ("]", "\r", "\n", "n"):
                pos = (pos + 1) % len(cands)
                apply_cur()
            elif k in ("[", "p"):
                pos = (pos - 1) % len(cands)
                apply_cur()
            elif k == "r":
                conn.send_cmd(CMD_STOP_NUDGE)
                print("  -> restored")
            elif k in ("m", "b", "i"):
                role_s = {"m": "main", "b": "bg", "i": "ignore"}[k]
                idx = cands[pos]
                rva = conn.read().slots[idx].caller_rva
                save_rule(rva, role_s)
                conn.send_cmd(CMD_RELOAD_RULES)
                print(f"  -> Saved 0x{rva:x} = {role_s} in cam_rules.ini (reloaded live!)")
                if role_s == "main":
                    conn.send_cmd(CMD_SET_SLOT, arg_i=idx)
                    print(f"  -> Active target switched to Cam #{idx}")
            elif k == "q":
                break
    finally:
        conn.send_cmd(CMD_STOP_NUDGE)
        print("Exited step mode (nudge restored).")


def main():
    conn = CamConn()
    ok, msg = conn.connect()
    print(msg)
    if not ok:
        if os.path.exists(DUMP_PATH):
            print("\nOffline cam_dump.txt preview:")
            with open(DUMP_PATH, "r", encoding="utf-8", errors="ignore") as f:
                print(f.read())
        return

    print("Type 'help' for commands, 'list' to view active cameras, 'step' to identify cameras live.")
    blk = conn.read()
    if blk:
        print_cameras(blk)

    while True:
        try:
            raw = input("\ncam> ").strip()
        except (EOFError, KeyboardInterrupt):
            break
        if not raw:
            continue
        parts = raw.split()
        cmd = parts[0].lower()

        if cmd in ("q", "quit", "exit"):
            conn.send_cmd(CMD_STOP_NUDGE)
            break
        elif cmd == "help":
            print(__doc__)
        elif cmd == "reconnect":
            ok, msg = conn.connect()
            print(msg)
        elif cmd == "list":
            blk = conn.read()
            if blk:
                print_cameras(blk, show_all=(len(parts) > 1 and parts[1].lower() == "all"))
        elif cmd == "step":
            run_step_mode(conn)
        elif cmd == "watch":
            target = int(parts[1]) if len(parts) > 1 else -1
            print("Watching (Ctrl+C to stop)...")
            try:
                while True:
                    blk = conn.read()
                    if not blk:
                        break
                    idx = target if target >= 0 else blk.auto_cam_idx
                    if 0 <= idx < 16:
                        s = blk.slots[idx]
                        print(
                            f"\rCam #{idx} 0x{s.caller_rva:08x} {s.hits_per_sec:3d}/s "
                            f"eye=({s.eye[0]:7.2f},{s.eye[1]:7.2f},{s.eye[2]:7.2f}) "
                            f"at=({s.at[0]:7.2f},{s.at[1]:7.2f},{s.at[2]:7.2f}) "
                            f"fov={s.fov_deg:5.1f} dist={slot_dist(s):7.1f}   ",
                            end="", flush=True
                        )
                    time.sleep(0.1)
            except KeyboardInterrupt:
                print()
        elif cmd == "on":
            conn.send_cmd(CMD_SET_ENABLED, arg_i=1)
            print("FreeCam ON")
        elif cmd == "off":
            conn.send_cmd(CMD_STOP_NUDGE)
            conn.send_cmd(CMD_SET_ENABLED, arg_i=0)
            print("FreeCam OFF (restored)")
        elif cmd == "reset":
            conn.send_cmd(CMD_RESET)
            print("Offsets reset")
        elif cmd == "recapture":
            conn.send_cmd(CMD_RECAPTURE)
            print("Base pose re-captured")
        elif cmd == "lock" and len(parts) > 1:
            v = 1 if parts[1] not in ("0", "false", "off") else 0
            conn.send_cmd(CMD_SET_LOCK_BASE, arg_i=v)
            print(f"LockBase = {v}")
        elif cmd == "use" and len(parts) > 1:
            idx = -1 if parts[1].lower() == "auto" else int(parts[1])
            conn.send_cmd(CMD_SET_SLOT, arg_i=idx)
            print(f"Target slot -> {'Auto' if idx < 0 else f'#{idx}'}")
        elif cmd in ("yaw", "pitch", "roll", "zoom", "zoff", "fov") and len(parts) > 1:
            blk = conn.read()
            if not blk:
                continue
            val = float(parts[1])
            if not blk.enabled:
                conn.send_cmd(CMD_SET_ENABLED, arg_i=1)
                time.sleep(0.05)
            yaw, pitch, roll = blk.cur_yaw_deg, blk.cur_pitch_deg, blk.cur_roll_deg
            zs, zo = blk.cur_zoom_scale, blk.cur_zoom_offset
            px, py, pz = blk.cur_pan_x, blk.cur_pan_y, blk.cur_pan_z
            ovf, fov = blk.cur_override_fov, blk.cur_fov_deg
            if cmd == "yaw": yaw = val
            elif cmd == "pitch": pitch = val
            elif cmd == "roll": roll = val
            elif cmd == "zoom": zs = val
            elif cmd == "zoff": zo = val
            elif cmd == "fov": ovf, fov = 1, val
            conn.send_cmd(CMD_SET_OFFSETS, yaw=yaw, pitch=pitch, roll=roll,
                          zoom_scale=zs, zoom_offset=zo, pan_x=px, pan_y=py, pan_z=pz,
                          override_fov=ovf, fov_deg=fov)
            print(f"Set {cmd} = {val}")
        elif cmd == "pan" and len(parts) == 4:
            blk = conn.read()
            if not blk:
                continue
            if not blk.enabled:
                conn.send_cmd(CMD_SET_ENABLED, arg_i=1)
                time.sleep(0.05)
            px, py, pz = float(parts[1]), float(parts[2]), float(parts[3])
            conn.send_cmd(CMD_SET_OFFSETS, yaw=blk.cur_yaw_deg, pitch=blk.cur_pitch_deg, roll=blk.cur_roll_deg,
                          zoom_scale=blk.cur_zoom_scale, zoom_offset=blk.cur_zoom_offset,
                          pan_x=px, pan_y=py, pan_z=pz,
                          override_fov=blk.cur_override_fov, fov_deg=blk.cur_fov_deg)
            print(f"Set pan = ({px}, {py}, {pz})")
        elif cmd == "mark" and len(parts) == 3:
            idx = int(parts[1])
            role_s = parts[2].lower()
            if role_s not in ROLE_MAP:
                print("Role must be main|bg|ignore|auto")
                continue
            norm = ROLE_NAMES[ROLE_MAP[role_s]].lower() if ROLE_MAP[role_s] in (1, 2, 3) else "auto"
            if norm == "ign":
                norm = "ignore"
            blk = conn.read()
            if blk and 0 <= idx < 16 and blk.slots[idx].active_flag:
                rva = blk.slots[idx].caller_rva
                save_rule(rva, norm)
                conn.send_cmd(CMD_RELOAD_RULES)
                print(f"Saved 0x{rva:x} = {norm} -> {RULES_PATH} (reloaded!)")
        elif cmd == "rules":
            rules = load_rules()
            if not rules:
                print("(no rules saved yet)")
            for rva, role in sorted(rules.items()):
                print(f"  0x{rva:08x} = {role}")
        else:
            print("Unknown command. Type 'help'.")

    conn.close()


if __name__ == "__main__":
    main()
