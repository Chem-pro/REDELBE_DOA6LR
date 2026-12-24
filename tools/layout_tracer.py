"""
Zero-overhead external Layout Tracer for DOA6LR.exe.
Runs completely outside the game process (ReadProcessMemory / 1-byte WriteProcessMemory),
so there is zero FPS impact, zero mutex contention, and zero ImGui polling.

Features:
  - Screen snapshots & diffs (`snap main`, `snap css`, `diff main css`)
  - Single-step radar (`step`, `step diff main css`) -> `]` / `[` hides 1 hash at a time
  - Binary search bisect (`bisect`, `bisect diff main css`) -> finds culprit in log2(N) steps
  - Auto-resolves hash -> readable name from REDELBE/hash_names.txt and REDELBE/redelbe_log*.txt
  - Saves labeled lists (`keep`, `hide`, `black`) to REDELBE/hud_lists.ini
"""

import ctypes
import ctypes.wintypes as wt
import json
import msvcrt
import os
import re
import struct
import sys
from collections import defaultdict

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
HASH_NAMES_PATH = os.path.join(REDELBE_DIR, "hash_names.txt")
SNAPS_PATH = os.path.join(REDELBE_DIR, "layout_snaps.json")
HUD_LISTS_PATH = os.path.join(REDELBE_DIR, "hud_lists.ini")
PLAYOUT_OBJ_RVA = 0x5E0B8B8

PROCESS_VM_READ = 0x0010
PROCESS_VM_WRITE = 0x0020
PROCESS_VM_OPERATION = 0x0008
PROCESS_QUERY_INFORMATION = 0x0400
TH32CS_SNAPPROCESS = 0x00000002
TH32CS_SNAPMODULE = 0x00000008
TH32CS_SNAPMODULE32 = 0x00000010

KNOWN_NAMES = {
    0xa509d3c4: "sys_b3b_a509d3c4",
    0xd006f918: "sys_b3b_d006f918",
    0xf82f8728: "sys_b3b_f82f8728",
    0xb6873be6: "tutorial_message",
    0x5adeac41: "tutorial_qte",
    0x950e531c: "skill_info",
    0x93afd90e: "battle_hud_93afd90e",
    0xc904ccf2: "battle_hud_c904ccf2",
    0xaaf4fcbf: "battle_hud_aaf4fcbf",
    0xd0805c2d: "stage_select_thumbs",
    0xe452d7df: "layout_e452d7df",
}


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD),
        ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
        ("pcPriClassBase", ctypes.c_long), ("dwFlags", wt.DWORD),
        ("szExeFile", wt.WCHAR * 260),
    ]


class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
        ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
        ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD),
        ("hModule", wt.HMODULE), ("szModule", wt.WCHAR * 256), ("szExePath", wt.WCHAR * 260),
    ]


k32 = ctypes.WinDLL("kernel32", use_last_error=True)


def katana_hash(s: str) -> int:
    b = s.encode("latin-1", "ignore")[:512]
    if not b:
        return 0
    acc = ctypes.c_int8(b[0]).value
    mult = 1
    for byte in b:
        if byte == 0:
            break
        mult = (mult * 31) & 0xFFFFFFFF
        signed_b = byte - 256 if byte >= 128 else byte
        acc = (acc + signed_b * mult) & 0xFFFFFFFF
    return acc


def find_pid(name="DOA6LR.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32W()
    pe.dwSize = ctypes.sizeof(pe)
    ok = k32.Process32FirstW(snap, ctypes.byref(pe))
    while ok:
        if pe.szExeFile.lower() == name.lower():
            k32.CloseHandle(snap)
            return pe.th32ProcessID
        ok = k32.Process32NextW(snap, ctypes.byref(pe))
    k32.CloseHandle(snap)
    return 0


def get_mod_base(pid, name="DOA6LR.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    me = MODULEENTRY32W()
    me.dwSize = ctypes.sizeof(me)
    ok = k32.Module32FirstW(snap, ctypes.byref(me))
    while ok:
        if me.szModule.lower() == name.lower():
            b = me.modBaseAddr
            k32.CloseHandle(snap)
            return b
        ok = k32.Module32NextW(snap, ctypes.byref(me))
    k32.CloseHandle(snap)
    return 0


class GameConn:
    def __init__(self):
        self.pid = 0
        self.base = 0
        self.handle = None
        self.saved_vis = {}  # addr -> original byte value (0 or 1)

    def ensure(self):
        if self.handle:
            code = wt.DWORD(0)
            if k32.GetExitCodeProcess(self.handle, ctypes.byref(code)) and code.value == 259:
                return True
            self.close()
        pid = find_pid()
        if not pid:
            print("DOA6LR.exe is not running.", flush=True)
            return False
        base = get_mod_base(pid)
        h = k32.OpenProcess(
            PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
            False, pid,
        )
        if not h:
            print(f"OpenProcess failed (err={ctypes.get_last_error()}).", flush=True)
            return False
        self.pid, self.base, self.handle = pid, base, h
        print(f"Connected to DOA6LR.exe PID={pid} base=0x{base:X}", flush=True)
        return True

    def close(self):
        if self.handle:
            k32.CloseHandle(self.handle)
        self.handle = None
        self.pid = 0
        self.base = 0

    def rpm(self, addr, sz):
        buf = ctypes.create_string_buffer(sz)
        rd = ctypes.c_size_t(0)
        if k32.ReadProcessMemory(self.handle, ctypes.c_void_p(addr), buf, sz, ctypes.byref(rd)) and rd.value == sz:
            return buf.raw
        return None

    def ru64(self, addr):
        b = self.rpm(addr, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    def wu8(self, addr, val):
        data = bytes([val & 0xFF])
        wr = ctypes.c_size_t(0)
        return bool(k32.WriteProcessMemory(self.handle, ctypes.c_void_p(addr), data, 1, ctypes.byref(wr)) and wr.value == 1)

    def read_nodes(self):
        if not self.ensure():
            return []
        lo = self.ru64(self.base + PLAYOUT_OBJ_RVA)
        if not lo:
            print("playout_object is null (game still loading?).", flush=True)
            return []
        nodes = []

        map_head = self.ru64(lo + 0x38)
        if map_head:
            cur = self.ru64(map_head)
            seen = set()
            while cur and cur != map_head and cur not in seen and len(seen) < 4096:
                seen.add(cur)
                b = self.rpm(cur, 0x40)
                if not b:
                    break
                if b[0x39] <= 1:
                    nodes.append({
                        "hash": struct.unpack_from("<I", b, 0x10)[0],
                        "z": struct.unpack_from("<I", b, 0x30)[0],
                        "active": b[0x38],
                        "vis": b[0x39],
                        "paused": b[0x3a],
                        "sys": b[0x3b],
                        "src": "M",
                        "vis_addr": cur + 0x39,
                    })
                cur = struct.unpack_from("<Q", b, 0)[0]

        tree_head = self.ru64(lo + 0x70)
        if tree_head:
            root = self.ru64(tree_head + 0x08)
            stk = [root]
            seen = set()
            while stk and len(seen) < 4096:
                node = stk.pop()
                if not node or node == tree_head or node in seen:
                    continue
                seen.add(node)
                b = self.rpm(node, 0x50)
                if not b or b[0x19] != 0:
                    continue
                if b[0x49] <= 1:
                    nodes.append({
                        "hash": struct.unpack_from("<I", b, 0x20)[0],
                        "z": struct.unpack_from("<I", b, 0x40)[0],
                        "active": b[0x48],
                        "vis": b[0x49],
                        "paused": b[0x4a],
                        "sys": b[0x4b],
                        "src": "T",
                        "vis_addr": node + 0x49,
                    })
                left, _, right = struct.unpack_from("<QQQ", b, 0)
                if right and right != tree_head:
                    stk.append(right)
                if left and left != tree_head:
                    stk.append(left)
        return nodes

    def set_hashes_visible(self, hashes, visible):
        nodes = self.read_nodes()
        target = set(hashes)
        changed = 0
        for n in nodes:
            if n["hash"] not in target or n["active"] == 0:
                continue
            addr = n["vis_addr"]
            if not visible:
                if addr not in self.saved_vis:
                    self.saved_vis[addr] = n["vis"]
                if n["vis"] != 0 and self.wu8(addr, 0):
                    changed += 1
            else:
                orig = self.saved_vis.pop(addr, 1)
                if n["vis"] != orig and self.wu8(addr, orig):
                    changed += 1
        return changed

    def restore_all(self):
        restored = 0
        for addr, orig in list(self.saved_vis.items()):
            if self.wu8(addr, orig):
                restored += 1
        self.saved_vis.clear()
        if hasattr(self, "saved_pane_flags"):
            for addr, orig_u32 in list(self.saved_pane_flags.items()):
                data = struct.pack("<I", orig_u32)
                wr = ctypes.c_size_t(0)
                if k32.WriteProcessMemory(self.handle, ctypes.c_void_p(addr), data, 4, ctypes.byref(wr)) and wr.value == 4:
                    restored += 1
            self.saved_pane_flags.clear()
        return restored

    def wu32(self, addr, val):
        data = struct.pack("<I", val & 0xFFFFFFFF)
        wr = ctypes.c_size_t(0)
        return bool(k32.WriteProcessMemory(self.handle, ctypes.c_void_p(addr), data, 4, ctypes.byref(wr)) and wr.value == 4)

    def read_panes(self, layout_hash):
        if not self.ensure():
            return []
        lo = self.ru64(self.base + PLAYOUT_OBJ_RVA)
        if not lo:
            return []
        map_head = self.ru64(lo + 0x38)
        obj = 0
        if map_head:
            cur = self.ru64(map_head)
            seen = set()
            while cur and cur != map_head and cur not in seen and len(seen) < 4096:
                seen.add(cur)
                b = self.rpm(cur, 0x40)
                if not b:
                    break
                if struct.unpack_from("<I", b, 0x10)[0] == layout_hash:
                    obj = struct.unpack_from("<Q", b, 0x18)[0]
                    break
                cur = struct.unpack_from("<Q", b, 0)[0]
        if not obj:
            print(f"Layout 0x{layout_hash:08x} not found in map.", flush=True)
            return []
        o20 = self.ru64(obj + 0x20)
        p10 = self.ru64(o20 + 0x10) if o20 else 0
        if not p10:
            return []
        cnt_b = self.rpm(p10 + 0x9a, 2)
        if not cnt_b:
            return []
        cnt = struct.unpack("<H", cnt_b)[0]
        node = self.ru64(p10 + 0x28)
        panes = []
        for idx in range(min(cnt, 1024)):
            if not node:
                break
            nb = self.rpm(node, 0x18)
            if not nb:
                break
            nxt = struct.unpack_from("<Q", nb, 0x08)[0]
            pane = struct.unpack_from("<Q", nb, 0x10)[0]
            pb = self.rpm(pane, 0x114) if pane else None
            if pb:
                vt = struct.unpack_from("<Q", pb, 0)[0]
                f104 = struct.unpack_from("<I", pb, 0x104)[0]
                w10e = struct.unpack_from("<H", pb, 0x10e)[0]
                panes.append({
                    "idx": idx,
                    "pane": pane,
                    "vt_rva": (vt - self.base) if self.base <= vt < self.base + 0x6000000 else vt,
                    "f104": f104,
                    "f104_addr": pane + 0x104,
                    "hidden": bool(f104 & 0x40),
                    "w10e": w10e,
                })
            node = nxt
        return panes

    def set_panes_hidden(self, layout_hash, indices, hidden):
        if not hasattr(self, "saved_pane_flags"):
            self.saved_pane_flags = {}
        panes = self.read_panes(layout_hash)
        target = set(indices)
        changed = 0
        for p in panes:
            if p["idx"] not in target:
                continue
            addr = p["f104_addr"]
            if hidden:
                if addr not in self.saved_pane_flags:
                    self.saved_pane_flags[addr] = p["f104"]
                new_val = p["f104"] | 0x40
                if new_val != p["f104"] and self.wu32(addr, new_val):
                    changed += 1
            else:
                orig = self.saved_pane_flags.pop(addr, p["f104"] & ~0x40)
                if orig != p["f104"] and self.wu32(addr, orig):
                    changed += 1
        return changed


def group_nodes(nodes, active_only=True, visible_only=True):
    groups = {}
    for n in nodes:
        if active_only and not n["active"]:
            continue
        if visible_only and not n["vis"]:
            continue
        h = n["hash"]
        g = groups.get(h)
        if g is None:
            groups[h] = {
                "hash": h,
                "z": n["z"],
                "count": 1,
                "srcs": {n["src"]},
                "active": bool(n["active"]),
                "visible": bool(n["vis"]),
                "paused": bool(n["paused"]),
                "sys": bool(n["sys"]),
            }
        else:
            g["count"] += 1
            if n["z"] < g["z"]:
                g["z"] = n["z"]
            g["srcs"].add(n["src"])
            g["active"] |= bool(n["active"])
            g["visible"] |= bool(n["vis"])
            g["paused"] |= bool(n["paused"])
            g["sys"] |= bool(n["sys"])
    rows = list(groups.values())
    rows.sort(key=lambda r: (not r["active"], r["z"], r["hash"]))
    return rows


def load_names():
    names = dict(KNOWN_NAMES)
    if os.path.exists(HASH_NAMES_PATH):
        with open(HASH_NAMES_PATH, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                m = re.match(r"^(0x[0-9a-fA-F]+)\s+(.+)$", line)
                if m:
                    names[int(m.group(1), 16)] = m.group(2).strip()
    for log_name in ("redelbe_log.prev.txt", "redelbe_log.txt"):
        p = os.path.join(REDELBE_DIR, log_name)
        if not os.path.exists(p):
            continue
        with open(p, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                m = re.search(r"HASH (0x[0-9a-fA-F]{8}), \"([^\"]+)\"", line)
                if m:
                    names[int(m.group(1), 16)] = m.group(2)
    return names


def save_names(names):
    os.makedirs(REDELBE_DIR, exist_ok=True)
    with open(HASH_NAMES_PATH, "w", encoding="utf-8") as f:
        f.write("# DOA6LR KatanaHash -> Name dictionary (auto-updated by layout_tracer.py)\n")
        for h in sorted(names):
            f.write(f"0x{h:08x} {names[h]}\n")


def load_snaps():
    if os.path.exists(SNAPS_PATH):
        with open(SNAPS_PATH, "r", encoding="utf-8") as f:
            return json.load(f)
    return {}


def save_snaps(snaps):
    os.makedirs(REDELBE_DIR, exist_ok=True)
    with open(SNAPS_PATH, "w", encoding="utf-8") as f:
        json.dump(snaps, f, indent=2)


def load_tags():
    tags = {"keep": set(), "hide": set(), "black": set(), "panes_hide": defaultdict(set)}
    if not os.path.exists(HUD_LISTS_PATH):
        return tags
    sec = None
    with open(HUD_LISTS_PATH, "r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            s = line.split("#", 1)[0].strip()
            if not s:
                continue
            if s.startswith("[") and s.endswith("]"):
                sec = s[1:-1].strip().lower()
                continue
            if sec == "panes_hide" and ":" in s:
                a, b = s.split(":", 1)
                try:
                    tags["panes_hide"][int(a.strip(), 0)].add(int(b.strip(), 0))
                except ValueError:
                    pass
            elif sec in ("keep", "hide", "black"):
                try:
                    tags[sec].add(int(s.split("=")[0].strip(), 0))
                except ValueError:
                    pass
    return tags


def save_tags(tags, names):
    os.makedirs(REDELBE_DIR, exist_ok=True)
    with open(HUD_LISTS_PATH, "w", encoding="utf-8") as f:
        f.write("# Generated by tools/layout_tracer.py\n")
        for sec in ("keep", "black", "hide"):
            f.write(f"\n[{sec}]\n")
            for h in sorted(tags[sec]):
                nm = names.get(h, "")
                f.write(f"0x{h:08x}" + (f"  # {nm}" if nm else "") + "\n")
        f.write("\n[panes_hide]\n")
        for lh in sorted(tags["panes_hide"]):
            for pi in sorted(tags["panes_hide"][lh]):
                nm = names.get(lh, "")
                f.write(f"0x{lh:08x}:{pi}" + (f"  # {nm}" if nm else "") + "\n")
    print(f"Saved tags -> {HUD_LISTS_PATH}", flush=True)


def fmt_row(idx, r, names, tags):
    h = r["hash"]
    src = "".join(sorted(r["srcs"]))
    flags = f"{'A' if r['active'] else '-'}{'V' if r['visible'] else '-'}{'P' if r['paused'] else '-'}{'S' if r['sys'] else '-'}"
    t = []
    if h in tags["keep"]:
        t.append("KEEP")
    if h in tags["black"]:
        t.append("BLACK")
    if h in tags["hide"]:
        t.append("HIDE")
    tstr = ",".join(t)
    nm = names.get(h, "")
    return f"[{idx:2d}] 0x{h:08x}  z=0x{r['z']:04x}  n={r['count']:2d}  {src:2s}  {flags}  {tstr:6s} {nm}"


def parse_target(tok, last_rows):
    if tok.isdigit() and int(tok) < len(last_rows):
        return last_rows[int(tok)]["hash"]
    return int(tok, 0)


def get_key():
    ch = msvcrt.getwch()
    if ch in ("\x00", "\xe0"):
        ext = msvcrt.getwch()
        if ext == "K":
            return "["
        if ext == "M":
            return "]"
        return ""
    return ch


def run_step(conn, candidates, names, tags):
    if not candidates:
        print("No candidate hashes.", flush=True)
        return
    print(f"\n--- STEP MODE ({len(candidates)} hashes) ---", flush=True)
    print("Keys: ]/Enter/n = next | [/p = prev | k = KEEP | h = HIDE | b = BLACK | r = restore | q = quit\n", flush=True)
    idx = 0
    while True:
        conn.restore_all()
        cur = candidates[idx]
        ch = conn.set_hashes_visible([cur["hash"]], False)
        print(f"HIDDEN ({idx+1}/{len(candidates)}, wrote {ch} byte(s)): {fmt_row(idx, cur, names, tags)}", flush=True)
        while True:
            key = get_key().lower()
            if key in ("]", "n", "\r", "\n"):
                idx = (idx + 1) % len(candidates)
                break
            if key in ("[", "p"):
                idx = (idx - 1) % len(candidates)
                break
            if key == "k":
                tags["keep"].add(cur["hash"]); tags["hide"].discard(cur["hash"]); tags["black"].discard(cur["hash"])
                print(f"  -> marked KEEP: 0x{cur['hash']:08x}", flush=True)
            elif key == "h":
                tags["hide"].add(cur["hash"]); tags["keep"].discard(cur["hash"]); tags["black"].discard(cur["hash"])
                print(f"  -> marked HIDE: 0x{cur['hash']:08x}", flush=True)
            elif key == "b":
                tags["black"].add(cur["hash"]); tags["keep"].discard(cur["hash"])
                print(f"  -> marked BLACK: 0x{cur['hash']:08x}", flush=True)
            elif key == "r":
                conn.restore_all()
                print("  -> restored all temporarily hidden bytes.", flush=True)
            elif key == "q":
                conn.restore_all()
                save_tags(tags, names)
                return


def run_bisect(conn, candidates, names, tags):
    pool = list(candidates)
    if not pool:
        print("No candidate hashes.", flush=True)
        return
    print(f"\n--- BISECT MODE ({len(pool)} hashes) ---", flush=True)
    print("Hides half the pool. Answer: y = effect happened (black/vanished) | n = normal | r = restore & exit | q = quit\n", flush=True)
    while len(pool) > 1:
        mid = len(pool) // 2
        half = pool[:mid]
        other = pool[mid:]
        conn.restore_all()
        conn.set_hashes_visible([r["hash"] for r in half], False)
        print(f"Pool={len(pool)} | HIDING {len(half)} hashes: " + ", ".join(f"0x{r['hash']:08x}" for r in half[:6]) + ("..." if len(half) > 6 else ""), flush=True)
        ans = input("Did the effect happen (black screen / target disappeared)? [y/n/s=hide other/r/q]: ").strip().lower()
        if ans == "y":
            pool = half
        elif ans == "n":
            pool = other
        elif ans == "s":
            conn.restore_all()
            conn.set_hashes_visible([r["hash"] for r in other], False)
            ans2 = input(f"Now hiding OTHER {len(other)} hashes. Did effect happen? [y/n/q]: ").strip().lower()
            if ans2 == "y":
                pool = other
            elif ans2 == "n":
                print("Effect requires combining BOTH halves! Stopping bisect.", flush=True)
                conn.restore_all()
                return
            else:
                conn.restore_all()
                return
        elif ans in ("r", "q"):
            conn.restore_all()
            return
    conn.restore_all()
    if pool:
        win = pool[0]
        print(f"\nFOUND CULPRIT: {fmt_row(0, win, names, tags)}", flush=True)
        tag = input("Mark as [k]eep / [h]ide / [b]lack / [enter]=skip: ").strip().lower()
        if tag == "k":
            tags["keep"].add(win["hash"])
        elif tag == "h":
            tags["hide"].add(win["hash"])
        elif tag == "b":
            tags["black"].add(win["hash"])
        save_tags(tags, names)


def run_step_panes(conn, layout_hash, panes, tags, names, start=0):
    if not panes:
        print("No panes found.", flush=True)
        return
    print(f"\n--- STEP PANES 0x{layout_hash:08x} ({len(panes)} panes) ---", flush=True)
    print("Keys: ]/Enter/n = next | [/p = prev | h = MARK HIDE | u = UNMARK | r = restore | q = quit\n", flush=True)
    idx = max(0, min(start, len(panes) - 1))
    while True:
        conn.restore_all()
        p = panes[idx]
        ch = conn.set_panes_hidden(layout_hash, [p["idx"]], True)
        mk = " [MARKED_HIDE]" if p["idx"] in tags["panes_hide"][layout_hash] else ""
        print(f"HIDDEN PANE ({p['idx']}/{len(panes)-1}, wrote {ch}): vt=0x{p['vt_rva']:X} f104=0x{p['f104']:x} w10e={p['w10e']}{mk}", flush=True)
        while True:
            key = get_key().lower()
            if key in ("]", "n", "\r", "\n"):
                idx = (idx + 1) % len(panes)
                break
            if key in ("[", "p"):
                idx = (idx - 1) % len(panes)
                break
            if key == "h":
                tags["panes_hide"][layout_hash].add(p["idx"])
                print(f"  -> marked pane HIDE: 0x{layout_hash:08x}:{p['idx']}", flush=True)
            elif key == "u":
                tags["panes_hide"][layout_hash].discard(p["idx"])
                print(f"  -> unmarked pane: 0x{layout_hash:08x}:{p['idx']}", flush=True)
            elif key == "r":
                conn.restore_all()
                print("  -> restored panes.", flush=True)
            elif key == "q":
                conn.restore_all()
                save_tags(tags, names)
                return


def run_bisect_panes(conn, layout_hash, panes, tags, names):
    pool = [p for p in panes if not p["hidden"]]
    if not pool:
        print("No visible panes to bisect.", flush=True)
        return
    print(f"\n--- BISECT PANES 0x{layout_hash:08x} ({len(pool)} visible panes) ---", flush=True)
    while len(pool) > 1:
        mid = len(pool) // 2
        half, other = pool[:mid], pool[mid:]
        conn.restore_all()
        conn.set_panes_hidden(layout_hash, [p["idx"] for p in half], True)
        print(f"Pool={len(pool)} | HIDING {len(half)} pane(s): idx {half[0]['idx']}..{half[-1]['idx']}", flush=True)
        ans = input("Did the target UI/model disappear? [y/n/s=hide other/r/q]: ").strip().lower()
        if ans == "y":
            pool = half
        elif ans == "n":
            pool = other
        elif ans == "s":
            conn.restore_all()
            conn.set_panes_hidden(layout_hash, [p["idx"] for p in other], True)
            ans2 = input(f"Now hiding OTHER {len(other)} pane(s). Did it disappear? [y/n/q]: ").strip().lower()
            if ans2 == "y":
                pool = other
            else:
                conn.restore_all()
                return
        else:
            conn.restore_all()
            return
    conn.restore_all()
    if pool:
        win = pool[0]
        print(f"\nFOUND PANE: 0x{layout_hash:08x}:{win['idx']} vt=0x{win['vt_rva']:X} f104=0x{win['f104']:x}", flush=True)
        ans = input("Mark this pane as HIDE in hud_lists.ini? [y/n]: ").strip().lower()
        if ans == "y":
            tags["panes_hide"][layout_hash].add(win["idx"])
            save_tags(tags, names)


def print_help():
    print("""Commands:
  active                      List active (b38=1) layouts sorted by Z
  all                         List all loaded layouts (including idle)
  snap <name>                 Save current active+visible layouts (e.g. snap main, snap css)
  snaps                       List saved snapshots
  diff <a> <b>                Show hashes added in <b> vs <a>
  step                        Single-step hide active hashes (skip KEEP)
  step diff <a> <b>           Single-step hide ONLY hashes added in <b> vs <a>
  bisect                      Binary-search active hashes (skip KEEP)
  bisect diff <a> <b>         Binary-search ONLY hashes added in <b> vs <a>
  panes <hash>                List all child panes inside a layout (e.g. panes 0xbbf9987c)
  steppanes <hash> [start]    Single-step hide panes inside a layout (bit 0x40 at +0x104)
  bisectpanes <hash>          Binary-search visible panes inside a layout (~7 steps for 106!)
  hidepane <hash> <i1> [i2..] Hide specific pane index(es)
  showpane <hash> <i1> [i2..] Show specific pane index(es)
  markpane <hash> <i1> [i2..] Save pane index(es) to [panes_hide] in hud_lists.ini
  hide <idx|0xhex...>         Hide one or more hashes
  show <idx|0xhex...>         Show one or more hashes
  keep <idx|0xhex>            Mark hash as KEEP (never hide)
  markhide <idx|0xhex>        Mark hash as HIDE (HUD)
  markblack <idx|0xhex>       Mark hash as BLACK (causes black screen / bg cutout)
  restore                     Restore every byte/pane modified by this session
  names                       Reload hash_names.txt + redelbe_log*.txt
  save                        Write REDELBE/hud_lists.ini
  quit                        Restore modified bytes, save hud_lists.ini, exit
""")


def resolve_diff_rows(snaps, a, b, live_rows):
    if a not in snaps or b not in snaps:
        print(f"Missing snapshot '{a}' or '{b}'. Available: {list(snaps.keys())}", flush=True)
        return None
    sa = {int(x, 16) for x in snaps[a]["hashes"]}
    sb = {int(x, 16) for x in snaps[b]["hashes"]}
    added = sb - sa
    by_h = {r["hash"]: r for r in live_rows}
    out = []
    for h in sorted(added):
        if h in by_h:
            out.append(by_h[h])
        else:
            meta = snaps[b]["meta"].get(f"0x{h:08x}", {})
            out.append({
                "hash": h, "z": meta.get("z", 0), "count": meta.get("count", 1),
                "srcs": set(meta.get("srcs", ["?"])), "active": True,
                "visible": True, "paused": False, "sys": False,
            })
    out.sort(key=lambda r: (r["z"], r["hash"]))
    return out


def main():
    conn = GameConn()
    names = load_names()
    save_names(names)
    snaps = load_snaps()
    tags = load_tags()
    last_rows = []

    print(f"DOA6LR External Layout Tracer | names={len(names)} | snaps={list(snaps.keys())}")
    print("Type 'help' for commands.\n", flush=True)

    # One-shot CLI mode support: e.g. `python layout_tracer.py active`
    if len(sys.argv) > 1:
        cmd = sys.argv[1].lower()
        if cmd == "active":
            rows = group_nodes(conn.read_nodes(), active_only=True)
            for i, r in enumerate(rows):
                print(fmt_row(i, r, names, tags))
            conn.close()
            return

    try:
        while True:
            try:
                raw = input("tracer> ").strip()
            except EOFError:
                break
            if not raw:
                continue
            parts = raw.split()
            cmd = parts[0].lower()

            if cmd in ("quit", "exit", "q"):
                break
            elif cmd == "help":
                print_help()
            elif cmd in ("active", "all"):
                rows = group_nodes(conn.read_nodes(), active_only=(cmd == "active"), visible_only=False)
                last_rows = rows
                print(f"--- {cmd.upper()} ({len(rows)} unique hashes) ---", flush=True)
                for i, r in enumerate(rows):
                    print(fmt_row(i, r, names, tags))
            elif cmd == "snap" and len(parts) >= 2:
                label = parts[1]
                rows = group_nodes(conn.read_nodes(), active_only=True, visible_only=True)
                last_rows = rows
                snaps[label] = {
                    "hashes": [f"0x{r['hash']:08x}" for r in rows],
                    "meta": {
                        f"0x{r['hash']:08x}": {"z": r["z"], "count": r["count"], "srcs": sorted(r["srcs"])}
                        for r in rows
                    },
                }
                save_snaps(snaps)
                print(f"Saved snapshot '{label}' ({len(rows)} active hashes) -> {SNAPS_PATH}", flush=True)
            elif cmd == "snaps":
                for k, v in snaps.items():
                    print(f"  {k}: {len(v['hashes'])} hashes")
            elif cmd == "diff" and len(parts) >= 3:
                live = group_nodes(conn.read_nodes(), active_only=True) if conn.ensure() else []
                rows = resolve_diff_rows(snaps, parts[1], parts[2], live)
                if rows is not None:
                    last_rows = rows
                    print(f"--- ADDED in '{parts[2]}' vs '{parts[1]}' ({len(rows)} hashes) ---", flush=True)
                    for i, r in enumerate(rows):
                        print(fmt_row(i, r, names, tags))
            elif cmd == "step":
                live = group_nodes(conn.read_nodes(), active_only=True)
                if len(parts) >= 4 and parts[1].lower() == "diff":
                    cands = resolve_diff_rows(snaps, parts[2], parts[3], live) or []
                else:
                    cands = live
                cands = [r for r in cands if r["hash"] not in tags["keep"]]
                run_step(conn, cands, names, tags)
            elif cmd == "bisect":
                live = group_nodes(conn.read_nodes(), active_only=True)
                if len(parts) >= 4 and parts[1].lower() == "diff":
                    cands = resolve_diff_rows(snaps, parts[2], parts[3], live) or []
                else:
                    cands = live
                cands = [r for r in cands if r["hash"] not in tags["keep"]]
                run_bisect(conn, cands, names, tags)
            elif cmd == "panes" and len(parts) >= 2:
                lh = parse_target(parts[1], last_rows)
                panes = conn.read_panes(lh)
                print(f"--- PANES of 0x{lh:08x} ({len(panes)}) ---", flush=True)
                for p in panes:
                    mk = " [MARKED_HIDE]" if p["idx"] in tags["panes_hide"][lh] else ""
                    print(f"  [{p['idx']:3d}] {'HID' if p['hidden'] else 'VIS'}  vt=0x{p['vt_rva']:X}  f104=0x{p['f104']:x}  w10e={p['w10e']}{mk}")
            elif cmd == "steppanes" and len(parts) >= 2:
                lh = parse_target(parts[1], last_rows)
                st = int(parts[2]) if len(parts) >= 3 and parts[2].isdigit() else 0
                run_step_panes(conn, lh, conn.read_panes(lh), tags, names, st)
            elif cmd == "bisectpanes" and len(parts) >= 2:
                lh = parse_target(parts[1], last_rows)
                run_bisect_panes(conn, lh, conn.read_panes(lh), tags, names)
            elif cmd == "hidepane" and len(parts) >= 3:
                lh = parse_target(parts[1], last_rows)
                idxs = [int(t) for t in parts[2:]]
                n = conn.set_panes_hidden(lh, idxs, True)
                print(f"Hid {len(idxs)} pane(s) in 0x{lh:08x} (wrote {n})", flush=True)
            elif cmd == "showpane" and len(parts) >= 3:
                lh = parse_target(parts[1], last_rows)
                idxs = [int(t) for t in parts[2:]]
                n = conn.set_panes_hidden(lh, idxs, False)
                print(f"Shown {len(idxs)} pane(s) in 0x{lh:08x} (wrote {n})", flush=True)
            elif cmd == "markpane" and len(parts) >= 3:
                lh = parse_target(parts[1], last_rows)
                for t in parts[2:]:
                    tags["panes_hide"][lh].add(int(t))
                save_tags(tags, names)
            elif cmd == "hide" and len(parts) >= 2:
                hs = [parse_target(t, last_rows) for t in parts[1:]]
                n = conn.set_hashes_visible(hs, False)
                print(f"Hid {len(hs)} hash(es) ({n} active byte(s))", flush=True)
            elif cmd == "show" and len(parts) >= 2:
                hs = [parse_target(t, last_rows) for t in parts[1:]]
                n = conn.set_hashes_visible(hs, True)
                print(f"Shown {len(hs)} hash(es) ({n} active byte(s))", flush=True)
            elif cmd == "keep" and len(parts) >= 2:
                h = parse_target(parts[1], last_rows)
                tags["keep"].add(h); tags["hide"].discard(h); tags["black"].discard(h)
                print(f"Marked KEEP: 0x{h:08x}", flush=True)
            elif cmd == "markhide" and len(parts) >= 2:
                h = parse_target(parts[1], last_rows)
                tags["hide"].add(h); tags["keep"].discard(h); tags["black"].discard(h)
                print(f"Marked HIDE: 0x{h:08x}", flush=True)
            elif cmd == "markblack" and len(parts) >= 2:
                h = parse_target(parts[1], last_rows)
                tags["black"].add(h); tags["keep"].discard(h)
                print(f"Marked BLACK: 0x{h:08x}", flush=True)
            elif cmd == "restore":
                n = conn.restore_all()
                print(f"Restored {n} byte(s).", flush=True)
            elif cmd == "names":
                names = load_names()
                save_names(names)
                print(f"Loaded {len(names)} hash names.", flush=True)
            elif cmd == "save":
                save_tags(tags, names)
            else:
                print("Unknown command. Type 'help'.", flush=True)
    finally:
        n = conn.restore_all()
        if n:
            print(f"Restored {n} modified byte(s) on exit.", flush=True)
        save_tags(tags, names)
        conn.close()


if __name__ == "__main__":
    main()
