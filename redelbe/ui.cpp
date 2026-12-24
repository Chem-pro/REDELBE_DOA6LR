#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Utils.h"
#include "redelbe.h"
#include "ui.h"
#include "layer2.h"
#include "game.h"
#include "debug.h"

typedef void (*LSHLayoutType)(void *, uint32_t);
typedef void (*SULType)(void *, uint32_t, void *);
typedef void (*SUMLType)(void *, uint32_t, uint32_t, void *);

static LSHLayoutType layout_show_layout, layout_hide_layout;
static void **playout_object;

struct LayoutInstanceKey
{
	uint32_t hash;
	uint32_t z_order;
	uint8_t from_map;

	bool operator==(const LayoutInstanceKey &o) const
	{
		return hash == o.hash && z_order == o.z_order && from_map == o.from_map;
	}
};

struct LayoutInstanceKeyHash
{
	size_t operator()(const LayoutInstanceKey &k) const
	{
		size_t h = (size_t)k.hash * 1315423911u;
		h ^= (size_t)k.z_order * 2654435761u;
		h ^= (size_t)k.from_map * 0x9e3779b9u;
		return h;
	}
};

// Optional single-purpose toggles exposed in the HUD & Camera tab
static constexpr uint32_t kHashBackdropZ0   = 0x16d94687u; // Background layer (black screen when hidden — opt-in via hide_bg_black!)
static constexpr uint32_t kHashCssBackdrop  = 0xaf19c6aeu; // Blurred DOA Colosseum overlay
static constexpr uint32_t kHashNameplate    = 0xbbf9987cu; // Entire CSS P1/P2 container (chars + names + stats + infinity!)
static constexpr uint32_t kHashSysBanner    = 0xd006f918u; // "Controller disconnected" banner (b3b=1)
static constexpr uint32_t kHashStatBars12   = 0xa37fad03u; // Shared 12-instance layer (also hides CSS char — keep false!)

static std::mutex g_ui_mutex;
static std::atomic<bool> g_ui_hook_active(false);
static bool g_is_layout_hidden = false;
static int g_hide_mode = UI_HIDE_CURATED;
static bool g_hide_beep = true;
static bool g_hide_nameplate = false; // KEEP 0xbbf9987c visible by default so characters stay!
static bool g_hide_sys_banner = true;
static bool g_hide_css_backdrop = false;
static bool g_hide_bg_black = false;  // Opt-in: hides 0x16d94687 + 0xaf19c6ae for characters on pure black!
static bool g_hide_stat_bars = false;
static bool g_skip_system_layouts = true;
static int g_min_z_to_hide = 1;
static bool g_ui_ini_loaded = false;

static std::unordered_set<LayoutInstanceKey, LayoutInstanceKeyHash> g_hidden_instances;
static std::unordered_set<uint32_t> g_hidden_hashes;
static std::unordered_set<uint32_t> g_pinned_visible;
static std::unordered_set<uint32_t> g_manual_hidden;
static std::unordered_set<uint32_t> g_black_never_hide = { kHashBackdropZ0 };
static std::unordered_set<uint32_t> g_extra_hide_from_file;
static std::unordered_set<uint32_t> g_extra_keep_from_file;
static std::unordered_map<uint32_t, std::vector<uint32_t>> g_panes_to_hide; // layout_hash -> pane indices
static std::vector<std::pair<uint32_t, uint32_t>> g_hidden_panes_applied;   // (layout_hash, pane_idx) we hid

static inline bool is_engine_system_hash(uint32_t hash)
{
	return hash == 0xa509d3c4u || hash == 0xd006f918u || hash == 0xf82f8728u;
}

static inline bool is_dedicated_toggle_hash(uint32_t hash)
{
	return hash == kHashNameplate || hash == kHashSysBanner ||
	       hash == kHashCssBackdrop || hash == kHashStatBars12;
}

static const std::unordered_set<uint32_t> kBattleLayouts =
{
	0x68c58d27, 0x44774b37, 0xa3476d26, 0x54861cba,
	0xb6873be6, // tutorial_message
	0x5adeac41, // tutorial_qte
	0xfd532010, 0xd332b554, 0x2b107044, 0x4cfc5638,
	0xd7c47612, 0x1b0565f4,
	0x950e531c, // skill_info
	0x32503255, 0xc0451ada, 0x899e7208, 0xe3ec1bc9,
	0x067e8cce, 0xaaf4fcbf,
	// Added by REDELBE
	0x134067c6, 0x2f6cdd26, 0xb0fb3d01
};

// Verified live via tools/layout_tracer.py (CSS + SSS + Wardrobe)
static const std::unordered_set<uint32_t> kMenuHudLayouts =
{
	0x1c3f5fee, // top header bar (SELECT CHARACTER / WARDROBE CHARACTER)
	0xf403bcba, // 35-fighter portrait grid
	0x696f5827, // 35-fighter roster layer 2
	0x470bc126, // P2 panel
	0xb384f573, // costume thumbnails + LB/RB
	0xf47071c7, // SSS stage list A (n=26)
	0x275fad90, // SSS stage list B (n=26)
	0xdd6728d2, // SSS panel (n=2)
	0xe825f3e2, // SSS panel (n=4)
	0xe452d7df, // bottom button guide (A OK / B Back)
};

static DWORD beep_thread(LPVOID param)
{
	uint64_t param64 = (uint64_t)(uintptr_t)param;
	Beep((DWORD)(param64 >> 32), (DWORD)(param64 & 0xFFFFFFFF));
	return 0;
}

static void AsyncBeep(DWORD frequency, DWORD duration)
{
	CreateThread(nullptr, 0, beep_thread, (void *)(uintptr_t)(duration | ((uint64_t)frequency << 32)), 0, nullptr);
}

static std::string get_redelbe_dir()
{
	std::string p = myself_path;
	if (!p.empty() && p.back() != '\\' && p.back() != '/')
		p.push_back('\\');
	p += "REDELBE\\";
	return p;
}

static std::string get_ini_full_path()
{
	return get_redelbe_dir() + "REDELBE.ini";
}

static void load_hud_lists_locked()
{
	g_black_never_hide.clear();
	g_black_never_hide.insert(kHashBackdropZ0);
	g_extra_hide_from_file.clear();
	g_extra_keep_from_file.clear();
	g_panes_to_hide.clear();

	std::string path = get_redelbe_dir() + "hud_lists.ini";
	FILE *f = std::fopen(path.c_str(), "r");
	if (!f)
		return;

	char line[256];
	std::string sec;
	while (std::fgets(line, sizeof(line), f))
	{
		char *hash_comment = std::strchr(line, '#');
		if (hash_comment) *hash_comment = '\0';
		char *semi = std::strchr(line, ';');
		if (semi) *semi = '\0';

		char *s = line;
		while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
		size_t len = std::strlen(s);
		while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
			s[--len] = '\0';
		if (len == 0)
			continue;

		if (s[0] == '[' && s[len - 1] == ']')
		{
			sec.assign(s + 1, len - 2);
			for (char &ch : sec)
				ch = (char)tolower((unsigned char)ch);
			continue;
		}

		if (sec == "panes_hide")
		{
			char *colon = std::strchr(s, ':');
			if (!colon) continue;
			*colon = '\0';
			char *end1 = nullptr, *end2 = nullptr;
			unsigned long lh = std::strtoul(s, &end1, 0);
			unsigned long pi = std::strtoul(colon + 1, &end2, 0);
			if (end1 != s && end2 != (colon + 1) && lh != 0)
				g_panes_to_hide[(uint32_t)lh].push_back((uint32_t)pi);
			continue;
		}
		char *end = nullptr;
		unsigned long v = std::strtoul(s, &end, 0);
		if (end == s || v == 0)
			continue;
		uint32_t h = (uint32_t)v;
		if (sec == "black")
			g_black_never_hide.insert(h);
		else if (sec == "keep" && !is_dedicated_toggle_hash(h))
			g_extra_keep_from_file.insert(h);
		else if (sec == "hide" && !is_dedicated_toggle_hash(h) && h != kHashBackdropZ0)
			g_extra_hide_from_file.insert(h);
	}
	std::fclose(f);
}

static void parse_pinned_csv_locked(const std::string &csv)
{
	g_pinned_visible.clear();
	const char *s = csv.c_str();
	while (*s)
	{
		while (*s == ' ' || *s == '\t' || *s == ',' || *s == ';') s++;
		if (!*s) break;
		char *end = nullptr;
		unsigned long v = std::strtoul(s, &end, 0);
		if (end == s)
		{
			while (*s && *s != ',' && *s != ';') s++;
			continue;
		}
		if (v != 0)
			g_pinned_visible.insert((uint32_t)v);
		s = end;
	}
}

static void ensure_ui_ini_loaded_locked()
{
	if (g_ui_ini_loaded)
		return;
	g_ui_ini_loaded = true;
	ini.GetIntegerValue("UI", "hide_mode", &g_hide_mode, UI_HIDE_CURATED);
	if (g_hide_mode < UI_HIDE_CURATED || g_hide_mode > UI_HIDE_ALL_SAFE)
		g_hide_mode = UI_HIDE_CURATED;
	ini.GetBooleanValue("UI", "hide_beep", &g_hide_beep, true);
	ini.GetBooleanValue("UI", "hide_nameplate", &g_hide_nameplate, false);
	ini.GetBooleanValue("UI", "hide_sys_banner", &g_hide_sys_banner, true);
	ini.GetBooleanValue("UI", "hide_css_backdrop", &g_hide_css_backdrop, false);
	ini.GetBooleanValue("UI", "hide_bg_black", &g_hide_bg_black, false);
	ini.GetBooleanValue("UI", "hide_stat_bars", &g_hide_stat_bars, false);
	ini.GetBooleanValue("UI", "skip_system_layouts", &g_skip_system_layouts, true);
	ini.GetIntegerValue("UI", "min_z_to_hide", &g_min_z_to_hide, 1);
	if (g_min_z_to_hide < 1)
		g_min_z_to_hide = 1;

	std::string pinned_csv;
	if (ini.GetStringValue("UI", "pinned_layouts", pinned_csv, "") && !pinned_csv.empty())
		parse_pinned_csv_locked(pinned_csv);

	load_hud_lists_locked();
}

static void save_ui_ini_locked()
{
	std::string path = get_ini_full_path();
	char buf[32];
	std::snprintf(buf, sizeof(buf), "%d", g_hide_mode);
	WritePrivateProfileStringA("UI", "hide_mode", buf, path.c_str());
	WritePrivateProfileStringA("UI", "hide_beep", g_hide_beep ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "hide_nameplate", g_hide_nameplate ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "hide_sys_banner", g_hide_sys_banner ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "hide_css_backdrop", g_hide_css_backdrop ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "hide_bg_black", g_hide_bg_black ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "hide_stat_bars", g_hide_stat_bars ? "true" : "false", path.c_str());
	WritePrivateProfileStringA("UI", "skip_system_layouts", g_skip_system_layouts ? "true" : "false", path.c_str());
	std::snprintf(buf, sizeof(buf), "%d", g_min_z_to_hide);
	WritePrivateProfileStringA("UI", "min_z_to_hide", buf, path.c_str());

	std::vector<uint32_t> pins(g_pinned_visible.begin(), g_pinned_visible.end());
	std::sort(pins.begin(), pins.end());
	std::string csv;
	for (size_t i = 0; i < pins.size(); i++)
	{
		if (i > 0) csv += ",";
		char hbuf[16];
		std::snprintf(hbuf, sizeof(hbuf), "0x%08x", pins[i]);
		csv += hbuf;
	}
	WritePrivateProfileStringA("UI", "pinned_layouts", csv.c_str(), path.c_str());
}

struct CachedMemRegion
{
	uintptr_t start = 0;
	uintptr_t end = 0;
	bool writable = false;
};

static inline bool IsValidRangeCached(uintptr_t addr, size_t bytes, bool writable, CachedMemRegion &cache)
{
	if (addr < 0x10000 || addr > 0x00007FFFFFFFFFFFULL - bytes)
		return false;
	if (addr >= cache.start && (addr + bytes) <= cache.end && (!writable || cache.writable))
		return true;
	MEMORY_BASIC_INFORMATION mbi{};
	if (VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) == 0)
		return false;
	if (mbi.State != MEM_COMMIT)
		return false;
	DWORD p = mbi.Protect & 0xFF;
	if (p == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD))
		return false;
	bool can_w = (p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY);
	bool can_r = can_w || (p == PAGE_READONLY || p == PAGE_EXECUTE_READ);
	if (writable ? !can_w : !can_r)
		return false;
	cache.start = (uintptr_t)mbi.BaseAddress;
	cache.end = cache.start + mbi.RegionSize;
	cache.writable = can_w;
	return (addr + bytes) <= cache.end;
}

struct LayoutNodeRef
{
	uint32_t hash;
	uint32_t z_order;
	uint8_t active;
	uint8_t paused;
	uint8_t system_flag;
	uint8_t *vis;
	bool from_map;
};

static void collect_layout_nodes(uintptr_t lo, std::vector<LayoutNodeRef> &out)
{
	out.clear();
	CachedMemRegion rcache;
	if (!lo || !IsValidRangeCached(lo, 0x78, false, rcache))
		return;

	uintptr_t map_head = *(uintptr_t *)(lo + 0x38);
	if (map_head && IsValidRangeCached(map_head, 0x10, false, rcache))
	{
		uintptr_t cur = *(uintptr_t *)map_head;
		std::unordered_set<uintptr_t> seen;
		for (int i = 0; i < 4096 && cur && cur != map_head; i++)
		{
			if (!seen.insert(cur).second) break;
			if (!IsValidRangeCached(cur, 0x40, true, rcache)) break;
			uint8_t *vis = (uint8_t *)(cur + 0x39);
			if (*vis <= 1)
			{
				LayoutNodeRef ref{};
				ref.hash = *(uint32_t *)(cur + 0x10);
				ref.z_order = *(uint32_t *)(cur + 0x30);
				ref.active = *(uint8_t *)(cur + 0x38);
				ref.paused = *(uint8_t *)(cur + 0x3a);
				ref.system_flag = *(uint8_t *)(cur + 0x3b);
				ref.vis = vis;
				ref.from_map = true;
				out.push_back(ref);
			}
			cur = *(uintptr_t *)cur;
		}
	}

	uintptr_t tree_head = *(uintptr_t *)(lo + 0x70);
	if (tree_head && IsValidRangeCached(tree_head, 0x20, false, rcache))
	{
		uintptr_t root = *(uintptr_t *)(tree_head + 0x08);
		if (root && root != tree_head && IsValidRangeCached(root, 0x50, false, rcache))
		{
			std::vector<uintptr_t> stk;
			std::unordered_set<uintptr_t> seen;
			stk.push_back(root);
			int visited = 0;
			while (!stk.empty() && visited < 4096)
			{
				uintptr_t node = stk.back();
				stk.pop_back();
				if (!node || node == tree_head || !seen.insert(node).second) continue;
				if (!IsValidRangeCached(node, 0x50, true, rcache)) continue;
				if (*(uint8_t *)(node + 0x19) != 0) continue;
				visited++;
				uint8_t *vis = (uint8_t *)(node + 0x49);
				if (*vis <= 1)
				{
					LayoutNodeRef ref{};
					ref.hash = *(uint32_t *)(node + 0x20);
					ref.z_order = *(uint32_t *)(node + 0x40);
					ref.active = *(uint8_t *)(node + 0x48);
					ref.paused = *(uint8_t *)(node + 0x4a);
					ref.system_flag = *(uint8_t *)(node + 0x4b);
					ref.vis = vis;
					ref.from_map = false;
					out.push_back(ref);
				}
				uintptr_t left = *(uintptr_t *)(node + 0x00);
				uintptr_t right = *(uintptr_t *)(node + 0x10);
				if (right && right != tree_head && stk.size() < 512) stk.push_back(right);
				if (left && left != tree_head && stk.size() < 512) stk.push_back(left);
			}
		}
	}
}

static bool should_hide_hash_locked(uint32_t hash)
{
	if (g_manual_hidden.count(hash))
		return true;
	if (!g_is_layout_hidden)
		return false;
	if (hash == kHashBackdropZ0)
		return g_hide_bg_black;
	if (hash == kHashCssBackdrop)
		return g_hide_bg_black || g_hide_css_backdrop;
	if (g_black_never_hide.count(hash))
		return false;
	if (g_pinned_visible.count(hash) || g_extra_keep_from_file.count(hash))
		return false;

	// Dedicated toggles apply cleanly in Curated and All-Safe modes
	if (g_hide_mode != UI_HIDE_BATTLE)
	{
		if (hash == kHashNameplate)   return g_hide_nameplate;
		if (hash == kHashSysBanner)   return g_hide_sys_banner;
		if (hash == kHashStatBars12)  return g_hide_stat_bars;
	}

	if (g_hide_mode == UI_HIDE_BATTLE)
		return kBattleLayouts.count(hash) != 0;

	if (g_hide_mode == UI_HIDE_CURATED)
	{
		bool in_battle = layer2_is_in_battle();
		if (in_battle && kBattleLayouts.count(hash) != 0)
			return true;
		return kMenuHudLayouts.count(hash) != 0 ||
		       g_extra_hide_from_file.count(hash) != 0;
	}

	// UI_HIDE_ALL_SAFE
	if (g_skip_system_layouts && is_engine_system_hash(hash))
		return false;
	return true;
}

static bool should_hide_node_locked(const LayoutNodeRef &n)
{
	if (!should_hide_hash_locked(n.hash))
		return false;
	if (g_hide_mode == UI_HIDE_ALL_SAFE && !g_manual_hidden.count(n.hash))
	{
		if (n.active == 0)
			return false;
		if (g_skip_system_layouts && n.system_flag != 0 && n.hash != kHashSysBanner)
			return false;
		if (g_min_z_to_hide > 0 && (int64_t)n.z_order < (int64_t)g_min_z_to_hide)
			return false;
	}
	return true;
}

static void rebuild_hidden_hashes_locked()
{
	g_hidden_hashes.clear();
	for (const auto &k : g_hidden_instances)
		g_hidden_hashes.insert(k.hash);
}

static bool set_layout_pane_hidden_locked(uintptr_t lo, uint32_t layout_hash, uint32_t pane_idx, bool hide, bool *out_was_hidden = nullptr)
{
	CachedMemRegion rc;
	if (!lo || !IsValidRangeCached(lo, 0x78, false, rc))
		return false;
	uintptr_t map_head = *(uintptr_t *)(lo + 0x38);
	if (!map_head || !IsValidRangeCached(map_head, 0x10, false, rc))
		return false;
	uintptr_t cur = *(uintptr_t *)map_head;
	std::unordered_set<uintptr_t> seen;
	for (int i = 0; i < 4096 && cur && cur != map_head; i++)
	{
		if (!seen.insert(cur).second) break;
		if (!IsValidRangeCached(cur, 0x40, false, rc)) break;
		if (*(uint32_t *)(cur + 0x10) == layout_hash)
		{
			uintptr_t obj = *(uintptr_t *)(cur + 0x18);
			if (!obj || !IsValidRangeCached(obj + 0x20, 8, false, rc)) return false;
			uintptr_t o20 = *(uintptr_t *)(obj + 0x20);
			if (!o20 || !IsValidRangeCached(o20 + 0x10, 8, false, rc)) return false;
			uintptr_t p10 = *(uintptr_t *)(o20 + 0x10);
			if (!p10 || !IsValidRangeCached(p10 + 0x18, 0x88, false, rc)) return false;
			uint16_t cnt = *(uint16_t *)(p10 + 0x9a);
			if (pane_idx >= cnt) return false;
			uintptr_t node = *(uintptr_t *)(p10 + 0x28);
			for (uint32_t k = 0; k < pane_idx; k++)
			{
				if (!node || !IsValidRangeCached(node, 0x18, false, rc)) return false;
				node = *(uintptr_t *)(node + 0x08);
			}
			if (!node || !IsValidRangeCached(node, 0x18, false, rc)) return false;
			uintptr_t pane = *(uintptr_t *)(node + 0x10);
			if (!pane || !IsValidRangeCached(pane + 0x104, 4, true, rc)) return false;
			uint32_t *flags = (uint32_t *)(pane + 0x104);
			bool was = (*flags & 0x40u) != 0;
			if (out_was_hidden) *out_was_hidden = was;
			if (hide) *flags |= 0x40u;
			else *flags &= ~0x40u;
			return true;
		}
		cur = *(uintptr_t *)cur;
	}
	return false;
}

static void restore_hidden_instances_locked()
{
	if (playout_object && *playout_object)
	{
		uintptr_t lo = (uintptr_t)(*playout_object);
		std::vector<LayoutNodeRef> nodes;
		collect_layout_nodes(lo, nodes);
		for (const auto &n : nodes)
		{
			if (g_manual_hidden.count(n.hash))
				continue;
			LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
			if (g_hidden_instances.count(k))
				*n.vis = 1;
		}
		for (const auto &hp : g_hidden_panes_applied)
			set_layout_pane_hidden_locked(lo, hp.first, hp.second, false);
	}
	g_hidden_panes_applied.clear();
	g_hidden_instances.clear();
	g_hidden_hashes.clear();
}

static void apply_hide_locked()
{
	if (!playout_object || !(*playout_object))
		return;
	uintptr_t lo = (uintptr_t)(*playout_object);
	std::vector<LayoutNodeRef> nodes;
	collect_layout_nodes(lo, nodes);
	for (const auto &n : nodes)
	{
		if (g_manual_hidden.count(n.hash))
			continue;
		if (!should_hide_node_locked(n))
			continue;
		if (*n.vis == 1)
		{
			LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
			g_hidden_instances.insert(k);
			g_hidden_hashes.insert(n.hash);
			*n.vis = 0;
		}
	}
	// Apply per-pane hides (e.g. nameplates / stat bars / infinity inside 0xbbf9987c while keeping 3D chars!)
	for (const auto &kv : g_panes_to_hide)
	{
		for (uint32_t pi : kv.second)
		{
			bool was = false;
			if (set_layout_pane_hidden_locked(lo, kv.first, pi, true, &was) && !was)
				g_hidden_panes_applied.push_back({ kv.first, pi });
		}
	}
}

static void reapply_if_hidden_locked()
{
	if (!g_is_layout_hidden)
		return;
	restore_hidden_instances_locked();
	apply_hide_locked();
}

static inline void sync_hook_active_locked()
{
	g_ui_hook_active.store(g_is_layout_hidden || !g_manual_hidden.empty(), std::memory_order_relaxed);
}

void ui_set_hud_hidden(bool hidden, bool play_beep)
{
	bool do_beep = false;
	{
		std::lock_guard<std::mutex> lk(g_ui_mutex);
		ensure_ui_ini_loaded_locked();
		if (g_is_layout_hidden == hidden)
			return;
		g_is_layout_hidden = hidden;
		sync_hook_active_locked();
		if (hidden)
			apply_hide_locked();
		else
			restore_hidden_instances_locked();
		do_beep = play_beep && g_hide_beep;
	}
	if (do_beep)
		AsyncBeep(hidden ? 980 : 1250, 45);
}

void toggle_battle_hud()
{
	bool target = false;
	bool do_beep = false;
	{
		std::lock_guard<std::mutex> lk(g_ui_mutex);
		ensure_ui_ini_loaded_locked();
		if (!playout_object || !(*playout_object))
			return;
		g_is_layout_hidden = !g_is_layout_hidden;
		target = g_is_layout_hidden;
		sync_hook_active_locked();
		if (target)
			apply_hide_locked();
		else
			restore_hidden_instances_locked();
		do_beep = g_hide_beep;
	}
	if (do_beep)
		AsyncBeep(target ? 980 : 1250, 45);
}

void toggle_battle_hud_reset()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_mode == UI_HIDE_BATTLE)
	{
		g_is_layout_hidden = false;
		g_hidden_instances.clear();
		g_hidden_hashes.clear();
		sync_hook_active_locked();
	}
}

bool ui_is_hud_hidden()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	return g_is_layout_hidden;
}

void ui_set_hide_mode(int mode)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (mode < UI_HIDE_CURATED || mode > UI_HIDE_ALL_SAFE)
		return;
	if (g_hide_mode == mode)
		return;
	g_hide_mode = mode;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

int ui_get_hide_mode()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_mode;
}

void ui_set_hide_beep(bool enabled)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	g_hide_beep = enabled;
	save_ui_ini_locked();
}

bool ui_get_hide_beep()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_beep;
}

void ui_set_hide_nameplate(bool hide)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_nameplate == hide) return;
	g_hide_nameplate = hide;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_hide_nameplate()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_nameplate;
}

void ui_set_hide_sys_banner(bool hide)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_sys_banner == hide) return;
	g_hide_sys_banner = hide;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_hide_sys_banner()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_sys_banner;
}

void ui_set_hide_css_backdrop(bool hide)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_css_backdrop == hide) return;
	g_hide_css_backdrop = hide;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_hide_css_backdrop()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_css_backdrop;
}

void ui_set_hide_bg_black(bool hide)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_bg_black == hide) return;
	g_hide_bg_black = hide;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_hide_bg_black()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_bg_black;
}

void ui_set_hide_stat_bars(bool hide)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_hide_stat_bars == hide) return;
	g_hide_stat_bars = hide;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_hide_stat_bars()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_hide_stat_bars;
}

void ui_set_skip_system_layouts(bool skip)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (g_skip_system_layouts == skip) return;
	g_skip_system_layouts = skip;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

bool ui_get_skip_system_layouts()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_skip_system_layouts;
}

void ui_set_min_z_to_hide(int min_z)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (min_z < 1) min_z = 1;
	if (g_min_z_to_hide == min_z) return;
	g_min_z_to_hide = min_z;
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

int ui_get_min_z_to_hide()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	return g_min_z_to_hide;
}

void ui_set_layout_pinned(uint32_t hash, bool pinned)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (pinned)
	{
		g_pinned_visible.insert(hash);
		g_manual_hidden.erase(hash);
		sync_hook_active_locked();
		if (playout_object && *playout_object)
		{
			std::vector<LayoutNodeRef> nodes;
			collect_layout_nodes((uintptr_t)(*playout_object), nodes);
			for (const auto &n : nodes)
			{
				if (n.hash == hash)
				{
					LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
					if (g_hidden_instances.erase(k) > 0 || *n.vis == 0)
						*n.vis = 1;
				}
			}
		}
		rebuild_hidden_hashes_locked();
	}
	else
	{
		g_pinned_visible.erase(hash);
		if (g_is_layout_hidden && playout_object && *playout_object)
		{
			std::vector<LayoutNodeRef> nodes;
			collect_layout_nodes((uintptr_t)(*playout_object), nodes);
			for (const auto &n : nodes)
			{
				if (n.hash == hash && should_hide_node_locked(n) && *n.vis == 1)
				{
					LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
					g_hidden_instances.insert(k);
					g_hidden_hashes.insert(n.hash);
					*n.vis = 0;
				}
			}
		}
	}
	save_ui_ini_locked();
}

void ui_set_layout_manual_hidden(uint32_t hash, bool hidden)
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (hidden)
	{
		if (g_black_never_hide.count(hash))
			return;
		g_manual_hidden.insert(hash);
		g_pinned_visible.erase(hash);
		sync_hook_active_locked();
		if (playout_object && *playout_object)
		{
			std::vector<LayoutNodeRef> nodes;
			collect_layout_nodes((uintptr_t)(*playout_object), nodes);
			for (const auto &n : nodes)
				if (n.hash == hash && n.active != 0 && *n.vis == 1)
					*n.vis = 0;
		}
	}
	else
	{
		g_manual_hidden.erase(hash);
		sync_hook_active_locked();
		if (!g_is_layout_hidden && playout_object && *playout_object)
		{
			std::vector<LayoutNodeRef> nodes;
			collect_layout_nodes((uintptr_t)(*playout_object), nodes);
			for (const auto &n : nodes)
				if (n.hash == hash && n.active != 0)
					*n.vis = 1;
		}
	}
}

void ui_restore_all_layouts()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	g_is_layout_hidden = false;
	if (playout_object && *playout_object)
	{
		std::vector<LayoutNodeRef> nodes;
		collect_layout_nodes((uintptr_t)(*playout_object), nodes);
		for (const auto &n : nodes)
		{
			LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
			if (g_hidden_instances.count(k) || g_manual_hidden.count(n.hash))
				*n.vis = 1;
		}
		for (const auto &hp : g_hidden_panes_applied)
			set_layout_pane_hidden_locked((uintptr_t)(*playout_object), hp.first, hp.second, false);
	}
	g_hidden_panes_applied.clear();
	g_hidden_instances.clear();
	g_hidden_hashes.clear();
	g_manual_hidden.clear();
	sync_hook_active_locked();
}

void ui_reload_hud_lists()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	load_hud_lists_locked();
	reapply_if_hidden_locked();
}

void ui_clear_pins()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	g_pinned_visible.clear();
	reapply_if_hidden_locked();
	save_ui_ini_locked();
}

void ui_save_settings()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	save_ui_ini_locked();
}

void ui_snapshot_layouts(std::vector<UiLayoutEntry> &out, uint32_t *out_active, uint32_t *out_visible)
{
	out.clear();
	if (out_active) *out_active = 0;
	if (out_visible) *out_visible = 0;

	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	if (!playout_object || !(*playout_object))
		return;

	std::vector<LayoutNodeRef> nodes;
	collect_layout_nodes((uintptr_t)(*playout_object), nodes);

	std::unordered_map<uint32_t, size_t> by_hash;
	for (const auto &n : nodes)
	{
		auto it = by_hash.find(n.hash);
		bool is_vis = (*n.vis == 1);
		bool is_act = (n.active != 0);
		bool is_sys = (n.system_flag != 0) || is_engine_system_hash(n.hash);
		LayoutInstanceKey k{ n.hash, n.z_order, (uint8_t)(n.from_map ? 1 : 0) };
		bool is_hid = (g_hidden_instances.count(k) != 0);

		if (it == by_hash.end())
		{
			UiLayoutEntry e{};
			e.hash = n.hash;
			e.z_order = n.z_order;
			e.instances = 1;
			e.active = is_act;
			e.visible = is_vis;
			e.paused = (n.paused != 0);
			e.system_flag = is_sys;
			e.from_map = n.from_map;
			e.from_tree = !n.from_map;
			e.pinned_visible = g_pinned_visible.count(n.hash) != 0;
			e.manual_hidden = g_manual_hidden.count(n.hash) != 0;
			e.hidden_by_us = is_hid;
			by_hash[n.hash] = out.size();
			out.push_back(e);
		}
		else
		{
			UiLayoutEntry &e = out[it->second];
			e.instances++;
			if (is_act && (!e.active || n.z_order < e.z_order)) e.z_order = n.z_order;
			else if (!e.active && n.z_order < e.z_order) e.z_order = n.z_order;
			e.active = e.active || is_act;
			e.visible = e.visible || is_vis;
			e.paused = e.paused || (n.paused != 0);
			e.system_flag = e.system_flag || is_sys;
			e.from_map = e.from_map || n.from_map;
			e.from_tree = e.from_tree || !n.from_map;
			e.hidden_by_us = e.hidden_by_us || is_hid;
		}
	}

	std::sort(out.begin(), out.end(), [](const UiLayoutEntry &a, const UiLayoutEntry &b) {
		if (a.active != b.active) return a.active > b.active;
		if (a.z_order != b.z_order) return a.z_order < b.z_order;
		return a.hash < b.hash;
	});

	uint32_t act = 0, vis = 0;
	for (const auto &e : out)
	{
		if (e.active) act++;
		if (e.active && e.visible) vis++;
	}
	if (out_active) *out_active = act;
	if (out_visible) *out_visible = vis;
}

bool ui_dump_active_to_file(char *out_path, size_t out_sz, uint32_t *out_active_count)
{
	std::vector<UiLayoutEntry> snap;
	uint32_t act = 0, vis = 0;
	ui_snapshot_layouts(snap, &act, &vis);
	if (out_active_count) *out_active_count = act;

	std::string path = get_redelbe_dir() + "layout_dump.txt";
	if (out_path && out_sz > 0)
		std::snprintf(out_path, out_sz, "%s", path.c_str());

	FILE *f = std::fopen(path.c_str(), "w");
	if (!f) return false;
	std::fprintf(f, "# DOA6LR Active Layouts Dump  (total=%u active=%u active+visible=%u)\n",
		(unsigned)snap.size(), (unsigned)act, (unsigned)vis);
	for (const auto &e : snap)
	{
		if (!e.active && !e.hidden_by_us && !e.manual_hidden && !e.pinned_visible)
			continue;
		std::fprintf(f, "0x%08x  z=0x%04x  n=%u  %s  %c%c%c%c%s%s%s\n",
			e.hash, e.z_order, e.instances,
			(e.from_map && e.from_tree) ? "MT" : (e.from_map ? "M " : "T "),
			e.active ? 'A' : '-', e.visible ? 'V' : '-',
			e.paused ? 'P' : '-', e.system_flag ? 'S' : '-',
			e.pinned_visible ? "  [PIN]" : "",
			e.manual_hidden ? "  [MAN_HIDE]" : "",
			e.hidden_by_us ? "  [HUD_HIDE]" : "");
	}
	std::fclose(f);
	return true;
}

bool ui_has_layout_object()
{
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	return playout_object != nullptr && (*playout_object) != nullptr;
}

void ui_get_hud_state(UiHudState *out)
{
	if (!out) return;
	std::lock_guard<std::mutex> lk(g_ui_mutex);
	ensure_ui_ini_loaded_locked();
	out->hud_hidden = g_is_layout_hidden;
	out->hide_mode = g_hide_mode;
	out->hide_beep = g_hide_beep;
	out->hide_nameplate = g_hide_nameplate;
	out->hide_sys_banner = g_hide_sys_banner;
	out->hide_css_backdrop = g_hide_css_backdrop;
	out->hide_bg_black = g_hide_bg_black;
	out->hide_stat_bars = g_hide_stat_bars;
	out->skip_system_layouts = g_skip_system_layouts;
	out->min_z_to_hide = g_min_z_to_hide;
	out->has_layout_object = (playout_object != nullptr && (*playout_object) != nullptr);
}

extern "C"
{

PUBLIC void OnLOLocated2(void *addr)
{
	playout_object = (void **)GetAddrFromRel(addr);
}

PUBLIC void SetupLSL(LSHLayoutType orig)
{
	layout_show_layout = orig;
}

PUBLIC void SetupLHL(LSHLayoutType orig)
{
	layout_hide_layout = orig;
}

PUBLIC void layout_show_layout_patched(void *pthis, uint32_t layout)
{
	if (!g_ui_hook_active.load(std::memory_order_relaxed))
	{
		layout_show_layout(pthis, layout);
		return;
	}
	{
		std::lock_guard<std::mutex> lk(g_ui_mutex);
		ensure_ui_ini_loaded_locked();
		// Strictly O(1) hash-set check — zero container traversal, zero VirtualQuery!
		if (should_hide_hash_locked(layout))
		{
			if (g_hide_mode != UI_HIDE_ALL_SAFE || g_hidden_hashes.count(layout) != 0)
			{
				if (g_is_layout_hidden && !g_manual_hidden.count(layout))
					g_hidden_hashes.insert(layout);
				return;
			}
		}
	}
	layout_show_layout(pthis, layout);
}

PUBLIC void layout_hide_layout_patched(void *pthis, uint32_t layout)
{
	if (g_ui_hook_active.load(std::memory_order_relaxed))
	{
		std::lock_guard<std::mutex> lk(g_ui_mutex);
		if (g_is_layout_hidden)
		{
			g_hidden_hashes.erase(layout);
			for (auto it = g_hidden_instances.begin(); it != g_hidden_instances.end(); )
			{
				if (it->hash == layout) it = g_hidden_instances.erase(it);
				else ++it;
			}
		}
	}
	layout_hide_layout(pthis, layout);
}

} // extern "C"
