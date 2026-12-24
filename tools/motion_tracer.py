"""
Offline + Live Motion / Animation Tracer for DOA6LR.exe (companion to layout_tracer.py & camera_tracer.py).

Offline mode (game closed or running):
  Parses fdata_package/root.rdb -> CE1CommonResource.motor.kidssingletondb.kidsobjdb (0x285CB0C3)
  + KissakiViewer CSV dicts + REDELBE/motion_names.txt to resolve EVERY SequentialPlayer (0x11A85121):
    - oid (SequentialPlayer hash passed to ModelDisplayMgr::SetMotion)
    - ActionID (prop 0x7fb88531 / 0x05d92acc -> runtime slot+0x140!)
    - kind: B=BODY (0x34f2ec8b), F=FACE (0x7bdd07f3 BlendPlayer), N=NONE
    - g1a file hash (0x1927f731) & name, fdata package, has_cam (0xadc35ba3)
    - numeric ActionID collision detection (e.g. TIN00001_TIN id=1 colliding with TIN_FACIAL_001_DAMAGE_A id=1)

Live mode (read-only ReadProcessMemory on DOA6LR.exe, zero FPS overhead):
  Reads ModelDisplayMgr (RVA 0x5E0FFD8), slot 0/1 (stride 0x2D8 at mgr+0x98):
    - act_id (+0x130), sub_id (+0x134), tmp_id (+0x138), tmp_sub_id (+0x13C), action_num (+0x140)
    - slot+0x00 -> entry -> obj_58 (+0x58), obj_60 (+0x60), obj_68 (+0x68)
    - FULL mp->obj_58 binary-search table (+0x60 values, +0x68 sorted ActionIDs, +0x70 count, +0x40 hashes, +0x0C count)
    - FULL res_mgr+0x2E8 B-tree walk (no 1024-node cap!) using saved res_mgr pointer from
      REDELBE/motion_res_mgr.txt (written lazily by REDELBE when menu/slot is active, if present)

Usage examples:
  python tools/motion_tracer.py db stats
  python tools/motion_tracer.py db char TIN [body|face|all]
  python tools/motion_tracer.py db id 1
  python tools/motion_tracer.py db find CHRSEL
  python tools/motion_tracer.py db export
  python tools/motion_tracer.py pm stats
  python tools/motion_tracer.py pm char TIN [cat]
  python tools/motion_tracer.py pm export [path]
  python tools/motion_tracer.py pm live
  python tools/motion_tracer.py live status
  python tools/motion_tracer.py live obj58 [0|1]
  python tools/motion_tracer.py live tree [0|1] [filter]
  python tools/motion_tracer.py live watch [0|1]
  python tools/motion_tracer.py live dump [0|1]
  python tools/motion_tracer.py                  (interactive prompt)
"""

import collections
import ctypes
import ctypes.wintypes as wt
import os
import re
import struct
import sys
import time
import zlib

GAME_DIR = r"G:\SteamLibrary\steamapps\common\Dead or Alive 6 Last Round"
FDATA_DIR = os.path.join(GAME_DIR, "fdata_package")
ARCHIVE_00_PATH = os.path.join(GAME_DIR, "archive", "archive_00.lnk")
REDELBE_DIR = os.path.join(GAME_DIR, "REDELBE")
MOTION_NAMES_PATH = os.path.join(REDELBE_DIR, "motion_names.txt")
MOTION_DB_PATH = os.path.join(REDELBE_DIR, "motion_db.txt")
MOVE_COMBOS_PATH = os.path.join(REDELBE_DIR, "move_combos.txt")
MOTION_DUMP_PATH = os.path.join(REDELBE_DIR, "motion_live_dump.txt")
RES_MGR_PATH = os.path.join(REDELBE_DIR, "motion_res_mgr.txt")
KISSAKIVIEWER_RES = r"G:\3D-Work\Games\DOA\DOA6\DOA6LR\Tools\KissakiViewer\res"

MODEL_DISPLAY_MGR_RVA = 0x5E0FFD8
PHOTOMODE_MGR_RVA = 0x5E63390
FIGHTER_MAP_RVA = 0x5EAE768

CAT_NAMES = {
    1: "Strikes",
    2: "Back",
    3: "Throws",
    4: "Holds",
    5: "Ground",
    6: "Special",
    10: "Fatal",
}

CHAR_FALLBACKS = {
    "PHF": ("PHF", "MPP", "KAS", "CMN"),
    "RID": ("RID", "ARD", "CMN"),
    "SRD": ("SRD", "ARD", "CMN"),
    "MPP": ("MPP", "PHF", "KAS", "CMN"),
}
MOTOR_SINGLETON_DB_FID = 0x285CB0C3
TYPE_SEQ_PLAYER = 0x11A85121
TYPE_G1A_MODEL = 0x34F2EC8B
TYPE_BLEND_PLAYER = 0x7BDD07F3
TYPE_DOPE_CAMERA = 0xADC35BA3
PROP_ACTION_ID = 0x7FB88531
PROP_FLAG = 0x05D92ACC
PROP_ANIM_ARR = 0x9E1E3953
PROP_DOPE_ARR = 0xE1773A02
PROP_G1A_HASH = 0x1927F731
PROP_DST_ANIM = 0x9EEDC1E1

SLOT_BASE_OFF = 0x98
SLOT_STRIDE = 0x2D8

PROCESS_VM_READ = 0x0010
PROCESS_QUERY_INFORMATION = 0x0400
TH32CS_SNAPPROCESS = 0x00000002
TH32CS_SNAPMODULE = 0x00000008
TH32CS_SNAPMODULE32 = 0x00000010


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
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.OpenProcess.restype = wt.HANDLE
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.ReadProcessMemory.restype = wt.BOOL


# ---------------------------------------------------------------------------
# Offline RDB / KODB parser
# ---------------------------------------------------------------------------
def _load_rdx(path):
    m = {}
    with open(path, "rb") as f:
        d = f.read()
    for i in range(0, len(d) - 7, 8):
        fid, _u02, h = struct.unpack_from("<HHI", d, i)
        m[fid] = h
    return m


def _extract_zlibext(blk):
    esz, comp, uncomp = struct.unpack_from("<QQQ", blk, 8)
    payload = blk[esz - comp : esz]
    if comp == uncomp:
        return payload
    out = bytearray()
    p = 0
    while p + 10 <= len(payload):
        csz = struct.unpack_from("<H", payload, p)[0]
        if csz == 0 or p + 10 + csz > len(payload):
            break
        out.extend(zlib.decompress(payload[p + 10 : p + 10 + csz]))
        p += 10 + csz
        if len(out) >= uncomp:
            break
    return bytes(out)


def _load_rdb_entries(rdb_name="root"):
    rdx = _load_rdx(os.path.join(FDATA_DIR, rdb_name + ".rdx"))
    out = {}
    with open(os.path.join(FDATA_DIR, rdb_name + ".rdb"), "rb") as f:
        _sig, _ver, hsz, _plat, nfiles, _namedb, _path = struct.unpack("<4s4sIIII8s", f.read(0x20))
        f.seek(hsz)
        for _ in range(nfiles):
            pos = f.tell()
            if pos & 3:
                pos = (pos + 3) & ~3
                f.seek(pos)
            e = f.read(0x30)
            if len(e) < 0x30:
                break
            _esig, _ever, esz, csz, _u14, fsz, _etype, fid, tid, flags = struct.unpack("<4s4sQIIQIIII", e)
            f.seek(pos + esz - csz)
            ef, off, fullsz, fdata_id, _u0c = struct.unpack("<HIIHB", f.read(csz))
            out[fid] = (ef, off, fullsz, rdx.get(fdata_id), fsz, tid, flags)
            f.seek(pos + esz)
    return out


def _extract_entry(root, fid):
    ef, off, fullsz, pkg, _fsz, _tid, _flags = root[fid]
    if ef == 0x0C01:
        with open(os.path.join(FDATA_DIR, "data", f"0x{fid:08x}.file"), "rb") as g:
            blk = g.read()
    else:
        with open(os.path.join(FDATA_DIR, f"0x{pkg:08x}.fdata"), "rb") as g:
            g.seek(off)
            blk = g.read(fullsz)
    return _extract_zlibext(blk)


def _parse_kodb(data):
    hdr_sz = struct.unpack_from("<I", data, 8)[0]
    off = hdr_sz
    objs = {}
    n = len(data)
    unit_sizes = (1, 1, 2, 2, 4, 4, 8, 8, 4, 1, 16, 0, 8, 12)
    while off + 0x14 <= n:
        magic = data[off : off + 4]
        if magic not in (b"IDOK", b"RDOK"):
            break
        sz, oid, typ = struct.unpack_from("<III", data, off + 8)
        if magic == b"IDOK":
            pc = struct.unpack_from("<I", data, off + 0x14)[0]
            props = {}
            vp = off + 0x18 + pc * 12
            for i in range(pc):
                pt, ac, ph = struct.unpack_from("<III", data, off + 0x18 + i * 12)
                unit = unit_sizes[pt] if pt < 14 else 0
                raw = data[vp : vp + unit * ac]
                props[ph] = (pt, ac, raw)
                vp += unit * ac
            objs[oid] = (typ, props)
        off = (off + sz + 3) & ~3
    return objs


def load_motion_names():
    mn = {}
    if not os.path.exists(MOTION_NAMES_PATH):
        return mn
    with open(MOTION_NAMES_PATH, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("#") or s.startswith(";") or "=" not in s:
                continue
            h, name = s.split("=", 1)
            try:
                mn[int(h.strip(), 16)] = name.strip()
            except ValueError:
                pass
    return mn


def load_csv_names():
    rnames = {}
    rdb_dir = os.path.join(KISSAKIVIEWER_RES, "dict_rdb_names")
    for fn in ("DOA6LR.csv", "DOA6.csv"):
        p = os.path.join(rdb_dir, fn)
        if not os.path.exists(p):
            continue
        with open(p, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                s = line.strip().lstrip("\ufeff")
                if not s or "," not in s:
                    continue
                h, name = s.split(",", 1)
                try:
                    rnames.setdefault(int(h.strip(), 16), name.strip())
                except ValueError:
                    pass
    return rnames


class MotionDB:
    def __init__(self):
        self.entries = {}          # oid -> dict
        self.by_id = collections.defaultdict(list)
        self.g1a_to_seqs = collections.defaultdict(list)
        self.collision_ids = set() # ActionIDs shared by BOTH Body and Face!
        self.loaded_full = False

    def load_fast(self):
        """Load pre-exported REDELBE/motion_db.txt if available (instant <0.1s), else parse RDB."""
        if os.path.exists(MOTION_DB_PATH):
            with open(MOTION_DB_PATH, "r", encoding="utf-8", errors="replace") as f:
                for line in f:
                    s = line.strip()
                    if not s or s.startswith("#"):
                        continue
                    parts = s.split("\t")
                    if len(parts) < 6:
                        continue
                    oid = int(parts[0], 16)
                    aid = int(parts[1])
                    kind = parts[2]
                    g1a = int(parts[3], 16)
                    has_cam = (parts[4] == "1")
                    name = parts[5]
                    pkg = parts[6] if len(parts) > 6 else ""
                    rec = {
                        "oid": oid, "id": aid, "kind": kind,
                        "g1a": g1a, "cam": has_cam, "name": name, "pkg": pkg,
                    }
                    self.entries[oid] = rec
                    self.by_id[aid].append(rec)
                    if g1a:
                        self.g1a_to_seqs[g1a].append(rec)
            self._compute_collisions()
            return True
        return self.load_from_rdb()

    def load_from_rdb(self):
        print(f"Parsing {FDATA_DIR}\\root.rdb -> 0x{MOTOR_SINGLETON_DB_FID:08x} ...", flush=True)
        root = _load_rdb_entries("root")
        mn = load_motion_names()
        rnames = load_csv_names()
        raw = _extract_entry(root, MOTOR_SINGLETON_DB_FID)
        objs = _parse_kodb(raw)

        self.entries.clear()
        self.by_id.clear()
        self.g1a_to_seqs.clear()

        for oid, (typ, props) in objs.items():
            if typ != TYPE_SEQ_PLAYER:
                continue
            aid = -1
            if PROP_ACTION_ID in props and len(props[PROP_ACTION_ID][2]) == 4:
                aid = struct.unpack("<i", props[PROP_ACTION_ID][2])[0]
            elif PROP_FLAG in props and len(props[PROP_FLAG][2]) == 4:
                aid = struct.unpack("<i", props[PROP_FLAG][2])[0]

            kind = "N"
            g1a = 0
            if PROP_ANIM_ARR in props and len(props[PROP_ANIM_ARR][2]) >= 4:
                c = struct.unpack_from("<I", props[PROP_ANIM_ARR][2], 0)[0]
                if c in objs:
                    ct, cp = objs[c]
                    if ct == TYPE_G1A_MODEL:
                        kind = "B"
                        if PROP_G1A_HASH in cp and len(cp[PROP_G1A_HASH][2]) == 4:
                            g1a = struct.unpack("<I", cp[PROP_G1A_HASH][2])[0]
                    elif ct == TYPE_BLEND_PLAYER:
                        kind = "F"
                        if PROP_DST_ANIM in cp and len(cp[PROP_DST_ANIM][2]) == 4:
                            c2 = struct.unpack("<I", cp[PROP_DST_ANIM][2])[0]
                            if c2 in objs and PROP_G1A_HASH in objs[c2][1] and len(objs[c2][1][PROP_G1A_HASH][2]) == 4:
                                g1a = struct.unpack("<I", objs[c2][1][PROP_G1A_HASH][2])[0]

            has_cam = False
            if PROP_DOPE_ARR in props and len(props[PROP_DOPE_ARR][2]) >= 4:
                n_dope = len(props[PROP_DOPE_ARR][2]) // 4
                for d_oid in struct.unpack(f"<{n_dope}I", props[PROP_DOPE_ARR][2][: n_dope * 4]):
                    if d_oid in objs and objs[d_oid][0] == TYPE_DOPE_CAMERA:
                        has_cam = True
                        break

            name = mn.get(oid, "")
            if not name and g1a in rnames:
                name = os.path.splitext(rnames[g1a])[0]
            pkg = ""
            if g1a in root and root[g1a][3] is not None:
                pkg = f"0x{root[g1a][3]:08x}"

            rec = {
                "oid": oid, "id": aid, "kind": kind,
                "g1a": g1a, "cam": has_cam, "name": name, "pkg": pkg,
            }
            self.entries[oid] = rec
            self.by_id[aid].append(rec)
            if g1a:
                self.g1a_to_seqs[g1a].append(rec)

        self._compute_collisions()
        self.loaded_full = True
        return True

    def _compute_collisions(self):
        self.collision_ids.clear()
        for aid, recs in self.by_id.items():
            if aid < 0:
                continue
            kinds = {r["kind"] for r in recs}
            if "B" in kinds and "F" in kinds:
                self.collision_ids.add(aid)

    def label_for(self, h):
        r = self.entries.get(h)
        if r:
            nm = r["name"] or f"seq_{h:08x}"
            col = "!" if r["id"] in self.collision_ids else ""
            return f"{nm} [id={r['id']} {r['kind']}{col}]"
        g_hits = self.g1a_to_seqs.get(h)
        if g_hits:
            r0 = g_hits[0]
            return f"G1A:{r0['name'] or hex(h)} [id={r0['id']} {r0['kind']}]"
        return ""

    def export_tsv(self, out_path=MOTION_DB_PATH):
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        recs = sorted(self.entries.values(), key=lambda r: (r["name"] == "", r["name"], r["id"], r["oid"]))
        with open(out_path, "w", encoding="utf-8", newline="\n") as f:
            f.write("# DOA6LR SequentialPlayer (0x11A85121) enriched motion database\n")
            f.write("# Generated by tools/motion_tracer.py db export\n")
            f.write("# Columns: OID\\tActionID\\tKind(B/F/N)\\tG1A_Hash\\tHasCam(0/1)\\tName\\tPkg\n")
            f.write(f"# Total={len(recs)} CollisionIDs={len(self.collision_ids)}\n")
            for r in recs:
                f.write(
                    f"0x{r['oid']:08x}\t{r['id']}\t{r['kind']}\t0x{r['g1a']:08x}\t"
                    f"{1 if r['cam'] else 0}\t{r['name']}\t{r['pkg']}\n"
                )
        print(f"Exported {len(recs)} motions ({len(self.collision_ids)} colliding ActionIDs) -> {out_path}")


# ---------------------------------------------------------------------------
# Offline Photo Mode / Combo Database (archive/archive_00.lnk + root.rdb)
# ---------------------------------------------------------------------------
def parse_archive_00(path=ARCHIVE_00_PATH):
    with open(path, "rb") as f:
        hdr = f.read(0x20)
        if hdr[:4] != b"K300":
            raise ValueError(f"Unexpected archive_00 magic: {hdr[:4]!r}")
        cnt = struct.unpack_from("<I", hdr, 0x08)[0]
        entries = [struct.unpack("<QQQQ", f.read(0x20)) for _ in range(cnt)]
    return entries


def parse_tdpack(buf):
    if len(buf) < 0x28 or buf[:6] != b"tdpack":
        return []
    n = struct.unpack_from("<I", buf, 0x14)[0]
    offs_pos, szs_pos = struct.unpack_from("<II", buf, 0x20)
    if offs_pos + n * 4 > len(buf) or szs_pos + n * 4 > len(buf):
        return []
    offs = struct.unpack_from(f"<{n}I", buf, offs_pos)
    szs = struct.unpack_from(f"<{n}I", buf, szs_pos)
    return [buf[o : o + s] for o, s in zip(offs, szs)]


def cat_name_for(cat_id):
    if cat_id in CAT_NAMES:
        return CAT_NAMES[cat_id]
    if 0 < cat_id < 1000:
        return "Stance"
    return "Other"


def format_cmd_ascii(raw_cmd):
    if not raw_cmd:
        return ""
    out = []
    for ch in raw_cmd:
        if ch == "N":
            out.append("T")
        elif ch == "F":
            out.append("H")
        elif ch == "c":
            out.append("(c)")
        else:
            out.append(ch)
    return "".join(out)


def read_g1a_durations(root, g1a_hashes):
    """Batch-read (frames, fps) from _A2G0400 headers in root.rdb sorted by (pkg, off)."""
    out = {}
    by_pkg = collections.defaultdict(list)
    loose = []
    for h in g1a_hashes:
        if not h or h not in root:
            continue
        ef, off, fullsz, pkg, _fsz, _tid, _flags = root[h]
        if ef == 0x0C01:
            loose.append(h)
        elif pkg is not None:
            by_pkg[pkg].append((off, fullsz, h))

    def _parse_g1a(blk):
        try:
            raw = _extract_zlibext(blk)
        except Exception:
            return None
        if len(raw) >= 0x14 and raw[:8] == b"_A2G0400":
            fps = struct.unpack_from("<f", raw, 0x0C)[0]
            frames = struct.unpack_from("<H", raw, 0x10)[0]
            if not (1.0 <= fps <= 240.0):
                fps = 60.0
            return (frames, fps)
        return None

    for pkg, items in by_pkg.items():
        items.sort()
        pkg_path = os.path.join(FDATA_DIR, f"0x{pkg:08x}.fdata")
        if not os.path.exists(pkg_path):
            continue
        with open(pkg_path, "rb") as g:
            for off, fullsz, h in items:
                g.seek(off)
                info = _parse_g1a(g.read(fullsz))
                if info is not None:
                    out[h] = info
    for h in loose:
        p = os.path.join(FDATA_DIR, "data", f"0x{h:08x}.file")
        if os.path.exists(p):
            with open(p, "rb") as g:
                info = _parse_g1a(g.read())
                if info is not None:
                    out[h] = info
    return out


class PhotoModeComboDB:
    def __init__(self, motion_db):
        self.db = motion_db
        self.combos = []          # list of dicts
        self.by_char = collections.defaultdict(list)
        self.chrsel_check = {}    # dict of coverage counts from idx=1032
        self.unresolved = []      # list of (char, cmd, ac_id, missing_u0s)
        self.g1a_durs = {}        # g1a -> (frames, fps)
        self.loaded = False

    def _resolve_body_by_id(self, char_tag, aid):
        recs = self.db.by_id.get(aid)
        if not recs:
            return None
        prefixes = CHAR_FALLBACKS.get(char_tag, (char_tag, "CMN"))
        for pref in prefixes:
            hits = [r for r in recs if r["kind"] == "B" and r["name"].upper().startswith(pref)]
            if hits:
                hits.sort(key=lambda r: (r["name"] == "", r["oid"]))
                return hits[0]
        return None

    def load(self, with_durations=True):
        if not os.path.exists(ARCHIVE_00_PATH):
            raise FileNotFoundError(f"Missing {ARCHIVE_00_PATH}")
        entries = parse_archive_00(ARCHIVE_00_PATH)
        self.combos.clear()
        self.by_char.clear()
        self.unresolved.clear()

        with open(ARCHIVE_00_PATH, "rb") as f:
            def read_idx(idx):
                off, sz, _uncomp, _flag = entries[idx]
                f.seek(off)
                return f.read(sz)

            # 1. Verify CHRSEL 7000/7001 table in idx=1032
            d1032 = read_idx(1032)
            chrsel_offs = [
                ("body_7000", 0x2650),
                ("face_7000", 0x26D4),
                ("body_7001", 0x2758),
                ("face_7001", 0x27DC),
            ]
            self.chrsel_check = {}
            for label, base_off in chrsel_offs:
                if base_off + 32 * 4 <= len(d1032):
                    hashes = struct.unpack_from("<32I", d1032, base_off)
                    found = sum(1 for h in hashes if h in self.db.entries)
                    self.chrsel_check[label] = (found, 32)

            # 2. Collect all 34 AC_* name packs in entries[126..660]
            ac_packs = []
            for idx in range(126, min(661, len(entries))):
                _off, sz, _u, _fl = entries[idx]
                if sz <= 0x6000:
                    continue
                buf = read_idx(idx)
                if buf[:6] != b"tdpack":
                    continue
                parts = parse_tdpack(buf)
                if len(parts) < 3 or parts[0][:6] != b"tdpack":
                    continue
                subs = parse_tdpack(parts[0])
                if len(subs) < 3:
                    continue
                tag = subs[0].split(b"\0", 1)[0].decode("ascii", "ignore").upper()
                c_names = [x.decode("ascii", "ignore") for x in subs[1].split(b"\0") if x]
                u_names = [x.decode("ascii", "ignore") for x in subs[2].split(b"\0") if x]
                if len(c_names) + len(u_names) >= 500 and len(tag) == 3:
                    ac_packs.append({
                        "idx": idx, "tag": tag,
                        "c_names": c_names, "u_names": u_names,
                        "cc": len(c_names), "uc": len(u_names),
                    })

            # Build per-tag Body ActionID sets for tie-breaking (e.g. HTM/JAN both (347, 501))
            tag_body_ids = {}
            for ap in ac_packs:
                t = ap["tag"]
                prefs = CHAR_FALLBACKS.get(t, (t,))
                ids = set()
                for r in self.db.entries.values():
                    if r["kind"] == "B" and r["id"] >= 0:
                        nu = r["name"].upper()
                        if any(nu.startswith(p) for p in prefs):
                            ids.add(r["id"])
                tag_body_ids[t] = ids

            ac_by_shape = collections.defaultdict(list)
            for ap in ac_packs:
                ac_by_shape[(ap["cc"], ap["uc"])].append(ap)

            # 3. Collect all 34 battle-data packs in entries[1176..1210] excluding 1177
            battle_packs = []
            for idx in range(1176, min(1211, len(entries))):
                if idx == 1177:
                    continue
                buf = read_idx(idx)
                parts = parse_tdpack(buf)
                if len(parts) != 46:
                    continue
                cc = len(parts[13]) // 10
                uc = len(parts[14]) // 10
                u0_14 = [struct.unpack_from("<H", parts[14], k * 10)[0] for k in range(uc)]
                battle_packs.append({
                    "idx": idx, "parts": parts, "cc": cc, "uc": uc, "u0_14": u0_14,
                })

            # Match battle packs to AC packs (unique shape match, then ActionID overlap score for ties)
            matched = {}
            used_tags = set()
            for bp in battle_packs:
                cands = ac_by_shape.get((bp["cc"], bp["uc"]), [])
                if len(cands) == 1:
                    matched[bp["idx"]] = cands[0]
                    used_tags.add(cands[0]["tag"])

            for bp in battle_packs:
                if bp["idx"] in matched:
                    continue
                cands = [ap for ap in ac_by_shape.get((bp["cc"], bp["uc"]), []) if ap["tag"] not in used_tags]
                if not cands:
                    continue
                u0_set = set(bp["u0_14"])
                best_ap = max(cands, key=lambda ap: len(u0_set & tag_body_ids.get(ap["tag"], set())))
                matched[bp["idx"]] = best_ap
                used_tags.add(best_ap["tag"])

            # 4. Extract p[42] Photo Mode moves and p[23] chains
            needed_g1as = set()
            for bp in sorted(battle_packs, key=lambda x: matched[x["idx"]]["tag"] if x["idx"] in matched else "ZZZ"):
                ap = matched.get(bp["idx"])
                if not ap:
                    continue
                tag = ap["tag"]
                parts = bp["parts"]
                p13 = parts[13]
                p14 = parts[14]
                p23 = parts[23]
                p42 = parts[42]
                c_names = ap["c_names"]
                u_names = ap["u_names"]
                if not p42:
                    continue

                def ac_to_u0(ac_id):
                    if ac_id < 8000:
                        if ac_id * 10 + 2 <= len(p13):
                            return struct.unpack_from("<H", p13, ac_id * 10)[0]
                    else:
                        ui = ac_id - 8000
                        if ui * 10 + 2 <= len(p14):
                            return struct.unpack_from("<H", p14, ui * 10)[0]
                    return None

                def ac_to_name(ac_id):
                    if ac_id < 8000:
                        if ac_id < len(c_names):
                            return c_names[ac_id]
                    else:
                        ui = ac_id - 8000
                        if ui < len(u_names):
                            return u_names[ui]
                    return ""

                # Longest chain ending at each ac_id from p[23]
                best_chain = {}
                for ch_buf in parse_tdpack(p23):
                    n_pairs = len(ch_buf) // 8
                    if n_pairs <= 0:
                        continue
                    seq = [v for t, v in struct.iter_unpack("<II", ch_buf[: n_pairs * 8]) if t == 2]
                    if not seq:
                        continue
                    end_ac = seq[-1]
                    prev = best_chain.get(end_ac)
                    if prev is None or len(seq) > len(prev):
                        best_chain[end_ac] = seq

                for k in range(0, len(p42) - 0xCF, 0xD0):
                    rec = p42[k : k + 0xD0]
                    fl = struct.unpack_from("<I", rec, 0x04)[0]
                    raw_cmd = rec[0x08:0x48].split(b"\0", 1)[0].decode("ascii", "ignore")
                    ac_id = struct.unpack_from("<I", rec, 0xB0)[0]
                    if ac_id in (0xFFFF, 0xFFFFFFFF):
                        continue
                    chain = best_chain.get(ac_id, [ac_id])
                    ac_nm = ac_to_name(ac_id)
                    steps = []
                    missing = []
                    for step_ac in chain:
                        u0 = ac_to_u0(step_ac)
                        if u0 is None:
                            missing.append(f"ac={step_ac}")
                            continue
                        mr = self._resolve_body_by_id(tag, u0)
                        if mr is None:
                            missing.append(f"ac={step_ac}->id={u0}")
                            continue
                        if mr["g1a"]:
                            needed_g1as.add(mr["g1a"])
                        steps.append({
                            "ac": step_ac,
                            "id": u0,
                            "oid": mr["oid"],
                            "g1a": mr["g1a"],
                            "name": mr["name"] or f"seq_{mr['oid']:08x}",
                            "frames": 0,
                            "fps": 60.0,
                        })
                    if missing or not steps:
                        self.unresolved.append((tag, raw_cmd, ac_id, missing))
                    if steps:
                        combo = {
                            "char": tag,
                            "cat_id": fl,
                            "cat_name": cat_name_for(fl),
                            "cmd": format_cmd_ascii(raw_cmd),
                            "raw_cmd": raw_cmd,
                            "ac_id": ac_id,
                            "ac_name": ac_nm,
                            "steps": steps,
                        }
                        self.combos.append(combo)
                        self.by_char[tag].append(combo)

        if with_durations and needed_g1as:
            print(f"Reading .g1a frame counts for {len(needed_g1as)} clips from root.rdb ...", flush=True)
            root = _load_rdb_entries("root")
            self.g1a_durs = read_g1a_durations(root, needed_g1as)
            for combo in self.combos:
                for st in combo["steps"]:
                    info = self.g1a_durs.get(st["g1a"])
                    if info is not None:
                        st["frames"], st["fps"] = info
        self.loaded = True

    def export_tsv(self, out_path=MOVE_COMBOS_PATH):
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        with open(out_path, "w", encoding="utf-8", newline="\n") as f:
            f.write("# DOA6LR Photo Mode curated move/combo database (archive_00.lnk + root.rdb)\n")
            f.write("# Generated by tools/motion_tracer.py pm export\n")
            f.write("# Columns: Char\\tCatID\\tCatName\\tCmd\\tAcName\\tSteps(seq_hex:frames:name|...)\n")
            f.write(f"# TotalCombos={len(self.combos)} Fighters={len(self.by_char)} Unresolved={len(self.unresolved)}\n")
            for c in self.combos:
                step_str = "|".join(
                    f"0x{s['oid']:08x}:{s['frames']}:{s['name']}" for s in c["steps"]
                )
                f.write(
                    f"{c['char']}\t{c['cat_id']}\t{c['cat_name']}\t{c['cmd']}\t{c['ac_name']}\t{step_str}\n"
                )
        print(
            f"Exported {len(self.combos)} combos across {len(self.by_char)} fighters "
            f"(unresolved={len(self.unresolved)}) -> {out_path}"
        )


def read_photomode_state(pm, base):
    mgr = pm.u64(base + PHOTOMODE_MGR_RVA)
    if not mgr:
        return None
    active_b = pm.read(mgr + 0x47E5, 2)
    active = active_b[0] if active_b else 0
    sub_flag = active_b[1] if active_b else 0
    block = pm.read(mgr + 0x47B4, 0x34)
    vals_u32 = struct.unpack_from("<12I", block, 0) if block else ()
    vals_f32 = struct.unpack_from("<12f", block, 0) if block else ()
    return {
        "mgr": mgr,
        "active": active,
        "sub_flag": sub_flag,
        "u09aa": pm.read(mgr + 0x09AA, 1),
        "u0cc8": pm.u32(mgr + 0x0CC8),
        "u0bc8": pm.u32(mgr + 0x0BC8),
        "u0bd0": pm.u32(mgr + 0x0BD0),
        "u0be8": pm.u32(mgr + 0x0BE8),
        "block_u32": vals_u32,
        "block_f32": vals_f32,
    }


# ---------------------------------------------------------------------------
# Live process reader (read-only)
# ---------------------------------------------------------------------------
def find_pid(exe_name="DOA6LR.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if snap == wt.HANDLE(-1).value:
        return 0
    pe = PROCESSENTRY32W()
    pe.dwSize = ctypes.sizeof(pe)
    pid = 0
    if k32.Process32FirstW(snap, ctypes.byref(pe)):
        while True:
            if pe.szExeFile.lower() == exe_name.lower():
                pid = pe.th32ProcessID
                break
            if not k32.Process32NextW(snap, ctypes.byref(pe)):
                break
    k32.CloseHandle(snap)
    return pid


def get_module_base(pid, mod_name="DOA6LR.exe"):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    if snap == wt.HANDLE(-1).value:
        return 0
    me = MODULEENTRY32W()
    me.dwSize = ctypes.sizeof(me)
    base = 0
    if k32.Module32FirstW(snap, ctypes.byref(me)):
        while True:
            if me.szModule.lower() == mod_name.lower():
                base = me.modBaseAddr or 0
                break
            if not k32.Module32NextW(snap, ctypes.byref(me)):
                break
    k32.CloseHandle(snap)
    return base


class ProcMem:
    def __init__(self, pid):
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, pid)
        if not self.h:
            raise RuntimeError(f"OpenProcess failed (pid={pid}, err={ctypes.get_last_error()})")

    def close(self):
        if self.h:
            k32.CloseHandle(self.h)
            self.h = None

    def read(self, addr, size):
        if not addr or addr < 0x10000 or addr >= 0x7FFFFFFFFFFF or size <= 0:
            return None
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(self.h, ctypes.c_void_p(addr), buf, size, ctypes.byref(got))
        if not ok or got.value != size:
            return None
        return buf.raw

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<I", b)[0] if b else None

    def i32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<i", b)[0] if b else None

    def f32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<f", b)[0] if b else None

    def u64(self, addr):
        b = self.read(addr, 8)
        return struct.unpack("<Q", b)[0] if b else None


def read_slot_state(pm, base, slot_idx):
    mgr = pm.u64(base + MODEL_DISPLAY_MGR_RVA)
    if not mgr:
        return None
    slot = mgr + SLOT_BASE_OFF + slot_idx * SLOT_STRIDE
    raw = pm.read(slot, 0x150)
    if not raw:
        return None
    entry = struct.unpack_from("<Q", raw, 0x00)[0]
    act_id = struct.unpack_from("<I", raw, 0x130)[0]
    sub_id = struct.unpack_from("<I", raw, 0x134)[0]
    tmp_id = struct.unpack_from("<I", raw, 0x138)[0]
    tmp_sub = struct.unpack_from("<I", raw, 0x13C)[0]
    action_num = struct.unpack_from("<i", raw, 0x140)[0]
    info = {
        "mgr": mgr, "slot": slot, "entry": entry,
        "act_id": act_id, "sub_id": sub_id, "tmp_id": tmp_id, "tmp_sub": tmp_sub,
        "action_num": action_num,
        "obj58": 0, "obj60": 0, "obj68": 0, "bt": None, "bfps": None, "cur_idx": None,
        "n_map": 0, "n_h40": 0, "n_28": 0,
    }
    if entry:
        eb = pm.read(entry, 0x78)
        if eb:
            info["obj58"] = struct.unpack_from("<Q", eb, 0x58)[0]
            info["obj60"] = struct.unpack_from("<Q", eb, 0x60)[0]
            info["obj68"] = struct.unpack_from("<Q", eb, 0x68)[0]
    if info["obj60"]:
        info["bt"] = pm.f32(info["obj60"] + 0x24)
        info["bfps"] = pm.f32(info["obj60"] + 0x28)
    if info["obj58"]:
        ob = pm.read(info["obj58"], 0x78)
        if ob:
            info["n_h40"] = struct.unpack_from("<I", ob, 0x0C)[0]
            info["n_28"] = struct.unpack_from("<I", ob, 0x10)[0]
            info["cur_idx"] = struct.unpack_from("<i", ob, 0x1C)[0]
            info["n_map"] = struct.unpack_from("<I", ob, 0x70)[0]
    return info


def dump_obj58(pm, obj58, db):
    if not obj58:
        return []
    ob = pm.read(obj58, 0x90)
    if not ob:
        return []
    n_h40 = struct.unpack_from("<I", ob, 0x0C)[0]
    p_h40 = struct.unpack_from("<Q", ob, 0x40)[0]
    p_vals = struct.unpack_from("<Q", ob, 0x60)[0]
    p_keys = struct.unpack_from("<Q", ob, 0x68)[0]
    n_map = struct.unpack_from("<I", ob, 0x70)[0]
    if n_map > 8192 or n_h40 > 8192:
        return []
    h40_raw = pm.read(p_h40, n_h40 * 4) if (p_h40 and n_h40) else b""
    h40 = struct.unpack(f"<{n_h40}I", h40_raw) if len(h40_raw) == n_h40 * 4 else ()
    vals_raw = pm.read(p_vals, n_map * 4) if (p_vals and n_map) else b""
    keys_raw = pm.read(p_keys, n_map * 4) if (p_keys and n_map) else b""
    vals = struct.unpack(f"<{n_map}I", vals_raw) if len(vals_raw) == n_map * 4 else ()
    keys = struct.unpack(f"<{n_map}i", keys_raw) if len(keys_raw) == n_map * 4 else ()
    rows = []
    for i in range(min(len(keys), len(vals))):
        aid = keys[i]
        idx = vals[i]
        h = h40[idx] if idx < len(h40) else 0
        rows.append((aid, idx, h, db.label_for(h)))
    return rows


def read_saved_res_mgr(slot_idx):
    if not os.path.exists(RES_MGR_PATH):
        return 0
    with open(RES_MGR_PATH, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if s.startswith(f"slot{slot_idx}="):
                try:
                    return int(s.split("=", 1)[1].strip(), 16)
                except ValueError:
                    pass
    return 0


def walk_res_tree(pm, res_mgr, db, max_nodes=65536):
    tree_obj = pm.u64(res_mgr + 0x2E8)
    if not tree_obj:
        return [], 0
    root = pm.u64(tree_obj)
    if not root:
        return [], 0
    seen = set()
    stack = [(root, 0)]
    results = []
    visited = 0
    while stack and visited < max_nodes:
        node, depth = stack.pop()
        if not node or node in seen or depth > 24:
            continue
        seen.add(node)
        nb = pm.read(node, 0x1BC)
        if not nb:
            continue
        visited += 1
        cnt = struct.unpack_from("<I", nb, 0x1B8)[0]
        if cnt > 18:
            continue
        for i in range(cnt):
            k = struct.unpack_from("<I", nb, i * 0x10)[0]
            if k:
                r = db.entries.get(k)
                g_hits = db.g1a_to_seqs.get(k)
                if r:
                    results.append(("SEQ", k, r))
                elif g_hits:
                    results.append(("G1A", k, g_hits[0]))
        for i in range(cnt + 1):
            ch = struct.unpack_from("<Q", nb, 0x120 + i * 8)[0]
            if ch:
                stack.append((ch, depth + 1))
    return results, visited


# ---------------------------------------------------------------------------
# CLI commands
# ---------------------------------------------------------------------------
def cmd_db(args, db):
    if not args or args[0] == "stats":
        kc = collections.Counter(r["kind"] for r in db.entries.values())
        print(f"Total SequentialPlayers: {len(db.entries)}")
        print(f"  BODY (0x34f2ec8b): {kc['B']}")
        print(f"  FACE (0x7bdd07f3): {kc['F']}")
        print(f"  NONE:              {kc['N']}")
        print(f"Unique ActionIDs: {len(db.by_id)}  |  BODY/FACE colliding IDs: {len(db.collision_ids)}")
        print(f"Sample colliding IDs: {sorted(db.collision_ids)[:25]}")
        return

    sub = args[0].lower()
    if sub == "export":
        if not db.loaded_full:
            db.load_from_rdb()
        out = args[1] if len(args) > 1 else MOTION_DB_PATH
        db.export_tsv(out)
    elif sub == "char" and len(args) >= 2:
        ch = args[1].upper()
        kfilt = args[2].upper() if len(args) > 2 else "ALL"
        recs = [
            r for r in db.entries.values()
            if r["name"].upper().startswith(ch)
            and (kfilt == "ALL" or (kfilt.startswith("B") and r["kind"] == "B") or (kfilt.startswith("F") and r["kind"] == "F"))
        ]
        recs.sort(key=lambda r: (r["kind"] != "B", r["id"], r["name"]))
        print(f"=== {ch} ({kfilt}): {len(recs)} entries ===")
        for r in recs:
            col = "  !COLLIDES" if r["id"] in db.collision_ids else ""
            cam = " [CAM]" if r["cam"] else ""
            print(f"  0x{r['oid']:08x}  id={r['id']:5d}  {r['kind']}  g1a=0x{r['g1a']:08x}{cam}  {r['name']}{col}")
    elif sub == "id" and len(args) >= 2:
        aid = int(args[1], 0)
        recs = sorted(db.by_id.get(aid, []), key=lambda r: (r["kind"], r["name"]))
        col = "  [COLLIDES BODY+FACE!]" if aid in db.collision_ids else ""
        print(f"=== ActionID {aid} (0x{aid:x}): {len(recs)} entries{col} ===")
        for r in recs[:120]:
            print(f"  0x{r['oid']:08x}  {r['kind']}  g1a=0x{r['g1a']:08x}  {r['name']}")
        if len(recs) > 120:
            print(f"  ... ({len(recs) - 120} more)")
    elif sub == "find" and len(args) >= 2:
        q = " ".join(args[1:]).lower()
        hits = [
            r for r in db.entries.values()
            if q in r["name"].lower() or q in f"0x{r['oid']:08x}" or q in f"0x{r['g1a']:08x}" or q == str(r["id"])
        ]
        hits.sort(key=lambda r: (r["name"], r["id"]))
        print(f"=== Find '{q}': {len(hits)} matches ===")
        for r in hits[:120]:
            col = " !" if r["id"] in db.collision_ids else ""
            print(f"  0x{r['oid']:08x}  id={r['id']:5d}  {r['kind']}{col}  g1a=0x{r['g1a']:08x}  {r['name']}")
        if len(hits) > 120:
            print(f"  ... ({len(hits) - 120} more)")
    elif sub == "check" and len(args) >= 2:
        oid = int(args[1], 0)
        r = db.entries.get(oid)
        if not r:
            print(f"OID 0x{oid:08x} not found in motion_db.")
            return
        root = _load_rdb_entries("root")
        g_info = read_g1a_durations(root, {r["g1a"]}) if r["g1a"] else {}
        fr, fps = g_info.get(r["g1a"], (0, 0.0))
        print(f"OID=0x{oid:08x}  ActionID={r['id']}  Kind={r['kind']}  HasCam={r['cam']}  Name={r['name']}")
        print(f"  G1A=0x{r['g1a']:08x}  Pkg={r['pkg']}  Frames={fr}  FPS={fps}  Collides={r['id'] in db.collision_ids}")
    else:
        print("Usage: db stats | db char <TIN> [body|face|all] | db id <N> | db find <q> | db check <oid> | db export [path]")


def _open_live():
    pid = find_pid()
    if not pid:
        print("DOA6LR.exe is not running.")
        return None, 0
    base = get_module_base(pid)
    if not base:
        print("Could not locate DOA6LR.exe base address.")
        return None, 0
    return ProcMem(pid), base


def cmd_live(args, db):
    sub = args[0].lower() if args else "status"
    slot_idx = int(args[1]) if (len(args) > 1 and args[1].isdigit()) else 0
    pm, base = _open_live()
    if not pm:
        return
    try:
        if sub == "status":
            fighters = read_pm_fighters(pm, base)
            for pi in sorted(fighters):
                fi = fighters[pi]
                print(
                    f"PM Fighter P{pi+1}: fptr=0x{fi['fptr']:x} ctx78=0x{fi['ctx78']:x} | "
                    f"Body(0x120)=0x{fi['body_obj58']:x} (n={fi['body_cnt']}, cur={fi['body_cur']}) | "
                    f"Face(0x130)=0x{fi['face_obj58']:x} (n={fi['face_cnt']}, cur={fi['face_cur']})"
                )
            for si in (0, 1):
                st = read_slot_state(pm, base, si)
                if not st:
                    print(f"Slot {si}: unavailable")
                    continue
                al = db.label_for(st["act_id"])
                sl = db.label_for(st["sub_id"])
                tl = db.label_for(st["tmp_id"])
                print(
                    f"Slot {si}: act=0x{st['act_id']:08x} {al} | sub=0x{st['sub_id']:08x} {sl} | "
                    f"tmp=0x{st['tmp_id']:08x} {tl}"
                )
                print(
                    f"        action_num(+0x140)={st['action_num']}  t={st['bt']}  fps={st['bfps']}  "
                    f"obj58=0x{st['obj58']:x} (map={st['n_map']} h40={st['n_h40']} cur={st['cur_idx']})  "
                    f"obj60=0x{st['obj60']:x}  obj68=0x{st['obj68']:x}"
                )
        elif sub == "obj58":
            st = read_slot_state(pm, base, slot_idx)
            if not st or not st["obj58"]:
                print(f"Slot {slot_idx}: obj58 unavailable")
                return
            rows = dump_obj58(pm, st["obj58"], db)
            print(f"=== Slot {slot_idx} obj58 @ 0x{st['obj58']:x} ({len(rows)} entries, cur_idx={st['cur_idx']}) ===")
            for aid, idx, h, lbl in rows:
                mark = " <--CUR" if idx == st["cur_idx"] else ""
                print(f"  id={aid:5d}  idx={idx:4d}  hash=0x{h:08x}  {lbl}{mark}")
        elif sub == "tree":
            filt = (args[2] if len(args) > 2 else (args[1] if len(args) > 1 and not args[1].isdigit() else "")).lower()
            rm = read_saved_res_mgr(slot_idx)
            if not rm:
                print(f"No saved res_mgr for slot {slot_idx} in {RES_MGR_PATH}.")
                print("Open the REDELBE++ menu once in-game so it writes REDELBE/motion_res_mgr.txt.")
                return
            res, visited = walk_res_tree(pm, rm, db)
            if filt:
                res = [x for x in res if filt in x[2]["name"].lower() or filt in f"0x{x[1]:08x}"]
            res.sort(key=lambda x: (x[0], x[2]["kind"], x[2]["id"], x[2]["name"]))
            print(f"=== Slot {slot_idx} res_mgr @ 0x{rm:x} (visited={visited} nodes, matched={len(res)}) ===")
            for tag, k, r in res[:200]:
                col = "!" if r["id"] in db.collision_ids else ""
                print(f"  [{tag}] 0x{k:08x}  id={r['id']:5d}  {r['kind']}{col}  {r['name']}")
            if len(res) > 200:
                print(f"  ... ({len(res) - 200} more)")
        elif sub == "watch":
            print(f"Watching Slot {slot_idx} (Ctrl+C to stop)...")
            last = None
            while True:
                st = read_slot_state(pm, base, slot_idx)
                if st:
                    key = (st["act_id"], st["sub_id"], st["tmp_id"], st["action_num"], st["cur_idx"])
                    if key != last:
                        last = key
                        print(
                            f"act=0x{st['act_id']:08x} {db.label_for(st['act_id'])} | "
                            f"sub=0x{st['sub_id']:08x} | tmp=0x{st['tmp_id']:08x} | "
                            f"num={st['action_num']} | obj58_idx={st['cur_idx']} | t={st['bt']}",
                            flush=True,
                        )
                time.sleep(0.1)
        elif sub == "dump":
            st = read_slot_state(pm, base, slot_idx)
            os.makedirs(REDELBE_DIR, exist_ok=True)
            with open(MOTION_DUMP_PATH, "w", encoding="utf-8", newline="\n") as f:
                f.write(f"# Live motion dump (Slot {slot_idx})\n")
                if st:
                    f.write(f"act=0x{st['act_id']:08x} {db.label_for(st['act_id'])}\n")
                    f.write(f"sub=0x{st['sub_id']:08x} {db.label_for(st['sub_id'])}\n")
                    f.write(f"tmp=0x{st['tmp_id']:08x} {db.label_for(st['tmp_id'])}\n")
                    f.write(f"action_num={st['action_num']} t={st['bt']} fps={st['bfps']}\n")
                    rows = dump_obj58(pm, st["obj58"], db)
                    f.write(f"\n[obj58] {len(rows)} entries\n")
                    for aid, idx, h, lbl in rows:
                        f.write(f"id={aid}\tidx={idx}\t0x{h:08x}\t{lbl}\n")
                rm = read_saved_res_mgr(slot_idx)
                if rm:
                    res, visited = walk_res_tree(pm, rm, db)
                    res.sort(key=lambda x: (x[0], x[2]["kind"], x[2]["id"], x[2]["name"]))
                    f.write(f"\n[res_mgr 0x{rm:x}] visited={visited} matched={len(res)}\n")
                    for tag, k, r in res:
                        f.write(f"{tag}\t0x{k:08x}\tid={r['id']}\t{r['kind']}\t{r['name']}\n")
            print(f"Dumped -> {MOTION_DUMP_PATH}")
        else:
            print("Usage: live status | live obj58 [0|1] | live tree [0|1] [filter] | live watch [0|1] | live dump [0|1]")
    except KeyboardInterrupt:
        pass
    finally:
        pm.close()


def read_pm_fighters(pm, base):
    """Walk std::map<uint8_t, Fighter*> at *(base + FIGHTER_MAP_RVA) -> dict[player_idx -> info]."""
    out = {}
    g = pm.u64(base + FIGHTER_MAP_RVA)
    if not g:
        return out
    head = pm.u64(g)
    if not head:
        return out
    root = pm.u64(head + 0x08)
    if not root or root == head:
        return out
    stack = [root]
    seen = {head}
    while stack and len(seen) < 32:
        node = stack.pop()
        if not node or node in seen:
            continue
        seen.add(node)
        nb = pm.read(node, 0x38)
        if not nb:
            continue
        left, _parent, right = struct.unpack_from("<QQQ", nb, 0x00)
        is_nil = nb[0x19]
        if is_nil:
            continue
        key = nb[0x20]
        fptr = struct.unpack_from("<Q", nb, 0x28)[0]
        if key in (0, 1) and fptr:
            ctx78 = pm.u64(fptr + 0x78) or 0
            body_o58 = pm.u64(ctx78 + 0x120) if ctx78 else 0
            face_o58 = pm.u64(ctx78 + 0x130) if ctx78 else 0
            out[key] = {
                "fptr": fptr,
                "ctx78": ctx78,
                "body_obj58": body_o58,
                "face_obj58": face_o58,
                "body_cnt": pm.u32(body_o58 + 0x70) if body_o58 else 0,
                "body_cur": pm.i32(body_o58 + 0x1C) if body_o58 else -1,
                "face_cnt": pm.u32(face_o58 + 0x70) if face_o58 else 0,
                "face_cur": pm.i32(face_o58 + 0x1C) if face_o58 else -1,
            }
        if left and left != head:
            stack.append(left)
        if right and right != head:
            stack.append(right)
    return out


def cmd_pm(args, db):
    sub = args[0].lower() if args else "stats"
    if sub in ("live", "trace", "body", "face"):
        pm, base = _open_live()
        if not pm:
            return
        try:
            if sub in ("body", "face"):
                p_idx = int(args[1]) if (len(args) > 1 and args[1].isdigit()) else 0
                filt = (args[2] if len(args) > 2 else (args[1] if len(args) > 1 and not args[1].isdigit() else "")).lower()
                fighters = read_pm_fighters(pm, base)
                fi = fighters.get(p_idx)
                if not fi:
                    print(f"Photo Mode P{p_idx+1} not available (enter Photo Mode first).")
                    return
                o58 = fi["body_obj58"] if sub == "body" else fi["face_obj58"]
                rows = dump_obj58(pm, o58, db)
                if filt:
                    rows = [r for r in rows if filt in r[3].lower() or filt in f"0x{r[2]:08x}" or filt == str(r[0])]
                cur = fi["body_cur"] if sub == "body" else fi["face_cur"]
                print(f"=== Photo Mode P{p_idx+1} {sub.upper()} obj58 @ 0x{o58:x} ({len(rows)} entries, cur_idx={cur}) ===")
                for aid, idx, h, lbl in rows[:200]:
                    mark = " <--CUR" if idx == cur else ""
                    print(f"  id={aid:5d}  idx={idx:4d}  hash=0x{h:08x}  {lbl}{mark}")
                if len(rows) > 200:
                    print(f"  ... ({len(rows) - 200} more)")
                return
            if sub == "trace":
                print("Watching PhotoModeMgr + REDELBE/photomode_trace.txt (Ctrl+C to stop)...", flush=True)
                trace_path = os.path.join(REDELBE_DIR, "photomode_trace.txt")
                last_pos = os.path.getsize(trace_path) if os.path.exists(trace_path) else 0
                last_state = None
                while True:
                    pst = read_photomode_state(pm, base)
                    st_key = (pst["active"], pst["sub_flag"], pst["u0cc8"]) if pst else None
                    if st_key != last_state:
                        last_state = st_key
                        if pst:
                            print(f"[PM] active={pst['active']} sub={pst['sub_flag']} +0x0CC8={pst['u0cc8']}", flush=True)
                    if os.path.exists(trace_path):
                        sz = os.path.getsize(trace_path)
                        if sz > last_pos:
                            with open(trace_path, "r", encoding="utf-8", errors="replace") as tf:
                                tf.seek(last_pos)
                                chunk = tf.read()
                                last_pos = tf.tell()
                            for ln in chunk.splitlines():
                                print(f"  {ln}", flush=True)
                        elif sz < last_pos:
                            last_pos = 0
                    time.sleep(0.15)
            pst = read_photomode_state(pm, base)
            if not pst:
                print(f"PhotoModeMgr (RVA 0x{PHOTOMODE_MGR_RVA:x}): null/unavailable")
            else:
                print(f"PhotoModeMgr @ 0x{pst['mgr']:x}: active(+0x47E5)={pst['active']} sub_flag(+0x47E6)={pst['sub_flag']}")
                u9 = pst["u09aa"][0] if pst["u09aa"] else None
                print(f"  +0x09AA={u9}  +0x0CC8={pst['u0cc8']}  +0x0BC8={pst['u0bc8']}  +0x0BD0={pst['u0bd0']}  +0x0BE8={pst['u0be8']}")
                if pst["block_u32"]:
                    u_str = " ".join(f"{v:08x}" for v in pst["block_u32"][:6])
                    u_str2 = " ".join(f"{v:08x}" for v in pst["block_u32"][6:12])
                    print(f"  +0x47B4..47CB: {u_str}")
                    print(f"  +0x47CC..47E3: {u_str2}")
            fighters = read_pm_fighters(pm, base)
            for pi in sorted(fighters):
                fi = fighters[pi]
                print(
                    f"PM Fighter P{pi+1}: fptr=0x{fi['fptr']:x} ctx78=0x{fi['ctx78']:x} | "
                    f"Body(0x120)=0x{fi['body_obj58']:x} (n={fi['body_cnt']}, cur={fi['body_cur']}) | "
                    f"Face(0x130)=0x{fi['face_obj58']:x} (n={fi['face_cnt']}, cur={fi['face_cur']})"
                )
            for si in (0, 1):
                st = read_slot_state(pm, base, si)
                if not st:
                    print(f"ModelSlot {si}: unavailable")
                    continue
                print(
                    f"ModelSlot {si}: act=0x{st['act_id']:08x} {db.label_for(st['act_id'])} | "
                    f"action_num={st['action_num']} t={st['bt']} fps={st['bfps']} "
                    f"obj58=0x{st['obj58']:x} (map={st['n_map']} cur={st['cur_idx']})"
                )
        finally:
            pm.close()
        return

    pmdb = PhotoModeComboDB(db)
    pmdb.load(with_durations=(sub == "export" or sub == "char"))
    if sub == "stats":
        cat_counts = collections.Counter(c["cat_name"] for c in pmdb.combos)
        total_resolved = len(pmdb.combos)
        print(f"Photo Mode Combo DB: {total_resolved} combos across {len(pmdb.by_char)} fighters (unresolved={len(pmdb.unresolved)})")
        if pmdb.chrsel_check:
            chk = "  ".join(f"{k}={v[0]}/{v[1]}" for k, v in pmdb.chrsel_check.items())
            print(f"CHRSEL table (archive_00 idx=1032): {chk}")
        print("Categories: " + ", ".join(f"{k}={v}" for k, v in cat_counts.most_common()))
        print("Per fighter:")
        row = []
        for ch in sorted(pmdb.by_char):
            row.append(f"{ch}:{len(pmdb.by_char[ch]):3d}")
            if len(row) == 8:
                print("  " + "  ".join(row))
                row = []
        if row:
            print("  " + "  ".join(row))
        if pmdb.unresolved:
            print(f"Unresolved ({len(pmdb.unresolved)}):")
            for item in pmdb.unresolved[:15]:
                print(f"  {item}")
    elif sub == "char" and len(args) >= 2:
        ch = args[1].upper()
        cfilt = args[2].lower() if len(args) > 2 else ""
        items = pmdb.by_char.get(ch, [])
        if cfilt:
            items = [c for c in items if cfilt in c["cat_name"].lower() or cfilt == str(c["cat_id"])]
        print(f"=== {ch} Photo Mode Combos ({len(items)}) ===")
        for c in items:
            st_str = " -> ".join(f"{s['name']}(0x{s['oid']:08x},{s['frames']}f)" for s in c["steps"])
            print(f"  [{c['cat_name']:7s} fl={c['cat_id']:2d}] {c['cmd']:14s} {c['ac_name']:20s} ({len(c['steps'])}) {st_str}")
    elif sub == "export":
        out = args[1] if len(args) > 1 else MOVE_COMBOS_PATH
        pmdb.export_tsv(out)
    else:
        print("Usage: pm stats | pm char <TIN> [cat] | pm export [path] | pm live | pm body [0|1] [filter] | pm face [0|1] [filter] | pm trace")


def main():
    db = MotionDB()
    argv = sys.argv[1:]
    if argv:
        if argv[0].lower() == "db":
            if len(argv) > 1 and argv[1].lower() == "export":
                db.load_from_rdb()
            else:
                db.load_fast()
            cmd_db(argv[1:], db)
        elif argv[0].lower() == "pm":
            db.load_fast()
            cmd_pm(argv[1:], db)
        elif argv[0].lower() == "live":
            db.load_fast()
            cmd_live(argv[1:], db)
        else:
            db.load_fast()
            cmd_db(argv, db)
        return

    db.load_fast()
    print(f"motion_tracer ready ({len(db.entries)} SequentialPlayers, {len(db.collision_ids)} colliding ActionIDs)")
    print("Commands: db stats | db char <TIN> [body|face|all] | db id <N> | db find <q> | db check <oid> | db export")
    print("          pm stats | pm char <TIN> [cat] | pm export [path] | pm live | pm trace")
    print("          live status | live obj58 [0|1] | live tree [0|1] [filter] | live watch [0|1] | live dump [0|1] | q")
    while True:
        try:
            line = input("motion> ").strip()
        except (EOFError, KeyboardInterrupt):
            break
        if not line:
            continue
        parts = line.split()
        cmd = parts[0].lower()
        if cmd in ("q", "quit", "exit"):
            break
        if cmd == "db":
            cmd_db(parts[1:], db)
        elif cmd == "pm":
            cmd_pm(parts[1:], db)
        elif cmd == "live":
            cmd_live(parts[1:], db)
        else:
            print("Unknown command. Try: db stats | pm stats | pm char TIN | live status | q")


if __name__ == "__main__":
    main()
