#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600

#include <windows.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <xinput.h>

#include "PatchUtils.h"
#include "Mutex.h"

#include "redelbe.h"
#include "rdbemu.h"
#include "layer2.h"
#include "extra_overlay.h"
#include "camera_tool.h"
#include "game.h"
#include "ui.h"
#include "misc.h"
#include "debug.h"
#include "mattex_bridge.h"

#include "doa6lr_db_tables.h"
static const std::unordered_map<uint32_t, std::string> &hash_to_costume = kDoa6lrHashToCostume;
static const std::unordered_map<uint32_t, std::string> &hash_to_hair    = kDoa6lrHashToHair;
static const std::unordered_map<uint32_t, std::string> &hash_to_face    = kDoa6lrHashToFace;
static const std::unordered_map<uint32_t, std::string> &hash_to_glasses = kDoa6lrHashToGlasses;
static const std::unordered_map<uint32_t, std::string> &hash_to_stage   = kDoa6lrHashToStage;

static const std::unordered_map<uint32_t, uint32_t> final_stages =
{
	{ 0xfb6cc144, 0xfd2199e3 }, // S0101PIR -> S0102PIR
	{ 0xfd2199e3, 0x099259c5 }, // S0102PIR -> S0199PIR
	{ 0x2b627f14, 0x2d1757b3 }, // S0801LOS -> S0802LOS
	{ 0x2d1757b3, 0x2b627f14 }, // S0802LOS -> S0801LOS
	{ 0xcf8f5330, 0xd1442bcf }, // S0701MUS -> S0702MUS
	{ 0xd1442bcf, 0xddb4ebb1 }, // S0702MUS -> S0799MUS
	{ 0x0d511087, 0x0f05e926 }, // S0301CRM -> S0302CRM
	{ 0x0f05e926, 0x1b76a908 }, // S0302CRM -> S0399CRM
	{ 0x50a99ac9, 0x525e7368 }, // S0501PAS -> S0502PAS
	{ 0x525e7368, 0x50a99ac9 }, // S0502PAS -> S0501PAS
	{ 0xf275f57a, 0xf42ace19 }, // S1101BAM -> S1102BAM
	{ 0xf42ace19, 0x009b8dfb }, // S1102BAM -> S1199BAM
	{ 0x1e5492c9, 0x2c7a2b4a }, // S1601ISL -> S1699ISL		
};

#define MAX_PADS			4
#define LAYER2_KEY		0x21 // F for dinput8
#define HIDE_UI_KEY		0x3F // F5 for dinput8
#define EXTRA_CYCLE_KEY		0x40 // F6 for dinput8
#define EXTRA_FOCUS_KEY		0x41 // F7 for dinput8
#define EXTRA_TOGGLE_KEY	0x42 // F8 for dinput8
#define EXTRA_RELOAD_KEY	0x43 // F9 for dinput8
#define EXTRA_CATEGORY_KEY	0x44 // F10 for dinput8
#define VIRTUAL_L_TRIGGER	0x10000000	

typedef int (* MRCWIType)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, int);
typedef int (* MCCType)(void *, uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint32_t (* MGDGType)(void *, uint32_t);
typedef uint32_t (* VGHType)(void *, uint32_t, uint32_t, uint32_t);
typedef bool (* VGBType)(void *, uint32_t, uint32_t, uint32_t);
typedef uintptr_t (* LPAType)(void *, uint32_t, const char *, uint32_t);
typedef bool (* ICMType)(void *, uintptr_t, uintptr_t, uintptr_t);
typedef void (* BIType)(void *);
typedef void (* BFType)(void *);
typedef void (* BNMType)(void *);
typedef void (* BRMType)(void *);
typedef void * (*SRType)(void *, GameCharSlot *, void *, uint32_t, bool, bool, uintptr_t, uint8_t);
typedef uint32_t (*SRSType)(void *, void *, bool, bool);
typedef void (* CISLType)(void *obj, uint32_t costume, uint32_t player_index);
typedef void (* CRDSLType)(void *obj, uint32_t player_index);
typedef uint32_t (* CGDHLIHType)(void *obj, uint32_t player_index, uint32_t list_index); // returns hair hash
typedef uint32_t (* CGDHLSType)(void *obj, uint32_t player_index); // returns list size
typedef uint32_t (* CGDFMType)(uint32_t costume, uint32_t hair, uint32_t unk); // returns face hash
typedef uint32_t (* OGCRFCType)();
typedef void (* LSPTUType)(void *obj, uintptr_t unused, uint32_t pane_id, uint32_t r9, uint32_t sp_20, const char *text);
typedef void (* LSPTIIType)(void *, uint32_t, uint32_t, uint32_t, const char *, uint32_t, uint32_t);
typedef void * (*LSType)(void *, void *, uint32_t, uint32_t, void *);
typedef void (* SSPType)(void *, void *, void *, uint32_t);
typedef uint32_t (* GCSBGMType)();
typedef void (* LSDType)(void *, void *, uint16_t, bool);
typedef void * (* CLRIType)(void *pthis, void *unk2, uint8_t char_code, GameCharSlot2 *slot, uint8_t unk5);
typedef bool (* EventFuncType)(void *);
typedef void * (* GPMAOType)(uint32_t);
typedef void (* BR1Type)(uint8_t *, void *);
typedef void (* BR2Type)(void *, uint8_t);
typedef uint32_t (* GRFType)(void *, uint32_t, int);
typedef uint32_t (* GRHType)(void *, uint32_t, uint32_t, int);
typedef void * (* LCType)(void *);

typedef DWORD (* XIGSType)(DWORD, XINPUT_STATE *);
typedef HRESULT (* DI8GDSType)(void *, DWORD, LPVOID);

static MRCWIType model_request_character_with_id;
static MCCType model_character_completed;
static MGDGType model_get_default_glasses;
static VGHType var_get_hash;
static VGBType var_get_boolean;
static LPAType layout_play_anime;
static ICMType is_cached_model, is_cached_face;

static BIType battle_initialize;
static BFType battle_finalize;
static BNMType battle_next_match;
static BRMType battle_rematch;
static SRType select_randomness;
static SRSType select_randomness_stage;

static CISLType mode_closet_initialize_select_list;
static CRDSLType mode_closet_reset_detail_select_list;
static CGDHLIHType mode_closet_get_detail_hair_list_item_hash;
static CGDHLSType mode_closet_get_detail_hair_list_size;
static CGDFMType mode_closet_get_different_face_model;
static OGCRFCType mode_option_get_character_random_filter_count;

static LSPTUType layout_set_pane_text_utf8;
static LSPTIIType layout_set_pane_texture_ii;

static LSType load_stage;
static SSPType set_stage_params;
static GCSBGMType get_current_stage_bgm;

static LSDType load_slot_data;

CLRIType CharacterLoadRequestImpl_ctor;

static XIGSType XInputGetState_Orig;

static EventFuncType OnCharacterBreak, OnCharacterTransform;
static GPMAOType get_player_mao;

static BR1Type break_requirement1;
static BR2Type break_requirement2;

static GRFType get_related_face;
static GRHType get_related_hair;
static LCType load_costumes;

extern "C" PUBLIC int model_request_character_with_id_patched(void *pthis, uint32_t player_index, uint32_t chara_hash, uint32_t costume_hash, uint32_t face_hash, uint32_t hair_hash, uint32_t color, int hair_color);

static void **pmodel_object;
static void **pcloset_object;
static void **playout_object;
//static void **poption_object;
static void **pdamaged_character_event_object;
static std::atomic<bool> g_disable_cache_now(false);
static std::atomic<DWORD> g_disable_cache_tid(0);
static std::atomic<uint64_t> g_disable_cache_until_ms(0);
static std::atomic<bool> g_saw_battle(false);
static std::atomic<uint64_t> g_post_battle_trace_until_ms(0);
static std::atomic<int> g_post_battle_trace_count(0);
static std::atomic<void *> g_last_mrcwi_pthis(nullptr);
static std::atomic<uint32_t> g_active_work_cos[NUM_PLAYERS];
static std::atomic<uint32_t> g_active_work_face[NUM_PLAYERS];
static std::atomic<uint32_t> g_active_work_hair[NUM_PLAYERS];
static std::atomic<DWORD> g_reqm_owner_tid(0);
static std::atomic<uint64_t> g_reqm_enter_ms(0);
static std::atomic<uint64_t> g_diag_start_ms(0);

struct DiagEvent
{
	uint64_t rel_ms;
	DWORD tid;
	char tag[20];
	char text[192];
};

static const size_t kDiagEventCap = 256;
static std::mutex g_diag_ev_mutex;
static DiagEvent g_diag_events[kDiagEventCap];
static size_t g_diag_ev_head = 0;
static size_t g_diag_ev_count = 0;

static void diag_push_event(const char *tag, const char *fmt, ...)
{
	uint64_t now = GetTickCount64();
	uint64_t start = g_diag_start_ms.load(std::memory_order_relaxed);
	if (start == 0)
	{
		g_diag_start_ms.compare_exchange_strong(start, now, std::memory_order_relaxed);
		start = g_diag_start_ms.load(std::memory_order_relaxed);
	}
	DiagEvent ev;
	ev.rel_ms = (now >= start) ? (now - start) : 0;
	ev.tid = GetCurrentThreadId();
	snprintf(ev.tag, sizeof(ev.tag), "%s", tag ? tag : "EV");
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(ev.text, sizeof(ev.text), fmt ? fmt : "", ap);
	va_end(ap);

	std::lock_guard<std::mutex> lk(g_diag_ev_mutex);
	g_diag_events[g_diag_ev_head] = ev;
	g_diag_ev_head = (g_diag_ev_head + 1) % kDiagEventCap;
	if (g_diag_ev_count < kDiagEventCap)
		g_diag_ev_count++;
}

static bool diag_safe_read(const void *src, void *dst, size_t sz)
{
	if (!src || !dst || sz == 0)
		return false;
	uintptr_t addr = (uintptr_t)src;
	if (addr < 0x10000ULL)
		return false;
	uint8_t *out = (uint8_t *)dst;
	size_t done = 0;
	while (done < sz)
	{
		uintptr_t cur = addr + done;
		MEMORY_BASIC_INFORMATION mbi;
		if (VirtualQuery((const void *)cur, &mbi, sizeof(mbi)) == 0)
			return false;
		if (mbi.State != MEM_COMMIT)
			return false;
		if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))
			return false;
		uintptr_t reg_end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
		if (cur >= reg_end)
			return false;
		size_t avail = reg_end - cur;
		size_t step = (sz - done < avail) ? (sz - done) : avail;
		memcpy(out + done, (const void *)cur, step);
		done += step;
	}
	return true;
}

static bool diag_read_slot_hdr(const void *obj, uint32_t *o8, uint32_t *oc, uint32_t *o10, uint32_t *o18)
{
	uintptr_t addr = (uintptr_t)obj;
	if (addr < 0x10000ULL || addr > 0x00007FFFFFFFFFE0ULL)
		return false;
	const uint8_t *p = (const uint8_t *)obj;
	if (o8)  memcpy(o8,  p + 0x08, 4);
	if (oc)  *oc = p[0x0c];
	if (o10) memcpy(o10, p + 0x10, 4);
	if (o18) memcpy(o18, p + 0x18, 4);
	return true;
}

static uint64_t diag_qpc_us()
{
	static uint64_t s_freq = 0;
	if (s_freq == 0)
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		s_freq = (f.QuadPart > 0) ? (uint64_t)f.QuadPart : 1ULL;
	}
	LARGE_INTEGER c;
	QueryPerformanceCounter(&c);
	return ((uint64_t)c.QuadPart * 1000000ULL) / s_freq;
}

static std::mutex g_last_req_mutex;
static Layer2Mod *g_last_req_cos_mod[NUM_PLAYERS] = {};
static Layer2Mod *g_last_req_hair_mod[NUM_PLAYERS] = {};
static Layer2Mod *g_last_req_face_mod[NUM_PLAYERS] = {};
static uint32_t g_last_req_work_cos[NUM_PLAYERS] = {};
static uint32_t g_last_req_work_face[NUM_PLAYERS] = {};
static uint32_t g_last_req_work_hair[NUM_PLAYERS] = {};
static std::vector<Layer2Mod *> g_last_req_extras[NUM_PLAYERS];

static inline uintptr_t ptr_to_rva(void *p)
{
	static uintptr_t s_base = (uintptr_t)GetModuleHandleW(nullptr);
	uintptr_t addr = (uintptr_t)p;
	return (addr >= s_base) ? (addr - s_base) : addr;
}

static void start_post_battle_trace(const char *reason)
{
	g_post_battle_trace_count.store(0, std::memory_order_relaxed);
	g_post_battle_trace_until_ms.store(GetTickCount64() + 30000ULL, std::memory_order_relaxed);
	DPRINTF("PBTRACE: start (%s) tid=%lu\n", reason, (unsigned long)GetCurrentThreadId());
}

static bool pb_trace_take()
{
	if (GetTickCount64() >= g_post_battle_trace_until_ms.load(std::memory_order_relaxed))
		return false;
	return g_post_battle_trace_count.fetch_add(1, std::memory_order_relaxed) < 240;
}

static void arm_disable_cache_window(uint64_t duration_ms)
{
	uint64_t target = GetTickCount64() + duration_ms;
	uint64_t cur = g_disable_cache_until_ms.load(std::memory_order_relaxed);
	while (target > cur && !g_disable_cache_until_ms.compare_exchange_weak(cur, target, std::memory_order_relaxed)) {}
}

static bool is_cache_disabled()
{
	if (g_disable_cache_now.load(std::memory_order_relaxed))
		return true;
	return GetTickCount64() < g_disable_cache_until_ms.load(std::memory_order_relaxed);
}

static bool should_bypass_cache_for_caller(void *ret_addr)
{
	uintptr_t rva = ptr_to_rva(ret_addr);
	// Never force readiness polls (ICM callers 0x22de3f9 / 0x22f273a) to return false.
	if (rva == 0x22de3feULL || rva == 0x22f273fULL)
		return false;
	if (g_disable_cache_now.load(std::memory_order_relaxed) &&
		g_disable_cache_tid.load(std::memory_order_relaxed) == GetCurrentThreadId())
	{
		return true;
	}
	if (GetTickCount64() < g_disable_cache_until_ms.load(std::memory_order_relaxed))
	{
		// Only bypass inside MRCWI / requestModelSlot / requestHairSlot.
		return (rva == 0x22dd770ULL || rva == 0x22f1ac6ULL || rva == 0x22f1f36ULL || rva == 0x22f212eULL);
	}
	return false;
}

static void reset_last_model_request_cache(int player_index)
{
	std::lock_guard<std::mutex> lk(g_last_req_mutex);
	if (player_index >= 0 && player_index < NUM_PLAYERS)
	{
		g_last_req_cos_mod[player_index] = nullptr;
		g_last_req_hair_mod[player_index] = nullptr;
		g_last_req_face_mod[player_index] = nullptr;
		g_last_req_work_cos[player_index] = 0;
		g_last_req_work_face[player_index] = 0;
		g_last_req_work_hair[player_index] = 0;
		g_last_req_extras[player_index].clear();
	}
	else
	{
		for (int i = 0; i < NUM_PLAYERS; i++)
		{
			g_last_req_cos_mod[i] = nullptr;
			g_last_req_hair_mod[i] = nullptr;
			g_last_req_face_mod[i] = nullptr;
			g_last_req_work_cos[i] = 0;
			g_last_req_work_face[i] = 0;
			g_last_req_work_hair[i] = 0;
			g_last_req_extras[i].clear();
		}
	}
}
static int css_index = -1;
static int dss_index = -1;
static bool in_sss = false;
static bool listener_installed = false;
static bool in_battle;

static WORD previous_buttons[MAX_PADS+1]; // Will use the extra entry for keyboard
static uint8_t previous_keys[256] = {};
static int extra_key_cycle = EXTRA_CYCLE_KEY;
static int extra_key_focus = EXTRA_FOCUS_KEY;
static int extra_key_toggle = EXTRA_TOGGLE_KEY;
static int extra_key_reload = EXTRA_RELOAD_KEY;
static int extra_key_category = EXTRA_CATEGORY_KEY;
static int extra_key_menu = EXTRA_MENU_KEY;
static bool enable_extra_menu = true;

static std::unordered_map<uint64_t, Layer2Slot *> slots;
static Layer2Slot *player_slots[NUM_PLAYERS];
static Layer2Slot saved_random_slots[NUM_PLAYERS]{{0, 0, 0}, { 0, 0, 0} };
static RandomQueue rqueue;
static bool old_random_mode;
// Vars used by new random approach
static bool player1_random, player2_random;
static int next_player_index; // 0 or 1. -1 to disable
static int fight_num;
//

static bool got_battle_costume;

static std::unordered_map<uint32_t, Layer2StageSlot *> stage_slots;
static Layer2StageSlot *stage_slot;
static RandomStageQueue rqueue_stages;

static Mutex reqm_mutex;

static bool enable_random_costume_mods;
static bool enable_random_underwear;
static bool enable_random_hair;
static bool enable_random_glasses;
static float random_hair_chance;
static float random_glasses_chance;
static bool allow_random_hair_mods;
static bool enable_random_stage_mods;

static bool slot_info_in_css, slot_info_in_sss;

static std::vector<std::vector<uint32_t>> random_glasses_list;

static uint32_t survival_stage; // This is the one that will be patched into the exe, can only be a valid game stage
static uint32_t survival_stage_slot;
static uint32_t survival_stage_work;
static std::string survival_stage_mod_str; // only to be used by layer2_add_mod and layer2_finalization
static uint32_t *p_survival_stage; // only to be used by layer2_finalization and OnSurvivalStageLocated
static Layer2Mod *survival_stage_mod = nullptr; 

static std::unordered_map<uint32_t, uint32_t> defaults_faces, defaults_hairs, mapped_face;

static bool transform_p1, transform_p2;

static thread_local int g_loading_player_index = -1;

struct ScopedLoadingPlayer
{
	int prev_index;
	explicit ScopedLoadingPlayer(int player_idx) : prev_index(g_loading_player_index)
	{
		g_loading_player_index = player_idx;
	}
	~ScopedLoadingPlayer()
	{
		g_loading_player_index = prev_index;
	}
};

struct PlayerCharaOverrides
{
	Layer2Mod *costume_mod = nullptr;
	Layer2Mod *hair_mod = nullptr;
	Layer2Mod *face_mod = nullptr;
};

static Mutex extras_mutex;
static std::unordered_map<uint32_t, std::vector<Layer2ExtraItem>> extra_mods_by_char;
static std::unordered_map<uint64_t, Layer2ExtraState> extra_states;
static std::vector<Layer2Mod *> all_layer2_mods;
static std::unordered_map<uint64_t, PlayerCharaOverrides> g_chara_overrides;
static std::unordered_map<uint32_t, std::vector<Layer2Mod *>> g_costume_mods_by_char;
static std::unordered_map<uint32_t, std::vector<Layer2Mod *>> g_hair_mods_by_char;
static std::unordered_map<uint32_t, std::vector<Layer2Mod *>> g_face_mods_by_char;
static Mutex overlay_data_mutex;
static DWORD g_main_dinput_tid = 0;

static inline uint64_t make_chara_player_key(int player_index, uint32_t chara_owner)
{
	return (uint64_t)chara_owner | ((uint64_t)(uint32_t)player_index << 32);
}

static Layer2Mod *resolve_effective_costume_mod(int player_index, Layer2Slot *slot)
{
	if (!slot || player_index < 0 || player_index >= NUM_PLAYERS)
		return nullptr;
	if (slot->chara_owner != 0)
	{
		auto it = g_chara_overrides.find(make_chara_player_key(player_index, slot->chara_owner));
		if (it != g_chara_overrides.end() && it->second.costume_mod && !it->second.costume_mod->live_disabled)
			return it->second.costume_mod;
	}
	if (slot->mod_index >= 0 && slot->mod_index < (int)slot->mods.size())
	{
		Layer2Mod *m = slot->mods[slot->mod_index];
		return (m && !m->live_disabled) ? m : nullptr;
	}
	return nullptr;
}

static Layer2Mod *resolve_effective_hair_mod(int player_index, Layer2Slot *slot)
{
	if (!slot || player_index < 0 || player_index >= NUM_PLAYERS)
		return nullptr;
	if (slot->chara_owner != 0)
	{
		auto it = g_chara_overrides.find(make_chara_player_key(player_index, slot->chara_owner));
		if (it != g_chara_overrides.end() && it->second.hair_mod && !it->second.hair_mod->live_disabled)
			return it->second.hair_mod;
	}
	auto it_h = slot->hair_map.find(slot->current_hair);
	if (it_h != slot->hair_map.end() && it_h->second)
	{
		Layer2HairSlot *hs = it_h->second;
		if (hs->mod_index >= 0 && hs->mod_index < (int)hs->mods.size())
		{
			Layer2Mod *m = hs->mods[hs->mod_index];
			return (m && !m->live_disabled) ? m : nullptr;
		}
	}
	return nullptr;
}

static Layer2Mod *resolve_effective_face_mod(int player_index, Layer2Slot *slot)
{
	if (!slot || player_index < 0 || player_index >= NUM_PLAYERS || slot->chara_owner == 0)
		return nullptr;
	auto it = g_chara_overrides.find(make_chara_player_key(player_index, slot->chara_owner));
	if (it != g_chara_overrides.end() && it->second.face_mod && !it->second.face_mod->live_disabled)
		return it->second.face_mod;
	return nullptr;
}

static bool cycle_mod_vector(const std::vector<Layer2Mod *> &list, Layer2Mod *cur, bool forward, Layer2Mod *&out_next)
{
	std::vector<Layer2Mod *> avail;
	avail.reserve(list.size());
	for (Layer2Mod *m : list)
	{
		if (m && !m->live_disabled)
			avail.push_back(m);
	}
	if (avail.empty())
		return false;
	int cur_idx = -1;
	for (int i = 0; i < (int)avail.size(); i++)
	{
		if (avail[i] == cur) { cur_idx = i; break; }
	}
	int n = (int)avail.size();
	int next_idx = forward ? (cur_idx + 1) : (cur_idx - 1);
	if (next_idx >= n) next_idx = -1;
	if (next_idx < -1) next_idx = n - 1;
	out_next = (next_idx >= 0) ? avail[next_idx] : nullptr;
	return (out_next != cur);
}

static uint32_t get_cmn_owner_hash()
{
	static uint32_t cmn_hash = 0;
	if (cmn_hash == 0)
		cmn_hash = hash_func("CMN");
	return cmn_hash;
}

// Caller must hold extras_mutex.
static Layer2ExtraState *get_extra_state_locked(int player_index, uint32_t chara_owner, bool create_if_any)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || chara_owner == 0)
		return nullptr;

	uint64_t key = (uint64_t)chara_owner | ((uint64_t)(uint32_t)player_index << 32);
	auto it = extra_states.find(key);
	if (it != extra_states.end())
		return it->second.items.empty() ? nullptr : &it->second;

	if (!create_if_any)
		return nullptr;

	Layer2ExtraState state;
	auto it_char = extra_mods_by_char.find(chara_owner);
	if (it_char != extra_mods_by_char.end())
	{
		for (const Layer2ExtraItem &item : it_char->second)
			state.items.push_back(item);
	}

	uint32_t cmn_owner = get_cmn_owner_hash();
	if (chara_owner != cmn_owner)
	{
		auto it_cmn = extra_mods_by_char.find(cmn_owner);
		if (it_cmn != extra_mods_by_char.end())
		{
			for (const Layer2ExtraItem &item : it_cmn->second)
				state.items.push_back(item);
		}
	}

	state.SyncSize();
	if (state.items.empty())
		return nullptr;

	auto res = extra_states.emplace(key, std::move(state));
	return &res.first->second;
}

static bool extra_next_category_for_player(int player_index, uint32_t chara_owner, bool forward)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, true);
	return st ? st->NextCategory(forward) : false;
}

static bool extra_cycle_for_player(int player_index, uint32_t chara_owner, bool forward)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, true);
	return st ? st->Cycle(forward) : false;
}

static bool extra_next_focus_for_player(int player_index, uint32_t chara_owner, bool forward)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, true);
	return st ? st->NextFocus(forward) : false;
}

static bool extra_toggle_focused_for_player(int player_index, uint32_t chara_owner)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, true);
	return st ? st->ToggleFocused() : false;
}

static bool extra_clear_category_for_player(int player_index, uint32_t chara_owner)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, false);
	if (!st)
		return false;
	if (st->ClearCategory())
		return true;
	return st->ClearAll();
}

static bool extra_clear_all_for_player(int player_index, uint32_t chara_owner)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, false);
	return st ? st->ClearAll() : false;
}

static std::string get_extra_summary_for_player(int player_index, uint32_t chara_owner)
{
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, chara_owner, true);
	return st ? st->BuildSummaryText() : std::string();
}

static std::vector<Layer2Mod *> get_active_extras_for_player(int player_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return {};
	Layer2Slot *slot = player_slots[player_index];
	if (!slot)
		return {};

	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, false);
	return st ? st->GetActiveMods() : std::vector<Layer2Mod *>();
}

static std::mutex g_color_mutex;
static std::unordered_map<std::string, int> g_mod_color_choice[NUM_PLAYERS];

static int get_mod_color_choice(int player_index, const std::string &mod_name)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || mod_name.empty())
		return 0;
	std::lock_guard<std::mutex> lk(g_color_mutex);
	std::unordered_map<std::string, int>::const_iterator it = g_mod_color_choice[player_index].find(mod_name);
	return (it != g_mod_color_choice[player_index].end()) ? it->second : 0;
}

static void fill_overlay_mod_colors(int player_index, const std::string &mod_name, int &out_active, std::vector<OverlayColorSwatch> &out_colors)
{
	out_active = 0;
	out_colors.clear();
	if (mod_name.empty())
		return;
	int cnt = RedelbeMatTex_GetModColorCount(mod_name.c_str());
	if (cnt <= 0)
		return;
	out_colors.reserve((size_t)cnt);
	char nbuf[128];
	for (int i = 0; i < cnt; i++)
	{
		nbuf[0] = '\0';
		uint32_t rgb = 0x808080u;
		if (RedelbeMatTex_GetModColorInfo(mod_name.c_str(), i, nbuf, sizeof(nbuf), &rgb))
			out_colors.push_back(OverlayColorSwatch(nbuf[0] ? std::string(nbuf) : ("Color " + std::to_string(i + 1)), rgb));
		else
			out_colors.push_back(OverlayColorSwatch("Color " + std::to_string(i + 1), rgb));
	}
	int sel = get_mod_color_choice(player_index, mod_name);
	if (sel < 0) sel = 0;
	if (sel >= (int)out_colors.size()) sel = (int)out_colors.size() - 1;
	out_active = sel;
}

static uint32_t resolve_mod_slot_for_player_color(int player_index, const Layer2Mod *mod, uint32_t orig_slot, uint32_t fallback_work)
{
	if (!mod || orig_slot == 0)
		return fallback_work;
	int cidx = get_mod_color_choice(player_index, mod->name);
	uint32_t priv = RedelbeMatTex_GetModPrivateSlotForColorPlayer(mod->name.c_str(), orig_slot, cidx, player_index);
	return (priv != 0) ? priv : fallback_work;
}

static uint32_t get_active_face_work_override(int player_index, uint32_t current_face)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || extra_mods_by_char.empty() || current_face == 0)
		return 0;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return 0;
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, false);
	if (!st)
		return 0;
	for (size_t i = 0; i < st->items.size() && i < st->enabled.size(); i++)
	{
		if (st->enabled[i] && !(st->items[i].mod && st->items[i].mod->live_disabled) &&
			st->items[i].category == "Face" && st->items[i].work_extra != 0 &&
			(st->items[i].slot_extra == current_face || (st->items[i].mod && st->items[i].mod->slot_face == current_face)))
		{
			return resolve_mod_slot_for_player_color(player_index, st->items[i].mod, st->items[i].slot_extra, st->items[i].work_extra);
		}
	}
	return 0;
}

static uint32_t resolve_effective_work_costume(int player_index, Layer2Slot *slot, Layer2Mod *cur_cos_mod)
{
	if (cur_cos_mod && cur_cos_mod->work_costume != 0)
		return resolve_mod_slot_for_player_color(player_index, cur_cos_mod, cur_cos_mod->slot_costume, cur_cos_mod->work_costume);
	return slot ? slot->GetWorkCostume() : 0;
}

static uint32_t resolve_effective_work_hair(int player_index, Layer2Slot *slot, Layer2Mod *cur_cos_mod, Layer2Mod *cur_hair_mod)
{
	if (cur_hair_mod && cur_hair_mod->work_hair != 0)
		return resolve_mod_slot_for_player_color(player_index, cur_hair_mod, cur_hair_mod->slot_hair, cur_hair_mod->work_hair);
	if (cur_cos_mod && cur_cos_mod->work_hair != 0 && slot && cur_cos_mod->slot_hair == slot->current_hair)
		return resolve_mod_slot_for_player_color(player_index, cur_cos_mod, cur_cos_mod->slot_hair, cur_cos_mod->work_hair);
	return slot ? slot->current_hair : 0;
}

static uint32_t resolve_effective_work_face(int player_index, Layer2Slot *slot, Layer2Mod *cur_cos_mod, Layer2Mod *cur_hair_mod, Layer2Mod *cur_face_mod)
{
	if (cur_face_mod && cur_face_mod->work_face != 0)
		return resolve_mod_slot_for_player_color(player_index, cur_face_mod, cur_face_mod->slot_face, cur_face_mod->work_face);
	if (cur_hair_mod && cur_hair_mod->work_face != 0 && slot && cur_hair_mod->slot_face == slot->current_face)
		return resolve_mod_slot_for_player_color(player_index, cur_hair_mod, cur_hair_mod->slot_face, cur_hair_mod->work_face);
	if (cur_cos_mod && cur_cos_mod->work_face != 0 && slot && cur_cos_mod->slot_face == slot->current_face)
		return resolve_mod_slot_for_player_color(player_index, cur_cos_mod, cur_cos_mod->slot_face, cur_cos_mod->work_face);
	if (slot)
	{
		uint32_t face_override = get_active_face_work_override(player_index, slot->current_face);
		return (face_override != 0) ? face_override : slot->current_face;
	}
	return 0;
}

static std::vector<uint32_t> get_active_extra_work_hashes(int player_index, uint32_t orig_cos)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || extra_mods_by_char.empty())
		return {};

	uint32_t owner = 0;
	if (player_slots[player_index])
		owner = player_slots[player_index]->chara_owner;
	if (owner == 0 && orig_cos != 0)
	{
		auto itSlot = slots.find((uint64_t)orig_cos | ((uint64_t)(uint32_t)player_index << 32));
		if (itSlot != slots.end() && itSlot->second)
			owner = itSlot->second->chara_owner;
	}
	if (owner == 0)
		return {};

	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, owner, false);
	if (!st)
		return {};
	std::vector<uint32_t> out;
	for (size_t i = 0; i < st->items.size() && i < st->enabled.size(); i++)
	{
		if (!st->enabled[i] || (st->items[i].mod && st->items[i].mod->live_disabled))
			continue;
		if (st->items[i].category == "Face" && st->items[i].mod && st->items[i].mod->slot_face == st->items[i].slot_extra)
			continue;
		uint32_t w = resolve_mod_slot_for_player_color(player_index, st->items[i].mod, st->items[i].slot_extra, st->items[i].work_extra);
		if (w != 0 && std::find(out.begin(), out.end(), w) == out.end())
			out.push_back(w);
	}
	return out;
}

static void sync_layer2_extras_for_player(int player_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	rdbemu_set_layer2_extras(get_active_extras_for_player(player_index), player_index);
}

static bool is_registered_extra_work_hash(uint32_t id)
{
	if (id == 0 || extra_mods_by_char.empty())
		return false;

	MutexLocker lock(&extras_mutex);
	for (const auto &kv : extra_mods_by_char)
	{
		for (const Layer2ExtraItem &item : kv.second)
		{
			if (item.work_extra == id || item.slot_extra == id)
				return true;
		}
	}
	return false;
}

static std::atomic<uint32_t> g_pending_overlay_reload_mask(0);
static std::atomic<bool> g_pending_stage_info_refresh(false);
static void reload_player_in_css(int active_index);
void show_slot_info(Layer2Slot *slot);
void show_stage_slot_info(Layer2StageSlot *slot);

static std::string resolve_display_name(const std::string &raw_name, const std::unordered_map<uint32_t, std::string> &table, uint32_t hash)
{
	auto it = table.find(hash);
	if (it != table.end() && !it->second.empty())
		return it->second;
	if (!raw_name.empty())
		return raw_name;
	if (hash == 0)
		return std::string();
	return Utils::UnsignedToHexString(hash, true);
}

static std::string get_chara_code_for_owner(uint32_t owner)
{
	if (owner == 0)
		return std::string();
	if (owner == get_cmn_owner_hash())
		return "CMN";
	uint8_t cid = character_hash_to_id(owner);
	if (cid < CHAR_NUM)
		return character_id_to_prefix(cid);
	return Utils::UnsignedToHexString(owner, true);
}

static Layer2Mod *safe_get_hair_mod(Layer2Slot *slot, uint32_t hair_hash)
{
	if (!slot || hair_hash == 0)
		return nullptr;
	auto it = slot->hair_map.find(hair_hash);
	if (it == slot->hair_map.end() || !it->second)
		return nullptr;
	Layer2HairSlot *hs = it->second;
	if (hs->mod_index < 0 || hs->mod_index >= (int)hs->mods.size())
		return nullptr;
	Layer2Mod *m = hs->mods[hs->mod_index];
	return (m && !m->live_disabled) ? m : nullptr;
}

static int find_mod_index(const std::vector<Layer2Mod *> &mods, const Layer2Mod *target)
{
	for (size_t i = 0; i < mods.size(); i++)
	{
		if (mods[i] == target)
			return (int)i;
	}
	return -1;
}

static void queue_overlay_reload_for_player(int player_index)
{
	if (player_index >= 0 && player_index < NUM_PLAYERS)
		g_pending_overlay_reload_mask.fetch_or(1u << player_index);
}

static std::string normalize_enabled_mod_key(std::string s)
{
	for (char &ch : s)
	{
		if (ch == '\\') ch = '/';
		ch = (char)std::tolower((unsigned char)ch);
	}
	while (!s.empty() && (s.front() == '/' || s.front() == ' ' || s.front() == '\t'))
		s.erase(s.begin());
	while (!s.empty() && (s.back() == '/' || s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
		s.pop_back();
	return s;
}

static bool poll_enabled_mods_ini(bool force)
{
	static ULONGLONG s_last_check_ms = 0;
	static bool s_has_stat = false;
	static bool s_file_existed = false;
	static FILETIME s_last_mtime = {};
	static DWORD s_last_size = 0;

	ULONGLONG now = GetTickCount64();
	if (!force && now - s_last_check_ms < 500)
		return false;
	s_last_check_ms = now;

	const char *ini_path = "REDELBE/enabled_mods.ini";
	WIN32_FILE_ATTRIBUTE_DATA fad = {};
	bool exists = (GetFileAttributesExA(ini_path, GetFileExInfoStandard, &fad) != 0);
	if (!force && s_has_stat && exists == s_file_existed)
	{
		if (!exists)
			return false;
		if (fad.ftLastWriteTime.dwLowDateTime == s_last_mtime.dwLowDateTime &&
			fad.ftLastWriteTime.dwHighDateTime == s_last_mtime.dwHighDateTime &&
			fad.nFileSizeLow == s_last_size)
		{
			return false;
		}
	}
	s_has_stat = true;
	s_file_existed = exists;
	s_last_mtime = exists ? fad.ftLastWriteTime : FILETIME{};
	s_last_size = exists ? fad.nFileSizeLow : 0;

	std::unordered_set<std::string> disabled_keys;
	if (exists)
	{
		FILE *fp = fopen(ini_path, "rb");
		if (fp)
		{
			char line[1024];
			std::string section;
			while (fgets(line, sizeof(line), fp))
			{
				std::string t(line);
				if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF)
					t.erase(0, 3);
				while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ' || t.back() == '\t'))
					t.pop_back();
				size_t s = 0;
				while (s < t.size() && (t[s] == ' ' || t[s] == '\t')) s++;
				t.erase(0, s);
				if (t.empty() || t[0] == ';' || t[0] == '#')
					continue;
				if (t.front() == '[' && t.back() == ']')
				{
					section = normalize_enabled_mod_key(t.substr(1, t.size() - 2));
					continue;
				}
				if (section != "disabled")
					continue;
				size_t eq = t.find('=');
				std::string key = normalize_enabled_mod_key((eq != std::string::npos) ? t.substr(0, eq) : t);
				std::string val = (eq != std::string::npos) ? normalize_enabled_mod_key(t.substr(eq + 1)) : "1";
				if (!key.empty() && val != "0" && val != "false" && val != "no")
					disabled_keys.insert(std::move(key));
			}
			fclose(fp);
		}
	}

	bool any_changed = false;
	uint32_t reload_mask = 0;
	bool stage_refresh = false;
	{
		MutexLocker data_lock(&overlay_data_mutex);
		MutexLocker extra_lock(&extras_mutex);
		for (Layer2Mod *m : all_layer2_mods)
		{
			if (!m) continue;
			std::string key = normalize_enabled_mod_key(m->name);
			bool want_dis = (disabled_keys.count(key) != 0);
			if (m->live_disabled != want_dis)
			{
				m->live_disabled = want_dis;
				any_changed = true;
			}
		}

		if (any_changed)
		{
			for (const auto &kv : slots)
			{
				Layer2Slot *sl = kv.second;
				if (!sl) continue;
				if (sl->mod_index >= 0 && sl->mod_index < (int)sl->mods.size() &&
					sl->mods[sl->mod_index] && sl->mods[sl->mod_index]->live_disabled)
				{
					sl->mod_index = -1;
					if (sl->player_index < NUM_PLAYERS && player_slots[sl->player_index] == sl)
						reload_mask |= (1u << sl->player_index);
				}
				for (const auto &hkv : sl->hair_map)
				{
					Layer2HairSlot *hs = hkv.second;
					if (!hs) continue;
					if (hs->mod_index >= 0 && hs->mod_index < (int)hs->mods.size() &&
						hs->mods[hs->mod_index] && hs->mods[hs->mod_index]->live_disabled)
					{
						hs->mod_index = -1;
						if (sl->player_index < NUM_PLAYERS && player_slots[sl->player_index] == sl && sl->current_hair == hkv.first)
							reload_mask |= (1u << sl->player_index);
					}
				}
			}
			for (const auto &skv : stage_slots)
			{
				Layer2StageSlot *ss = skv.second;
				if (!ss) continue;
				if (ss->mod_index >= 0 && ss->mod_index < (int)ss->mods.size() &&
					ss->mods[ss->mod_index] && ss->mods[ss->mod_index]->live_disabled)
				{
					ss->mod_index = -1;
					if (ss == stage_slot)
						stage_refresh = true;
				}
			}
			for (auto &okv : g_chara_overrides)
			{
				int p = (int)(uint32_t)(okv.first >> 32);
				uint32_t owner = (uint32_t)(okv.first & 0xFFFFFFFFu);
				bool cleared = false;
				if (okv.second.costume_mod && okv.second.costume_mod->live_disabled) { okv.second.costume_mod = nullptr; cleared = true; }
				if (okv.second.hair_mod && okv.second.hair_mod->live_disabled) { okv.second.hair_mod = nullptr; cleared = true; }
				if (okv.second.face_mod && okv.second.face_mod->live_disabled) { okv.second.face_mod = nullptr; cleared = true; }
				if (cleared && p >= 0 && p < NUM_PLAYERS && player_slots[p] && player_slots[p]->chara_owner == owner)
					reload_mask |= (1u << p);
			}
			for (auto &ekv : extra_states)
			{
				int p = (int)(uint32_t)(ekv.first >> 32);
				uint32_t owner = (uint32_t)(ekv.first & 0xFFFFFFFFu);
				Layer2ExtraState &st = ekv.second;
				bool cleared_any = false;
				for (size_t i = 0; i < st.items.size() && i < st.enabled.size(); i++)
				{
					if (st.enabled[i] && st.items[i].mod && st.items[i].mod->live_disabled)
					{
						st.enabled[i] = false;
						cleared_any = true;
					}
				}
				st.SyncSize();
				if (cleared_any && p >= 0 && p < NUM_PLAYERS && player_slots[p] &&
					(player_slots[p]->chara_owner == owner || owner == get_cmn_owner_hash()))
				{
					reload_mask |= (1u << p);
				}
			}
			DPRINTF("enabled_mods.ini reloaded: %u disabled key(s).\n", (unsigned)disabled_keys.size());
		}
	}
	if (stage_refresh)
		g_pending_stage_info_refresh.store(true);
	if (reload_mask != 0)
		g_pending_overlay_reload_mask.fetch_or(reload_mask);
	return any_changed;
}

void layer2_refresh_enabled_mods_ini()
{
	poll_enabled_mods_ini(true);
}

bool layer2_get_slot_info_css()
{
	return slot_info_in_css;
}

void layer2_set_slot_info_css(bool enabled)
{
	slot_info_in_css = enabled;
	WritePrivateProfileStringA("Misc", "slot_info_in_css", enabled ? "true" : "false", "REDELBE/REDELBE.ini");
	if (enabled)
	{
		int p = layer2_get_active_player_index();
		if (p >= 0 && p < NUM_PLAYERS && player_slots[p])
			show_slot_info(player_slots[p]);
	}
}

bool layer2_get_slot_info_sss()
{
	return slot_info_in_sss;
}

void layer2_set_slot_info_sss(bool enabled)
{
	slot_info_in_sss = enabled;
	WritePrivateProfileStringA("Misc", "slot_info_in_sss", enabled ? "true" : "false", "REDELBE/REDELBE.ini");
	if (enabled && in_sss && stage_slot)
		show_stage_slot_info(stage_slot);
}

static void process_pending_overlay_reloads()
{
	poll_enabled_mods_ini(false);
	if (in_battle)
		return;
	if (g_pending_stage_info_refresh.exchange(false))
	{
		if (in_sss && stage_slot)
			show_stage_slot_info(stage_slot);
	}
	uint32_t mask = g_pending_overlay_reload_mask.exchange(0);
	if (mask == 0)
		return;
	for (int p = 0; p < NUM_PLAYERS; p++)
	{
		if ((mask & (1u << p)) == 0)
			continue;
		if (player_slots[p])
		{
			reload_player_in_css(p);
			if (p == css_index || p == dss_index)
				show_slot_info(player_slots[p]);
		}
	}
}

int layer2_get_active_player_index()
{
	if (css_index >= 0 && css_index < NUM_PLAYERS)
		return css_index;
	if (dss_index >= 0 && dss_index < NUM_PLAYERS)
		return dss_index;
	return 0;
}

bool layer2_is_in_battle()
{
	return in_battle;
}

bool layer2_get_extra_overlay_snapshot(int player_index, OverlayPlayerSnapshot &out)
{
	out = OverlayPlayerSnapshot();
	out.player_index = player_index;
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return false;

	MutexLocker data_lock(&overlay_data_mutex);
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return false;

	out.has_slot = true;
	out.chara_owner = slot->chara_owner;
	out.chara_code = get_chara_code_for_owner(slot->chara_owner);
	out.current_costume_hash = slot->costume;
	out.current_costume_slot = resolve_display_name("", hash_to_costume, slot->costume);
	Layer2Mod *cur_cos = resolve_effective_costume_mod(player_index, slot);
	out.active_costume_mod = cur_cos ? cur_cos->friendly_name : "Vanilla";
	if (cur_cos)
	{
		out.active_costume_mod_key = cur_cos->name;
		fill_overlay_mod_colors(player_index, cur_cos->name, out.active_costume_color, out.active_costume_colors);
	}

	out.current_hair_hash = slot->current_hair;
	out.current_hair_slot = (slot->current_hair != 0) ? resolve_display_name("", hash_to_hair, slot->current_hair) : "";
	Layer2Mod *cur_hair = resolve_effective_hair_mod(player_index, slot);
	out.active_hair_mod = cur_hair ? cur_hair->friendly_name : "Vanilla";
	if (cur_hair)
	{
		out.active_hair_mod_key = cur_hair->name;
		fill_overlay_mod_colors(player_index, cur_hair->name, out.active_hair_color, out.active_hair_colors);
	}

	out.current_face_hash = slot->current_face;
	out.current_face_slot = (slot->current_face != 0) ? resolve_display_name("", hash_to_face, slot->current_face) : "";
	Layer2Mod *cur_face = resolve_effective_face_mod(player_index, slot);
	out.active_face_mod = cur_face ? cur_face->friendly_name : "Vanilla";
	if (cur_face)
	{
		out.active_face_mod_key = cur_face->name;
		fill_overlay_mod_colors(player_index, cur_face->name, out.active_face_color, out.active_face_colors);
	}

	// Collect all costume mods for this character & player (slot-agnostic activation!)
	for (const auto &kv : slots)
	{
		Layer2Slot *s = kv.second;
		if (!s || s->player_index != (uint32_t)player_index || s->chara_owner != slot->chara_owner)
			continue;
		for (int i = 0; i < (int)s->mods.size(); i++)
		{
			Layer2Mod *m = s->mods[i];
			if (!m || m->live_disabled)
				continue;
			OverlayCostumeEntry ce;
			ce.mod_name = m->name;
			ce.friendly_name = m->friendly_name;
			ce.slot_hash = s->costume;
			ce.slot_name = resolve_display_name(m->slot_costume_name, hash_to_costume, s->costume);
			ce.mod_index = i;
			ce.on_current_slot = (s == slot);
			ce.active_on_slot = (s->mod_index == i);
			ce.active_on_player = (cur_cos == m);
			fill_overlay_mod_colors(player_index, m->name, ce.active_color, ce.colors);
			out.costumes.push_back(std::move(ce));
		}
	}
	std::sort(out.costumes.begin(), out.costumes.end(), [](const OverlayCostumeEntry &a, const OverlayCostumeEntry &b) {
		if (a.on_current_slot != b.on_current_slot)
			return a.on_current_slot > b.on_current_slot;
		if (a.slot_name != b.slot_name)
			return a.slot_name < b.slot_name;
		return a.friendly_name < b.friendly_name;
	});

	// Collect all hair mods for this character & player (slot-agnostic activation!)
	for (const auto &hkv : slot->hair_map)
	{
		uint32_t hair_hash = hkv.first;
		Layer2HairSlot *hs = hkv.second;
		if (!hs)
			continue;
		for (int i = 0; i < (int)hs->mods.size(); i++)
		{
			Layer2Mod *m = hs->mods[i];
			if (!m || m->live_disabled)
				continue;
			OverlayHairEntry he;
			he.mod_name = m->name;
			he.friendly_name = m->friendly_name;
			he.slot_hash = hair_hash;
			he.slot_name = resolve_display_name(m->slot_hair_name, hash_to_hair, hair_hash);
			he.mod_index = i;
			he.on_current_hair = (hair_hash == slot->current_hair);
			he.active_on_hair_slot = (hs->mod_index == i);
			he.active_on_player = (cur_hair == m);
			fill_overlay_mod_colors(player_index, m->name, he.active_color, he.colors);
			out.hairs.push_back(std::move(he));
		}
	}
	std::sort(out.hairs.begin(), out.hairs.end(), [](const OverlayHairEntry &a, const OverlayHairEntry &b) {
		if (a.on_current_hair != b.on_current_hair)
			return a.on_current_hair > b.on_current_hair;
		if (a.slot_name != b.slot_name)
			return a.slot_name < b.slot_name;
		return a.friendly_name < b.friendly_name;
	});

	// Collect all face mods for this character (single-active, slot-agnostic!)
	auto it_f = g_face_mods_by_char.find(slot->chara_owner);
	if (it_f != g_face_mods_by_char.end())
	{
		for (int i = 0; i < (int)it_f->second.size(); i++)
		{
			Layer2Mod *m = it_f->second[i];
			if (!m || m->live_disabled)
				continue;
			OverlayFaceEntry fe;
			fe.mod_name = m->name;
			fe.friendly_name = m->friendly_name;
			fe.slot_hash = m->slot_face;
			fe.slot_name = resolve_display_name(m->slot_face_name, hash_to_face, m->slot_face);
			fe.mod_index = i;
			fe.on_current_face = (m->slot_face == slot->current_face);
			fe.active_on_player = (cur_face == m);
			fill_overlay_mod_colors(player_index, m->name, fe.active_color, fe.colors);
			out.faces.push_back(std::move(fe));
		}
		std::sort(out.faces.begin(), out.faces.end(), [](const OverlayFaceEntry &a, const OverlayFaceEntry &b) {
			if (a.on_current_face != b.on_current_face)
				return a.on_current_face > b.on_current_face;
			if (a.slot_name != b.slot_name)
				return a.slot_name < b.slot_name;
			return a.friendly_name < b.friendly_name;
		});
	}

	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, true);
	if (!st)
		return true;

	st->SyncSize();
	out.categories = st->categories;
	out.cat_cursor = st->cat_cursor;
	out.items.reserve(st->items.size());
	for (size_t i = 0; i < st->items.size(); i++)
	{
		if (st->items[i].mod && st->items[i].mod->live_disabled)
			continue;
		OverlayExtraEntryInfo ei;
		if (st->items[i].mod)
		{
			ei.mod_name = st->items[i].mod->name;
			fill_overlay_mod_colors(player_index, st->items[i].mod->name, ei.active_color, ei.colors);
		}
		ei.category = st->items[i].category;
		ei.label = st->items[i].label;
		ei.enabled = (i < st->enabled.size()) ? (bool)st->enabled[i] : false;
		ei.item_index = (int)i;
		out.items.push_back(ei);
	}
	return true;
}
bool layer2_get_stage_overlay_snapshot(std::vector<OverlayStageEntry> &out, std::string &active_stage_name, std::string &active_stage_mod)
{
	out.clear();
	active_stage_name.clear();
	active_stage_mod = "Vanilla";

	MutexLocker data_lock(&overlay_data_mutex);
	if (stage_slot)
	{
		active_stage_name = resolve_display_name("", hash_to_stage, stage_slot->stage);
		if (stage_slot->mod_index >= 0 && stage_slot->mod_index < (int)stage_slot->mods.size() &&
			stage_slot->mods[stage_slot->mod_index] && !stage_slot->mods[stage_slot->mod_index]->live_disabled)
			active_stage_mod = stage_slot->mods[stage_slot->mod_index]->friendly_name;
	}

	for (const auto &kv : stage_slots)
	{
		Layer2StageSlot *ss = kv.second;
		if (!ss)
			continue;
		for (int i = 0; i < (int)ss->mods.size(); i++)
		{
			Layer2Mod *m = ss->mods[i];
			if (!m || m->live_disabled)
				continue;
			OverlayStageEntry se;
			se.mod_name = m->name;
			se.friendly_name = m->friendly_name;
			se.stage_hash = ss->stage;
			se.stage_name = resolve_display_name(m->slot_stage_name, hash_to_stage, ss->stage);
			se.mod_index = i;
			se.on_current_stage = (stage_slot && stage_slot->stage == ss->stage);
			se.active_on_stage_slot = (ss->mod_index == i);
			out.push_back(std::move(se));
		}
	}

	std::sort(out.begin(), out.end(), [](const OverlayStageEntry &a, const OverlayStageEntry &b) {
		if (a.on_current_stage != b.on_current_stage)
			return a.on_current_stage > b.on_current_stage;
		if (a.stage_name != b.stage_name)
			return a.stage_name < b.stage_name;
		return a.friendly_name < b.friendly_name;
	});
	return true;
}
static bool is_hair_mod_active_on_player(int player_index, Layer2Mod *m)
{
	if (!m || player_index < 0 || player_index >= NUM_PLAYERS)
		return false;
	Layer2Slot *cur_slot = player_slots[player_index];
	if (cur_slot && cur_slot->chara_owner == m->chara_owner)
	{
		if (safe_get_hair_mod(cur_slot, m->slot_hair) == m)
			return true;
	}
	for (const auto &kv : slots)
	{
		Layer2Slot *s = kv.second;
		if (!s || s->player_index != (uint32_t)player_index || s->chara_owner != m->chara_owner)
			continue;
		if (safe_get_hair_mod(s, m->slot_hair) == m)
			return true;
	}
	return false;
}

static bool is_extra_mod_active_on_player_locked(int player_index, Layer2Mod *m)
{
	if (!m || player_index < 0 || player_index >= NUM_PLAYERS)
		return false;
	uint32_t target_owner = m->chara_owner;
	for (const auto &kv : extra_states)
	{
		int p = (int)(uint32_t)(kv.first >> 32);
		uint32_t state_owner = (uint32_t)(kv.first & 0xFFFFFFFFu);
		if (p != player_index)
			continue;
		if (target_owner != 0 && state_owner != target_owner && target_owner != get_cmn_owner_hash())
			continue;
		const Layer2ExtraState &st = kv.second;
		for (size_t i = 0; i < st.items.size() && i < st.enabled.size(); i++)
		{
			if (st.enabled[i] && st.items[i].mod == m)
				return true;
		}
	}
	return false;
}

bool layer2_get_all_mods_catalog(std::vector<OverlayCatalogMod> &out)
{
	out.clear();
	MutexLocker data_lock(&overlay_data_mutex);
	MutexLocker extra_lock(&extras_mutex);
	out.reserve(all_layer2_mods.size());

	for (size_t i = 0; i < all_layer2_mods.size(); i++)
	{
		Layer2Mod *m = all_layer2_mods[i];
		if (!m || m->live_disabled)
			continue;
		OverlayCatalogMod cm;
		cm.catalog_index = (int)i;
		cm.type = m->type;
		cm.mod_name = m->name;
		cm.friendly_name = m->friendly_name;
		cm.chara_owner = m->chara_owner;

		if (m->type == MOD_TYPE_STAGE)
		{
			cm.chara_code = "STAGE";
			cm.slot_hash = m->slot_stage;
			cm.slot_name = resolve_display_name(m->slot_stage_name, hash_to_stage, m->slot_stage);
			auto it_s = stage_slots.find(m->slot_stage);
			if (it_s != stage_slots.end() && it_s->second)
			{
				Layer2StageSlot *ss = it_s->second;
				if (ss->mod_index >= 0 && ss->mod_index < (int)ss->mods.size() && ss->mods[ss->mod_index] == m)
					cm.active_stage = true;
			}
		}
		else if (m->type == MOD_TYPE_COSTUME)
		{
			cm.chara_code = get_chara_code_for_owner(m->chara_owner);
			cm.slot_hash = m->slot_costume;
			cm.slot_name = resolve_display_name(m->slot_costume_name, hash_to_costume, m->slot_costume);
			for (int p = 0; p < NUM_PLAYERS; p++)
			{
				bool active = (player_slots[p] && resolve_effective_costume_mod(p, player_slots[p]) == m);
				if (!active)
				{
					auto it_ov = g_chara_overrides.find(make_chara_player_key(p, m->chara_owner));
					active = (it_ov != g_chara_overrides.end() && it_ov->second.costume_mod == m);
				}
				if (p == 0) cm.active_p1 = active;
				else cm.active_p2 = active;
			}
		}
		else if (m->type == MOD_TYPE_HAIR)
		{
			cm.chara_code = get_chara_code_for_owner(m->chara_owner);
			cm.slot_hash = m->slot_hair;
			cm.slot_name = resolve_display_name(m->slot_hair_name, hash_to_hair, m->slot_hair);
			for (int p = 0; p < NUM_PLAYERS; p++)
			{
				auto it_ov = g_chara_overrides.find(make_chara_player_key(p, m->chara_owner));
				bool active = (it_ov != g_chara_overrides.end() && it_ov->second.hair_mod == m) || is_hair_mod_active_on_player(p, m);
				if (p == 0) cm.active_p1 = active;
				else cm.active_p2 = active;
			}
		}
		else if (m->type == MOD_TYPE_FACE)
		{
			cm.chara_code = get_chara_code_for_owner(m->chara_owner);
			cm.slot_hash = m->slot_face;
			cm.slot_name = resolve_display_name(m->slot_face_name, hash_to_face, m->slot_face);
			for (int p = 0; p < NUM_PLAYERS; p++)
			{
				auto it_ov = g_chara_overrides.find(make_chara_player_key(p, m->chara_owner));
				bool active = (it_ov != g_chara_overrides.end() && it_ov->second.face_mod == m);
				if (p == 0) cm.active_p1 = active;
				else cm.active_p2 = active;
			}
		}
		else if (m->type == MOD_TYPE_EXTRA)
		{
			cm.chara_code = get_chara_code_for_owner(m->chara_owner);
			cm.slot_hash = m->slot_extra;
			cm.slot_name = m->slot_extra_name.empty() ? Utils::UnsignedToHexString(m->slot_extra, true) : m->slot_extra_name;
			for (const auto &ex : m->extra_defs)
			{
				if (ex.category.empty())
					continue;
				if (cm.extra_categories.find(ex.category) == std::string::npos)
				{
					if (!cm.extra_categories.empty())
						cm.extra_categories += ", ";
					cm.extra_categories += ex.category;
				}
			}
			cm.active_p1 = is_extra_mod_active_on_player_locked(0, m);
			cm.active_p2 = is_extra_mod_active_on_player_locked(1, m);
		}

		out.push_back(std::move(cm));
	}
	return true;
}
void layer2_overlay_set_category(int player_index, const std::string &cat_name)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return;
	MutexLocker lock(&extras_mutex);
	Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, true);
	if (st)
		st->SetCategoryByName(cat_name);
}

void layer2_overlay_toggle_item(int player_index, int item_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return;
	bool changed = false;
	{
		MutexLocker lock(&extras_mutex);
		Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, true);
		if (st && item_index >= 0 && item_index < (int)st->items.size())
		{
			if (st->items[item_index].mod && st->items[item_index].mod->live_disabled)
				return;
			st->SyncSize();
			st->enabled[item_index] = !st->enabled[item_index];
			st->SetCategoryByName(st->items[item_index].category);
			changed = true;
		}
	}
	if (changed)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_cycle_category(int player_index, const std::string &cat_name, bool forward)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return;
	bool changed = false;
	{
		MutexLocker lock(&extras_mutex);
		Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, true);
		if (st)
		{
			if (!cat_name.empty() && cat_name != "All")
				st->SetCategoryByName(cat_name);
			changed = st->Cycle(forward);
		}
	}
	if (changed)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_clear_category(int player_index, const std::string &cat_name)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return;
	bool changed = false;
	{
		MutexLocker lock(&extras_mutex);
		Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, false);
		if (st)
		{
			if (!cat_name.empty() && cat_name != "All")
				st->SetCategoryByName(cat_name);
			changed = st->ClearCategory();
		}
	}
	if (changed)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_clear_all(int player_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	Layer2Slot *slot = player_slots[player_index];
	if (!slot || slot->chara_owner == 0)
		return;
	bool changed = false;
	{
		MutexLocker lock(&extras_mutex);
		Layer2ExtraState *st = get_extra_state_locked(player_index, slot->chara_owner, false);
		if (st)
			changed = st->ClearAll();
	}
	if (changed)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_select_costume(int player_index, uint32_t slot_hash, int mod_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || slot_hash == 0)
		return;
	bool should_reload = false;
	{
		MutexLocker data_lock(&overlay_data_mutex);
		auto it = slots.find((uint64_t)slot_hash | ((uint64_t)(uint32_t)player_index << 32));
		if (it == slots.end() || !it->second)
			return;
		Layer2Slot *target_slot = it->second;
		if (mod_index < -1 || mod_index >= (int)target_slot->mods.size())
			return;
		Layer2Mod *target_mod = (mod_index >= 0) ? target_slot->mods[mod_index] : nullptr;
		if (mod_index >= 0 && (!target_mod || target_mod->live_disabled))
			return;

		uint32_t owner = target_slot->chara_owner;
		if (target_mod == nullptr)
		{
			target_slot->mod_index = -1;
			g_chara_overrides[make_chara_player_key(player_index, owner)].costume_mod = nullptr;
			if (player_slots[player_index] && player_slots[player_index]->chara_owner == owner)
				player_slots[player_index]->mod_index = -1;
		}
		else
		{
			g_chara_overrides[make_chara_player_key(player_index, owner)].costume_mod = target_mod;
			target_slot->mod_index = mod_index;
		}

		// Keep player_slots[player_index] as the REAL equipped slot so cross-slot mods (e.g. COS_004 on COS_001) stick!
		Layer2Slot *cur_slot = player_slots[player_index];
		if (!in_battle && cur_slot && cur_slot->chara_owner == owner)
			should_reload = true;
	}
	if (should_reload)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_select_hair(int player_index, uint32_t hair_slot_hash, int mod_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || hair_slot_hash == 0)
		return;
	bool should_reload = false;
	{
		MutexLocker data_lock(&overlay_data_mutex);
		Layer2Slot *cur_slot = player_slots[player_index];
		if (!cur_slot)
			return;
		auto it_h = cur_slot->hair_map.find(hair_slot_hash);
		if (it_h == cur_slot->hair_map.end() || !it_h->second)
			return;
		Layer2HairSlot *hs = it_h->second;
		if (mod_index < -1 || mod_index >= (int)hs->mods.size())
			return;
		Layer2Mod *target_mod = (mod_index >= 0) ? hs->mods[mod_index] : nullptr;
		if (mod_index >= 0 && (!target_mod || target_mod->live_disabled))
			return;

		uint32_t owner = cur_slot->chara_owner;
		if (target_mod == nullptr)
		{
			hs->mod_index = -1;
			g_chara_overrides[make_chara_player_key(player_index, owner)].hair_mod = nullptr;
			auto it_cur_h = cur_slot->hair_map.find(cur_slot->current_hair);
			if (it_cur_h != cur_slot->hair_map.end() && it_cur_h->second)
				it_cur_h->second->mod_index = -1;
		}
		else
		{
			g_chara_overrides[make_chara_player_key(player_index, owner)].hair_mod = target_mod;
			hs->mod_index = mod_index;
		}
		// Keep cur_slot->current_hair as the REAL equipped hair slot!
		should_reload = !in_battle;
	}
	if (should_reload)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_select_face(int player_index, uint32_t face_slot_hash, int mod_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return;
	bool should_reload = false;
	{
		MutexLocker data_lock(&overlay_data_mutex);
		Layer2Slot *cur_slot = player_slots[player_index];
		if (!cur_slot || cur_slot->chara_owner == 0)
			return;
		uint32_t owner = cur_slot->chara_owner;
		if (mod_index < 0)
		{
			g_chara_overrides[make_chara_player_key(player_index, owner)].face_mod = nullptr;
			should_reload = !in_battle;
		}
		else
		{
			auto it_f = g_face_mods_by_char.find(owner);
			if (it_f == g_face_mods_by_char.end() || mod_index >= (int)it_f->second.size())
				return;
			Layer2Mod *target_mod = it_f->second[mod_index];
			if (!target_mod || target_mod->live_disabled)
				return;
			g_chara_overrides[make_chara_player_key(player_index, owner)].face_mod = target_mod;
			should_reload = !in_battle;
		}
	}
	if (should_reload)
		queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_select_stage(uint32_t stage_hash, int mod_index)
{
	if (stage_hash == 0)
		return;
	MutexLocker data_lock(&overlay_data_mutex);
	auto it = stage_slots.find(stage_hash);
	if (it == stage_slots.end() || !it->second)
		return;
	Layer2StageSlot *ss = it->second;
	if (mod_index < -1 || mod_index >= (int)ss->mods.size())
		return;
	if (mod_index >= 0 && (!ss->mods[mod_index] || ss->mods[mod_index]->live_disabled))
		return;
	ss->mod_index = mod_index;
	if (stage_slot == ss)
		g_pending_stage_info_refresh.store(true);
}

bool layer2_overlay_activate_catalog_mod(int player_index, int catalog_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS)
		return false;

	Layer2Mod *m = nullptr;
	{
		MutexLocker data_lock(&overlay_data_mutex);
		if (catalog_index < 0 || catalog_index >= (int)all_layer2_mods.size())
			return false;
		m = all_layer2_mods[catalog_index];
	}
	if (!m || m->live_disabled)
		return false;

	if (m->type == MOD_TYPE_COSTUME)
	{
		bool should_reload = false;
		{
			MutexLocker data_lock(&overlay_data_mutex);
			uint64_t okey = make_chara_player_key(player_index, m->chara_owner);
			Layer2Mod *cur_ov = g_chara_overrides[okey].costume_mod;
			bool turn_off = (cur_ov == m) || (player_slots[player_index] && resolve_effective_costume_mod(player_index, player_slots[player_index]) == m);
			g_chara_overrides[okey].costume_mod = turn_off ? nullptr : m;
			if (turn_off)
			{
				auto it = slots.find((uint64_t)m->slot_costume | ((uint64_t)(uint32_t)player_index << 32));
				if (it != slots.end() && it->second) it->second->mod_index = -1;
				if (player_slots[player_index] && player_slots[player_index]->chara_owner == m->chara_owner)
					player_slots[player_index]->mod_index = -1;
			}
			should_reload = (!in_battle && player_slots[player_index] && player_slots[player_index]->chara_owner == m->chara_owner);
		}
		if (should_reload)
			queue_overlay_reload_for_player(player_index);
		return true;
	}
	else if (m->type == MOD_TYPE_HAIR)
	{
		bool should_reload = false;
		{
			MutexLocker data_lock(&overlay_data_mutex);
			uint64_t okey = make_chara_player_key(player_index, m->chara_owner);
			Layer2Mod *cur_ov = g_chara_overrides[okey].hair_mod;
			bool turn_off = (cur_ov == m) || (player_slots[player_index] && resolve_effective_hair_mod(player_index, player_slots[player_index]) == m);
			g_chara_overrides[okey].hair_mod = turn_off ? nullptr : m;
			if (turn_off && player_slots[player_index] && player_slots[player_index]->chara_owner == m->chara_owner)
			{
				auto it_h = player_slots[player_index]->hair_map.find(player_slots[player_index]->current_hair);
				if (it_h != player_slots[player_index]->hair_map.end() && it_h->second)
					it_h->second->mod_index = -1;
			}
			should_reload = (!in_battle && player_slots[player_index] && player_slots[player_index]->chara_owner == m->chara_owner);
		}
		if (should_reload)
			queue_overlay_reload_for_player(player_index);
		return true;
	}
	else if (m->type == MOD_TYPE_FACE)
	{
		bool should_reload = false;
		{
			MutexLocker data_lock(&overlay_data_mutex);
			uint64_t okey = make_chara_player_key(player_index, m->chara_owner);
			Layer2Mod *cur_ov = g_chara_overrides[okey].face_mod;
			g_chara_overrides[okey].face_mod = (cur_ov == m) ? nullptr : m;
			should_reload = (!in_battle && player_slots[player_index] && player_slots[player_index]->chara_owner == m->chara_owner);
		}
		if (should_reload)
			queue_overlay_reload_for_player(player_index);
		return true;
	}
	else if (m->type == MOD_TYPE_STAGE)
	{
		int new_idx = -1;
		{
			MutexLocker data_lock(&overlay_data_mutex);
			auto it = stage_slots.find(m->slot_stage);
			if (it == stage_slots.end() || !it->second)
				return false;
			int idx = find_mod_index(it->second->mods, m);
			if (idx < 0)
				return false;
			new_idx = (it->second->mod_index == idx) ? -1 : idx;
		}
		layer2_overlay_select_stage(m->slot_stage, new_idx);
		return true;
	}
	else if (m->type == MOD_TYPE_EXTRA)
	{
		uint32_t owner = m->chara_owner;
		bool matches_active_player = false;
		bool changed = false;
		{
			MutexLocker data_lock(&overlay_data_mutex);
			Layer2Slot *cur_slot = player_slots[player_index];
			uint32_t cur_owner = cur_slot ? cur_slot->chara_owner : 0;
			uint32_t target_owner = (owner == get_cmn_owner_hash() && cur_owner != 0) ? cur_owner : owner;
			if (target_owner == 0)
				return false;
			matches_active_player = (cur_slot && (cur_slot->chara_owner == owner || owner == get_cmn_owner_hash()));

			MutexLocker extra_lock(&extras_mutex);
			Layer2ExtraState *st = get_extra_state_locked(player_index, target_owner, true);
			if (!st)
				return false;
			st->SyncSize();
			bool any_on = false;
			for (size_t i = 0; i < st->items.size(); i++)
			{
				if (st->items[i].mod == m && st->enabled[i])
				{
					any_on = true;
					break;
				}
			}
			for (size_t i = 0; i < st->items.size(); i++)
			{
				if (st->items[i].mod == m)
				{
					st->enabled[i] = !any_on;
					changed = true;
				}
			}
		}
		if (changed && matches_active_player)
			queue_overlay_reload_for_player(player_index);
		return changed;
	}

	return false;
}

void layer2_overlay_set_mod_color(int player_index, const std::string &mod_name, int color_index)
{
	if (player_index < 0 || player_index >= NUM_PLAYERS || mod_name.empty())
		return;
	int cnt = RedelbeMatTex_GetModColorCount(mod_name.c_str());
	if (cnt <= 0)
		return;
	if (color_index < 0) color_index = 0;
	if (color_index >= cnt) color_index = cnt - 1;
	{
		std::lock_guard<std::mutex> lk(g_color_mutex);
		g_mod_color_choice[player_index][mod_name] = color_index;
	}
	DPRINTF("overlay_set_mod_color: p=%d mod='%s' color=%d/%d\n", player_index, mod_name.c_str(), color_index + 1, cnt);
	diag_push_event("OV_COLOR", "p=%d mod=%s color=%d/%d", player_index, mod_name.c_str(), color_index + 1, cnt);
	reset_last_model_request_cache(player_index);
	arm_disable_cache_window(600);
	queue_overlay_reload_for_player(player_index);
}

void layer2_overlay_request_reload(int player_index)
{
	if (player_index >= 0 && player_index < NUM_PLAYERS && player_slots[player_index])
		queue_overlay_reload_for_player(player_index);
}

namespace
{
	struct CompanionRange
	{
		const uint32_t *begin;
		const uint32_t *end;
	};

	typedef void *(*ScnOutRangeLookupType)(void *mgr, void *outRange, uint32_t id);
	typedef uint32_t (*ScnTableHashLookupType)(void *mgr, uint32_t tableHash, uint32_t id);
	typedef uint32_t (*ScnIdU32LookupType)(void *mgr, uint32_t id);
	typedef bool (*ScnIdBoolLookupType)(void *mgr, uint32_t id);
	typedef void *(*ScnPairLookupType)(void *mgr, void *out12, uint32_t item, uint32_t key);
	typedef bool (__fastcall *CssReadyCheckType)(void *pthis, uint8_t player_index, uint32_t cos_hash, uint32_t hair_hash, uint32_t face_hash);
	typedef void *(__fastcall *BattlePrepPlayerModelType)(void *outVec, void *reqData, uint32_t player_flags, uint8_t flag, void *sp20);
	typedef void (__fastcall *BattleBuildAllType)(void *rcx, void *rdx, void *r8, void *r9);
	typedef void (__fastcall *BattleRebuildType)(void *rcx, void *rdx, uint16_t slot_idx, uint8_t r9b);

	ScnOutRangeLookupType  orig_item_attr_lookup = nullptr;
	ScnOutRangeLookupType  orig_companion_resolver = nullptr;
	ScnTableHashLookupType orig_table_hash_lookup = nullptr;
	ScnIdU32LookupType     orig_remap_id_rbtree = nullptr;
	ScnIdBoolLookupType    orig_hair_identity_check = nullptr;
	typedef bool (__fastcall *HasAttrLookupType)(void *mgr, uint32_t item_id, uint32_t attr_hash);
	HasAttrLookupType      orig_has_attr_lookup = nullptr;
	ScnIdU32LookupType     orig_abb0dba1_lookup = nullptr;
	ScnPairLookupType      orig_f295e414_lookup = nullptr;
	ScnIdU32LookupType     orig_2817fc4b_lookup = nullptr;
	ScnOutRangeLookupType  orig_7abfa077_lookup = nullptr;
	CssReadyCheckType      orig_css_ready_check_0 = nullptr;
	CssReadyCheckType      orig_css_ready_check_1 = nullptr;
	typedef void *(__fastcall *StaticOutRangeLookupType)(void *outRange, uint32_t id);
	typedef bool  (__fastcall *StaticIdBoolLookupType)(uint32_t id);
	typedef uint32_t (__fastcall *StaticIdU32LookupType)(uint32_t id);
	typedef void *(__fastcall *StaticPairLookupType)(void *out12, uint32_t item, uint32_t key);
	typedef void *(__fastcall *StaticPtrLookupType)(uint32_t id);
	typedef uint32_t (__fastcall *StaticTwoU32LookupType)(uint32_t a1, uint32_t a2);
	typedef uint32_t (__fastcall *MemberTwoU32LookupType)(void *mgr, uint32_t a1, uint32_t a2);
	typedef uint32_t (__fastcall *ThreeU32LookupType)(uint32_t a1, uint32_t a2, uint32_t a3);
	typedef void (__fastcall *FaceSecSetupType)(void *ctx, void **sharedObjPtr, uint32_t param, float f);
	typedef bool (__fastcall *IsCachedSlotType)(void *slotObj, uint32_t id);
	typedef void (__fastcall *RequestHairSlotType)(void *mgr, void **slotSp, uint32_t hairId, uint32_t color, uint32_t hairColor, uint8_t flag);
	typedef void *(__fastcall *CreateHairTaskType)(uint32_t *slotIdPtr, uint32_t *colorPtr, uint32_t *hairColorPtr, uint32_t *keyPtr, uint8_t *flagPtr);
	typedef uint32_t (__fastcall *ResolveHairHashType)(uint32_t hairId);
	typedef uint32_t (__fastcall *ResolveHairColorType)(void *rcx, uint32_t hairId, uint32_t faceHash, uint32_t hairColor);
	typedef bool (__fastcall *SlotReadyByIdType)(void *rcx, void **slotSp, uint32_t reqId);
	StaticOutRangeLookupType orig_static_companion_resolver = nullptr;
	StaticIdBoolLookupType   orig_static_hair_check         = nullptr;
	StaticIdU32LookupType    orig_static_abb0_lookup        = nullptr;
	StaticIdU32LookupType    orig_static_2817_lookup        = nullptr;
	StaticPairLookupType     orig_static_f295_lookup        = nullptr;
	StaticOutRangeLookupType orig_static_7abf_lookup        = nullptr;
	StaticPtrLookupType      orig_static_ed40_lookup        = nullptr;
	StaticIdBoolLookupType   orig_static_6082_lookup        = nullptr;
	ScnIdBoolLookupType      orig_member_6082_lookup        = nullptr;
	StaticTwoU32LookupType   orig_static_eff0_lookup        = nullptr;
	StaticTwoU32LookupType   orig_static_6082_idx_lookup    = nullptr;
	MemberTwoU32LookupType   orig_member_eff0_lookup        = nullptr;
	ThreeU32LookupType       orig_fn3916880_lookup          = nullptr;
	FaceSecSetupType         orig_face_sec_setup            = nullptr;
	IsCachedSlotType         orig_is_cached_slot_22db630    = nullptr;
	RequestHairSlotType      orig_request_hair_slot         = nullptr;
	CreateHairTaskType       orig_create_hair_task          = nullptr;
	ResolveHairHashType      orig_fn37d40b0                 = nullptr;
	ResolveHairColorType     orig_fn22dd5d0                 = nullptr;
	SlotReadyByIdType        orig_slot_ready_22f2440        = nullptr;
	SlotReadyByIdType        orig_extra_ready_22f2550       = nullptr;

	BattlePrepPlayerModelType orig_battle_prep_player_model = nullptr;
	BattleBuildAllType     orig_battle_build_all = nullptr;
	BattleRebuildType      orig_battle_rebuild = nullptr;

	bool __fastcall css_ready_check_0_patched(void *pthis, uint8_t player_index, uint32_t cos_hash, uint32_t hair_hash, uint32_t face_hash)
	{
		ScopedLoadingPlayer guard((player_index <= 1) ? (int)player_index : -1);
		return orig_css_ready_check_0(pthis, player_index, cos_hash, hair_hash, face_hash);
	}

	bool __fastcall css_ready_check_1_patched(void *pthis, uint8_t player_index, uint32_t cos_hash, uint32_t hair_hash, uint32_t face_hash)
	{
		ScopedLoadingPlayer guard((player_index <= 1) ? (int)player_index : -1);
		return orig_css_ready_check_1(pthis, player_index, cos_hash, hair_hash, face_hash);
	}

	void *__fastcall battle_prep_player_model_patched(void *outVec, void *reqData, uint32_t player_flags, uint8_t flag, void *sp20)
	{
		g_loading_player_index = (int)(player_flags & 1);
		return orig_battle_prep_player_model(outVec, reqData, player_flags, flag, sp20);
	}

	void __fastcall battle_build_all_patched(void *rcx, void *rdx, void *r8, void *r9)
	{
		ScopedLoadingPlayer guard(-1);
		orig_battle_build_all(rcx, rdx, r8, r9);
	}

	void __fastcall battle_rebuild_patched(void *rcx, void *rdx, uint16_t slot_idx, uint8_t r9b)
	{
		ScopedLoadingPlayer guard(-1);
		orig_battle_rebuild(rcx, rdx, slot_idx, r9b);
	}

	inline uint32_t UnmapPrivSlot(uint32_t id)
	{
		uint32_t orig = RedelbeMatTex_GetPrivateSourceSlot(id);
		return (orig != 0) ? orig : id;
	}

	void *__fastcall item_attr_lookup_patched(void *mgr, void *outRange, uint32_t id)
	{
		return orig_item_attr_lookup(mgr, outRange, UnmapPrivSlot(id));
	}

	static void *append_extras_to_companion_range(void *ret, void *outRange, uint32_t orig_cos, const char *tag)
	{
		if (!outRange)
			return ret;

		std::vector<uint32_t> extras = get_active_extra_work_hashes(g_loading_player_index, orig_cos);
		if (extras.empty())
			return ret;

		CompanionRange *range = (CompanionRange *)outRange;
		static thread_local std::vector<uint32_t> tl_comp_bufs[4];
		static thread_local uint32_t tl_comp_slot = 0;

		std::vector<uint32_t> &buf = tl_comp_bufs[tl_comp_slot++ & 3];
		buf.clear();
		if (range->begin && range->end && range->end >= range->begin)
		{
			size_t count = (size_t)(range->end - range->begin);
			buf.reserve(count + extras.size());
			buf.insert(buf.end(), range->begin, range->end);
		}
		for (uint32_t eh : extras)
		{
			if (eh == 0)
				continue;
			bool dup = false;
			for (uint32_t existing : buf)
			{
				if (existing == eh)
				{
					dup = true;
					break;
				}
			}
			if (!dup)
				buf.push_back(eh);
		}
		if (!buf.empty())
		{
			range->begin = buf.data();
			range->end = buf.data() + buf.size();
		}
		{
			uint32_t sig = 2166136261u;
			for (uint32_t eh : extras)
				sig = (sig ^ eh) * 16777619u;
			int lp = (g_loading_player_index >= 0 && g_loading_player_index < NUM_PLAYERS) ? g_loading_player_index : -1;
			static uint32_t last_cos[NUM_PLAYERS] = {};
			static uint32_t last_sig[NUM_PLAYERS] = {};
			static uint32_t last_cnt[NUM_PLAYERS] = {};
			static uint32_t last_tot[NUM_PLAYERS] = {};
			static int last_bad_p = -99;
			static uint32_t last_bad_cos = 0, last_bad_sig = 0;
			bool should_log = false;
			if (lp >= 0)
			{
				if (last_cos[lp] != orig_cos || last_sig[lp] != sig || last_cnt[lp] != (uint32_t)extras.size() || last_tot[lp] != (uint32_t)buf.size())
				{
					last_cos[lp] = orig_cos;
					last_sig[lp] = sig;
					last_cnt[lp] = (uint32_t)extras.size();
					last_tot[lp] = (uint32_t)buf.size();
					should_log = true;
				}
			}
			else if (g_loading_player_index != last_bad_p || orig_cos != last_bad_cos || sig != last_bad_sig)
			{
				last_bad_p = g_loading_player_index;
				last_bad_cos = orig_cos;
				last_bad_sig = sig;
				should_log = true;
			}
			if (should_log)
			{
				DPRINTF("%s: p=%d orig_cos=0x%08x added=%u extra(s) first=0x%08x total=%u\n",
					tag, g_loading_player_index, orig_cos, (unsigned)extras.size(), extras[0], (unsigned)buf.size());
			}
		}
		return ret;
	}

	void *__fastcall companion_resolver_patched(void *mgr, void *outRange, uint32_t cos_hash)
	{
		uint32_t orig_cos = UnmapPrivSlot(cos_hash);
		void *ret = orig_companion_resolver(mgr, outRange, orig_cos);
		return append_extras_to_companion_range(ret, outRange, orig_cos, "companion_resolver_patched");
	}

	void *__fastcall static_companion_resolver_patched(void *outRange, uint32_t cos_hash)
	{
		uint32_t orig_cos = UnmapPrivSlot(cos_hash);
		if (orig_cos != cos_hash)
		{
			static std::unordered_set<uint32_t> s_logged;
			if (s_logged.insert(cos_hash).second)
				DPRINTF("static_companion_resolver: unmap 0x%08x -> 0x%08x\n", cos_hash, orig_cos);
		}
		void *ret = orig_static_companion_resolver(outRange, orig_cos);
		return append_extras_to_companion_range(ret, outRange, orig_cos, "static_companion_resolver_patched");
	}

	bool __fastcall static_hair_check_patched(uint32_t hair_hash)
	{
		return orig_static_hair_check(UnmapPrivSlot(hair_hash));
	}

	uint32_t __fastcall static_abb0_lookup_patched(uint32_t id)
	{
		return orig_static_abb0_lookup(UnmapPrivSlot(id));
	}

	uint32_t __fastcall static_2817_lookup_patched(uint32_t id)
	{
		return orig_static_2817_lookup(UnmapPrivSlot(id));
	}

	void *__fastcall static_f295_lookup_patched(void *out12, uint32_t item, uint32_t key)
	{
		return orig_static_f295_lookup(out12, UnmapPrivSlot(item), key);
	}

	void *__fastcall static_7abf_lookup_patched(void *outRange, uint32_t id)
	{
		return orig_static_7abf_lookup(outRange, UnmapPrivSlot(id));
	}

	void *__fastcall static_ed40_lookup_patched(uint32_t id)
	{
		uint32_t orig = UnmapPrivSlot(id);
		if (orig != id)
		{
			static std::unordered_set<uint32_t> s_logged;
			if (s_logged.insert(id).second)
				DPRINTF("static_ed40_lookup: unmap 0x%08x -> 0x%08x\n", id, orig);
		}
		return orig_static_ed40_lookup(orig);
	}

	bool __fastcall static_6082_lookup_patched(uint32_t id)
	{
		uint32_t orig = UnmapPrivSlot(id);
		if (orig != id)
		{
			static std::unordered_set<uint32_t> s_logged;
			if (s_logged.insert(id).second)
				DPRINTF("static_6082_lookup: unmap 0x%08x -> 0x%08x\n", id, orig);
		}
		return orig_static_6082_lookup(orig);
	}

	bool __fastcall member_6082_lookup_patched(void *mgr, uint32_t id)
	{
		return orig_member_6082_lookup(mgr, UnmapPrivSlot(id));
	}

	uint32_t __fastcall static_eff0_lookup_patched(uint32_t key, uint32_t id)
	{
		uint32_t ukey = UnmapPrivSlot(key);
		uint32_t uid  = UnmapPrivSlot(id);
		uint32_t ret  = orig_static_eff0_lookup(ukey, uid);
		if (ukey != key || uid != id || key == 0x9e5d0017u || key == 0xcfa03112u || key == 0x2d45f780u || id == 0xcdab5e41u)
		{
			static std::unordered_set<uint64_t> s_logged;
			uint64_t k = ((uint64_t)key << 32) | id;
			if (s_logged.size() < 128 && s_logged.insert(k).second)
				DPRINTF("static_eff0_lookup: key=0x%08x id=0x%08x->0x%08x => 0x%08x\n", key, id, uid, ret);
		}
		return ret;
	}

	bool __fastcall hair_slot_cmp_safe(void *slotObj, void **hairSp)
	{
		uint8_t *hairObj = (hairSp && *hairSp) ? (uint8_t *)(*hairSp) : nullptr;
		if (!hairObj)
		{
			static uint32_t s_cnt = 0;
			if (s_cnt++ < 16)
				DPRINTF("hair_slot_cmp_safe: NULL hair shared_ptr! slot=%p(id=0x%08x) tid=%lu (prevented 0x22f3da3 crash)\n",
					slotObj, slotObj ? *(uint32_t *)((uint8_t *)slotObj + 0x10) : 0u, (unsigned long)GetCurrentThreadId());
			diag_push_event("HAIR_NULL", "slot=%p id=0x%08x", slotObj, slotObj ? *(uint32_t *)((uint8_t *)slotObj + 0x10) : 0u);
			return false;
		}
		uint32_t hairId = *(uint32_t *)(hairObj + 0x10);
		return orig_is_cached_slot_22db630(slotObj, hairId);
	}

	void *FindExeTextPattern(const int16_t *pat, size_t len);
	void FindAllExeTextPatterns(const int16_t *pat, size_t len, std::vector<void *> &out);

	void __fastcall request_hair_slot_patched(void *mgr, void **slotSp, uint32_t hairId, uint32_t color, uint32_t hairColor, uint8_t flag)
	{
		bool expected_battle = true;
		if (g_saw_battle.compare_exchange_strong(expected_battle, false, std::memory_order_relaxed))
			start_post_battle_trace("requestHairSlot");

		void *caller = __builtin_return_address(0);
		void *before = slotSp ? *slotSp : nullptr;
		uint64_t t0 = GetTickCount64();
		bool trace = pb_trace_take();
		static uint32_t s_cnt = 0;
		if (trace || (s_cnt < 64 && (UnmapPrivSlot(hairId) != hairId || hairId == 0)))
		{
			if (!trace) s_cnt++;
			DPRINTF("requestHairSlot[%s]: ra=0x%llx hair=0x%08x (unmap=0x%08x) col=%u hcol=%u flag=%u before=%p tid=%lu\n",
				trace ? "PB" : "init", (unsigned long long)ptr_to_rva(caller),
				hairId, UnmapPrivSlot(hairId), color, hairColor, (unsigned)flag, before, (unsigned long)GetCurrentThreadId());
		}
		diag_push_event("REQ_HAIR_IN", "ra=0x%llx hair=0x%08x unmap=0x%08x col=%u hcol=%u fl=%u bef=%p",
			(unsigned long long)ptr_to_rva(caller), hairId, UnmapPrivSlot(hairId), color, hairColor, (unsigned)flag, before);
		orig_request_hair_slot(mgr, slotSp, hairId, color, hairColor, flag);
		{
			void *after = slotSp ? *slotSp : nullptr;
			uint32_t a8 = 0, ac = 0, a10 = 0;
			diag_read_slot_hdr(after, &a8, &ac, &a10, nullptr);
			uint64_t dt = GetTickCount64() - t0;
			diag_push_event("REQ_HAIR_OUT", "aft=%p +8=%d +c=%u +10=0x%08x dt=%llums",
				after, (int32_t)a8, ac, a10, (unsigned long long)dt);
			if (trace)
			{
				DPRINTF("requestHairSlot<-ret[PB]: after=%p (+8=%u +c=%u +10=0x%08x) dt=%llums tid=%lu\n",
					after, a8, ac, a10, (unsigned long long)dt, (unsigned long)GetCurrentThreadId());
			}
		}
	}

	void *__fastcall create_hair_task_patched(uint32_t *slotIdPtr, uint32_t *colorPtr, uint32_t *hairColorPtr, uint32_t *keyPtr, uint8_t *flagPtr)
	{
		void *caller = __builtin_return_address(0);
		uint32_t sid = slotIdPtr ? *slotIdPtr : 0;
		uint32_t key = keyPtr ? *keyPtr : 0;
		uint64_t t0 = GetTickCount64();
		void *ret = orig_create_hair_task(slotIdPtr, colorPtr, hairColorPtr, keyPtr, flagPtr);
		bool trace = pb_trace_take();
		static uint32_t s_cnt = 0;
		if (trace || (s_cnt < 64 && (UnmapPrivSlot(sid) != sid || sid == 0 || ret == nullptr)))
		{
			if (!trace) s_cnt++;
			DPRINTF("createHairTask[%s]: ra=0x%llx slot=0x%08x (unmap=0x%08x) key=0x%08x col=%u hcol=%u flag=%u => %p dt=%llums tid=%lu\n",
				trace ? "PB" : "init", (unsigned long long)ptr_to_rva(caller),
				sid, UnmapPrivSlot(sid), key, colorPtr ? *colorPtr : 0, hairColorPtr ? *hairColorPtr : 0,
				flagPtr ? (unsigned)*flagPtr : 0, ret, (unsigned long long)(GetTickCount64() - t0), (unsigned long)GetCurrentThreadId());
		}
		diag_push_event("CREATE_HAIR", "ra=0x%llx slot=0x%08x unmap=0x%08x col=%u => %p dt=%llums",
			(unsigned long long)ptr_to_rva(caller), sid, UnmapPrivSlot(sid), colorPtr ? *colorPtr : 0,
			ret, (unsigned long long)(GetTickCount64() - t0));
		return ret;
	}

	uint32_t __fastcall fn37d40b0_patched(uint32_t hairId)
	{
		uint32_t orig = UnmapPrivSlot(hairId);
		uint32_t ret = orig_fn37d40b0(orig);
		if (orig != hairId)
		{
			if (ret == orig)
				ret = hairId;
			static std::unordered_set<uint32_t> s_logged;
			if (s_logged.insert(hairId).second)
				DPRINTF("fn37d40b0: hair=0x%08x->0x%08x => 0x%08x\n", hairId, orig, ret);
		}
		return ret;
	}

	uint32_t __fastcall fn22dd5d0_patched(void *rcx, uint32_t hairId, uint32_t faceHash, uint32_t hairColor)
	{
		return orig_fn22dd5d0(rcx, UnmapPrivSlot(hairId), UnmapPrivSlot(faceHash), hairColor);
	}

	static bool is_active_cross_slot_work_id(void **slotSp, uint32_t loaded_id)
	{
		void *mgr = g_last_mrcwi_pthis.load(std::memory_order_relaxed);
		if (!mgr || !slotSp || loaded_id == 0)
			return false;
		uintptr_t sp = (uintptr_t)slotSp;
		for (int p = 0; p < NUM_PLAYERS; p++)
		{
			uintptr_t r14 = (uintptr_t)mgr + 0x98 + (size_t)p * 0x2d8;
			if (sp == r14 + 0x00) return loaded_id == g_active_work_cos[p].load(std::memory_order_relaxed);
			if (sp == r14 + 0x38) return loaded_id == g_active_work_face[p].load(std::memory_order_relaxed);
			if (sp == r14 + 0x70) return loaded_id == g_active_work_hair[p].load(std::memory_order_relaxed);
			if (sp == r14 + 0xf8) return loaded_id == g_active_work_cos[p].load(std::memory_order_relaxed);
			const uintptr_t *range = (const uintptr_t *)(r14 + 0xa8);
			uintptr_t comp_b = range[0], comp_e = range[1];
			if (comp_e > comp_b && (comp_e - comp_b) <= 0x38 * 32 &&
				sp >= comp_b && sp < comp_e)
			{
				return (loaded_id == g_active_work_cos[p].load(std::memory_order_relaxed) ||
					loaded_id == g_active_work_face[p].load(std::memory_order_relaxed) ||
					loaded_id == g_active_work_hair[p].load(std::memory_order_relaxed));
			}
		}
		return false;
	}

	static bool slot_ready_unmap_helper(const char *tag, SlotReadyByIdType orig_fn, void *rcx, void **slotSp, uint32_t reqId)
	{
		if (orig_fn(rcx, slotSp, reqId))
			return true;
		// orig_fn already dereferenced *slotSp and obj+0x0c/+0x10 before returning false.
		void *obj = slotSp ? *slotSp : nullptr;
		if (!obj)
			return false;
		uint32_t loaded_id = *(const uint32_t *)((const uint8_t *)obj + 0x10);
		if (loaded_id == 0)
			return false;
		uint32_t loaded_orig = UnmapPrivSlot(loaded_id);
		uint32_t req_orig = UnmapPrivSlot(reqId);
		bool same_slot_priv = (loaded_orig != loaded_id && loaded_orig == req_orig);
		bool cross_slot_priv = (!same_slot_priv && loaded_orig != loaded_id && is_active_cross_slot_work_id(slotSp, loaded_id));
		if (same_slot_priv || cross_slot_priv)
		{
			bool ok = orig_fn(rcx, slotSp, loaded_id);
			static std::unordered_set<uint64_t> s_logged_fix;
			uint64_t lk = ((uint64_t)loaded_id << 32) | reqId;
			if (s_logged_fix.size() < 64 && s_logged_fix.insert(lk).second)
			{
				DPRINTF("%s: %s ready match loaded=0x%08x (orig=0x%08x) req=0x%08x => %d\n",
					tag, cross_slot_priv ? "cross-slot" : "unmap", loaded_id, loaded_orig, reqId, ok ? 1 : 0);
				diag_push_event("READY_FIX", "%s(%s) loaded=0x%08x req=0x%08x => %d",
					tag, cross_slot_priv ? "x" : "u", loaded_id, reqId, ok ? 1 : 0);
			}
			return ok;
		}
		if (loaded_orig != loaded_id && loaded_orig != req_orig)
		{
			static std::unordered_set<uint64_t> s_logged_miss;
			uint64_t lk = ((uint64_t)loaded_id << 32) | reqId;
			if (s_logged_miss.size() < 32 && s_logged_miss.insert(lk).second)
			{
				diag_push_event("READY_MISS", "%s loaded=0x%08x(orig=0x%08x) req=0x%08x", tag, loaded_id, loaded_orig, reqId);
			}
		}
		return false;
	}

	bool __fastcall slot_ready_22f2440_patched(void *rcx, void **slotSp, uint32_t reqId)
	{
		return slot_ready_unmap_helper("slotReady22f2440", orig_slot_ready_22f2440, rcx, slotSp, reqId);
	}

	bool __fastcall extra_ready_22f2550_patched(void *rcx, void **slotSp, uint32_t reqId)
	{
		return slot_ready_unmap_helper("extraReady22f2550", orig_extra_ready_22f2550, rcx, slotSp, reqId);
	}

	static void InstallHairSlotNullGuard()
	{
		static const int16_t kPatHairCmpFirst[] = {
			0x48,0x8b,0x18, 0x49,0x8b,0x4f,0x08, 0x48,0x83,0xc1,0x70, 0x48,0x8d,0x55,0xd7,
			0xe8,-1,-1,-1,-1, 0x90, 0x83,0xcf,0x04, 0x89,0x7d,0xa7,
			0x48,0x8b,0x00, 0x8b,0x50,0x10, 0x48,0x8b,0xcb, 0xe8,-1,-1,-1,-1, 0x84,0xc0, 0x74,0x04
		};
		uint8_t *firstSite = (uint8_t *)FindExeTextPattern(kPatHairCmpFirst, sizeof(kPatHairCmpFirst) / sizeof(int16_t));
		if (!firstSite)
		{
			DPRINTF("WARNING: Failed to locate hairSlotCmpNullGuard anchor pattern\n");
			return;
		}
		uint8_t *firstPatch = firstSite + 27;
		int32_t firstRel = *(int32_t *)(firstPatch + 10);
		orig_is_cached_slot_22db630 = (IsCachedSlotType)(firstPatch + 14 + firstRel);

		static const int16_t kPatAllCmp[] = {
			0x89,0x7d,-1, 0x48,0x8b,0x00, 0x8b,0x50,0x10, 0x48,0x8b,0xcb,
			0xe8,-1,-1,-1,-1, 0x84,0xc0, 0x74
		};
		std::vector<void *> hits;
		FindAllExeTextPatterns(kPatAllCmp, sizeof(kPatAllCmp) / sizeof(int16_t), hits);
		int patched = 0;
		for (void *h : hits)
		{
			uint8_t *patchAt = (uint8_t *)h + 3; // mov rax,[rax]; mov edx,[rax+0x10]; mov rcx,rbx; call 0x22db630 (14 bytes)
			int32_t rel = *(int32_t *)(patchAt + 10);
			void *target = (void *)(patchAt + 14 + rel);
			if (target != (void *)orig_is_cached_slot_22db630)
				continue;

			uint8_t *resumeAt = patchAt + 14; // test al, al
			uint8_t *stub = (uint8_t *)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
			if (!stub)
			{
				DPRINTF("WARNING: VirtualAlloc failed for hairSlotCmpNullGuard at %p\n", patchAt);
				continue;
			}
			uint8_t code[] = {
				0x48, 0x89, 0xD9,                         // mov rcx, rbx
				0x48, 0x89, 0xC2,                         // mov rdx, rax
				0x48, 0x83, 0xEC, 0x20,                   // sub rsp, 0x20
				0x48, 0xB8, 0,0,0,0,0,0,0,0,              // mov rax, &hair_slot_cmp_safe
				0xFF, 0xD0,                               // call rax
				0x48, 0x83, 0xC4, 0x20,                   // add rsp, 0x20
				0xFF, 0x25, 0x00, 0x00, 0x00, 0x00,       // jmp [rip+0]
				0,0,0,0,0,0,0,0                           // resumeAt
			};
			uint64_t fnAddr = (uint64_t)(uintptr_t)&hair_slot_cmp_safe;
			uint64_t resAddr = (uint64_t)(uintptr_t)resumeAt;
			memcpy(code + 12, &fnAddr, 8);
			memcpy(code + 32, &resAddr, 8);
			memcpy(stub, code, sizeof(code));
			FlushInstructionCache(GetCurrentProcess(), stub, sizeof(code));

			DWORD oldProt = 0;
			if (!VirtualProtect(patchAt, 14, PAGE_EXECUTE_READWRITE, &oldProt))
			{
				DPRINTF("WARNING: VirtualProtect failed for hairSlotCmpNullGuard at %p\n", patchAt);
				continue;
			}
			uint8_t jmp[14] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
			uint64_t stubAddr = (uint64_t)(uintptr_t)stub;
			memcpy(jmp + 6, &stubAddr, 8);
			memcpy(patchAt, jmp, 14);
			FlushInstructionCache(GetCurrentProcess(), patchAt, 14);
			VirtualProtect(patchAt, 14, oldProt, &oldProt);
			DPRINTF("Installed hairSlotCmpNullGuard[%d] at %p (target=%p, resume=%p)\n",
				patched, patchAt, target, resumeAt);
			patched++;
		}
		if (patched == 0)
			DPRINTF("WARNING: hairSlotCmpNullGuard matched 0 sites!\n");
	}

	void __fastcall face_sec_setup_patched(void *ctx, void **sharedObjPtr, uint32_t param, float f)
	{
		uint8_t *obj = (sharedObjPtr && *sharedObjPtr) ? (uint8_t *)(*sharedObjPtr) : nullptr;
		if (obj)
		{
			uint32_t slotId = *(uint32_t *)(obj + 0x10);
			uint32_t eff0Id = *(uint32_t *)(obj + 0x14);
			void *p30 = *(void **)(obj + 0x30);
			void *p58 = *(void **)(obj + 0x58);
			void *p60 = *(void **)(obj + 0x60);
			void *p68 = *(void **)(obj + 0x68);
			static std::unordered_set<uint64_t> s_logged_face;
			uint64_t lk = ((uint64_t)slotId << 32) | (p58 ? 1u : 0u);
			if (s_logged_face.size() < 64 && s_logged_face.insert(lk).second)
			{
				DPRINTF("face_sec_setup: slot=0x%08x eff0=0x%08x p30=%p p58=%p p60=%p p68=%p param=0x%x f=%.3f\n",
					slotId, eff0Id, p30, p58, p60, p68, param, f);
			}
			if (!p58)
			{
				diag_push_event("FACE_SEC_SKIP", "slot=0x%08x eff0=0x%08x p60=%p", slotId, eff0Id, p60);
				static std::unordered_set<uint32_t> s_logged_skip;
				if (s_logged_skip.insert(slotId).second)
					DPRINTF("face_sec_setup: SKIPPING null p58 for face slot=0x%08x (eff0=0x%08x) to prevent crash at 0x2d5f136 (logged once)\n",
						slotId, eff0Id);
				return;
			}
			else if (GetTickCount64() < g_post_battle_trace_until_ms.load(std::memory_order_relaxed))
			{
				static uint32_t s_last_fslot = 0;
				static void *s_last_fp58 = nullptr;
				if (slotId != s_last_fslot || p58 != s_last_fp58)
				{
					s_last_fslot = slotId;
					s_last_fp58 = p58;
					diag_push_event("FACE_SEC", "slot=0x%08x eff0=0x%08x p58=%p p60=%p", slotId, eff0Id, p58, p60);
				}
			}
		}
		orig_face_sec_setup(ctx, sharedObjPtr, param, f);
	}

	uint32_t __fastcall static_6082_idx_lookup_patched(uint32_t id, uint32_t idx)
	{
		return orig_static_6082_idx_lookup(UnmapPrivSlot(id), idx);
	}

	uint32_t __fastcall member_eff0_lookup_patched(void *mgr, uint32_t key, uint32_t id)
	{
		return orig_member_eff0_lookup(mgr, UnmapPrivSlot(key), UnmapPrivSlot(id));
	}

	uint32_t __fastcall fn3916880_lookup_patched(uint32_t a1, uint32_t a2, uint32_t a3)
	{
		uint32_t u1 = UnmapPrivSlot(a1);
		uint32_t u2 = UnmapPrivSlot(a2);
		uint32_t u3 = UnmapPrivSlot(a3);
		uint32_t ret = orig_fn3916880_lookup(u1, u2, u3);
		if (u1 != a1 || u2 != a2 || u3 != a3)
		{
			static std::unordered_set<uint32_t> s_logged;
			uint32_t p = (u1 != a1) ? a1 : ((u2 != a2) ? a2 : a3);
			if (s_logged.insert(p).second)
				DPRINTF("fn3916880: unmap (0x%08x, 0x%08x, 0x%08x) => 0x%08x\n", a1, a2, a3, ret);
		}
		return ret;
	}

	uint32_t __fastcall table_hash_lookup_patched(void *mgr, uint32_t table_hash, uint32_t id)
	{
		return orig_table_hash_lookup(mgr, table_hash, UnmapPrivSlot(id));
	}

	uint32_t __fastcall remap_id_rbtree_patched(void *mgr, uint32_t id)
	{
		uint32_t orig = RedelbeMatTex_GetPrivateSourceSlot(id);
		if (orig != 0)
		{
			uint32_t res = orig_remap_id_rbtree(mgr, orig);
			return (res == orig) ? id : res;
		}
		return orig_remap_id_rbtree(mgr, id);
	}

	bool __fastcall hair_identity_check_patched(void *mgr, uint32_t hair_hash)
	{
		return orig_hair_identity_check(mgr, UnmapPrivSlot(hair_hash));
	}

	bool __fastcall has_attr_lookup_patched(void *mgr, uint32_t id, uint32_t attr_hash)
	{
		if (attr_hash == 0xcdd20dc3u && is_registered_extra_work_hash(id))
		{
			static std::unordered_set<uint32_t> logged_ids;
			bool should_log = false;
			{
				MutexLocker lock(&extras_mutex);
				should_log = logged_ids.insert(id).second;
			}
			if (should_log)
				DPRINTF("has_attr_lookup_patched: allowing Extra work_hash 0x%08x (attr=0xcdd20dc3)\n", id);
			return true;
		}
		return orig_has_attr_lookup(mgr, UnmapPrivSlot(id), attr_hash);
	}

	uint32_t __fastcall abb0dba1_lookup_patched(void *mgr, uint32_t id)
	{
		return orig_abb0dba1_lookup(mgr, UnmapPrivSlot(id));
	}

	void *__fastcall f295e414_lookup_patched(void *mgr, void *out12, uint32_t item, uint32_t key)
	{
		return orig_f295e414_lookup(mgr, out12, UnmapPrivSlot(item), key);
	}

	uint32_t __fastcall x2817fc4b_lookup_patched(void *mgr, uint32_t id)
	{
		return orig_2817fc4b_lookup(mgr, UnmapPrivSlot(id));
	}

	void *__fastcall x7abfa077_lookup_patched(void *mgr, void *outRange, uint32_t id)
	{
		return orig_7abfa077_lookup(mgr, outRange, UnmapPrivSlot(id));
	}

	void FindAllExeTextPatterns(const int16_t *pat, size_t len, std::vector<void *> &out)
	{
		out.clear();
		uint8_t *base = (uint8_t *)GetModuleHandleW(nullptr);
		if (!base) return;
		IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
		if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
		IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
		if (nt->Signature != IMAGE_NT_SIGNATURE) return;
		IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
		for (WORD s = 0; s < nt->FileHeader.NumberOfSections; s++, sec++)
		{
			if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE))
				continue;
			uint8_t *start = base + sec->VirtualAddress;
			size_t sz = sec->Misc.VirtualSize;
			if (sz < len) continue;
			size_t end = sz - len;
			for (size_t i = 0; i <= end; i++)
			{
				if (pat[0] >= 0 && start[i] != (uint8_t)pat[0])
					continue;
				bool ok = true;
				for (size_t j = 1; j < len; j++)
				{
					if (pat[j] >= 0 && start[i + j] != (uint8_t)pat[j])
					{
						ok = false;
						break;
					}
				}
				if (ok)
					out.push_back(start + i);
			}
		}
	}

	void *FindExeTextPattern(const int16_t *pat, size_t len)
	{
		std::vector<void *> hits;
		FindAllExeTextPatterns(pat, len, hits);
		return hits.empty() ? nullptr : hits[0];
	}

	void InstallPrivateSlotHooks()
	{
		static bool installed = false;
		if (installed) return;
		installed = true;

		struct HookSpec
		{
			const char *name;
			const int16_t *pat;
			size_t len;
			void **orig;
			void *detour;
		};

		static const int16_t kPatItemAttr[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89,0x74,0x24,0x18, 0x48,0x89,0x7c,0x24,0x20,
			0x41,0x56, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x45,0x8b,0xf0,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x48,0x8b,0xf2, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0xab,0xd0,0x01,0x00,0x00, 0xba,0x55,0x1d,0x9f,0x67
		};
		static const int16_t kPatCompanion[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89,0x74,0x24,0x18, 0x48,0x89,0x7c,0x24,0x20,
			0x41,0x56, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x45,0x8b,0xf0,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x48,0x8b,0xf2, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0xab,0xc8,0x01,0x00,0x00, 0xba,0x72,0x30,0xaa,0xad
		};
		static const int16_t kPatTableHash[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x48,0x8b,0xb9,0xc8,0x01,0x00,0x00, 0x41,0x8b,0xf0, 0x48,0x8b,0xcf,
			0xe8,-1,-1,-1,-1, 0x45,0x33,0xdb, 0x48,0x85,0xc0, 0x74,0x1a
		};
		static const int16_t kPatRemapTree[] = {
			0x4c,0x8b,0x89,0xb8,0x01,0x00,0x00, 0x4d,0x8b,0xc1, 0x49,0x8b,0x41,0x08,
			0x80,0x78,0x19,0x00, 0x75,0x17, 0x39,0x50,0x1c, 0x73,0x06
		};
		static const int16_t kPatHairCheck[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x8b,0xfa,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0x56,0x2a,0xba,0xed
		};
		static const int16_t kPatHasAttrLookup[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x30,
			0x48,0x8b,0xf9, 0x41,0x8b,0xf0,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x8b,0xda, 0xe8,-1,-1,-1,-1,
			0x44,0x8b,0xc3, 0x48,0x8d,0x54,0x24,0x20, 0x48,0x8b,0xcf, 0xe8,0x3d,0x00,0x00,0x00
		};
		static const int16_t kPatAbb0[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x8b,0xfa,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0xa1,0xdb,0xb0,0xab
		};
		static const int16_t kPatF295[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89,0x74,0x24,0x18,
			0x57, 0x41,0x56, 0x41,0x57, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x45,0x8b,0xf1,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x45,0x8b,0xf8, 0x48,0x8b,0xf2, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0xab,0xc8,0x01,0x00,0x00, 0xba,0x14,0xe4,0x95,0xf2
		};
		static const int16_t kPat2817[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x8b,0xfa,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0x4b,0xfc,0x17,0x28
		};
		static const int16_t kPat7abf[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x6c,0x24,0x10, 0x48,0x89,0x74,0x24,0x18, 0x48,0x89,0x7c,0x24,0x20,
			0x41,0x56, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x45,0x8b,0xf0,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x48,0x8b,0xf2, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0xab,0xc8,0x01,0x00,0x00, 0xba,0x77,0xa0,0xbf,0x7a
		};
		static const int16_t kPatBattlePrep[] = {
			0x44,0x88,0x4c,0x24,0x20, 0x48,0x89,0x4c,0x24,0x08, 0x55,0x56,0x57, 0x41,0x56,0x41,0x57,
			0x48,0x8b,0xec, 0x48,0x81,0xec,0x80,0x00,0x00,0x00, 0x48,0xc7,0x45,0xb8,0xfe,0xff,0xff,0xff
		};
		static const int16_t kPatBattleBuildAll[] = {
			0x48,0x89,0x4c,0x24,0x08, 0x55,0x56,0x57, 0x41,0x54, 0x41,0x55, 0x41,0x56, 0x41,0x57,
			0x48,0x8d,0xac,0x24,0xd0,0xfe,0xff,0xff, 0x48,0x81,0xec,0x30,0x02,0x00,0x00
		};
		static const int16_t kPatBattleRebuild[] = {
			0x48,0x8b,0xc4, 0x44,0x88,0x48,0x20, 0x48,0x89,0x50,0x10, 0x48,0x89,0x48,0x08,
			0x55,0x56,0x57, 0x41,0x54, 0x41,0x55, 0x41,0x56, 0x41,0x57,
			0x48,0x8d,0x6c,0x24,0xa0, 0x48,0x81,0xec,0x60,0x01,0x00,0x00
		};
		static const int16_t kPatCssReadyCheck[] = {
			0x48,0x8b,0xc4, 0x57, 0x41,0x54, 0x41,0x55, 0x41,0x56, 0x41,0x57,
			0x48,0x81,0xec,0x80,0x00,0x00,0x00, 0x48,0xc7,0x44,0x24,0x20,0xfe,0xff,0xff,0xff,
			0x48,0x89,0x58,0x08, 0x48,0x89,0x68,0x10, 0x48,0x89,0x70,0x18,
			0x45,0x8b,0xe9, 0x45,0x8b,0xf8, 0x80,0xfa,0xff
		};

		static const int16_t kPatStaticCompanion[] = {
			0x48,0x89,0x6c,0x24,0x18, 0x48,0x89,0x74,0x24,0x20, 0x41,0x56, 0x48,0x83,0xec,0x30,
			0x48,0x8b,0xe9, 0x44,0x8b,0xf2, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x35,-1,-1,-1,-1, 0x48,0x85,0xf6, 0x0f,0x84,0xbf,0x00,0x00,0x00,
			0x48,0x8b,0xb6,0xc8,0x01,0x00,0x00, 0xba,0x72,0x30,0xaa,0xad
		};
		static const int16_t kPatStaticHairCheck[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x8b,0xf9,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x1d,-1,-1,-1,-1, 0x48,0x85,0xdb, 0x74,0x4f,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0x56,0x2a,0xba,0xed
		};
		static const int16_t kPatStaticAbb0[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20, 0x8b,0xf1,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x3d,-1,-1,-1,-1, 0x48,0x85,0xff, 0x74,0x5a,
			0x48,0x8b,0xbf,0xc8,0x01,0x00,0x00, 0xba,0xa1,0xdb,0xb0,0xab
		};
		static const int16_t kPatStatic2817[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20, 0x8b,0xf1,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x3d,-1,-1,-1,-1, 0x48,0x85,0xff, 0x74,0x5a,
			0x48,0x8b,0xbf,0xc8,0x01,0x00,0x00, 0xba,0x4b,0xfc,0x17,0x28
		};
		static const int16_t kPatStaticF295[] = {
			0x48,0x89,0x5c,0x24,0x10, 0x48,0x89,0x6c,0x24,0x18, 0x56, 0x41,0x56, 0x41,0x57, 0x48,0x83,0xec,0x30,
			0x4c,0x8b,0xf1, 0x41,0x8b,0xe8, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0x44,0x8b,0xfa, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x35,-1,-1,-1,-1, 0x48,0x85,0xf6, 0x0f,0x84,0xce,0x00,0x00,0x00,
			0x48,0x8b,0xb6,0xc8,0x01,0x00,0x00, 0xba,0x14,0xe4,0x95,0xf2
		};
		static const int16_t kPatStatic7abf[] = {
			0x48,0x89,0x6c,0x24,0x18, 0x48,0x89,0x74,0x24,0x20, 0x41,0x56, 0x48,0x83,0xec,0x30,
			0x48,0x8b,0xe9, 0x44,0x8b,0xf2, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x35,-1,-1,-1,-1, 0x48,0x85,0xf6, 0x0f,0x84,0xbf,0x00,0x00,0x00,
			0x48,0x8b,0xb6,0xc8,0x01,0x00,0x00, 0xba,0x77,0xa0,0xbf,0x7a
		};
		static const int16_t kPatStaticEd40[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x8b,0xd9, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x35,-1,-1,-1,-1, 0x8b,0xd3, 0x48,0x8b,0xbe,0xe0,0x01,0x00,0x00
		};
		static const int16_t kPatStatic6082[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x8b,0xf9,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x1d,-1,-1,-1,-1, 0x48,0x85,0xdb, 0x74,0x4f,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0xcc,0xde,0x82,0x60
		};
		static const int16_t kPatMember6082[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x57, 0x48,0x83,0xec,0x20, 0x48,0x8b,0xd9, 0x8b,0xfa,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00, 0xba,0xcc,0xde,0x82,0x60
		};
		static const int16_t kPatStaticEff0[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x8b,0xd9, 0x8b,0xf2, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x3d,-1,-1,-1,-1, 0x48,0x85,0xff, 0x74,0x57,
			0x48,0x8b,0xbf,0xc8,0x01,0x00,0x00
		};
		static const int16_t kPatStatic6082Idx[] = {
			0x48,0x89,0x5c,0x24,0x10, 0x48,0x89,0x6c,0x24,0x18, 0x48,0x89,0x74,0x24,0x20,
			0x41,0x56, 0x48,0x83,0xec,0x20, 0x8b,0xe9, 0x4c,0x63,0xf2,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x35,-1,-1,-1,-1, 0x48,0x85,0xf6, 0x0f,0x84,0xb6,0x00,0x00,0x00,
			0x48,0x8b,0xb6,0xc8,0x01,0x00,0x00, 0xba,0xcc,0xde,0x82,0x60
		};
		static const int16_t kPatMemberEff0[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x48,0x8b,0xd9, 0x41,0x8b,0xf0, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0x8b,0xfa, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x9b,0xc8,0x01,0x00,0x00
		};
		static const int16_t kPatFn3916880[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x8b,0xf1, 0x41,0x8b,0xd8, 0x48,0x8d,0x0d,-1,-1,-1,-1, 0x8b,0xfa, 0xe8,-1,-1,-1,-1,
			0x48,0x8b,0x05,-1,-1,-1,-1, 0x48,0x85,0xc0, 0x74,0x3e
		};
		static const int16_t kPatFaceSecSetup[] = {
			0xf3,0x0f,0x11,0x5c,0x24,0x20, 0x55, 0x56, 0x57, 0x41,0x56, 0x41,0x57,
			0x48,0x8d,0x6c,0x24,0xc9, 0x48,0x81,0xec,0xb0,0x00,0x00,0x00,
			0x48,0xc7,0x45,0x27,0xfe,0xff,0xff,0xff,
			0x48,0x89,0x9c,0x24,0xf0,0x00,0x00,0x00,
			0x45,0x8b,0xf8, 0x48,0x8b,0xfa, 0x4c,0x8b,0xf1, 0x33,0xf6, 0x89,0x75,0xb7
		};
		static const int16_t kPatRequestHairSlot[] = {
			0x44,0x89,0x4c,0x24,0x20, 0x44,0x89,0x44,0x24,0x18,
			0x55, 0x53, 0x56, 0x57, 0x41,0x54, 0x41,0x56, 0x41,0x57,
			0x48,0x8d,0x6c,0x24,0xf1, 0x48,0x81,0xec,0xb0,0x00,0x00,0x00,
			0x48,0xc7,0x45,0xcf,0xfe,0xff,0xff,0xff,
			0x48,0x8b,0x05,-1,-1,-1,-1, 0x48,0x33,0xc4, 0x48,0x89,0x45,0xff
		};
		static const int16_t kPatCreateHairTask[] = {
			0x48,0x8b,0xc4, 0x56, 0x57, 0x41,0x54, 0x41,0x56, 0x41,0x57,
			0x48,0x83,0xec,0x40, 0x48,0xc7,0x40,0xb8,0xfe,0xff,0xff,0xff,
			0x48,0x89,0x58,0x18, 0x48,0x89,0x68,0x20,
			0x49,0x8b,0xf9, 0x49,0x8b,0xf0, 0x4c,0x8b,0xfa, 0x48,0x8b,0xe9
		};
		static const int16_t kPatFn37d40b0[] = {
			0x40,0x53, 0x48,0x83,0xec,0x20, 0x8b,0xd9, 0x48,0x8d,0x0d,-1,-1,-1,-1,
			0xe8,-1,-1,-1,-1, 0x48,0x8b,0x0d,-1,-1,-1,-1, 0x44,0x8b,0xc3,
			0x48,0x83,0xc1,0x78, 0xba,0x22,0xab,0x77,0x06
		};
		static const int16_t kPatFn22dd5d0[] = {
			0x48,0x89,0x5c,0x24,0x08, 0x48,0x89,0x74,0x24,0x10, 0x57, 0x48,0x83,0xec,0x20,
			0x48,0x8d,0x0d,-1,-1,-1,-1, 0x41,0x8b,0xd9, 0x41,0x8b,0xf0, 0x8b,0xfa,
			0xe8,-1,-1,-1,-1, 0x8b,0xcf, 0xe8
		};
		static const int16_t kPatSlotReady22f2440[] = {
			0x40,0x57,0x48,0x83,0xec,0x60,0x48,0xc7,0x44,0x24,0x28,0xfe,0xff,0xff,0xff,
			0x48,0x89,0x5c,0x24,0x70,0x48,0x89,0x74,0x24,0x78,0x41,0x8b,0xf0,0x48,0x8b,0xfa,0x33,0xdb,
			0x89,0x5c,0x24,0x20,0x48,0x8d,0x0d,-1,-1,-1,-1,0xe8,-1,-1,-1,-1,
			0x48,0x39,0x1f,0x74,0x6a,0x48,0x8d,0x54,0x24,0x50,0x48,0x8b,0xcf,0xe8,-1,-1,-1,-1,
			0x90,0xbb,0x01,0x00,0x00,0x00,0x89,0x5c,0x24,0x20,0x8b,0xd6,0x48,0x8b,0x08,0xe8
		};
		static const int16_t kPatExtraReady22f2550[] = {
			0x40,0x57,0x48,0x83,0xec,0x60,0x48,0xc7,0x44,0x24,0x28,0xfe,0xff,0xff,0xff,
			0x48,0x89,0x5c,0x24,0x70,0x48,0x89,0x74,0x24,0x78,0x41,0x8b,0xf0,0x48,0x8b,0xfa,0x33,0xdb,
			0x89,0x5c,0x24,0x20,0x48,0x8d,0x0d,-1,-1,-1,-1,0xe8,-1,-1,-1,-1,
			0x48,0x39,0x1f,0x74,0x6a,0x48,0x8d,0x54,0x24,0x50,0x48,0x8b,0xcf,0xe8,-1,-1,-1,-1,
			0x90,0xbb,0x01,0x00,0x00,0x00,0x89,0x5c,0x24,0x20,0x48,0x8b,0x08,0x80,0x79,0x0c,0x00,0x75,0x4a,0x39,0x71,0x10
		};

		const HookSpec specs[] = {
			{ "itemAttrLookup",       kPatItemAttr,       sizeof(kPatItemAttr) / sizeof(int16_t),       (void **)&orig_item_attr_lookup,         (void *)item_attr_lookup_patched         },
			{ "companionResolver",    kPatCompanion,      sizeof(kPatCompanion) / sizeof(int16_t),      (void **)&orig_companion_resolver,      (void *)companion_resolver_patched       },
			{ "hairIdentityCheck",    kPatHairCheck,      sizeof(kPatHairCheck) / sizeof(int16_t),      (void **)&orig_hair_identity_check,     (void *)hair_identity_check_patched      },
			{ "hasAttrLookup",        kPatHasAttrLookup,  sizeof(kPatHasAttrLookup) / sizeof(int16_t),  (void **)&orig_has_attr_lookup,          (void *)has_attr_lookup_patched          },
			{ "abb0dba1Lookup",       kPatAbb0,           sizeof(kPatAbb0) / sizeof(int16_t),           (void **)&orig_abb0dba1_lookup,         (void *)abb0dba1_lookup_patched          },
			{ "f295e414Lookup",       kPatF295,           sizeof(kPatF295) / sizeof(int16_t),           (void **)&orig_f295e414_lookup,         (void *)f295e414_lookup_patched          },
			{ "x2817fc4bLookup",      kPat2817,           sizeof(kPat2817) / sizeof(int16_t),           (void **)&orig_2817fc4b_lookup,         (void *)x2817fc4b_lookup_patched         },
			{ "x7abfa077Lookup",      kPat7abf,           sizeof(kPat7abf) / sizeof(int16_t),           (void **)&orig_7abfa077_lookup,         (void *)x7abfa077_lookup_patched         },
			{ "member6082Lookup",     kPatMember6082,     sizeof(kPatMember6082) / sizeof(int16_t),     (void **)&orig_member_6082_lookup,        (void *)member_6082_lookup_patched       },
			{ "memberEff0Lookup",     kPatMemberEff0,     sizeof(kPatMemberEff0) / sizeof(int16_t),     (void **)&orig_member_eff0_lookup,        (void *)member_eff0_lookup_patched       },
			{ "staticCompanion",      kPatStaticCompanion,sizeof(kPatStaticCompanion) / sizeof(int16_t),(void **)&orig_static_companion_resolver,(void *)static_companion_resolver_patched},
			{ "staticHairCheck",      kPatStaticHairCheck,sizeof(kPatStaticHairCheck) / sizeof(int16_t),(void **)&orig_static_hair_check,        (void *)static_hair_check_patched        },
			{ "staticAbb0",           kPatStaticAbb0,     sizeof(kPatStaticAbb0) / sizeof(int16_t),     (void **)&orig_static_abb0_lookup,       (void *)static_abb0_lookup_patched       },
			{ "static2817",           kPatStatic2817,     sizeof(kPatStatic2817) / sizeof(int16_t),     (void **)&orig_static_2817_lookup,       (void *)static_2817_lookup_patched       },
			{ "staticF295",           kPatStaticF295,     sizeof(kPatStaticF295) / sizeof(int16_t),     (void **)&orig_static_f295_lookup,       (void *)static_f295_lookup_patched       },
			{ "static7abf",           kPatStatic7abf,     sizeof(kPatStatic7abf) / sizeof(int16_t),     (void **)&orig_static_7abf_lookup,       (void *)static_7abf_lookup_patched       },
			{ "staticEd40",           kPatStaticEd40,     sizeof(kPatStaticEd40) / sizeof(int16_t),     (void **)&orig_static_ed40_lookup,       (void *)static_ed40_lookup_patched       },
			{ "static6082",           kPatStatic6082,     sizeof(kPatStatic6082) / sizeof(int16_t),     (void **)&orig_static_6082_lookup,       (void *)static_6082_lookup_patched       },
			{ "staticEff0",           kPatStaticEff0,     sizeof(kPatStaticEff0) / sizeof(int16_t),     (void **)&orig_static_eff0_lookup,       (void *)static_eff0_lookup_patched       },
			{ "static6082Idx",        kPatStatic6082Idx,  sizeof(kPatStatic6082Idx) / sizeof(int16_t),  (void **)&orig_static_6082_idx_lookup,   (void *)static_6082_idx_lookup_patched   },
			{ "fn3916880Lookup",      kPatFn3916880,      sizeof(kPatFn3916880) / sizeof(int16_t),      (void **)&orig_fn3916880_lookup,         (void *)fn3916880_lookup_patched         },
			{ "faceSecSetup",         kPatFaceSecSetup,   sizeof(kPatFaceSecSetup) / sizeof(int16_t),   (void **)&orig_face_sec_setup,           (void *)face_sec_setup_patched           },
			{ "requestHairSlot",      kPatRequestHairSlot,sizeof(kPatRequestHairSlot) / sizeof(int16_t),(void **)&orig_request_hair_slot,        (void *)request_hair_slot_patched        },
			{ "createHairTask",       kPatCreateHairTask, sizeof(kPatCreateHairTask) / sizeof(int16_t), (void **)&orig_create_hair_task,         (void *)create_hair_task_patched         },
			{ "fn37d40b0HairResolve", kPatFn37d40b0,      sizeof(kPatFn37d40b0) / sizeof(int16_t),      (void **)&orig_fn37d40b0,                (void *)fn37d40b0_patched                },
			{ "fn22dd5d0HairColor",   kPatFn22dd5d0,      sizeof(kPatFn22dd5d0) / sizeof(int16_t),      (void **)&orig_fn22dd5d0,                (void *)fn22dd5d0_patched                },
			{ "slotReady22f2440",     kPatSlotReady22f2440, sizeof(kPatSlotReady22f2440) / sizeof(int16_t),(void **)&orig_slot_ready_22f2440,       (void *)slot_ready_22f2440_patched       },
			{ "extraReady22f2550",    kPatExtraReady22f2550,sizeof(kPatExtraReady22f2550) / sizeof(int16_t),(void **)&orig_extra_ready_22f2550,     (void *)extra_ready_22f2550_patched      },
			{ "battleBuildAllModels", kPatBattleBuildAll, sizeof(kPatBattleBuildAll) / sizeof(int16_t), (void **)&orig_battle_build_all,        (void *)battle_build_all_patched         },
			{ "battleRebuildModels",  kPatBattleRebuild,  sizeof(kPatBattleRebuild) / sizeof(int16_t),  (void **)&orig_battle_rebuild,          (void *)battle_rebuild_patched           },
		};

		for (const auto &s : specs)
		{
			void *addr = FindExeTextPattern(s.pat, s.len);
			if (!addr || !PatchUtils::Hook(addr, s.orig, s.detour))
			{
				DPRINTF("WARNING: Failed to locate/hook %s (%p)\n", s.name, addr);
			}
			else
			{
				DPRINTF("Hooked %s at %p\n", s.name, addr);
			}
		}
		InstallHairSlotNullGuard();
		DPRINTF("Info: DOA6LR private-slot note: tableHashLookup/remapIdRbTree are inlined (covered by the 24 hooks above); battlePrep/cssReadyCheck skipped until ABI verified.\n");
		(void)kPatTableHash; (void)kPatRemapTree; (void)kPatBattlePrep; (void)kPatCssReadyCheck;
		(void)orig_table_hash_lookup; (void)orig_remap_id_rbtree; (void)orig_battle_prep_player_model;
		(void)orig_css_ready_check_0; (void)orig_css_ready_check_1;
		(void)table_hash_lookup_patched; (void)remap_id_rbtree_patched; (void)battle_prep_player_model_patched;
		(void)css_ready_check_0_patched; (void)css_ready_check_1_patched;
	}
}

static inline bool costume_exists(uint32_t hash)
{
	auto it = hash_to_costume.find(hash);
	return (it != hash_to_costume.end());
}

static inline  bool face_exists(uint32_t hash)
{
	auto it = hash_to_face.find(hash);
	return (it != hash_to_face.end());
}

static inline bool hair_exists(uint32_t hash)
{
	auto it = hash_to_hair.find(hash);
	return (it != hash_to_hair.end());
}

static inline bool glasses_exists(uint32_t hash)
{
	auto it = hash_to_glasses.find(hash);
	return (it != hash_to_glasses.end());
}

static inline bool stage_exists(uint32_t hash)
{
	auto it = hash_to_stage.find(hash);
	return (it != hash_to_stage.end());
}


static uint32_t get_stage_by_indexes(uint32_t idx1, uint32_t idx2)
{
	if (idx1 == 1)
	{
		if (idx2 == 1)
			return 0xfb6cc144; // S0101PIR  
		else if (idx2 == 2)
			return 0xfd2199e3; // S0102PIR
	}
	else if (idx1 == 8)
	{
		if (idx2 == 1)
			return 0x2b627f14; // S0801LOS
		else if (idx2 == 2)
			return 0x2d1757b3; // S0802LOS
	}
	else if (idx1 == 7)
	{
		if (idx2 == 1)
			return 0xcf8f5330; // S0701MUS
		else if (idx2 == 2)
			return 0xd1442bcf; // S0702MUS
	}
	else if (idx1 == 4 && idx2 == 1)
		return 0x17a511b2; // S0401CLS
	else if (idx1 == 9 && idx2 == 1)
		return 0x3c91a512; // S0901WAY
	else if (idx1 == 3)
	{
		if (idx2 == 1)
			return 0x0d511087; // S0301CRM
		else if (idx2 == 2)
			return 0x0f05e926;  // S0302CRM
	}
	else if (idx1 == 6 && idx2 == 1)
		return 0xff9c23fe; // S0601LBN
	else if (idx1 == 5)
	{
		if (idx2 == 1)
			return 0x50a99ac9; // S0501PAS
		else if (idx2 == 2)
			return 0x525e7368; // S0502PAS
	}
	else if (idx1 == 2 && idx2 == 1)
		return 0x4e2a96cd; // S0201BST
	else if (idx1 == 11)
	{
		if (idx2 == 1)
			return 0xf275f57a; // S1101BAM
		else if (idx2 == 2)
			return 0xf42ace19; // S1102BAM
	}
	else if (idx1 == 12 && idx2 == 1)
		return 0xe58a8038; // S1201PRO
	else if (idx1 == 13 && idx2 == 1)
		return 0xb8123b65; // S1301GYM
	else if (idx1 == 15 && idx2 == 1)
		return 0xaa830301; // S1501GRD
	else if (idx1 == 16 && idx2 == 1)
		return 0x1e5492c9; // S1601ISL
	
	return 0;
}

static inline bool is_boss_stage(uint32_t hash)
{
	return (hash == 0x04b88a2d);
}

static inline bool is_bossl_stage(uint32_t hash)
{
	return (hash == 0x8668d961);
}

static inline bool is_colnight_stage(uint32_t hash)
{
	return (hash == 0x0aa42598);
}	

static inline bool is_rrnight_stage(uint32_t hash)
{
	return (hash == 0x73f4de08);
}

static inline bool is_throwa_stage(uint32_t hash)
{
	return (hash == 0x076a493b);
}

static inline bool is_special_stage(uint32_t hash)
{
	return (is_boss_stage(hash) || is_bossl_stage(hash) || is_colnight_stage(hash) || is_rrnight_stage(hash) || is_throwa_stage(hash));
}

static inline uint32_t resolve_work_stage(uint32_t hash)
{
	if (is_boss_stage(hash) || is_bossl_stage(hash))
		return 0xf42ace19; // Hidden Forest
	
	if (is_colnight_stage(hash))
		return 0x17a511b2; // Colosseum
	
	if (is_rrnight_stage(hash))
		return 0x3c91a512; // Road Rage
	
	if (is_throwa_stage(hash))
		return 0x4e2a96cd; // Throwdown
	
	return hash;
}

__attribute__ ((unused)) static std::string get_costume_name(uint32_t costume) 
{
	auto it = hash_to_costume.find(costume);
	if (it != hash_to_costume.end())
	{
		return it->second;
	}
	
	return Utils::UnsignedToHexString(costume, true);
}

__attribute__ ((unused)) static std::string get_hair_name(uint32_t hair) 
{
	auto it = hash_to_hair.find(hair);
	if (it != hash_to_hair.end())
	{
		return it->second;
	}
	
	return Utils::UnsignedToHexString(hair, true);
}

__attribute__ ((unused)) static std::string get_face_name(uint32_t face) 
{
	auto it = hash_to_face.find(face);
	if (it != hash_to_face.end())
	{
		return it->second;
	}
	
	return Utils::UnsignedToHexString(face, true);
}

__attribute__ ((unused)) static std::string get_glasses_name(uint32_t glasses) 
{
	auto it = hash_to_glasses.find(glasses);
	if (it != hash_to_glasses.end())
	{
		return it->second;
	}
	
	return Utils::UnsignedToHexString(glasses, true);
}

void show_slot_info(Layer2Slot *slot)
{
	//DPRINTF("show slot info %d %d\n", css_index, dss_index);
	
	if (!playout_object || !*playout_object || !slot_info_in_css)
		return;
	
	std::string text;
	
	if (css_index >= 0)
	{
		Layer2Mod *cos_mod = resolve_effective_costume_mod(css_index, slot);
		uint32_t work = (cos_mod && cos_mod->work_costume != 0) ? cos_mod->work_costume : slot->GetWorkCostume();
		std::string cos_text = resolve_display_name("", hash_to_costume, slot->costume);
		std::string work_text;
		uint32_t disp_work = RedelbeMatTex_GetPrivateSourceSlot(work);
		if (disp_work == 0)
			disp_work = work;
		if (slot->costume != disp_work)
			work_text = resolve_display_name("", hash_to_costume, disp_work);
		std::string mod_text = cos_mod ? cos_mod->friendly_name : "Vanilla";

		text = "Slot: " + cos_text + " ";
		if (!work_text.empty())
			text += "(Work: " + work_text + ") ";
		text += "Mod: " + mod_text;
	}
	else if (dss_index >= 0)
	{
		Layer2Mod *hair_mod = resolve_effective_hair_mod(dss_index, slot);
		uint32_t work = (hair_mod && hair_mod->work_hair != 0) ? hair_mod->work_hair : slot->GetWorkHair();
		std::string hair_text = resolve_display_name("", hash_to_hair, slot->current_hair);
		std::string work_text;
		uint32_t disp_work = RedelbeMatTex_GetPrivateSourceSlot(work);
		if (disp_work == 0)
			disp_work = work;
		if (slot->current_hair != disp_work)
			work_text = resolve_display_name("", hash_to_hair, disp_work);
		std::string mod_text = hair_mod ? hair_mod->friendly_name : "Vanilla";

		text = "Slot: " + hair_text + " ";
		if (!work_text.empty())
			text += "(Work: " + work_text + ") ";
		text += "Mod: " + mod_text;
	}

	if (text.length() > 0 && layout_set_pane_text_utf8)
	{
		int active_idx = (css_index >= 0) ? css_index : dss_index;
		Layer2Mod *face_mod = resolve_effective_face_mod(active_idx, slot);
		if (face_mod)
			text += " | Face: " + face_mod->friendly_name;
		std::string extra_summary = get_extra_summary_for_player(active_idx, slot->chara_owner);
		if (!extra_summary.empty())
			text += " | Extra: " + extra_summary;
		layout_set_pane_text_utf8(*playout_object, 0, 0xF121F112, 0, 4, text.c_str());
	}
}

void show_stage_slot_info(Layer2StageSlot *slot)
{
	if (!playout_object || !*playout_object || !slot_info_in_sss)
		return;
	
	std::string text;
	
	if (in_sss)
	{
		std::string stg_text;
		std::string work_text;
		std::string mod_text;
		
		auto it = hash_to_stage.find(slot->stage);
		if (it != hash_to_stage.end())
		{
			stg_text = it->second;			
		}
		else
		{
			stg_text = Utils::UnsignedToHexString(slot->stage, true);
		}
		
		uint32_t work = slot->GetWorkStage();			
		if (slot->stage != work)
		{
			auto it2 = hash_to_stage.find(work);
			if (it2  != hash_to_stage.end())
			{
				work_text = it2->second;	
			}
			else
			{
				work_text = Utils::UnsignedToHexString(work, true);
			}
		}
		
		Layer2Mod *mod = slot->GetCurrentMod();
		if (mod)
		{
			mod_text = mod->friendly_name;
		}
		else
		{
			mod_text = "Vanilla";
		}
		
		text = "Slot: " + stg_text + " ";
		
		if (work_text.length() > 0)
			text += " (Work: " + work_text + ") ";
		
		text += "Mod: " + mod_text;
	}
	
	if (text.length() > 0 && layout_set_pane_text_utf8)
	{
		layout_set_pane_text_utf8(*playout_object, 0, 0xF121F112, 0, 4, text.c_str());
	}
}

static void reload_player_in_css(int active_index)
{
	if (active_index < 0 || active_index >= NUM_PLAYERS)
		return;
	if (!pmodel_object || !*pmodel_object)
		return;
	Layer2Slot *slot = player_slots[active_index];
	if (!slot)
		return;

	sync_layer2_extras_for_player(active_index);
	std::vector<uint32_t> active_extras = get_active_extra_work_hashes(active_index, slot->costume);
	DPRINTF("reload_player_in_css: p=%d cos=0x%08x hair=0x%08x extras=%u%s (0x%08x) tid=%lu\n",
		active_index, slot->costume, slot->current_hair, (unsigned)active_extras.size(),
		active_extras.empty() ? "" : " first=",
		active_extras.empty() ? 0u : active_extras[0], (unsigned long)GetCurrentThreadId());
	model_request_character_with_id_patched(
		*pmodel_object,
		(uint32_t)active_index | 0x80000000,
		slot->chara_hash,
		slot->costume,
		slot->current_face,
		slot->current_hair,
		slot->current_color,
		slot->current_hair_color);
}

static void on_extra_hotkey_pressed(int action, bool shift_down, bool ctrl_down)
{
	int active_index = (css_index >= 0) ? css_index : dss_index;
	if (active_index < 0 || active_index >= NUM_PLAYERS)
		return;

	Layer2Slot *slot = player_slots[active_index];
	if (!slot)
		return;

	if (action == 4 || (action == 1 && ctrl_down)) // Switch Extra Category (HUD only)
	{
		if (extra_next_category_for_player(active_index, slot->chara_owner, !shift_down))
			show_slot_info(slot);
		else
			show_slot_info(slot);
		return;
	}

	if (action == 1) // Focus next/prev Extra inside active category (HUD only)
	{
		if (extra_next_focus_for_player(active_index, slot->chara_owner, !shift_down))
			show_slot_info(slot);
		return;
	}

	static uint64_t next_allowed_reload = 0;
	uint64_t tick = GetTickCount64();
	if (tick < next_allowed_reload)
		return;
	next_allowed_reload = tick + 150;

	if (action == 0) // Cycle Extra within active category (+Shift reverse)
	{
		if (extra_cycle_for_player(active_index, slot->chara_owner, !shift_down))
			reload_player_in_css(active_index);
	}
	else if (action == 2) // Toggle focused Extra (Shift = Clear category/all, Ctrl+Shift = Clear all)
	{
		bool changed = false;
		if (ctrl_down && shift_down)
			changed = extra_clear_all_for_player(active_index, slot->chara_owner);
		else if (shift_down)
			changed = extra_clear_category_for_player(active_index, slot->chara_owner);
		else
			changed = extra_toggle_focused_for_player(active_index, slot->chara_owner);

		if (changed)
			reload_player_in_css(active_index);
		else if (shift_down)
			show_slot_info(slot);
	}
	else if (action == 3) // Force reload current character & textures from disk
	{
		reload_player_in_css(active_index);
	}
}

static inline bool is_dik_just_pressed(const uint8_t *outData, DWORD outDataLen, int dik)
{
	if (!outData || outDataLen < 256 || dik <= 0 || dik >= 256)
		return false;
	return ((outData[dik] & 0x80) != 0) && ((previous_keys[dik] & 0x80) == 0);
}

static inline bool is_dik_down(const uint8_t *outData, DWORD outDataLen, int dik)
{
	if (!outData || outDataLen < 256 || dik <= 0 || dik >= 256)
		return false;
	return (outData[dik] & 0x80) != 0;
}

void on_mod_button_pressed(bool direction_up)
{
	int update_index = -1;
	Layer2Slot *slot = nullptr;
	
	static uint64_t next_allowed = 0;
	uint64_t tick = GetTickCount64();
	
	if (tick < next_allowed)
		return;
	
	next_allowed = tick + 500;
	
	if (css_index >= 0)
	{	
		slot = player_slots[css_index];
		if (!slot)
			return;
		
		Layer2Mod *next_mod = nullptr;
		auto it_c = g_costume_mods_by_char.find(slot->chara_owner);
		if (it_c != g_costume_mods_by_char.end() && cycle_mod_vector(it_c->second, resolve_effective_costume_mod(css_index, slot), direction_up, next_mod))
		{
			g_chara_overrides[make_chara_player_key(css_index, slot->chara_owner)].costume_mod = next_mod;
			if (!next_mod) slot->mod_index = -1;
			update_index = css_index;
		}
		else
		{
			auto it_f = g_face_mods_by_char.find(slot->chara_owner);
			if (it_f != g_face_mods_by_char.end() && cycle_mod_vector(it_f->second, resolve_effective_face_mod(css_index, slot), direction_up, next_mod))
			{
				g_chara_overrides[make_chara_player_key(css_index, slot->chara_owner)].face_mod = next_mod;
				reload_player_in_css(css_index);
				return;
			}
		}
	}
	else if (dss_index >= 0)
	{
		slot = player_slots[dss_index];
		if (!slot)
			return;
		
		Layer2Mod *next_mod = nullptr;
		auto it_h = g_hair_mods_by_char.find(slot->chara_owner);
		if (it_h != g_hair_mods_by_char.end() && cycle_mod_vector(it_h->second, resolve_effective_hair_mod(dss_index, slot), direction_up, next_mod))
		{
			g_chara_overrides[make_chara_player_key(dss_index, slot->chara_owner)].hair_mod = next_mod;
			if (!next_mod)
			{
				auto it_hs = slot->hair_map.find(slot->current_hair);
				if (it_hs != slot->hair_map.end() && it_hs->second) it_hs->second->mod_index = -1;
			}
			update_index = dss_index;
		}
		else
		{
			auto it_f = g_face_mods_by_char.find(slot->chara_owner);
			if (it_f != g_face_mods_by_char.end() && cycle_mod_vector(it_f->second, resolve_effective_face_mod(dss_index, slot), direction_up, next_mod))
			{
				g_chara_overrides[make_chara_player_key(dss_index, slot->chara_owner)].face_mod = next_mod;
				reload_player_in_css(dss_index);
				return;
			}
		}
	}
	else if (in_sss)
	{
		if (!stage_slot)
			return;
		
		if (stage_slot->Advance(direction_up))
		{
			show_stage_slot_info(stage_slot);
		}
	}
	
	if (update_index >= 0)
	{
		//DPRINTF("Will reload model: mi=%d hi=%d (player = %d)\n", slot->mod_index, slot->hair_mod_index, update_index);
		
		/*rdbemu_set_layer2_mode(update_index);
		
		rdbemu_set_layer2(slot->GetCurrentMod(), update_index);
		rdbemu_set_layer2_hair(slot->GetCurrentHairMod(), update_index);		
		
		MutexLocker lock(&reqm_mutex);
		
		disable_cache = true;
		show_slot_info(slot);*/
		
		if (slot->current_hair_color != -1)
		{
			DPRINTF("Notice: going to issue call with hair_color != -1 (%d)\n", slot->current_hair_color);
		}
		
		if (pmodel_object && *pmodel_object)
			model_request_character_with_id_patched(*pmodel_object, update_index | 0x80000000, slot->chara_hash, slot->costume, slot->current_face, slot->current_hair, slot->current_color, slot->current_hair_color);
		//disable_cache = false;
	}
}

static DWORD XinputGetState_Patched(DWORD dwUserIndex, XINPUT_STATE *pState)
{
	DWORD ret = XInputGetState_Orig(dwUserIndex, pState);
	if (dwUserIndex == 0 && (g_main_dinput_tid == 0 || GetCurrentThreadId() == g_main_dinput_tid))
		process_pending_overlay_reloads();
	
	if (!listener_installed)
		return ret;
	
	if (ret == ERROR_SUCCESS && dwUserIndex >= 0 && dwUserIndex < MAX_PADS)
	{
		DWORD buttons = pState->Gamepad.wButtons;
		
		if (pState->Gamepad.bLeftTrigger > 0x80)
			buttons |= VIRTUAL_L_TRIGGER;
		else
			buttons &= ~VIRTUAL_L_TRIGGER;
				
		if ((buttons & ~previous_buttons[dwUserIndex]) & XINPUT_GAMEPAD_BACK)
		{
			//DPRINTF("Back button pressed!\n");	
			on_mod_button_pressed(true);			
		}
		else if ((buttons & ~previous_buttons[dwUserIndex]) & VIRTUAL_L_TRIGGER)
		{
			on_mod_button_pressed(false);
		}
		
		previous_buttons[dwUserIndex] = buttons;
	}
	
	return ret;
}

static HRESULT DirectInputDevice8_GetDeviceState_Patched(void *obj, DWORD outDataLen, uint8_t *outData)
{
	uintptr_t *vtable = (uintptr_t *) *(uintptr_t *)obj;
	DI8GDSType DirectInputDevice8_GetDeviceState = (DI8GDSType) vtable[9];
		
	HRESULT ret = DirectInputDevice8_GetDeviceState(obj, outDataLen, outData);
	
	if (ret == S_OK && outData && outDataLen >= 256)
	{
		if (g_main_dinput_tid == 0)
			g_main_dinput_tid = GetCurrentThreadId();
		process_pending_overlay_reloads();

		bool overlay_open = extra_overlay_is_open();
		bool suppress_all = (overlay_open && extra_overlay_wants_keyboard());

		if (!suppress_all && is_dik_just_pressed(outData, outDataLen, HIDE_UI_KEY))
		{
			toggle_battle_hud();
		}

		if (!suppress_all && is_dik_just_pressed(outData, outDataLen, FREECAM_TOGGLE_KEY))
		{
			camera_tool_toggle_enabled();
		}
		if (!suppress_all && is_dik_just_pressed(outData, outDataLen, FREECAM_CAPTURE_KEY))
		{
			camera_tool_toggle_capture();
		}
		if (!suppress_all && camera_tool_is_enabled() && is_dik_just_pressed(outData, outDataLen, FREECAM_RESET_KEY))
		{
			camera_tool_reset_offsets();
		}
		if (!suppress_all && is_dik_just_pressed(outData, outDataLen, ANIM_PAUSE_KEY))
		{
			camera_tool_toggle_anim_paused();
		}

		bool menu_toggle_pressed = is_dik_just_pressed(outData, outDataLen, extra_key_menu) ||
			(extra_key_menu == EXTRA_MENU_KEY && is_dik_just_pressed(outData, outDataLen, EXTRA_MENU_ALT_KEY));
		if (menu_toggle_pressed)
		{
			extra_overlay_toggle();
		}
		uint8_t suppressed_diks[32];
		int suppressed_cnt = 0;

		if (overlay_open && !menu_toggle_pressed && !suppress_all)
		{
			static const uint8_t kOverlayNavDiks[] = {
				0x01, 0xC8, 0xD0, 0xCB, 0xCD, 0x1C, 0x9C, 0x39, 0x0F, 0xD3
			};
			for (size_t i = 0; i < sizeof(kOverlayNavDiks); i++)
			{
				uint8_t d = kOverlayNavDiks[i];
				if ((outData[d] & 0x80) != 0 && suppressed_cnt < 32)
					suppressed_diks[suppressed_cnt++] = d;
			}
		}

		if (camera_tool_wants_keyboard() && !suppress_all)
		{
			static const uint8_t kFreeCamDiks[] = {
				0x11, 0x1E, 0x1F, 0x20, // W, A, S, D
				0x10, 0x12,             // Q, E
				0x2C, 0x2E,             // Z, C
				0x13,                   // R
				0x0C, 0x0D, 0x4A, 0x4E, // -, =, Num-, Num+
				0x1A, 0x1B,             // [, ]
				0xC7                    // Home
			};
			for (size_t i = 0; i < sizeof(kFreeCamDiks); i++)
			{
				uint8_t d = kFreeCamDiks[i];
				if ((outData[d] & 0x80) != 0 && suppressed_cnt < 32)
					suppressed_diks[suppressed_cnt++] = d;
			}
		}

		if (listener_installed && !suppress_all)
		{
			bool shift_down = is_dik_down(outData, outDataLen, 0x2A) || is_dik_down(outData, outDataLen, 0x36);
			bool ctrl_down = is_dik_down(outData, outDataLen, 0x1D) || is_dik_down(outData, outDataLen, 0x9D);

			if (is_dik_just_pressed(outData, outDataLen, LAYER2_KEY))
			{
				//DPRINTF("You pressed the F key. Congratulations.\n");
				on_mod_button_pressed(true);
			}
			else if (is_dik_just_pressed(outData, outDataLen, extra_key_cycle))
			{
				on_extra_hotkey_pressed(0, shift_down, ctrl_down);
			}
			else if (is_dik_just_pressed(outData, outDataLen, extra_key_focus))
			{
				on_extra_hotkey_pressed(1, shift_down, ctrl_down);
			}
			else if (is_dik_just_pressed(outData, outDataLen, extra_key_toggle))
			{
				on_extra_hotkey_pressed(2, shift_down, ctrl_down);
			}
			else if (is_dik_just_pressed(outData, outDataLen, extra_key_reload))
			{
				on_extra_hotkey_pressed(3, shift_down, ctrl_down);
			}
			else if (is_dik_just_pressed(outData, outDataLen, extra_key_category))
			{
				on_extra_hotkey_pressed(4, shift_down, ctrl_down);
			}
		}

		memcpy(previous_keys, outData, sizeof(previous_keys));
		if (suppress_all)
		{
			for (DWORD i = 0; i < 256; i++)
				outData[i] &= ~0x80;
		}
		else
		{
			for (int i = 0; i < suppressed_cnt; i++)
				outData[suppressed_diks[i]] &= ~0x80;
		}
	}
	
	return ret;
}

static void install_listener()
{
	if (listener_installed)
		return;
	
	memset(previous_buttons, 0, sizeof(previous_buttons));
	memset(previous_keys, 0, sizeof(previous_keys));
	listener_installed = true;
}

// We will be calling this before battles so to make sure that there is not overhead (which is probably unnoticeable, but just in case)
static void uninstall_listener()
{
	if (!listener_installed)
		return;
	
	listener_installed = false;
}

static std::string diag_hash_label(uint32_t id)
{
	if (id == 0) return "0x00000000";
	char hbuf[96];
	uint32_t orig = RedelbeMatTex_GetPrivateSourceSlot(id);
	uint32_t lookup = (orig != 0) ? orig : id;
	const char *nm = nullptr;
	auto it1 = hash_to_costume.find(lookup);
	if (it1 != hash_to_costume.end()) nm = it1->second.c_str();
	if (!nm) { auto it2 = hash_to_hair.find(lookup); if (it2 != hash_to_hair.end()) nm = it2->second.c_str(); }
	if (!nm) { auto it3 = hash_to_face.find(lookup); if (it3 != hash_to_face.end()) nm = it3->second.c_str(); }
	if (!nm) { auto it4 = hash_to_glasses.find(lookup); if (it4 != hash_to_glasses.end()) nm = it4->second.c_str(); }
	if (orig != 0 && nm)
		snprintf(hbuf, sizeof(hbuf), "0x%08x(PRIV->0x%08x:%s)", id, orig, nm);
	else if (orig != 0)
		snprintf(hbuf, sizeof(hbuf), "0x%08x(PRIV->0x%08x)", id, orig);
	else if (nm)
		snprintf(hbuf, sizeof(hbuf), "0x%08x(%s)", id, nm);
	else
		snprintf(hbuf, sizeof(hbuf), "0x%08x", id);
	return hbuf;
}

static void diag_append_hex_dump(std::string &out, const char *sec, const void *ptr, size_t len)
{
	if (!ptr || len == 0) return;
	std::vector<uint8_t> buf(len, 0);
	if (!diag_safe_read(ptr, buf.data(), len)) return;
	char hdr[96];
	snprintf(hdr, sizeof(hdr), "[%s]\nRAW_BYTES=%u\n", sec, (unsigned)len);
	out += hdr;
	for (size_t off = 0; off < len; off += 16)
	{
		char line[96];
		int pos = snprintf(line, sizeof(line), "+0x%03x:", (unsigned)off);
		for (size_t j = 0; j < 16 && off + j + 4 <= len; j += 4)
		{
			uint32_t v = 0;
			memcpy(&v, &buf[off + j], 4);
			pos += snprintf(line + pos, sizeof(line) - pos, " %08x", v);
		}
		out += line;
		out += "\n";
	}
}

static std::string css_diag_build_status(bool include_raw)
{
	uint64_t now = GetTickCount64();
	uint64_t start = g_diag_start_ms.load(std::memory_order_relaxed);
	uintptr_t exe_base = (uintptr_t)GetModuleHandleW(nullptr);
	void *mgr = g_last_mrcwi_pthis.load(std::memory_order_relaxed);
	if (!mgr && pmodel_object)
		diag_safe_read(pmodel_object, &mgr, sizeof(mgr));
	void *pmodel_val = nullptr;
	if (pmodel_object)
		diag_safe_read(pmodel_object, &pmodel_val, sizeof(pmodel_val));

	DWORD reqm_tid = g_reqm_owner_tid.load(std::memory_order_relaxed);
	uint64_t reqm_enter = g_reqm_enter_ms.load(std::memory_order_relaxed);
	uint64_t reqm_held = (reqm_tid != 0 && reqm_enter != 0 && now >= reqm_enter) ? (now - reqm_enter) : 0;
	bool dcn = g_disable_cache_now.load(std::memory_order_relaxed);
	DWORD dct = g_disable_cache_tid.load(std::memory_order_relaxed);
	uint64_t dc_until = g_disable_cache_until_ms.load(std::memory_order_relaxed);
	uint64_t dc_rem = (now < dc_until) ? (dc_until - now) : 0;
	int l2m = rdbemu_get_layer2_mode();
	uint32_t vh = rdbemu_get_open_handle_count();

	std::string out;
	out.reserve(include_raw ? 16384 : 6144);
	std::vector<std::string> anomalies;
	char buf[512];

	if (reqm_held > 250)
	{
		snprintf(buf, sizeof(buf), "reqm_mutex held by tid=%lu for %llums (possible deadlock!)", (unsigned long)reqm_tid, (unsigned long long)reqm_held);
		anomalies.push_back(buf);
	}
	if (dcn) anomalies.push_back("g_disable_cache_now is TRUE");
	if (css_index >= 0 && l2m == -1) anomalies.push_back("css_index >= 0 while rdbemu l2_mode_index == -1");
	if (vh > 128)
	{
		snprintf(buf, sizeof(buf), "open RdbVirtualFile handles unusually high (%u)", vh);
		anomalies.push_back(buf);
	}

	out += "[GLOBAL]\n";
	snprintf(buf, sizeof(buf),
		"PID=%lu\nUPTIME_MS=%llu\nEXE_BASE=0x%llx\nMODEL_OBJ=%p\nLAST_MRCWI_PTHIS=%p\n"
		"CSS_INDEX=%d\nDSS_INDEX=%d\nIN_SSS=%d\nGOT_BATTLE_COS=%d\nSAW_BATTLE=%d\n"
		"L2_MODE=%d\nOPEN_VHANDLES=%u\nDISABLE_CACHE_NOW=%d\nDISABLE_CACHE_TID=%lu\n"
		"DISABLE_CACHE_REM_MS=%llu\nREQM_OWNER_TID=%lu\nREQM_HELD_MS=%llu\n",
		(unsigned long)GetCurrentProcessId(),
		(unsigned long long)((now >= start) ? (now - start) : 0),
		(unsigned long long)exe_base,
		pmodel_val, mgr,
		css_index, dss_index, in_sss ? 1 : 0, got_battle_costume ? 1 : 0,
		g_saw_battle.load(std::memory_order_relaxed) ? 1 : 0,
		l2m, vh, dcn ? 1 : 0, (unsigned long)dct,
		(unsigned long long)dc_rem, (unsigned long)reqm_tid, (unsigned long long)reqm_held);
	out += buf;

	std::string raw_sec;
	struct SubInfo { const char *name; size_t off; };
	static const SubInfo kSubs[] = {
		{ "BODY",  0x00 },
		{ "FACE",  0x38 },
		{ "HAIR",  0x70 },
		{ "EXTRA", 0xf8 },
	};

	for (int p = 0; p < NUM_PLAYERS; p++)
	{
		char psec[16];
		snprintf(psec, sizeof(psec), "[P%d]\n", p);
		out += psec;

		Layer2Slot *slot = player_slots[p];
		if (!slot)
		{
			out += "SLOT_PTR=0x0\n";
		}
		else
		{
			Layer2Mod *cm = resolve_effective_costume_mod(p, slot);
			Layer2Mod *hm = resolve_effective_hair_mod(p, slot);
			Layer2Mod *fm = resolve_effective_face_mod(p, slot);
			snprintf(buf, sizeof(buf),
				"SLOT_PTR=%p\nCHARA_HASH=0x%08x\nCHARA_OWNER=0x%08x\n"
				"COSTUME=%s\nFACE=%s\nHAIR=%s\nCOLOR=%u\nHAIR_COLOR=%d\nMOD_INDEX=%d\n"
				"EFF_COS_MOD=%s\nEFF_HAIR_MOD=%s\nEFF_FACE_MOD=%s\n",
				slot, slot->chara_hash, slot->chara_owner,
				diag_hash_label(slot->costume).c_str(),
				diag_hash_label(slot->current_face).c_str(),
				diag_hash_label(slot->current_hair).c_str(),
				slot->current_color, slot->current_hair_color, slot->mod_index,
				cm ? cm->name.c_str() : "none",
				hm ? hm->name.c_str() : "none",
				fm ? fm->name.c_str() : "none");
			out += buf;
		}

		{
			std::unique_lock<std::mutex> lk(g_last_req_mutex, std::try_to_lock);
			if (lk.owns_lock())
			{
				snprintf(buf, sizeof(buf),
					"LAST_REQ_COS=%s\nLAST_REQ_FACE=%s\nLAST_REQ_HAIR=%s\nLAST_REQ_EXTRAS=%u\n",
					diag_hash_label(g_last_req_work_cos[p]).c_str(),
					diag_hash_label(g_last_req_work_face[p]).c_str(),
					diag_hash_label(g_last_req_work_hair[p]).c_str(),
					(unsigned)g_last_req_extras[p].size());
				out += buf;
			}
			else
			{
				out += "LAST_REQ_LOCKED=1\n";
			}
		}

		if (!mgr)
		{
			out += "R14_ADDR=0x0\n";
			continue;
		}

		const uint8_t *r14 = (const uint8_t *)mgr + 0x98 + (size_t)p * 0x2d8;
		uint8_t r14buf[0x2d8];
		if (!diag_safe_read(r14, r14buf, sizeof(r14buf)))
		{
			snprintf(buf, sizeof(buf), "R14_ADDR=%p (UNREADABLE)\n", r14);
			out += buf;
			continue;
		}

		auto rd32 = [&](size_t o) { uint32_t v = 0; memcpy(&v, r14buf + o, 4); return v; };
		auto rd64 = [&](size_t o) { uint64_t v = 0; memcpy(&v, r14buf + o, 8); return v; };
		uint64_t comp_b = rd64(0xa8), comp_e = rd64(0xb0);
		size_t comp_cnt = (comp_e >= comp_b && (comp_e - comp_b) <= 0x38 * 32) ? (size_t)((comp_e - comp_b) / 0x38) : 0;
		uint32_t dirty_mask = rd32(0x16c);
		uint32_t cached_cos = rd32(0x280);
		uint32_t cached_col = rd32(0x284);
		int32_t  cached_hcol = (int32_t)rd32(0x288);
		uint8_t  cached_pidx = r14buf[0x28c];

		snprintf(buf, sizeof(buf),
			"R14_ADDR=%p\nCOMP_CNT=%u\nACT_ID=%u\nSUB_ID=%u\nTMP_ID=%u\nTMP_SUB_ID=%u\nACTION_NUM=%d\n"
			"P148=0x%llx\nU150=0x%08x\nB168=%u\nB169=%u\nDIRTY_MASK=0x%x\n"
			"CACHED_COS=%s\nCACHED_COL=%u\nCACHED_HCOL=%d\nCACHED_PIDX=%u\n"
			"U2B8=0x%08x\nP2C0=0x%llx\nP2C8=0x%llx\n",
			r14, (unsigned)comp_cnt,
			rd32(0x130), rd32(0x134), rd32(0x138), rd32(0x13c), (int32_t)rd32(0x140),
			(unsigned long long)rd64(0x148), rd32(0x150),
			(unsigned)r14buf[0x168], (unsigned)r14buf[0x169], dirty_mask,
			diag_hash_label(cached_cos).c_str(), cached_col, cached_hcol, (unsigned)cached_pidx,
			rd32(0x2b8), (unsigned long long)rd64(0x2c0), (unsigned long long)rd64(0x2c8));
		out += buf;

		if (dirty_mask != 0)
		{
			snprintf(buf, sizeof(buf), "P%d DIRTY_MASK=0x%x (bit0=hair bit1=body bit2=face pending)", p, dirty_mask);
			anomalies.push_back(buf);
		}
		if (include_raw)
		{
			char secname[32];
			snprintf(secname, sizeof(secname), "P%d.R14", p);
			diag_append_hex_dump(raw_sec, secname, r14, sizeof(r14buf));
		}

		for (size_t ci = 0; ci < comp_cnt && ci < 8; ci++)
		{
			uint64_t cobj = 0;
			if (diag_safe_read((const void *)(uintptr_t)(comp_b + ci * 0x38), &cobj, 8) && cobj)
			{
				uint8_t cbuf[0x20];
				if (diag_safe_read((const void *)(uintptr_t)cobj, cbuf, sizeof(cbuf)))
				{
					int32_t cs = 0; uint32_t cid = 0;
					memcpy(&cs, cbuf + 0x08, 4);
					memcpy(&cid, cbuf + 0x10, 4);
					snprintf(buf, sizeof(buf), "COMP_%u=obj=0x%llx +8=%d +c=%u +10=%s\n",
						(unsigned)ci, (unsigned long long)cobj, cs, (unsigned)cbuf[0x0c], diag_hash_label(cid).c_str());
					out += buf;
				}
			}
		}

		for (size_t si = 0; si < sizeof(kSubs) / sizeof(kSubs[0]); si++)
		{
			const char *sn = kSubs[si].name;
			uint64_t obj_addr = rd64(kSubs[si].off);
			uint64_t ctrl_addr = rd64(kSubs[si].off + 8);
			snprintf(buf, sizeof(buf), "%s.OBJ=0x%llx\n%s.CTRL=0x%llx\n",
				sn, (unsigned long long)obj_addr, sn, (unsigned long long)ctrl_addr);
			out += buf;
			if (!obj_addr)
			{
				if (p == 0 && si < 3 && css_index >= 0)
				{
					snprintf(buf, sizeof(buf), "P%d.%s.OBJ is NULL while CSS_INDEX=%d", p, sn, css_index);
					anomalies.push_back(buf);
				}
				continue;
			}
			uint8_t obuf[0x88];
			if (!diag_safe_read((const void *)(uintptr_t)obj_addr, obuf, sizeof(obuf)))
			{
				snprintf(buf, sizeof(buf), "%s.READ_ERR=1\n", sn);
				out += buf;
				continue;
			}
			auto ord32 = [&](size_t o) { uint32_t v = 0; memcpy(&v, obuf + o, 4); return v; };
			auto ord64 = [&](size_t o) { uint64_t v = 0; memcpy(&v, obuf + o, 8); return v; };
			uint64_t vt = ord64(0x00);
			uint64_t vt_rva = (vt >= exe_base) ? (vt - exe_base) : vt;
			int32_t st8 = (int32_t)ord32(0x08);
			uint8_t dirty = obuf[0x0c];
			uint32_t oid = ord32(0x10);
			uint32_t eff0 = ord32(0x14);
			uint32_t ocol = ord32(0x18);
			uint8_t f24 = obuf[0x24];
			uint64_t p30 = ord64(0x30), p58 = ord64(0x58), p60 = ord64(0x60), p68 = ord64(0x68);
			snprintf(buf, sizeof(buf),
				"%s.VT_RVA=0x%llx\n%s.STATE_I32=%d\n%s.DIRTY_U8=%u\n%s.ID=%s\n"
				"%s.EFF0=0x%08x\n%s.COL=%u\n%s.F24=%u\n"
				"%s.P28=0x%llx\n%s.P30=0x%llx\n%s.P38=0x%llx\n%s.P40=0x%llx\n"
				"%s.P48=0x%llx\n%s.P50=0x%llx\n%s.P58=0x%llx\n%s.P60=0x%llx\n"
				"%s.P68=0x%llx\n%s.P70=0x%llx\n%s.P78=0x%llx\n%s.P80=0x%llx\n",
				sn, (unsigned long long)vt_rva, sn, st8, sn, (unsigned)dirty, sn, diag_hash_label(oid).c_str(),
				sn, eff0, sn, ocol, sn, (unsigned)f24,
				sn, (unsigned long long)ord64(0x28), sn, (unsigned long long)p30,
				sn, (unsigned long long)ord64(0x38), sn, (unsigned long long)ord64(0x40),
				sn, (unsigned long long)ord64(0x48), sn, (unsigned long long)ord64(0x50),
				sn, (unsigned long long)p58, sn, (unsigned long long)p60,
				sn, (unsigned long long)p68, sn, (unsigned long long)ord64(0x70),
				sn, (unsigned long long)ord64(0x78), sn, (unsigned long long)ord64(0x80));
			out += buf;

			if (dirty != 0)
			{
				snprintf(buf, sizeof(buf), "P%d.%s DIRTY(+0x0c)=%u", p, sn, (unsigned)dirty);
				anomalies.push_back(buf);
			}
			if (st8 != -1)
			{
				snprintf(buf, sizeof(buf), "P%d.%s STATE(+0x08)=%d (expected -1 when ready)", p, sn, st8);
				anomalies.push_back(buf);
			}
			if (si < 3 && p60 == 0)
			{
				snprintf(buf, sizeof(buf), "P%d.%s.P60 is NULL", p, sn);
				anomalies.push_back(buf);
			}
			if (si == 1 && p58 == 0)
			{
				snprintf(buf, sizeof(buf), "P%d.FACE.P58 is NULL (face_sec_setup skipped!)", p);
				anomalies.push_back(buf);
			}
			if (include_raw)
			{
				char secname[32];
				snprintf(secname, sizeof(secname), "P%d.%s", p, sn);
				diag_append_hex_dump(raw_sec, secname, (const void *)(uintptr_t)obj_addr, sizeof(obuf));
			}
		}
	}

	out += "[ANOMALIES]\n";
	if (anomalies.empty())
		out += "COUNT=0\n";
	else
	{
		snprintf(buf, sizeof(buf), "COUNT=%u\n", (unsigned)anomalies.size());
		out += buf;
		for (size_t i = 0; i < anomalies.size(); i++)
		{
			snprintf(buf, sizeof(buf), "A%u=%s\n", (unsigned)i, anomalies[i].c_str());
			out += buf;
		}
	}

	if (include_raw)
	{
		out += "[RAW_DUMP]\n";
		out += raw_sec;
	}
	return out;
}

static std::string css_diag_build_events(int max_n)
{
	if (max_n < 1) max_n = 1;
	if (max_n > (int)kDiagEventCap) max_n = (int)kDiagEventCap;
	std::vector<DiagEvent> snap;
	{
		std::lock_guard<std::mutex> lk(g_diag_ev_mutex);
		size_t take = (g_diag_ev_count < (size_t)max_n) ? g_diag_ev_count : (size_t)max_n;
		snap.reserve(take);
		size_t start_idx = (g_diag_ev_head + kDiagEventCap - take) % kDiagEventCap;
		for (size_t i = 0; i < take; i++)
			snap.push_back(g_diag_events[(start_idx + i) % kDiagEventCap]);
	}
	std::string out = "[EVENTS]\n";
	char line[300];
	for (size_t i = 0; i < snap.size(); i++)
	{
		const DiagEvent &ev = snap[i];
		snprintf(line, sizeof(line), "[+%llums tid=%lu] %s: %s\n",
			(unsigned long long)ev.rel_ms, (unsigned long)ev.tid, ev.tag, ev.text);
		out += line;
	}
	return out;
}

static DWORD WINAPI css_diag_pipe_thread(LPVOID)
{
	const char *pipe_name = "\\\\.\\pipe\\RedelbeCssDiag";
	for (;;)
	{
		HANDLE h = CreateNamedPipeA(
			pipe_name,
			PIPE_ACCESS_DUPLEX,
			PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
			4, 65536, 4096, 0, nullptr);
		if (h == INVALID_HANDLE_VALUE)
		{
			Sleep(500);
			continue;
		}
		BOOL ok = ConnectNamedPipe(h, nullptr);
		if (ok || GetLastError() == ERROR_PIPE_CONNECTED)
		{
			char req[256];
			DWORD nread = 0;
			if (ReadFile(h, req, sizeof(req) - 1, &nread, nullptr) && nread > 0)
			{
				req[nread] = '\0';
				std::string cmd = req;
				while (!cmd.empty() && (cmd.back() == '\r' || cmd.back() == '\n' || cmd.back() == ' '))
					cmd.pop_back();
				std::string resp;
				if (cmd == "PING")
				{
					char pbuf[64];
					snprintf(pbuf, sizeof(pbuf), "PONG pid=%lu\n", (unsigned long)GetCurrentProcessId());
					resp = pbuf;
				}
				else if (cmd == "CLEAR")
				{
					std::lock_guard<std::mutex> lk(g_diag_ev_mutex);
					g_diag_ev_head = 0;
					g_diag_ev_count = 0;
					resp = "CLEARED\n";
				}
				else if (cmd == "RAW")
				{
					resp = css_diag_build_status(true);
				}
				else if (cmd.compare(0, 6, "EVENTS") == 0)
				{
					int n = 80;
					if (cmd.size() > 7) n = atoi(cmd.c_str() + 7);
					resp = css_diag_build_events(n);
				}
				else
				{
					resp = css_diag_build_status(false);
				}
				size_t sent = 0;
				while (sent < resp.size())
				{
					DWORD wr = 0;
					DWORD chunk = (resp.size() - sent > 16384) ? 16384 : (DWORD)(resp.size() - sent);
					if (!WriteFile(h, resp.data() + sent, chunk, &wr, nullptr) || wr == 0)
						break;
					sent += wr;
				}
				FlushFileBuffers(h);
			}
		}
		DisconnectNamedPipe(h);
		CloseHandle(h);
	}
	return 0;
}

void css_diag_start_server()
{
	static std::atomic<bool> s_started(false);
	bool expected = false;
	if (!s_started.compare_exchange_strong(expected, true, std::memory_order_relaxed))
		return;
	g_diag_start_ms.store(GetTickCount64(), std::memory_order_relaxed);
	HANDLE th = CreateThread(nullptr, 0, css_diag_pipe_thread, nullptr, 0, nullptr);
	if (th)
	{
		CloseHandle(th);
		DPRINTF("css_diag: listening on \\\\.\\pipe\\RedelbeCssDiag\n");
	}
}

void layer2_init()
{
	int random_hair_probability, random_glasses_probability;
	
	ini.GetBooleanValue("Random", "enable_random_costume_mods", &enable_random_costume_mods, true);	
	ini.GetBooleanValue("Random", "enable_random_underwear", &enable_random_underwear, false);
	ini.GetBooleanValue("Random", "enable_random_hair", &enable_random_hair, false);
	ini.GetBooleanValue("Random", "enable_random_glasses", &enable_random_glasses, false);
	ini.GetBooleanValue("Random", "enable_random_stage_mods", &enable_random_stage_mods, true);	
	ini.GetIntegerValue("RandomHair", "probability", &random_hair_probability, 35);
	ini.GetBooleanValue("RandomHair", "allow_mods", &allow_random_hair_mods, true);
	ini.GetIntegerValue("RandomGlasses", "probability", &random_glasses_probability, 25);
	
	ini.GetBooleanValue("Misc", "slot_info_in_css", &slot_info_in_css, true);
	ini.GetBooleanValue("Misc", "slot_info_in_sss", &slot_info_in_sss, true);
	
	ini.GetBooleanValue("Debug", "old_random_mode", &old_random_mode, false);

	auto read_ini_dik = [&](const char *key, int &out_val) {
		std::string s;
		if (ini.GetStringValue("Extras", key, s) && !s.empty())
		{
			char *endp = nullptr;
			long parsed = strtol(s.c_str(), &endp, 0);
			if (endp != s.c_str() && parsed > 0 && parsed < 256)
				out_val = (int)parsed;
		}
	};
	read_ini_dik("key_cycle", extra_key_cycle);
	read_ini_dik("key_next", extra_key_focus);
	read_ini_dik("key_toggle", extra_key_toggle);
	read_ini_dik("key_reload", extra_key_reload);
	read_ini_dik("key_category", extra_key_category);
	read_ini_dik("key_menu", extra_key_menu);
	ini.GetBooleanValue("Extras", "enable_menu", &enable_extra_menu, true);
	extra_overlay_init(enable_extra_menu);
	extern void css_diag_start_server();
	css_diag_start_server();
	
	if (random_hair_probability < 0)
		random_hair_probability = 0;
	else if (random_hair_probability > 100)
		random_hair_probability = 100;
	
	random_hair_chance = ((float)random_hair_probability) / 100.0f;	
	//DPRINTF("random_hair_chance = %f\n", random_hair_chance);
	
	if (random_glasses_probability < 0)
		random_glasses_probability = 0;
	else if (random_glasses_probability > 100)
		random_glasses_probability = 100;
	
	random_glasses_chance = ((float)random_glasses_probability) / 100.0f;	
	//DPRINTF("random_glasses_chance = %f\n", random_glasses_chance);
	
	if (enable_random_glasses)
	{
		random_glasses_list.resize(CHAR_NUM);
		
		for (uint8_t i = CHAR_CMN+1; i < CHAR_NUM; i++)
		{
			std::string ch = character_id_to_prefix(i);
			std::vector<std::string> values;
			
			if (ini.GetMultipleStringsValues("RandomGlasses", ch, values))
			{
				for (const std::string &str : values)
				{
					uint32_t glasses = hash_func(str);
					
					if (glasses_exists(glasses))
					{
						random_glasses_list[i].push_back(glasses);
					}
					else
					{
						DPRINTF("Warning: glasses \"%s\" specified in the ini is not recognized, it will be omitted.\n", str.c_str());
					}
				}
			}
		}
	}
	
	for (auto &it : hash_to_costume)
	{
		std::string chara = it.second.substr(0, 3);
		uint32_t chara_hash = hash_func(chara);
		
		Layer2Slot *l2s_0 = new Layer2Slot(chara_hash, it.first, 0);	
		Layer2Slot *l2s_1 = new Layer2Slot(chara_hash, it.first, 1);	
		
		slots[it.first] = l2s_0;
		slots[it.first | (1ULL << 32)] = l2s_1;
	}
	
	for (auto &it : hash_to_stage)
	{
		Layer2StageSlot *slot = new Layer2StageSlot(it.first);
		stage_slots[it.first] = slot;
	}

	InstallPrivateSlotHooks();
}

static bool get_hash_value(IniFile &cos, const std::string &mod_name, const std::string &section, const std::string &name, uint32_t *ret, uint32_t backup, bool mandatory, uint32_t *powner=nullptr)
{
	std::string value;
	
	if (!cos.GetStringValue(section, name, value))
	{
		if (mandatory)
		{
			FTPRINTF(true, "Error in mod \"%s\".\n\nError in %s section: slot field is mandatory.\n", mod_name.c_str(), section.c_str());	
			return false;
		}
		else
		{
			*ret = backup;	
			return true;
		}
	}
	
	value = Utils::ToUpperCase(value);
	uint32_t hash = hash_func(value);
	
	/*if (name == "Costume" && !costume_exists(hash))
	{
		FTPRINTF(true, "Error in mod \"%s\".\n\nError in Costume section: \"%s\" is not a valid costume.\n", mod_name.c_str(), value.c_str());
		return false;
	}
	else if (name == "Hair" && !hair_exists(hash))
	{
		FTPRINTF(true, "Error in mod \"%s\".\n\nError in Hair section: \"%s\" is not a valid hair.\n", mod_name.c_str(), value.c_str());
		return false;
	}
	else if (name == "Face" && !face_exists(hash))
	{
		FTPRINTF(true, "Error in mod \"%s\".\n\nError in Face section: \"%s\" is not a valid face.\n", mod_name.c_str(), value.c_str());
		return false;
	}*/
	
	if (powner)
	{
		*powner = hash_func(value.substr(0, 3));
	}
	
	*ret = hash;		
	return true;
}
static std::vector<Layer2Mod *> temp_default_hair_mods; // Used temporary, for layer2_finalization to resolve mods that have another mod in default hair
static std::unordered_map<std::string, Layer2Mod *> temp_hair_mods_map; // Used temporary, for layer2_finalization to resolve mods that have another mod in default hair

static bool is_extra_section_name(const std::string &sec)
{
	std::string lc = Utils::ToLowerCase(sec);
	if (lc == "extra" || lc == "accessory")
		return true;
	size_t pfx = 0;
	if (lc.size() > 5 && lc.substr(0, 5) == "extra")
		pfx = 5;
	else if (lc.size() > 9 && lc.substr(0, 9) == "accessory")
		pfx = 9;
	else
		return false;
	std::string rest = lc.substr(pfx);
	if (rest.empty())
		return true;
	if (rest[0] >= '0' && rest[0] <= '9')
	{
		for (char c : rest)
		{
			if (c < '0' || c > '9')
				return false;
		}
		return true;
	}
	return ((rest[0] == '_' || rest[0] == '-') && rest.size() > 1);
}

static std::vector<std::string> collect_extra_section_names(const std::string &ini_path, const IniFile &m_ini)
{
	std::vector<std::string> sections;
	auto push_if_new = [&](const std::string &sec) {
		if (!m_ini.SectionExists(sec))
			return;
		std::string sec_lc = Utils::ToLowerCase(sec);
		for (const auto &existing : sections)
		{
			if (Utils::ToLowerCase(existing) == sec_lc)
				return;
		}
		sections.push_back(sec);
	};

	auto read_file_bytes = [&](std::string &out) -> bool {
		HANDLE h = INVALID_HANDLE_VALUE;
		for (UINT cp : { CP_UTF8, CP_ACP })
		{
			DWORD flags = (cp == CP_UTF8) ? MB_ERR_INVALID_CHARS : 0;
			int wlen = MultiByteToWideChar(cp, flags, ini_path.c_str(), -1, nullptr, 0);
			if (wlen > 0)
			{
				std::wstring wpath((size_t)wlen, L'\0');
				MultiByteToWideChar(cp, flags, ini_path.c_str(), -1, &wpath[0], wlen);
				h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (h != INVALID_HANDLE_VALUE)
					break;
			}
		}
		if (h == INVALID_HANDLE_VALUE)
			return false;
		LARGE_INTEGER fsz{};
		if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > 1024 * 1024)
		{
			CloseHandle(h);
			return false;
		}
		out.resize((size_t)fsz.QuadPart);
		DWORD rd = 0;
		BOOL ok = ReadFile(h, &out[0], (DWORD)out.size(), &rd, nullptr);
		CloseHandle(h);
		if (!ok)
			return false;
		out.resize((size_t)rd);
		return true;
	};

	std::string text;
	if (read_file_bytes(text))
	{
		size_t pos = 0;
		if (text.size() >= 3 && (uint8_t)text[0] == 0xEF && (uint8_t)text[1] == 0xBB && (uint8_t)text[2] == 0xBF)
			pos = 3;
		while (pos < text.size())
		{
			size_t eol = text.find('\n', pos);
			if (eol == std::string::npos)
				eol = text.size();
			std::string line = text.substr(pos, eol - pos);
			Utils::TrimString(line);
			pos = (eol < text.size()) ? (eol + 1) : eol;
			if (line.size() >= 3 && line.front() == '[' && line.back() == ']')
			{
				std::string sec = line.substr(1, line.size() - 2);
				Utils::TrimString(sec);
				if (is_extra_section_name(sec))
					push_if_new(sec);
			}
		}
	}

	if (sections.empty())
	{
		push_if_new("Extra");
		push_if_new("Accessory");
	}
	return sections;
}

bool layer2_add_mod(const std::string &name, const std::string &ini_path, std::unordered_map<uint32_t, VirtualRdbEntry> *cfiles, std::unordered_map<uint32_t, VirtualRdbEntry> *mfiles,
					std::unordered_map<uint32_t, VirtualRdbEntry> *kfiles, std::unordered_map<uint32_t, VirtualRdbEntry> *ffiles, std::unordered_map<uint32_t, VirtualRdbEntry> *rfiles)
{
	IniFile m_ini;
	
	if (!m_ini.LoadFromFile(ini_path))
		return false;
	
	Layer2Mod *mod = new Layer2Mod(name);
	
	std::string type;
	bool is_face_mod = false;
	if (m_ini.GetStringValue("General", "type", type))
	{
		type = Utils::ToLowerCase(type);
		if (type == "costume")
		{
			mod->type = MOD_TYPE_COSTUME; // Not really needed, since constructor already defaults to this
		}
		else if (type == "hair")
		{
			mod->type = MOD_TYPE_HAIR;
		}
		else if (type == "stage")
		{
			mod->type = MOD_TYPE_STAGE;
		}
		else if (type == "extra" || type == "accessory")
		{
			mod->type = MOD_TYPE_EXTRA;
		}
		else if (type == "face")
		{
			mod->type = MOD_TYPE_FACE;
			is_face_mod = true;
		}
		else
		{
			FTPRINTF(true, "Error in mod \"%s\".\ntype \"%s\" is not recognized.\n", name.c_str(), type.c_str());
			delete mod;
			return false;
		}
	}

	if (mod->type == MOD_TYPE_COSTUME)
	{
		if (!m_ini.SectionExists("Costume"))
		{
			FTPRINTF(true, "Error in mod \"%s\".\n\nCostume section is mandatory for costume mods.\n", name.c_str());
			delete mod;
			return false;
		}
		
		if (!get_hash_value(m_ini, name, "Costume", "slot", &mod->slot_costume, 0, true, &mod->chara_owner))
		{
			delete mod;
			return false;
		}
		{
			std::string sstr;
			if (m_ini.GetStringValue("Costume", "slot", sstr))
			{
				Utils::TrimString(sstr);
				mod->slot_costume_name = Utils::ToUpperCase(sstr);
			}
		}
		
		if (!get_hash_value(m_ini, name, "Costume", "work", &mod->work_costume, mod->slot_costume, false))
		{
			delete mod;
			return false;
		}
		
		if (mod->work_costume == 0x73f15cc3)
		{
			mod->is_random = true;
			mod->work_costume = mod->slot_costume;
		}
		
		if (!mod->is_random)
		{
			m_ini.GetBooleanValue("General", "transform", &mod->is_transform, false);
		}
		
		std::string glasses;
		if (m_ini.GetStringValue("Costume", "glasses", glasses))
		{
			mod->has_default_glasses = true;
			
			glasses = Utils::ToUpperCase(glasses);
			if (glasses == "NONE")
			{
				mod->default_glasses = 0;
			}
			else
			{
				mod->default_glasses = hash_func(glasses);
				if (!glasses_exists(mod->default_glasses))
				{
					DPRINTF("Warning: mod \"%s\": glasses \"%s\" are not recognized. This could cause a crash if glasses don't really exist.\n", mod->name.c_str(), glasses.c_str());	
					//return false;
				}
			}
		}
	}
	
	if (mod->type != MOD_TYPE_STAGE && m_ini.SectionExists("Hair"))
	{
		if (!get_hash_value(m_ini, name, "Hair", "slot", &mod->slot_hair, 0, true, (mod->type == MOD_TYPE_HAIR) ? &mod->chara_owner : nullptr))
		{
			delete mod;
			return false;
		}
		{
			std::string hstr;
			if (m_ini.GetStringValue("Hair", "slot", hstr))
			{
				Utils::TrimString(hstr);
				mod->slot_hair_name = Utils::ToUpperCase(hstr);
			}
		}
	
		if (!get_hash_value(m_ini, name, "Hair", "work", &mod->work_hair, mod->slot_hair, false))
		{
			delete mod;
			return false;
		}
	}
	else if (mod->type == MOD_TYPE_HAIR)
	{
		FTPRINTF(true, "Error in mod \"%s\".\n\nHair section is mandatory for hair mods.\n", name.c_str());
		delete mod;
		return false;
	}
	
	if (mod->type != MOD_TYPE_STAGE && m_ini.SectionExists("Face"))
	{
		if (!get_hash_value(m_ini, name, "Face", "slot", &mod->slot_face, 0, true, (mod->type == MOD_TYPE_FACE) ? &mod->chara_owner : nullptr))
		{
			delete mod;
			return false;
		}
		{
			std::string fstr;
			if (m_ini.GetStringValue("Face", "slot", fstr))
			{
				Utils::TrimString(fstr);
				mod->slot_face_name = Utils::ToUpperCase(fstr);
			}
		}
	
		if (!get_hash_value(m_ini, name, "Face", "work", &mod->work_face, mod->slot_face, false))
		{
			delete mod;
			return false;
		}
	}
	else if (mod->type == MOD_TYPE_FACE)
	{
		FTPRINTF(true, "Error in mod \"%s\".\n\nFace section is mandatory for face mods.\n", name.c_str());
		delete mod;
		return false;
	}
	
	if (mod->type == MOD_TYPE_EXTRA)
	{
		std::vector<std::string> sec_names = collect_extra_section_names(ini_path, m_ini);
		if (sec_names.empty() && is_face_mod && m_ini.SectionExists("Face"))
		{
			sec_names.push_back("Face");
		}
		if (sec_names.empty())
		{
			FTPRINTF(true, "Error in mod \"%s\".\n\nExtra (or Accessory) section is mandatory for extra/accessory mods.\n", name.c_str());
			delete mod;
			return false;
		}

		for (const std::string &sec_name : sec_names)
		{
			Layer2ExtraDef def;
			def.section = sec_name;

			std::string slot_str;
			m_ini.GetStringValue(sec_name, "slot", slot_str);
			Utils::TrimString(slot_str);
			def.slot_name = Utils::ToUpperCase(slot_str);

			if (!get_hash_value(m_ini, name, sec_name, "slot", &def.slot_extra, 0, true, &def.chara_owner))
			{
				delete mod;
				return false;
			}

			if (!get_hash_value(m_ini, name, sec_name, "work", &def.work_extra, def.slot_extra, false))
			{
				delete mod;
				return false;
			}

			std::string raw_cat;
			if (!m_ini.GetStringValue(sec_name, "category", raw_cat) || raw_cat.empty())
			{
				if (!m_ini.GetStringValue(sec_name, "part", raw_cat) || raw_cat.empty())
					m_ini.GetStringValue(sec_name, "group", raw_cat);
			}
			def.category = NormalizeExtraCategory(raw_cat, sec_name, slot_str);

			std::string raw_label;
			if (!m_ini.GetStringValue(sec_name, "name", raw_label) || raw_label.empty())
				m_ini.GetStringValue(sec_name, "label", raw_label);
			Utils::TrimString(raw_label);
			if (!raw_label.empty())
				def.label = raw_label;
			else if (sec_names.size() > 1)
				def.label = mod->friendly_name + " [" + sec_name + "]";
			else
				def.label = mod->friendly_name;

			if (mod->chara_owner == 0)
				mod->chara_owner = def.chara_owner;

			mod->extra_defs.push_back(std::move(def));
		}

		mod->slot_extra = mod->extra_defs[0].slot_extra;
		mod->work_extra = mod->extra_defs[0].work_extra;
		mod->slot_extra_name = mod->extra_defs[0].slot_name;
	}
	else if (mod->type == MOD_TYPE_STAGE)
	{
		std::string bgm;
		
		if (!get_hash_value(m_ini, name, "Stage", "slot", &mod->slot_stage, 0, true))
		{
			delete mod;
			return false;
		}
		{
			std::string stg_str;
			if (m_ini.GetStringValue("Stage", "slot", stg_str))
			{
				Utils::TrimString(stg_str);
				mod->slot_stage_name = Utils::ToUpperCase(stg_str);
			}
		}
		
		if (!get_hash_value(m_ini, name, "Stage", "work", &mod->work_stage, mod->slot_stage, false))
		{
			delete mod;
			return false;
		}
		
		m_ini.GetBooleanValue("Stage", "disable_npc", &mod->disable_npc, false);
		if (m_ini.GetStringValue("Stage", "bgm", bgm))
		{
			bgm = Utils::ToLowerCase(bgm);
			mod->bgm = hash_func(bgm);
		}
	}
	
	if (mod->type == MOD_TYPE_COSTUME)
	{
		std::string value;
		
		mod->default_hair = 0; // Not really needed, done in constructor	
		mod->default_hair_mod = nullptr; // Not really needed, done in constructor		
		
		if (m_ini.GetStringValue("General", "default_hair", value))
		{
			uint32_t hash = hash_func(Utils::ToUpperCase(value));
			if (hair_exists(hash))
			{
				mod->default_hair = hash;
			}
			else
			{
				// It will be resolved later in layer2 finalization
				mod->default_hair_mod_name = value;
				temp_default_hair_mods.push_back(mod);
			}
		}
	}
	else if (mod->type == MOD_TYPE_HAIR)
	{
		temp_hair_mods_map[Utils::ToLowerCase(mod->name)] = mod;
	}
	
	mod->character_files = cfiles;
	mod->material_files = mfiles;
	mod->kids_files = kfiles;
	mod->field4_files = ffiles;
	mod->rrp_files = rfiles;

	if (mod->type != MOD_TYPE_STAGE && !mod->is_random)
	{
		if (mod->slot_costume != 0)
		{
			uint32_t priv = RedelbeMatTex_GetModPrivateSlot(name.c_str(), mod->slot_costume);
			if (priv != 0)
				mod->work_costume = priv;
		}
		if (mod->slot_hair != 0)
		{
			uint32_t priv = RedelbeMatTex_GetModPrivateSlot(name.c_str(), mod->slot_hair);
			if (priv != 0)
				mod->work_hair = priv;
		}
		if (mod->slot_face != 0)
		{
			uint32_t priv = RedelbeMatTex_GetModPrivateSlot(name.c_str(), mod->slot_face);
			if (priv != 0)
				mod->work_face = priv;
		}
		for (auto &ex : mod->extra_defs)
		{
			if (ex.slot_extra != 0)
			{
				uint32_t priv = RedelbeMatTex_GetModPrivateSlot(name.c_str(), ex.slot_extra);
				if (priv != 0)
					ex.work_extra = priv;
			}
		}
		if (!mod->extra_defs.empty())
		{
			mod->slot_extra = mod->extra_defs[0].slot_extra;
			mod->work_extra = mod->extra_defs[0].work_extra;
			if (mod->slot_extra_name.empty())
				mod->slot_extra_name = mod->extra_defs[0].slot_name;
		}
		else if (mod->slot_extra != 0)
		{
			uint32_t priv = RedelbeMatTex_GetModPrivateSlot(name.c_str(), mod->slot_extra);
			if (priv != 0)
				mod->work_extra = priv;
		}
	}
	
	if (mod->type == MOD_TYPE_COSTUME)
	{	
		auto it = slots.find(mod->slot_costume);
		auto it2 = slots.find(mod->slot_costume | (1ULL << 32));
		if (it != slots.end() && it2 != slots.end())
		{
			it->second->mods.push_back(mod);
			it2->second->mods.push_back(mod);
			g_costume_mods_by_char[mod->chara_owner].push_back(mod);
			DPRINTF("Costume mod \"%s\" successfully loaded.\n", name.c_str());
		}
		else
		{
			FTPRINTF(false, "Error in mod %s, slot 0x%08x is not recognized.\n", name.c_str(), mod->slot_costume);
			return false;
		}
	}
	else if (mod->type == MOD_TYPE_HAIR)
	{
		// We need to insert to all slots of this character
		for (auto &it : slots)
		{
			if (it.second->chara_owner == mod->chara_owner)
			{
				Layer2HairSlot *hslot;
				auto it_h = it.second->hair_map.find(mod->slot_hair);
				if (it_h == it.second->hair_map.end())
				{
					hslot = new Layer2HairSlot();
					it.second->hair_map[mod->slot_hair] = hslot;
				}
				else
				{
					hslot = it_h->second;
				}
				
				hslot->mods.push_back(mod);
			}
		}
		g_hair_mods_by_char[mod->chara_owner].push_back(mod);
		DPRINTF("Hair mod \"%s\" successfully loaded.\n", name.c_str());
	}
	else if (mod->type == MOD_TYPE_FACE)
	{
		g_face_mods_by_char[mod->chara_owner].push_back(mod);
		DPRINTF("Face mod \"%s\" successfully loaded (owner=0x%08x, slot=0x%08x, work=0x%08x).\n",
			name.c_str(), mod->chara_owner, mod->slot_face, mod->work_face);
	}
	else if (mod->type == MOD_TYPE_STAGE)
	{
		auto it = stage_slots.find(mod->slot_stage);
		if (it != stage_slots.end())
		{
			if (!survival_stage_mod && survival_stage_mod_str.length() > 0)
			{
				if (Utils::ToLowerCase(survival_stage_mod_str) == Utils::ToLowerCase(mod->name))
				{
					survival_stage_mod = mod;
				}
			}
			
			it->second->mods.push_back(mod);
			DPRINTF("Stage mod \"%s\" successfully loaded.\n", name.c_str());
		}
		else
		{
			FTPRINTF(false, "Error in mod %s, slot 0x%08x is not recognized.\n", name.c_str(), mod->slot_stage);
			return false;
		}
	}
	else if (mod->type == MOD_TYPE_EXTRA)
	{
		MutexLocker lock(&extras_mutex);
		for (const auto &ex : mod->extra_defs)
		{
			uint32_t owner = (ex.chara_owner != 0) ? ex.chara_owner : mod->chara_owner;
			Layer2ExtraItem item;
			item.mod = mod;
			item.slot_extra = ex.slot_extra;
			item.work_extra = ex.work_extra;
			item.category = ex.category;
			item.label = ex.label;
			extra_mods_by_char[owner].push_back(std::move(item));
			DPRINTF("Extra mod \"%s\" [%s] successfully loaded (owner=0x%08x, cat=%s, slot=0x%08x, work=0x%08x).\n",
				name.c_str(), ex.section.c_str(), owner, ex.category.c_str(), ex.slot_extra, ex.work_extra);
		}
	}

	{
		MutexLocker data_lock(&overlay_data_mutex);
		all_layer2_mods.push_back(mod);
	}
	
	return true;
}
void layer2_finalization()
{
	for (Layer2Mod *mod : temp_default_hair_mods)
	{
		std::string search_name = Utils::ToLowerCase(mod->default_hair_mod_name);
		
		if (mod->name != mod->friendly_name)
		{
			size_t pos = mod->name.rfind('/');
			if (pos != std::string::npos && (pos != mod->name.length()-1)) // Should always evaluate to true
			{
				search_name = Utils::ToLowerCase(mod->name.substr(0, pos+1)) + search_name;
			}
		}
		
		auto it = temp_hair_mods_map.find(search_name);
		if (it != temp_hair_mods_map.end())
		{
			Layer2Mod *hmod = it->second;
			
			if (mod->chara_owner != hmod->chara_owner)
			{
				DPRINTF("Mod \"%s\" cannot be used as default hair for mod \"%s\" because they are for different characters.\n", hmod->name.c_str(), mod->name.c_str());
				continue;
			}
			
			mod->default_hair_mod = hmod;
			mod->default_hair = hmod->slot_hair;
		}
		else
		{
			DPRINTF("Warning: in mod \"%s\", default_hair \"%s\" couldn't be resolved (mod not found)\n", mod->name.c_str(), mod->default_hair_mod_name.c_str());
		}
	}
	
	// Remove from emmory uneeded things
	temp_default_hair_mods.clear();
	
	// Handle survival stage now
	if (survival_stage_mod)
	{
		survival_stage = survival_stage_mod->work_stage;
		survival_stage_slot = survival_stage_mod->slot_stage;
	}
	else
	{
		if (survival_stage_mod_str.length() > 0)
		{
			DPRINTF("Warning: Misc:survival_stage_mod: mod %s not found, doesn't have an .ini or is not a stage mod.\n", survival_stage_mod_str.c_str()); 
		}
	}
	
	if (survival_stage != 0)
	{	
		survival_stage_work = survival_stage;
		survival_stage = resolve_work_stage(survival_stage);
		
		if (survival_stage_slot == 0)
			survival_stage_slot = survival_stage;
		
		if (p_survival_stage)
			PatchUtils::Write32(p_survival_stage, survival_stage);
	}

	poll_enabled_mods_ini(true);
}

void battle_select_end()
{
	DPRINTF("battle_select_end: arming post-battle trace flag\n");
	diag_push_event("BATTLE_END", "arming post-battle trace; resetting last_req");
	g_saw_battle.store(true, std::memory_order_relaxed);
	rdbemu_set_layer2_mode(-1);
	reset_last_model_request_cache(-1);
	arm_disable_cache_window(400);
	
	for (int i = 0; i < NUM_PLAYERS; i++)
	{
		Layer2Slot *slot = player_slots[i];
		Layer2Mod *mod = nullptr;
		Layer2Mod *hair_mod = nullptr;
		Layer2Mod *face_mod = nullptr;
		
		if (slot)
		{
			mod = resolve_effective_costume_mod(i, slot);
			hair_mod = resolve_effective_hair_mod(i, slot);
			face_mod = resolve_effective_face_mod(i, slot);
		}
		
		rdbemu_set_layer2(mod, i);
		rdbemu_set_layer2_hair(hair_mod, i);
		rdbemu_set_layer2_face(face_mod, i);
		sync_layer2_extras_for_player(i);
		
		//player_slots[i] = nullptr; No! Because of randomness, this is now moved to battle_finalize_patched
	}
}

static void process_randomness(Layer2Slot *rslot, uint32_t player_index)
{
	Layer2Slot *slot = nullptr;
	Layer2Mod *mod = nullptr;
	Layer2Mod *hair_mod = nullptr;
	Layer2Mod *face_mod = nullptr;
		
	auto it = slots.find(rslot->costume | ((uint64_t)player_index << 32));
	
	if (it != slots.end())
	{
		slot = it->second;
		*slot = *rslot;
		
		mod = resolve_effective_costume_mod((int)player_index, slot);
		hair_mod = resolve_effective_hair_mod((int)player_index, slot);
		face_mod = resolve_effective_face_mod((int)player_index, slot);
	}
	
	rdbemu_set_layer2(mod, player_index);
	rdbemu_set_layer2_hair(hair_mod, player_index);
	rdbemu_set_layer2_face(face_mod, player_index);
	sync_layer2_extras_for_player((int)player_index);
}

static void process_randomness_stage(Layer2StageSlot *rslot)
{
	Layer2StageSlot *slot = nullptr;
	Layer2Mod *mod = nullptr;
	
	auto it = stage_slots.find(rslot->stage);
	if (it != stage_slots.end())
	{
		slot = it->second;
		*slot = *rslot;
		
		mod = slot->GetCurrentMod();
		
		// Old code, not longer needed
		/* if (mod && is_special_stage(slot->GetWorkStage()))
		{
			activate_special_next = true;			
			
			if (is_bossl_stage(slot->GetWorkStage()))
			{
				activate_special_param = 1;
			}
		}*/
	}
	
	rdbemu_set_layer2_stage(mod);
}

static size_t get_hair_list(uint32_t costume, uint32_t player_index, std::vector<uint32_t> &hair_list, bool init=true, bool clear=true)
{
	// Imitation of how the game gets the list of hair available for a specific costume	
	if (!pcloset_object || !*pcloset_object ||
		!mode_closet_initialize_select_list || !mode_closet_get_detail_hair_list_size ||
		!mode_closet_get_detail_hair_list_item_hash || !mode_closet_reset_detail_select_list)
		return 0;
	void *closet = *pcloset_object;
	
	if (init)	
		mode_closet_initialize_select_list(closet, costume, player_index);
	
	uint32_t num = mode_closet_get_detail_hair_list_size(closet, player_index);
	
	for (uint32_t i = 0; i < num; i++)
	{
		hair_list.push_back(mode_closet_get_detail_hair_list_item_hash(closet, player_index, i));
	}
	
	if (clear)
		mode_closet_reset_detail_select_list(closet, player_index);
	
	return (size_t)num;
}

// Random flag: if it is was the user who selected the randomness (as opossed to being selected automatically by certain modes)
// char_id: randomness only applies to this char. Game uses 0xFF all the time to include all characters.
static void *select_randomness_common(void *pthis, GameCharSlot *game_slot, void *random_input_data, uint32_t player_index, bool random_flag, bool cpu_random_flag, uintptr_t unused, uint8_t char_id)
{
	Layer2Slot *current_slot = player_slots[player_index];
	bool single_char_random = false;
	
	if (current_slot && current_slot->IsRandom())
	{
		char_id = character_hash_to_id(current_slot->chara_hash);
		saved_random_slots[player_index] = *current_slot;
		single_char_random = true;
	}
	else if (!current_slot && saved_random_slots[player_index].chara_owner != 0)
	{
		if (saved_random_slots[player_index].IsRandom())
		{
			char_id = character_hash_to_id(saved_random_slots[player_index].chara_hash);
			single_char_random = true;
		}
	}
	
	void *ret = select_randomness(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
	
	if (player_index >= NUM_PLAYERS || rqueue.mode < 0)
		return ret;
	
	//DPRINTF("randomness_common %d\n", player_index);
	
	Layer2Slot *other_player = nullptr;
	Layer2Slot *slot = nullptr;
	Layer2Slot rslot(0, 0xDEADC0DE, player_index);
	
	if (current_slot)
	{
		current_slot->mod_index = -1;
		current_slot->SetCurrentHairModIndex(-1);
		player_slots[player_index] = nullptr;
	}
	
	if (player_index == 0)
		other_player = player_slots[1];
	else
		other_player = player_slots[0];
	
	if (!other_player && player_index == 1)
	{
		if (rqueue.mode == MODE_VS || rqueue.mode == MODE_FREE_TRAINING)
		{
			other_player = rqueue.GetNextSlot(0);
		}
		else if (rqueue.mode == MODE_ARCADE || rqueue.mode == MODE_SURVIVAL)
		{
			other_player = rqueue.GetSlotAt(0, 0);
		}
	}
	
	bool use_randomization = true;
	bool use_hair_randomization = false;
	
	auto it = slots.find(game_slot->costume_hash | ((uint64_t)player_index << 32));
	if (it != slots.end())
	{
		slot = it->second;
	}
	
	if (slot)
	{
		rslot = *slot;
	}
	
	if (!slot || slot->mods.size() == 0 || !enable_random_costume_mods)
	{
		use_randomization = false;
	}
	else if (other_player && (other_player->costume == game_slot->costume_hash || other_player->GetWorkCostume() == game_slot->costume_hash))
	{
		use_randomization = false;
	}
	
	if (enable_random_hair)
	{
		use_hair_randomization = (Utils::RandomProbability() <= random_hair_chance);
		
		if (use_hair_randomization && other_player)
		{
			if (other_player->current_hair == game_slot->hair_hash || other_player->GetWorkHair() == game_slot->hair_hash)
				use_hair_randomization = false;
		}

		if (use_hair_randomization)
		{
			std::vector<uint32_t> hair_list;							
			get_hair_list(game_slot->costume_hash, player_index, hair_list);
			
			if (hair_list.size() > 0)
			{
				size_t rnd = (size_t)Utils::RandomInt(0, hair_list.size()); // >= 0 && < hair_list.size
				
				if (rnd >= hair_list.size()) // This is just in case I change the implementation of RandomInt...
					rnd = 0;
					
				if (hair_list[rnd] != game_slot->hair_hash)
				{
					uint32_t prev_face = game_slot->face_hash; 
					if (mode_closet_get_different_face_model)
					game_slot->face_hash = mode_closet_get_different_face_model(game_slot->costume_hash, hair_list[rnd], 0);
					
					if (prev_face != game_slot->face_hash)
					{
						// We will only be here in few cases, LIS is the most likley character that has a different face associated to a costume/hair
						//DPRINTF("Face changed from 0x%08x to 0x%08x (costume=0x%08x, hair=0x%08x)\n", prev_face, game_slot->face_hash, game_slot->costume_hash, hair_list[rnd]);
					}
				}
					
				game_slot->hair_hash = hair_list[rnd];
			}
			else
			{
				use_hair_randomization = false;
			}
		}
	}
	
	rslot.current_face = game_slot->face_hash;
	rslot.current_hair = game_slot->hair_hash;
	rslot.current_color = game_slot->color;
	rslot.current_hair_color = game_slot->hair_color;
	rslot.mod_index = -1;
	rslot.SetCurrentHairModIndex(-1);
		
	if (use_randomization && slot)
	{
		std::vector<int> enabled_idxs;
		for (size_t i = 0; i < slot->mods.size(); i++)
		{
			if (slot->mods[i] && !slot->mods[i]->live_disabled)
				enabled_idxs.push_back((int)i);
		}
		if (!enabled_idxs.empty())
		{
			int rnd = (int)Utils::RandomInt(0, enabled_idxs.size() + 1);
			rslot.mod_index = (rnd >= (int)enabled_idxs.size()) ? -1 : enabled_idxs[rnd];
		}
	}
	
	if (use_hair_randomization && allow_random_hair_mods && slot)
	{
		auto it_h = slot->hair_map.find(rslot.current_hair);
		if (it_h != slot->hair_map.end() && it_h->second)
		{
			std::vector<int> enabled_hidxs;
			for (size_t i = 0; i < it_h->second->mods.size(); i++)
			{
				if (it_h->second->mods[i] && !it_h->second->mods[i]->live_disabled)
					enabled_hidxs.push_back((int)i);
			}
			if (!enabled_hidxs.empty())
			{
				int rnd = (int)Utils::RandomInt(0, enabled_hidxs.size() + 1);
				rslot.SetCurrentHairModIndex((rnd >= (int)enabled_hidxs.size()) ? -1 : enabled_hidxs[rnd]);
			}
		}
	}
	
	if (slot)
	{
		game_slot->costume_hash = rslot.GetWorkCostume();
		game_slot->face_hash = rslot.GetWorkFace();
		game_slot->hair_hash = rslot.GetWorkHair();
	}
	
	if (enable_random_underwear)
	{
		game_slot->underwear = Utils::RandomInt(0, 4); // should generate >= 0 && <= 3
		if (game_slot->underwear >= 4) // Failsafe just in case I screw RandomInt implementation in the future
			game_slot->underwear = 0;
	}
	
	if (enable_random_glasses && game_slot->char_id < CHAR_NUM && Utils::RandomProbability() <= random_glasses_chance)
	{
		std::vector<uint32_t> other_list;
		std::vector<uint32_t> *plist;
		
		if (game_slot->glasses_hash == 0)
		{
			plist = &random_glasses_list[game_slot->char_id];
		}
		else
		{
			other_list = random_glasses_list[game_slot->char_id];
			other_list.push_back(0); // Insert no glasses
			// Remove current glasses
			for (size_t i = 0; i < other_list.size(); i++)
			{
				if (other_list[i] == game_slot->glasses_hash)
				{
					other_list.erase(other_list.begin() + i);
					i--;
				}
			}
			
			plist = &other_list;
		}
		
		if (plist->size() > 0)
		{		
			int rnd = Utils::RandomInt(0, plist->size()); 
			if (rnd >= (int)plist->size()) // Failsafe just in case I screw RandomInt implementation in the future
				rnd = 0;
				
			game_slot->glasses_hash = (*plist)[rnd];
		}
	}
	
	if (rqueue.mode == MODE_VS || rqueue.mode == MODE_FREE_TRAINING)
	{
		rqueue.GetQueue(player_index).push_back(rslot);
		
		if (rqueue.QueueSize(player_index) == 1)
		{
			if (old_random_mode)
			{
				process_randomness(&rslot, player_index);
			}
			else
			{
				if (player_index == 0)
					player1_random = true;
				else
					player2_random = true;
			}
		}
	}
	else if (rqueue.mode == MODE_ARCADE)
	{
		rqueue.GetQueue(player_index).push_back(rslot);
		
		if (rqueue.QueueSize(player_index) == 1)
		{
			if (old_random_mode)
			{
				process_randomness(&rslot, player_index);
			}
			else
			{
				if (player_index == 0)
					player1_random = true;
				
				player2_random = true;
			}
		}
	}
	else if (rqueue.mode == MODE_SURVIVAL)
	{
		rqueue.GetQueue(player_index).push_back(rslot);
		
		if (old_random_mode)
		{		
			if (player_index == 0)
			{
				process_randomness(&rslot, player_index);
			}
			else
			{
				if (rqueue.QueueSize(player_index) == 2)
				{
					// We will only process first cpu opponent if it doesn't collide with second
					Layer2Slot *prev = rqueue.GetSlotAt(player_index, 0);
					if (prev && prev->chara_owner != rslot.chara_owner)
					{
						process_randomness(prev, player_index);
					}
				}
			}
		}
		else
		{
			if (rqueue.QueueSize(player_index) == 1)
			{
				if (player_index == 0)
					player1_random = true;
				
				player2_random = true;
			}
		}
	}
	
	if ((player_index == 1 || rqueue.mode == MODE_VS) && rqueue.QueueSize(player_index) > 1)
	{
		// Atm, don't allow two random characters to be same in a row. This is to hide a current problem with game caching files...
		Layer2Slot *r_prev = rqueue.GetSlotAt(player_index, rqueue.QueueSize(player_index)-2);
		if (r_prev && r_prev->chara_owner == rslot.chara_owner && !single_char_random)
		{
			// But if this is a user-selected random, then the randomness only applies to the random filter count. And if only one char, we would enter infinite loop, so check this case
			if (random_flag && mode_option_get_character_random_filter_count && mode_option_get_character_random_filter_count() <= 1)
			{
				return ret;
			}
			
			rqueue.GetQueue(player_index).pop_back();
			return select_randomness_common(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
		}
	}
	
	return ret;
}

uint32_t select_randomness_stage_common(void *obj, void *random_input_data, bool random_flag, bool cpu_random_flag)
{
	uint32_t stage = select_randomness_stage(obj, random_input_data, random_flag, cpu_random_flag);
	
	if (rqueue_stages.mode < 0)
		return stage;	
	
	Layer2StageSlot *slot = nullptr;
	Layer2StageSlot rslot(0xDEADC0DE);
	
	if (stage_slot)
	{
		stage_slot->mod_index = -1;
		stage_slot = nullptr;
	}
	
	bool use_randomization = true;
		
	auto it = stage_slots.find(stage);
	if (it != stage_slots.end())
	{
		slot = it->second;
	}
	
	if (slot)
	{
		rslot = *slot;
	}
	
	if (!slot || slot->mods.size() == 0 || !enable_random_stage_mods)
	{
		use_randomization = false;
	}
	
	rslot.mod_index = -1;
		
	if (use_randomization && slot)
	{
		std::vector<int> enabled_idxs;
		for (size_t i = 0; i < slot->mods.size(); i++)
		{
			if (slot->mods[i] && !slot->mods[i]->live_disabled)
				enabled_idxs.push_back((int)i);
		}
		if (!enabled_idxs.empty())
		{
			int rnd = (int)Utils::RandomInt(0, enabled_idxs.size() + 1);
			rslot.mod_index = (rnd >= (int)enabled_idxs.size()) ? -1 : enabled_idxs[rnd];
		}
	}
	
	if (slot)
	{
		stage = resolve_work_stage(rslot.GetWorkStage());
	}	
	
	if (rqueue_stages.mode == MODE_VS || rqueue_stages.mode == MODE_FREE_TRAINING)
	{
		rqueue_stages.GetQueue().push_back(rslot);
		
		// This has been moved to be done in load_stage
		/*if (rqueue_stages.QueueSize() == 1)
		{
			process_randomness_stage(&rslot);
		}*/
	}
	else if (rqueue_stages.mode == MODE_ARCADE)
	{
		rqueue_stages.GetQueue().push_back(rslot);
		
		// This has been moved to be done in load_stage
		/*if (rqueue_stages.QueueSize() == 1)
		{
			process_randomness_stage(&rslot);
		}*/
	}
		
	return stage;
}

// Patch section referenced by the xml (needs to be in C linking)

extern "C"
{
	
PUBLIC void SetupMRCWI(MRCWIType orig)
{
	model_request_character_with_id = orig;
}

PUBLIC void SetupMCC(MCCType orig)
{
	model_character_completed = orig;
}

PUBLIC void SetupMGDG(MGDGType orig)
{
	model_get_default_glasses = orig;
}

PUBLIC void SetupVGH(VGHType orig)
{
	var_get_hash = orig;
}

PUBLIC void SetupVGB(VGBType orig)
{
	var_get_boolean = orig;
}

PUBLIC void SetupLPA(LPAType orig)
{
	layout_play_anime = orig;
}

PUBLIC void OnMOLocated(void *addr)
{
	pmodel_object = (void **)GetAddrFromRel(addr);
}

PUBLIC void OnCOLocated(void *addr)
{
	pcloset_object = (void **)GetAddrFromRel(addr);
}

/*PUBLIC void OnOOLocated(void *addr)
{
	poption_object = (void **)GetAddrFromRel(addr);
}*/
PUBLIC void OnLOLocated(void *addr)
{
	playout_object = (void **)GetAddrFromRel(addr);
}

PUBLIC void SetupICM(ICMType orig)
{
	is_cached_model = orig;
}

PUBLIC void SetupICF(ICMType orig)
{
	is_cached_face = orig;
}

PUBLIC void SetupBI(BFType orig)
{
	battle_initialize = orig;
}

PUBLIC void SetupBF(BIType orig)
{
	battle_finalize = orig;
}

PUBLIC void SetupBNM(BNMType orig)
{
	battle_next_match = orig;
}

PUBLIC void SetupBRM(BRMType orig)
{
	battle_rematch = orig;
}

PUBLIC void SetupSR(SRType orig)
{
	select_randomness = orig;
}

PUBLIC void SetupSRS(SRSType orig)
{
	select_randomness_stage = orig;
}

PUBLIC void OnCISLLocated(CISLType orig)
{
	mode_closet_initialize_select_list = orig;
}

PUBLIC void OnCRDSLLocated(CRDSLType orig)
{
	mode_closet_reset_detail_select_list = orig;
}

PUBLIC void OnCGDHLIH_NNN_Located(CGDHLIHType orig)
{
	mode_closet_get_detail_hair_list_item_hash = orig;
}

PUBLIC void OnCGDHLS_NNN_Located(CGDHLSType orig)
{
	mode_closet_get_detail_hair_list_size = orig;
}

PUBLIC void OnOGCRFCLocated(OGCRFCType orig)
{
	mode_option_get_character_random_filter_count = orig;
}

PUBLIC void OnCGDFMLocated(CGDFMType orig)
{
	mode_closet_get_different_face_model = orig;
}

PUBLIC void OnLSPTULocated(LSPTUType orig)
{
	layout_set_pane_text_utf8 = orig;
}

PUBLIC void SetupLSPTII(LSPTIIType orig)
{
	layout_set_pane_texture_ii = orig;
}

PUBLIC void SetupLS(LSType orig)
{
	load_stage = orig;
}

PUBLIC void SetupSSP(SSPType orig)
{
	set_stage_params = orig;
}

PUBLIC void SetupGCSBGM(GCSBGMType orig)
{
	get_current_stage_bgm = orig;
}

PUBLIC void SetupLSD(LSDType orig)
{
	load_slot_data = orig;
}

PUBLIC void SetupCLRI(CLRIType orig)
{
	CharacterLoadRequestImpl_ctor = orig;
}

PUBLIC void SetupOCB(EventFuncType orig)
{
	OnCharacterBreak = orig;
}

PUBLIC void SetupOCT(EventFuncType orig)
{
	OnCharacterTransform = orig;
}

PUBLIC void OnPatchCK(uint8_t *addr)
{
	// Patch dinput (keyboard)
	PatchUtils::Write16(addr, 0xE890); 
	PatchUtils::HookCall(addr+1, nullptr, (void *)DirectInputDevice8_GetDeviceState_Patched);
	
	// Patch xinput (pad) - DOA6LR imports XINPUTUAP.dll!XInputGetState by name
	uintptr_t *iat = (uintptr_t *)PatchUtils::FindImport("XINPUTUAP.dll", "XInputGetState", nullptr, false);
	if (!iat)
		iat = (uintptr_t *)PatchUtils::FindImport("XINPUT1_3.dll", (const char *)2, nullptr, true);
	if (!iat)
	{
		FTPRINTF(false, "Error: cannot find XInputGetState.\n");
		return;
	}
	
	XInputGetState_Orig = (XIGSType)*iat;
	PatchUtils::Write64(iat, (uint64_t)XinputGetState_Patched);
}

// color2 was added in 1.19 (chinese dress update, and possibly the update where Tamaki was implemented internally)
PUBLIC int model_request_character_with_id_patched(void *pthis, uint32_t player_index, uint32_t chara_hash, uint32_t costume_hash, uint32_t face_hash, uint32_t hair_hash, uint32_t color, int hair_color)
{
	static void *g_captured_model_obj = nullptr;
	if (pthis)
	{
		g_captured_model_obj = pthis;
		g_last_mrcwi_pthis.store(pthis, std::memory_order_relaxed);
		if (!pmodel_object)
			pmodel_object = &g_captured_model_obj;
	}
	{
		static uint32_t s_last_cos[NUM_PLAYERS] = {};
		static uint32_t s_last_hair[NUM_PLAYERS] = {};
		static uint32_t s_last_face[NUM_PLAYERS] = {};
		uint32_t pi_raw = player_index & 0x7FFFFFFFu;
		if (pi_raw < NUM_PLAYERS && (s_last_cos[pi_raw] != costume_hash || s_last_hair[pi_raw] != hair_hash || s_last_face[pi_raw] != face_hash))
		{
			s_last_cos[pi_raw] = costume_hash;
			s_last_hair[pi_raw] = hair_hash;
			s_last_face[pi_raw] = face_hash;
			DPRINTF("MRCWI: p=%u chara=0x%08x cos=0x%08x face=0x%08x hair=0x%08x col=%u hcol=%d tid=%lu\n",
				pi_raw, chara_hash, costume_hash, face_hash, hair_hash, color, hair_color, (unsigned long)GetCurrentThreadId());
		}
	}
	//DPRINTF("------ model::request_character_with_id (called from %p)\nplayer_index: %x\nchara_hash: 0x%08x\n", BRA(0), player_index, chara_hash);
	if (hair_color != -1)
	{
		DPRINTF("Notice: hair_color != -1 (model::request_character_with_id %d 0x%08x, 0x%08x, 0x%08x, 0x%08x %d %d, RA: %p)\n", player_index, chara_hash, costume_hash, face_hash, hair_hash, color, hair_color, BRA(0));
	}
	
	bool force_disable_cache = ((player_index & 0x80000000) != 0);
	player_index &= 0x7FFFFFFF;
	ScopedLoadingPlayer loading_player_guard((player_index < NUM_PLAYERS) ? (int)player_index : -1);
	
	if (chara_hash == 0 && costume_hash == 0xc6de52db && face_hash == 0xbc28f906 && player_index == 1) // This is a work around for Nico face edits not working
	{
		return 0;
	}
	
	/*auto it_cos = hash_to_costume.find(costume_hash);
	if (it_cos != hash_to_costume.end())
	{
		DPRINTF("costume: %s (0x%08x)\n", it_cos->second.c_str(), costume_hash);
	}
	else
	{
		DPRINTF("costume_hash: 0x%08x\n", costume_hash);
	}
	
	auto it_face = hash_to_face.find(face_hash);
	if (it_face != hash_to_face.end())
	{
		DPRINTF("face: %s (0x%08x)\n", it_face->second.c_str(), face_hash);
	}
	else
	{	
		DPRINTF("face_hash: 0x%08x\n", face_hash);
	}
	
	auto it_hair = hash_to_hair.find(hair_hash);
	if (it_hair != hash_to_hair.end())
	{
		DPRINTF("hair: %s (0x%08x)\n", it_hair->second.c_str(), hair_hash);
	}
	else
	{
		DPRINTF("hair_hash: 0x%08x\n", hair_hash);
	}
	
	DPRINTF("color = %d\n------------\n", color); */
	
	//if (css_index >= 0 || dss_index >= 0)	
	if (true)
	{	
		auto it = slots.find(costume_hash | ((uint64_t)player_index << 32));		
		
		if (it != slots.end() && player_index < NUM_PLAYERS)
		{
			Layer2Slot *slot = it->second;			
			
			//if (player_slots[player_index] != slot)
			if (true) // Fixes color shit
			{
				Layer2Slot *prev_slot = player_slots[player_index];
				Layer2Slot prev_slot_copy(0, 0, 0);
				uint32_t prev_hair = 0;
				
				g_disable_cache_now.store(false, std::memory_order_relaxed);
				
				if (prev_slot)
				{
					prev_slot_copy = *prev_slot;
				}
				
				if (prev_slot && prev_slot != slot)
				{
					if (prev_slot->chara_owner == slot->chara_owner)
					{
						prev_hair = prev_slot->current_hair;
					}
				}
				else if (!prev_slot)
				{
					slot->mod_index = -1;
					//slot->SetCurrentHairModIndex(-1);
					g_disable_cache_now.store(true, std::memory_order_relaxed);
				}
				
				player_slots[player_index] = slot;	
				slot->chara_hash = chara_hash;
				slot->costume = costume_hash;
				slot->current_face = face_hash;
				slot->current_hair = hair_hash;
				slot->current_color = color;
				slot->current_hair_color = hair_color;
				
				if (prev_hair != 0 && prev_hair != slot->current_hair)
				{
					//slot->SetCurrentHairModIndex(-1);
				}
				
				if (force_disable_cache)
					g_disable_cache_now.store(true, std::memory_order_relaxed);
				
				else
				{				
					if (prev_slot && prev_slot_copy != *slot)
						g_disable_cache_now.store(true, std::memory_order_relaxed);					
				}				
				
				//DPRINTF("-------------- %d %d %d\n", slot->player_index, slot->mod_index, slot->hair_mod_index);	

				// Resolve default hair (if any)
				// Currently disabled, too many problems
				/*
				if (dss_index < 0) // Only do it if detail screen is not up
				{
					DPRINTF("Resolving default hair.\n");
					Layer2Mod *mod = resolve_effective_costume_mod(player_index, slot);
					if (mod && mod->default_hair != 0)
					{
						slot->current_hair = mod->default_hair;
						bool ret = slot->SetCurrentHairMod(mod->default_hair_mod);
						DPRINTF("Hair resolved: %d\n", ret);
					}
				}
				else
				{
					DPRINTF("Skipping default hair because detail screen up.\n");
				}*/
				
				
				Layer2Mod *cur_cos_mod = resolve_effective_costume_mod(player_index, slot);
				Layer2Mod *cur_hair_mod = resolve_effective_hair_mod(player_index, slot);
				Layer2Mod *cur_face_mod = resolve_effective_face_mod(player_index, slot);
				std::vector<Layer2Mod *> cur_extras = get_active_extras_for_player(player_index);

				// Slot-agnostic resolution: any Costume/Hair/Face mod for this character works on ANY equipped slot!
				uint32_t orig_cos_slot = slot->costume;
				costume_hash = resolve_effective_work_costume(player_index, slot, cur_cos_mod);
				if (cur_cos_mod && cur_cos_mod->work_costume != 0 && cur_cos_mod->slot_costume != orig_cos_slot)
					color = 0; // avoid out-of-range color index on cross-slot donor costume

				hair_hash = resolve_effective_work_hair(player_index, slot, cur_cos_mod, cur_hair_mod);
				face_hash = resolve_effective_work_face(player_index, slot, cur_cos_mod, cur_hair_mod, cur_face_mod);

				{
					std::lock_guard<std::mutex> lk(g_last_req_mutex);
					if (g_last_req_cos_mod[player_index] != cur_cos_mod ||
						g_last_req_hair_mod[player_index] != cur_hair_mod ||
						g_last_req_face_mod[player_index] != cur_face_mod ||
						g_last_req_work_cos[player_index] != costume_hash ||
						g_last_req_work_face[player_index] != face_hash ||
						g_last_req_work_hair[player_index] != hair_hash ||
						g_last_req_extras[player_index] != cur_extras)
					{
						g_disable_cache_now.store(true, std::memory_order_relaxed);
						g_last_req_cos_mod[player_index] = cur_cos_mod;
						g_last_req_hair_mod[player_index] = cur_hair_mod;
						g_last_req_face_mod[player_index] = cur_face_mod;
						g_last_req_work_cos[player_index] = costume_hash;
						g_last_req_work_face[player_index] = face_hash;
						g_last_req_work_hair[player_index] = hair_hash;
						g_last_req_extras[player_index] = cur_extras;
					}
				}
				
				
				rdbemu_set_layer2_mode(player_index);
				
				rdbemu_set_layer2(cur_cos_mod, player_index);				
				rdbemu_set_layer2_hair(cur_hair_mod, player_index); 
				rdbemu_set_layer2_face(cur_face_mod, player_index);
				rdbemu_set_layer2_extras(cur_extras, player_index);
				
				show_slot_info(slot);
			}
		}		
	}
	
	//DPRINTF("disable_cache = %d\n", disable_cache); 
	if (player_index < NUM_PLAYERS)
	{
		static uint32_t s_out_cos[NUM_PLAYERS] = {}, s_out_face[NUM_PLAYERS] = {}, s_out_hair[NUM_PLAYERS] = {};
		if (s_out_cos[player_index] != costume_hash || s_out_face[player_index] != face_hash || s_out_hair[player_index] != hair_hash)
		{
			s_out_cos[player_index] = costume_hash;
			s_out_face[player_index] = face_hash;
			s_out_hair[player_index] = hair_hash;
			DPRINTF("MRCWI->orig: p=%u work_cos=0x%08x work_face=0x%08x work_hair=0x%08x nocache=%d\n",
				player_index, costume_hash, face_hash, hair_hash, is_cache_disabled() ? 1 : 0);
		}
	}
	bool trace_pb = pb_trace_take();
	uint64_t mrcwi_t0 = GetTickCount64();
	uint64_t mrcwi_qpc0 = diag_qpc_us();
	if (trace_pb)
	{
		DPRINTF("MRCWI[PB]: ra=0x%llx pthis=%p p=%u cos=0x%08x face=0x%08x hair=0x%08x col=%u hcol=%d nocache=%d tid=%lu\n",
			(unsigned long long)ptr_to_rva(__builtin_return_address(0)), pthis,
			player_index, costume_hash, face_hash, hair_hash, color, hair_color, is_cache_disabled() ? 1 : 0,
			(unsigned long)GetCurrentThreadId());
	}
	MutexLocker lock(&reqm_mutex);
	g_reqm_owner_tid.store(GetCurrentThreadId(), std::memory_order_relaxed);
	g_reqm_enter_ms.store(GetTickCount64(), std::memory_order_relaxed);
	if (g_disable_cache_now.load(std::memory_order_relaxed))
	{
		g_disable_cache_tid.store(GetCurrentThreadId(), std::memory_order_relaxed);
		arm_disable_cache_window(450);
	}
	if (player_index < NUM_PLAYERS)
	{
		g_active_work_cos[player_index].store(costume_hash, std::memory_order_relaxed);
		g_active_work_face[player_index].store(face_hash, std::memory_order_relaxed);
		g_active_work_hair[player_index].store(hair_hash, std::memory_order_relaxed);
	}
	diag_push_event("MRCWI_IN", "ra=0x%llx p=%u cos=0x%08x face=0x%08x hair=0x%08x col=%u hcol=%d nc=%d",
		(unsigned long long)ptr_to_rva(__builtin_return_address(0)), player_index,
		costume_hash, face_hash, hair_hash, color, hair_color, is_cache_disabled() ? 1 : 0);
	int ret = model_request_character_with_id(pthis, player_index, chara_hash, costume_hash, face_hash, hair_hash, color, hair_color);
	g_disable_cache_tid.store(0, std::memory_order_relaxed);
	g_disable_cache_now.store(false, std::memory_order_relaxed);
	g_reqm_owner_tid.store(0, std::memory_order_relaxed);
	g_reqm_enter_ms.store(0, std::memory_order_relaxed);
	uint64_t mrcwi_us = diag_qpc_us() - mrcwi_qpc0;
	diag_push_event("MRCWI_OUT", "p=%u ret=0x%x dt=%llums(%lluus)",
		player_index, (unsigned)ret, (unsigned long long)(GetTickCount64() - mrcwi_t0), (unsigned long long)mrcwi_us);
	if (trace_pb)
	{
		DPRINTF("MRCWI<-ret[PB]: p=%u ret=%d dt=%llums tid=%lu\n",
			player_index, ret, (unsigned long long)(GetTickCount64() - mrcwi_t0), (unsigned long)GetCurrentThreadId());
	}

	return ret;
}

PUBLIC uint32_t model_get_default_glasses_patched(void *pthis, uint32_t costume_hash)
{
	int player_index = (css_index >= 0) ? css_index : dss_index;
	uint32_t orig_costume = UnmapPrivSlot(costume_hash);
	
	if (player_index >= 0 && player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		
		if (slot && (slot->costume == orig_costume || slot->GetWorkCostume() == costume_hash))
		{
			Layer2Mod *mod = resolve_effective_costume_mod(player_index, slot);
			if (mod && mod->has_default_glasses)
			{
				DPRINTF("Setting default glasses to 0x%08x\n", mod->default_glasses);
				return mod->default_glasses;	
			}
		}
	}
	
	return model_get_default_glasses(pthis, orig_costume);
}

typedef uint32_t (* VGHLRType)(uint32_t, uint32_t, uint32_t);
static VGHLRType var_get_hash_lr = nullptr;
struct Doa6lrVarEntry { uint32_t row, col; uint32_t *begin; uint32_t *end; uint32_t *cap; };
typedef Doa6lrVarEntry **(* VGELRType)(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col);
static VGELRType var_get_entry_lr = nullptr;

PUBLIC void SetupVGH_LR(VGHLRType orig)
{
	var_get_hash_lr = orig;
}

PUBLIC void SetupVGE_BG(VGELRType orig)
{
	var_get_entry_lr = orig;
}

static uint32_t apply_bg_override_costume(uint32_t hash, uint32_t player_index)
{
	got_battle_costume = true;
	if (listener_installed)
		uninstall_listener();
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		if (slot)
		{
			if (hash == 0 || slot->costume != hash)
			{
				DPRINTF("BGC_OVERRIDE: p=%u CLEARED slot (in=0x%08x != slot_cos=0x%08x)\n", player_index, hash, slot->costume);
				slot->mod_index = -1;
				slot->SetCurrentHairModIndex(-1);
				player_slots[player_index] = nullptr;
			}
			else
			{
				Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
				bool is_xform = cur_cos_mod ? cur_cos_mod->is_transform : slot->IsTransform();
				if (player_index == 0) transform_p1 = is_xform;
				else transform_p2 = is_xform;
				uint32_t out = resolve_effective_work_costume((int)player_index, slot, cur_cos_mod);
				DPRINTF("BGC_OVERRIDE: p=%u cos 0x%08x -> 0x%08x (mod=%s)\n",
					player_index, hash, out, cur_cos_mod ? cur_cos_mod->name.c_str() : "none");
				diag_push_event("BGC", "p=%u 0x%08x -> 0x%08x", player_index, hash, out);
				return out;
			}
		}
		else
		{
			DPRINTF("BGC_OVERRIDE: p=%u no slot (in=0x%08x)\n", player_index, hash);
		}
	}
	return hash;
}

static uint32_t apply_bg_override_face(uint32_t hash, uint32_t player_index)
{
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		if (slot && hash == slot->current_face)
		{
			Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
			Layer2Mod *cur_hair_mod = resolve_effective_hair_mod((int)player_index, slot);
			Layer2Mod *cur_face_mod = resolve_effective_face_mod((int)player_index, slot);
			uint32_t out = resolve_effective_work_face((int)player_index, slot, cur_cos_mod, cur_hair_mod, cur_face_mod);
			DPRINTF("BGF_OVERRIDE: p=%u face 0x%08x -> 0x%08x (mod=%s)\n",
				player_index, hash, out, cur_face_mod ? cur_face_mod->name.c_str() : "none");
			return out;
		}
	}
	return hash;
}

static uint32_t apply_bg_override_hair(uint32_t hash, uint32_t player_index)
{
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		if (slot && hash == slot->current_hair)
		{
			Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
			Layer2Mod *cur_hair_mod = resolve_effective_hair_mod((int)player_index, slot);
			uint32_t out = resolve_effective_work_hair((int)player_index, slot, cur_cos_mod, cur_hair_mod);
			DPRINTF("BGH_OVERRIDE: p=%u hair 0x%08x -> 0x%08x (mod=%s)\n",
				player_index, hash, out, cur_hair_mod ? cur_hair_mod->name.c_str() : "none");
			diag_push_event("BGH", "p=%u 0x%08x -> 0x%08x", player_index, hash, out);
			hash = out;
		}
	}
	if (player_index == 1)
		battle_select_end();
	return hash;
}

static uint32_t apply_bg_override_stage(uint32_t hash)
{
	if (stage_slot)
	{
		if (hash == 0 || hash != stage_slot->stage)
			stage_slot = nullptr;
		else
			hash = resolve_work_stage(stage_slot->GetWorkStage());
	}
	rdbemu_set_layer2_stage(stage_slot ? stage_slot->GetCurrentMod() : nullptr);
	return hash;
}

PUBLIC uint32_t get_battle_costume_lr_patched(uint32_t row, uint32_t col, uint32_t player_index)
{
	return apply_bg_override_costume(var_get_hash_lr(row, col, player_index), player_index);
}

PUBLIC uint32_t get_battle_face_lr_patched(uint32_t row, uint32_t col, uint32_t player_index)
{
	return apply_bg_override_face(var_get_hash_lr(row, col, player_index), player_index);
}

PUBLIC uint32_t get_battle_hair_lr_patched(uint32_t row, uint32_t col, uint32_t player_index)
{
	return apply_bg_override_hair(var_get_hash_lr(row, col, player_index), player_index);
}

PUBLIC uint32_t get_battle_stage_lr_patched(uint32_t row, uint32_t col, uint32_t)
{
	return apply_bg_override_stage(var_get_hash_lr(row, col, 0));
}

static Doa6lrVarEntry **wrap_bg_entry(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col, int kind)
{
	Doa6lrVarEntry **ret = var_get_entry_lr(map, out, row, col);
	if (!ret || !*ret || kind < 0 || kind >= 4) return ret;
	Doa6lrVarEntry *e = *ret;
	if (!e->begin || !e->end || e->end <= e->begin) return ret;
	thread_local uint32_t tl_buf[3][16];
	thread_local uint8_t tl_bool[16];
	thread_local Doa6lrVarEntry tl_entry[4];
	if (kind == 3)
	{
		const uint8_t *b = (const uint8_t *)e->begin;
		const uint8_t *en = (const uint8_t *)e->end;
		size_t cnt = (size_t)(en - b);
		if (cnt > 16) return ret;
		for (size_t i = 0; i < cnt; i++)
		{
			uint8_t v = b[i];
			if (i < NUM_PLAYERS && player_slots[i] && player_slots[i]->IsRandom())
				v = 1u;
			tl_bool[i] = v;
		}
		tl_entry[3].row = e->row;
		tl_entry[3].col = e->col;
		tl_entry[3].begin = (uint32_t *)tl_bool;
		tl_entry[3].end = (uint32_t *)(tl_bool + cnt);
		tl_entry[3].cap = (uint32_t *)(tl_bool + 16);
		*out = &tl_entry[3];
		return out;
	}
	size_t cnt = (size_t)(e->end - e->begin);
	if (cnt > 16) return ret;
	for (size_t i = 0; i < cnt; i++)
	{
		uint32_t v = e->begin[i];
		if (kind == 0) v = apply_bg_override_costume(v, (uint32_t)i);
		else if (kind == 1) v = apply_bg_override_face(v, (uint32_t)i);
		else if (kind == 2) v = apply_bg_override_hair(v, (uint32_t)i);
		tl_buf[kind][i] = v;
	}
	if (kind <= 2)
	{
		DPRINTF("wrap_bg_entry: kind=%d row=0x%08x col=0x%08x cnt=%llu in=[0x%08x,0x%08x] out=[0x%08x,0x%08x]\n",
			kind, row, col, (unsigned long long)cnt,
			cnt > 0 ? e->begin[0] : 0u, cnt > 1 ? e->begin[1] : 0u,
			cnt > 0 ? tl_buf[kind][0] : 0u, cnt > 1 ? tl_buf[kind][1] : 0u);
	}
	tl_entry[kind].row = e->row;
	tl_entry[kind].col = e->col;
	tl_entry[kind].begin = tl_buf[kind];
	tl_entry[kind].end = tl_buf[kind] + cnt;
	tl_entry[kind].cap = tl_buf[kind] + 16;
	*out = &tl_entry[kind];
	return out;
}

PUBLIC Doa6lrVarEntry **get_battle_costume_bg_patched(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col) { return wrap_bg_entry(map, out, row, col, 0); }
PUBLIC Doa6lrVarEntry **get_battle_face_bg_patched(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col)    { return wrap_bg_entry(map, out, row, col, 1); }
PUBLIC Doa6lrVarEntry **get_battle_hair_bg_patched(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col)    { return wrap_bg_entry(map, out, row, col, 2); }
PUBLIC Doa6lrVarEntry **get_random_char_bg_patched(void *map, Doa6lrVarEntry **out, uint32_t row, uint32_t col)    { return wrap_bg_entry(map, out, row, col, 3); }

PUBLIC uint32_t get_battle_costume_patched(void *pthis, uint32_t row, uint32_t col, uint32_t player_index)
{
	uint32_t hash = var_get_hash(pthis, row, col, player_index);
	
	//DPRINTF("battle_costume %d, 0x%08x\n", player_index, hash);
	got_battle_costume = true;
	
	if (listener_installed)
		uninstall_listener();
	
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		
		if (slot)
		{		
			if (hash == 0 || slot->costume != hash)
			{
				slot->mod_index = -1;	
				slot->SetCurrentHairModIndex(-1);
				player_slots[player_index] = nullptr;
			}
			else 
			{
				// This moved to get_random_characer_flag_patched
				/*if (slot->IsRandom())
					return 0;*/
				
				Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
				bool is_xform = cur_cos_mod ? cur_cos_mod->is_transform : slot->IsTransform();
				if (player_index == 0)
					transform_p1 = is_xform;
				else
					transform_p2 = is_xform;
				
				return resolve_effective_work_costume((int)player_index, slot, cur_cos_mod);
			}
		}
	}
	
	return hash;
}

PUBLIC uint32_t get_battle_face_patched(void *pthis, uint32_t row, uint32_t col, uint32_t player_index)
{
	uint32_t hash = var_get_hash(pthis, row, col, player_index);
	
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		
		if (slot)
		{		
			if (hash == slot->current_face) 
			{
				Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
				Layer2Mod *cur_hair_mod = resolve_effective_hair_mod((int)player_index, slot);
				Layer2Mod *cur_face_mod = resolve_effective_face_mod((int)player_index, slot);
				return resolve_effective_work_face((int)player_index, slot, cur_cos_mod, cur_hair_mod, cur_face_mod);
			}
		}
	}
	
	return hash;
}

PUBLIC uint32_t get_battle_hair_patched(void *pthis, uint32_t row, uint32_t col, uint32_t player_index)
{
	uint32_t hash = var_get_hash(pthis, row, col, player_index);
	
	if (player_index < NUM_PLAYERS)
	{
		Layer2Slot *slot = player_slots[player_index];
		
		if (slot)
		{		
			if (hash == slot->current_hair) 
			{
				Layer2Mod *cur_cos_mod = resolve_effective_costume_mod((int)player_index, slot);
				Layer2Mod *cur_hair_mod = resolve_effective_hair_mod((int)player_index, slot);
				hash = resolve_effective_work_hair((int)player_index, slot, cur_cos_mod, cur_hair_mod);
			}
		}
	}
	
	if (player_index == 1)
		battle_select_end();
	
	return hash;
}

PUBLIC uint32_t get_battle_stage_patched(void *pthis, uint32_t row, uint32_t col, uint32_t extra)
{
	uint32_t hash = var_get_hash(pthis, row, col, extra);
	//DPRINTF("stage hash = 0x%08x\n", hash);
	
	if (stage_slot)
	{
		if (hash == 0 || hash != stage_slot->stage)
		{
			stage_slot = nullptr;
		}
		else
		{
			hash = resolve_work_stage(stage_slot->GetWorkStage());
		}
	}
	
	if (stage_slot)
	{
		rdbemu_set_layer2_stage(stage_slot->GetCurrentMod());
	}
	else
	{
		rdbemu_set_layer2_stage(nullptr);
	}
	
	return hash;
}

PUBLIC bool get_random_character_flag_patched(void *pthis, uint32_t row, uint32_t col, uint32_t player_index)
{
	Layer2Slot *slot = player_slots[player_index];
	if (slot && slot->IsRandom())
		return true;
	
	return var_get_boolean(pthis, row, col, player_index);
}

PUBLIC uintptr_t layout_play_anime_patched(void *pthis, uint32_t hash, const char *str, uint32_t unk_r9d)
{
	uintptr_t ret = layout_play_anime(pthis, hash, str, unk_r9d); // It is really a void func, but let's preserve rax, just in case...	
	
	//DPRINTF("LPA 0x%x %s\n", hash, str);
	
	if (!str)
		return ret;
	
	if (hash == 0xb384f573 && *(uint32_t *)str == 0x5F736F63) // "cos_"
	{
		int css_index_prev = css_index;
		
		if (memcmp(str+4, "in_p", 4) == 0)
		{		
			int16_t n = *(int16_t *)(str+8); // int16_t to include the null terminating
			
			if (n == '1')
			{
				css_index = 0;
			}
			else if (n == '2')
			{
				css_index = 1;
			}
		}
		else if (memcmp(str+4, "out_p", 5) == 0)
		{
			int16_t n = *(int16_t *)(str+9); // int16_t to include the null terminating
			
			if (n == '1')
			{
				if (css_index == 0)
					css_index = -1;
			}
			else if (n == '2')
			{
				if (css_index == 1)
					css_index = -1;
			}
		}
		
		if (css_index != css_index_prev)
		{
			DPRINTF("LPA: css_index = %d\n", css_index);
			diag_push_event("LPA", "css_index %d -> %d", css_index_prev, css_index);
			if (css_index >= 0 && css_index_prev < 0)
			{
				// Returned to Character Select (e.g., from Battle): clear stale request cache & force fresh task allocation.
				bool expected_battle = true;
				if (g_saw_battle.compare_exchange_strong(expected_battle, false, std::memory_order_relaxed))
					start_post_battle_trace("LPA css_index");
				reset_last_model_request_cache(-1);
				arm_disable_cache_window(800);
			}
			else if (css_index < 0 && css_index_prev >= 0)
			{
				reset_last_model_request_cache(-1);
			}
			
			if (css_index >= 0 && !listener_installed)
				install_listener();
		}
	}
	else if (hash == 0xdd6728d2 && memcmp(str, "detail_", 7) == 0)
	{
		int dss_index_prev = dss_index;
		
		if (strcmp(str+7, "pos_1p") == 0)
		{
			dss_index = 0;
		}
		else if (strcmp(str+7, "pos_2p") == 0)
		{
			dss_index = 1;
		}
		else if (strcmp(str+7, "out") == 0)
		{
			dss_index = -1;
		}
		
		if (dss_index != dss_index_prev)
		{
			//DPRINTF("dss_index = %d\n", dss_index); 
		}
	}
	else if (hash == 0xd0805c2d && strcmp(str, "stage_sele_base_out") == 0)
	{
		bool in_sss_prev = in_sss;		
		in_sss = false;
		
		if (in_sss != in_sss_prev)
		{
			//DPRINTF("in_sss = %d\n", in_sss);
		}
	}
	
	return ret;
}

PUBLIC bool is_cached_model_patched(void *rcx, uintptr_t rdx, uintptr_t r8, uintptr_t r9)
{
	void *ra = __builtin_return_address(0);
	uintptr_t rva = ptr_to_rva(ra);
	bool bypass = should_bypass_cache_for_caller(ra);
	bool ret = bypass ? false : is_cached_model(rcx, rdx, r8, r9);
	if (!bypass && !ret && rcx && (rva == 0x22de3feULL || rva == 0x22f273fULL))
	{
		uint32_t loaded_id = 0;
		uintptr_t rcx_addr = (uintptr_t)rcx;
		if (rcx_addr >= 0x10000ULL && rcx_addr <= 0x00007FFFFFFFFFE0ULL)
			memcpy(&loaded_id, (const uint8_t *)rcx + 0x10, 4);
		if (loaded_id != 0)
		{
			uint32_t loaded_orig = RedelbeMatTex_GetPrivateSourceSlot(loaded_id);
			uint32_t req_orig = RedelbeMatTex_GetPrivateSourceSlot((uint32_t)rdx);
			if (req_orig == 0) req_orig = (uint32_t)rdx;
			if (loaded_orig != 0)
			{
				bool match = (loaded_orig == req_orig);
				if (!match)
				{
					void *mgr = g_last_mrcwi_pthis.load(std::memory_order_relaxed);
					if (mgr)
					{
						for (int p = 0; p < NUM_PLAYERS; p++)
						{
							uintptr_t r14 = (uintptr_t)mgr + 0x98 + (size_t)p * 0x2d8;
							void *body_obj = *(void *const *)(r14 + 0x00);
							if (body_obj == rcx)
							{
								match = (loaded_id == g_active_work_cos[p].load(std::memory_order_relaxed));
								break;
							}
						}
					}
				}
				if (match)
				{
					ret = is_cached_model(rcx, loaded_id, r8, r9);
					diag_push_event("ICM_FIX", "ra=0x%llx loaded=0x%08x req=0x%08x => %d",
						(unsigned long long)rva, loaded_id, (uint32_t)rdx, ret ? 1 : 0);
				}
			}
		}
	}
	if (bypass || !ret || pb_trace_take())
	{
		uint32_t o8 = 0, oc = 0, o10 = 0, o18 = 0;
		diag_read_slot_hdr(rcx, &o8, &oc, &o10, &o18);
		diag_push_event("ICM", "ra=0x%llx +8=%d +c=%u +10=0x%08x +18=%u req=0x%08x col=%u byp=%d ret=%d",
			(unsigned long long)ptr_to_rva(ra), (int32_t)o8, oc, o10, o18, (uint32_t)rdx, (uint32_t)r8,
			bypass ? 1 : 0, ret ? 1 : 0);
		if (GetTickCount64() < g_post_battle_trace_until_ms.load(std::memory_order_relaxed))
		{
			DPRINTF("ICM[PB]: ra=0x%llx obj=%p (+8=%u +c=%u +10=0x%08x +18=%u) req=0x%08x col=%u bypass=%d ret=%d tid=%lu\n",
				(unsigned long long)ptr_to_rva(ra), rcx, o8, oc, o10, o18, (uint32_t)rdx, (uint32_t)r8,
				bypass ? 1 : 0, ret ? 1 : 0, (unsigned long)GetCurrentThreadId());
		}
	}
	return ret;
}

PUBLIC bool is_cached_face_patched(void *rcx, uintptr_t rdx, uintptr_t r8, uintptr_t r9)
{
	void *ra = __builtin_return_address(0);
	bool bypass = should_bypass_cache_for_caller(ra);
	bool ret = bypass ? false : is_cached_face(rcx, rdx, r8, r9);
	if (bypass || !ret || pb_trace_take())
	{
		uint32_t o8 = 0, oc = 0, o10 = 0, o18 = 0;
		diag_read_slot_hdr(rcx, &o8, &oc, &o10, &o18);
		diag_push_event("ICF", "ra=0x%llx +8=%d +c=%u +10=0x%08x +18=%u req=0x%08x col=%u byp=%d ret=%d",
			(unsigned long long)ptr_to_rva(ra), (int32_t)o8, oc, o10, o18, (uint32_t)rdx, (uint32_t)r8,
			bypass ? 1 : 0, ret ? 1 : 0);
		if (GetTickCount64() < g_post_battle_trace_until_ms.load(std::memory_order_relaxed))
		{
			DPRINTF("ICF[PB]: ra=0x%llx obj=%p (+8=%u +c=%u +10=0x%08x +18=%u) req=0x%08x col=%u bypass=%d ret=%d tid=%lu\n",
				(unsigned long long)ptr_to_rva(ra), rcx, o8, oc, o10, o18, (uint32_t)rdx, (uint32_t)r8,
				bypass ? 1 : 0, ret ? 1 : 0, (unsigned long)GetCurrentThreadId());
		}
	}
	return ret;
}

PUBLIC void battle_initialize_patched(void *pthis)
{
	//DPRINTF("battle_initialize\n");
	
	for (int i = 0; i < 2; i++)
		saved_random_slots[i] = Layer2Slot(0, 0, 0);
	
	got_battle_costume = false;
	rqueue.Reset();
	rqueue_stages.Reset();
	
	player1_random = player2_random = false;
	next_player_index = 0;
	fight_num = 0;		
	transform_p1 = transform_p2 = false;
	
	in_battle = true;
	uninstall_listener();
	toggle_battle_hud_reset();
	
	battle_initialize(pthis);	
}

PUBLIC void battle_finalize_patched(void *pthis)
{
	//DPRINTF("battle_finalize\n");
	in_battle = false;
	
	for (int i = 0; i < 2; i++)
		saved_random_slots[i] = Layer2Slot(0, 0, 0);
	
	rqueue.Reset();
	rqueue_stages.Reset();
	
	/*for (int i = 0; i < NUM_PLAYERS; i++)
	{	
		Layer2Slot *slot = player_slots[i];
		if (slot)
		{
			slot->mod_index = slot->hair_mod_index = -1;
		}
		
		player_slots[i] = nullptr;
	}*/
	
	for (auto &it : slots)
	{
		if (it.second != player_slots[0] && it.second != player_slots[1])
		{
			it.second->mod_index = -1;
			it.second->SetCurrentHairModIndex(-1);
		}
	}
	
	player1_random = player2_random = false;
	next_player_index = 0;
	fight_num = 0;
	transform_p1 = transform_p2 = false;
	
	battle_finalize(pthis);
}

PUBLIC void battle_next_match_patched(void *pthis)
{
	//DPRINTF("battle_next_match\n");
	
	if (old_random_mode)
	{
		if (rqueue.mode == MODE_ARCADE || rqueue.mode == MODE_SURVIVAL)
		{
			rqueue.Advance(1);
			
			if (rqueue.mode == MODE_SURVIVAL && rqueue.next_p2 == 1)
			{
				rqueue.Advance(1); 
			}
			
			Layer2Slot *rslot2 = rqueue.GetNextSlot(1);
			
			if (rslot2)
				process_randomness(rslot2, 1); // Remainder: for survival we are actually loading now not the char for this match, but for next.
		}
	}
	
	// Old code, we do things now in load_stage_patched and set_stage_params_patched 
	/*if (rqueue_stages.mode == MODE_ARCADE)
	{
		rqueue_stages.Advance();
		
		Layer2StageSlot *rslot = rqueue_stages.GetNextSlot();
		
		if (rslot)
			process_randomness_stage(rslot);
	}*/
	
	battle_next_match(pthis);
}

PUBLIC void battle_rematch_patched(void *pthis)
{
	//DPRINTF("battle_rematch\n");
	if (old_random_mode)
	{	
		if (rqueue.mode == MODE_VS)
		{
			for (int i = 0; i < NUM_PLAYERS; i++)
			{
				rqueue.Advance(i);
				Layer2Slot *rslot = rqueue.GetNextSlot(i);
				
				if (rslot)
					process_randomness(rslot, i);
			}
		}
	}
	
	// Old code, we do things now in load_stage_patched and set_stage_params_patched 
	/*if (rqueue_stages.mode == MODE_VS)
	{
		rqueue_stages.Advance();
		Layer2StageSlot *rslot = rqueue_stages.GetNextSlot();
		
		if (rslot)
			process_randomness_stage(rslot);
	}*/
	
	battle_rematch(pthis);
}

PUBLIC void *CharacterLoadRequestImpl_ctor_Patched(void *pthis, void *unk2, uint8_t char_code, GameCharSlot2 *slot, uint8_t unk5)
{
	//DPRINTF("Load request impl ctor 0x%08x, pi = %d, mode = %d\n", slot->costume_hash, next_player_index, rqueue.mode);
	
	if (rqueue.mode >= 0)
	{
		if (next_player_index >= 0 && !old_random_mode)
		{
			bool is_random = (next_player_index == 0) ? player1_random : player2_random;			
			
			if (is_random)
			{
				if (next_player_index == 0)
					transform_p1 = false;
				else
					transform_p2 = false;
				
				Layer2Slot *rslot = rqueue.GetNextSlot(next_player_index);
				rqueue.Advance(next_player_index);
				
				if (rslot)
				{
					// These two conditions can happen without error, when the game detects an invalid configuration in the random list, such as that the combination of player+costume is identical in player2 than player1
					// We fix this, by recursing, which will advance our queue aswell.
					// In case of weirdness, there is no risk of infinite loop, because eventually rslot would be null
					uint8_t r_id = character_hash_to_id(rslot->chara_owner);
					
					if (rslot->GetWorkCostume() != slot->costume_hash || r_id != char_code)
					{						
						DPRINTF("Warning: there may be desync in random queue, costume != work costume or char != owner (0x%08x != 0x%08x or %d != %d) (mode=%d) (under certain conditions, this warning is normal)\n", slot->costume_hash, rslot->GetWorkCostume(), char_code, r_id, rqueue.mode);						
						return CharacterLoadRequestImpl_ctor_Patched(pthis, unk2, char_code, slot, unk5);
					}
					
					if (rslot->GetWorkHair() != slot->hair_hash)
					{
						DPRINTF("Warning: there may be desync in random queue, hair != work hair (0x%08x != 0x%08x) (mode=%d)\n", slot->hair_hash, rslot->GetWorkHair(), rqueue.mode);
					}
					
					process_randomness(rslot, next_player_index);	

					if (rslot->IsTransform())
					{
						if (next_player_index == 0) 
							transform_p1 = true;
						else 
							transform_p2 = true;
					}					
				}
				else
				{
					DPRINTF("Warning: rslot null when not expected (costume = 0x%08x, mode = %d).\n", slot->costume_hash, rqueue.mode);							
				}
			}
			
			if (rqueue.mode == MODE_VS || rqueue.mode == MODE_FREE_TRAINING)
			{
				if (fight_num == 0)
				{
					if (next_player_index == 0)
					{
						next_player_index = 1;
					}
					else
					{
						fight_num++;
						
						if (player1_random)
							next_player_index = 0;
						else if (player2_random)
							next_player_index = 1; // No change
						else
							next_player_index = -1; // There is no random slot. 
					}
				}
				else
				{
					if (next_player_index == 0)
					{
						if (player2_random)
						{
							next_player_index = 1;
						}
						else
						{
							fight_num++;
							next_player_index = 0; // No change
						}
					}
					else
					{
						fight_num++;
						
						if (player1_random)
						{
							next_player_index = 0;
						}
						else
						{
							next_player_index = 1; // No change
						}
					}
				}
			}
			else if (rqueue.mode == MODE_ARCADE || rqueue.mode == MODE_SURVIVAL)
			{
				if (next_player_index == 0)
					next_player_index = 1;
				else
					fight_num++;
			}	
			else
			{
				DPRINTF("ERROR: Unknown rqueue.mode %d\n", rqueue.mode);
			}
		}
	}
	else
	{
		if (!got_battle_costume && next_player_index >= 0)
		{
			Layer2Slot *pslot = player_slots[next_player_index];
			
			if (pslot)
			{
				if (pslot->costume == slot->costume_hash)
				{
					DPRINTF("Warning: battle costume couldn't be obtained, resolving layer2 now (this warning is expected if in online).\n");
					
					rdbemu_set_layer2_mode(-1);
					
					Layer2Mod *mod = resolve_effective_costume_mod(next_player_index, pslot);
					Layer2Mod *hair_mod = resolve_effective_hair_mod(next_player_index, pslot);
					Layer2Mod *face_mod = resolve_effective_face_mod(next_player_index, pslot);
					
					rdbemu_set_layer2(mod, next_player_index);
					rdbemu_set_layer2_hair(hair_mod, next_player_index);
					rdbemu_set_layer2_face(face_mod, next_player_index);
					sync_layer2_extras_for_player(next_player_index);

					if (!pslot->IsRandom())
					{
						slot->costume_hash = resolve_effective_work_costume(next_player_index, pslot, mod);
						if (pslot->current_face == slot->face_hash)
							slot->face_hash = resolve_effective_work_face(next_player_index, pslot, mod, hair_mod, face_mod);
						if (pslot->current_hair == slot->hair_hash)
							slot->hair_hash = resolve_effective_work_hair(next_player_index, pslot, mod, hair_mod);
					}
				}
			}
			
			if (next_player_index == 0)
				next_player_index = 1;
			else
				next_player_index = -1;
		}
	}
	
	return CharacterLoadRequestImpl_ctor(pthis, unk2, char_code, slot, unk5);
}

PUBLIC void *select_randomness_arcade_ta(void *pthis, GameCharSlot *game_slot, void *random_input_data, uint32_t player_index, bool random_flag, bool cpu_random_flag, uintptr_t unused, uint8_t char_id)
{
	//DPRINTF("Select randomness Arcade/TA: %d\n", player_index);	
	rqueue.mode = MODE_ARCADE;
	
	return select_randomness_common(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
}

PUBLIC void *select_randomness_survival(void *pthis, GameCharSlot *game_slot, void *random_input_data, uint32_t player_index, bool random_flag, bool cpu_random_flag, uintptr_t unused, uint8_t char_id)
{
	//DPRINTF("Select randomness survival: %d\n", player_index);
	rqueue.mode = MODE_SURVIVAL;
	
	if (player_index == 0)
	{
		// Handle survival stage now, before the game loads it
		if (survival_stage_slot != 0)
		{
			Layer2StageSlot *slot = nullptr;
			
			auto it = stage_slots.find(survival_stage_slot);
			if (it != stage_slots.end())
			{
				slot = it->second;				
			}
			
			if (slot)
			{
				stage_slot = slot;
				
				slot->SetCurrentMod(survival_stage_mod);
				rdbemu_set_layer2_stage(survival_stage_mod);				
			}
		}
	}
	
	return select_randomness_common(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
}

PUBLIC void *select_randomness_versus(void *pthis, GameCharSlot *game_slot, void *random_input_data, uint32_t player_index, bool random_flag, bool cpu_random_flag, uintptr_t unused, uint8_t char_id)
{
	//DPRINTF("Select randomness VS %d\n", player_index);
	rqueue.mode = MODE_VS;
	
	return select_randomness_common(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
}

PUBLIC void *select_randomness_ft(void *pthis, GameCharSlot *game_slot, void *random_input_data, uint32_t player_index, bool random_flag, bool cpu_random_flag, uintptr_t unused, uint8_t char_id)
{
	//DPRINTF("Select randomness free training %d\n", player_index);
	rqueue.mode = MODE_FREE_TRAINING;
	
	return select_randomness_common(pthis, game_slot, random_input_data, player_index, random_flag, cpu_random_flag, unused, char_id);
}

PUBLIC uint32_t select_randomness_stage_arcade_ta(void *pthis, void *random_input_data, bool random_flag, bool cpu_random_flag)
{
	//DPRINTF("Select randomness Arcade/TA: %d\n", player_index);	
	rqueue_stages.mode = MODE_ARCADE;	
	return select_randomness_stage_common(pthis, random_input_data, random_flag, cpu_random_flag);
}

PUBLIC uint32_t select_randomness_stage_versus(void *pthis, void *random_input_data, bool random_flag, bool cpu_random_flag)
{
	//DPRINTF("Select randomness VS %d\n", player_index);
	rqueue_stages.mode = MODE_VS;	
	return select_randomness_stage_common(pthis, random_input_data, random_flag, cpu_random_flag);
}

PUBLIC uint32_t select_randomness_stage_ft(void *pthis, void *random_input_data, bool random_flag, bool cpu_random_flag)
{
	//DPRINTF("Select randomness VS %d\n", player_index);
	rqueue_stages.mode = MODE_FREE_TRAINING;	
	return select_randomness_stage_common(pthis, random_input_data, random_flag, cpu_random_flag);
}

PUBLIC void fix_random_glasses(void *rcx, void *rdx, uint16_t battle_index, bool allow_random_glasses)
{
	allow_random_glasses = true;
	load_slot_data(rcx, rdx, battle_index, allow_random_glasses);
}

PUBLIC int model_character_completed_patched(void *pthis, uint32_t player_index, uint32_t costume_hash, uint32_t face_hash, uint32_t hair_hash)
{
	int ret = model_character_completed(pthis, player_index, costume_hash, face_hash, hair_hash);
	if (ret)
	{
		g_disable_cache_now.store(false, std::memory_order_relaxed);
	}
	
	/*DPRINTF("------ model::character_completed (called from %p)\nplayer_index: %d\n", BRA(0), player_index);
	
	auto it = hash_to_costume.find(costume_hash);
	if (it != hash_to_costume.end())
	{
		DPRINTF("costume: %s\n", it->second.c_str());
	}
	else
	{
		DPRINTF("costume_hash: 0x%08x\n", costume_hash);
	}
	
	DPRINTF("face_hash: 0x%08x\nhair_hash: 0x%08x\nRet = %d\n----------------------\n", face_hash, hair_hash, ret);*/
	return ret;
}

PUBLIC void layout_set_pane_texture_ii_patched(void *obj, uint32_t hash, uint32_t t1, uint32_t t2, const char *fmt, uint32_t n1, uint32_t n2)
{
	if (hash == 0xd0805c2d && strcmp(fmt, "stage_%02d_%d") == 0)
	{
		bool in_iss_prev = in_sss;		
		in_sss = true;
		
		if (in_iss_prev != in_sss)
		{
			//DPRINTF("in_sss %d\n", in_sss);
			if (!listener_installed)
				install_listener();
			
			rdbemu_set_layer2_stage(nullptr);
		}
		//DPRINTF("Stage %d %d %d %d\n", t1, t2, n1, n2);		

		uint32_t stage = get_stage_by_indexes(n1, n2);
		if (stage != 0)
		{
			/*auto it = hash_to_stage.find(stage);
			if (it != hash_to_stage.end())
			{
				DPRINTF("Stage %s\n", it->second.c_str());
			}
			else
			{
				DPRINTF("Stage 0x%08x\n", stage);
			}*/
		}
		
		auto it = stage_slots.find(stage);
		if (it == stage_slots.end())
		{
			stage_slot = nullptr;
			if (slot_info_in_sss && playout_object && *playout_object && layout_set_pane_text_utf8)
			{
				std::string msg = (stage == 0)
					? "Slot: Random Vanilla Stage/Modded Stage"
					: ("Slot: " + resolve_display_name("", hash_to_stage, stage) + " Mod: Vanilla");
				layout_set_pane_text_utf8(*playout_object, 0, 0xF121F112, 0, 4, msg.c_str());
			}
			layout_set_pane_texture_ii(obj, hash, t1, t2, fmt, n1, n2);
			return;
		}
		
		stage_slot = it->second;		
		show_stage_slot_info(stage_slot);		
	}
	
	layout_set_pane_texture_ii(obj, hash, t1, t2, fmt, n1, n2);
}

PUBLIC void *load_stage_patched(void *obj, void *unused, uint32_t stage_hash, uint32_t param, void *unk)
{
	/*auto it = hash_to_stage.find(stage_hash);
	if (it != hash_to_stage.end())
	{
		DPRINTF("Load stage %s 0x%08x\n", it->second.c_str(), param);
	}
	else
	{
		DPRINTF("Load stage 0x%08x 0x%08x\n", stage_hash, param);
	}*/	
	
	int type = 0;
	
	if (stage_hash == 0xf42ace19 || stage_hash == 0x009b8dfb) // S1102BAM, S1199BAM
		type = 1;
	else if (stage_hash == 0x17a511b2) // S0401CLS
		type = 2;
	else if (stage_hash == 0x3c91a512) // S0901WAY
		type = 3;
	else if (stage_hash == 0x4e2a96cd) // S0201BST
		type = 4;	
	
	Layer2StageSlot *slot = nullptr;
	
	if (rqueue_stages.mode >= 0)
	{
		slot = rqueue_stages.GetNextSlot();
		
		if (slot)
		{
			bool advance = true;
			process_randomness_stage(slot);
			
			auto it = final_stages.find(resolve_work_stage(slot->GetWorkStage()));
			if (it != final_stages.end())
			{
				advance = (stage_hash == it->second);
			}
			
			auto it2 = stage_slots.find(slot->stage);
			if (it2 != stage_slots.end())
			{
				*(it2->second) = *slot;
			}

			if (advance)
			{				
				rqueue_stages.Advance();
			}
		}
	}
	else
	{
		slot = stage_slot;
	}

	if (slot && param == 0 && type != 0 && is_special_stage(slot->GetWorkStage()))
	{
		bool is_bossl = is_bossl_stage(slot->GetWorkStage());
		
		if (type == 1)
		{
			param = (is_bossl) ? 0xbc80ce64: 0x87171e40;	
		}
		else if (type == 2)
		{
			param = 0xe1afea9c;
		}
		else if (type == 3)
		{
			param = 0x41bfa289;
		}
		else if (type == 4)
		{
			param = 0x32ec82f2;
		}
	}	
	
	return load_stage(obj, unused, stage_hash, param, unk);
}

static Layer2StageSlot *get_ss(uint32_t current_stage)
{
	Layer2StageSlot *slot = nullptr;
	
	if (rqueue_stages.mode >= 0)
	{
		uint32_t s = current_stage;
		if (s == 0x17b32933) s = 0x17a511b2; // S0411CLS -> S0401CLS
		
		auto it = stage_slots.find(s);
		if (it != stage_slots.end())
			slot = it->second;
	}
	else if (rqueue.mode == MODE_SURVIVAL && survival_stage_slot == 0)
	{
		slot = nullptr;
	}
	else
	{
		slot = stage_slot;
		
		if (slot && resolve_work_stage(slot->GetWorkStage()) != current_stage)
			slot = nullptr;
	}
	
	return slot;
}

PUBLIC void set_stage_params_patched(void *pthis, void *rdx, StageDetail *details, uint32_t r9d)
{
	uint32_t current_stage = get_current_stage();
	
	/*auto it = hash_to_stage.find(current_stage);
	if (it != hash_to_stage.end())
	{
		DPRINTF("set_stage_params %s 0x%08x\n", it->second.c_str(), details->param2);
	}
	else
	{
		DPRINTF("set_stage_params 0x%08x 0x%08x\n", current_stage, details->param2);
	}*/
	
	Layer2StageSlot *slot = get_ss(current_stage);
	
	//DPRINTF("slot %p\n", slot);
	
	if (slot)
	{
		Layer2Mod *mod = slot->GetCurrentMod();
		if (mod && mod->disable_npc)
		{
			uint32_t param2 = 0;
			uint32_t stage = resolve_work_stage(slot->GetWorkStage());
			
			switch (stage)
			{
				case 0x17a511b2: // S0401CLS
					param2 = 0x97d0be76;
				break;
				
				case 0x4e2a96cd: // S0201BST
					param2 = 0xf16f9ea7;
				break;
				
				case 0x0d511087: case 0x0f05e926: // S0301CRM, S0302CRM
					param2 = 0xd0c52e4c;
				break;
				
				case 0xb8123b65: // S1301GYM
					param2 = 0xf4172d90;
				break;
			}
			
			//DPRINTF("param2 = 0x%08x\n", param2);
			
			if (param2 != 0)
			{
				details->param2 = param2;
				details->no_mob_flag = true;
			}
		}
	}
	
	set_stage_params(pthis, rdx, details, r9d);
}

PUBLIC uint32_t get_current_stage_bgm_patched()
{
	uint32_t bgm = misc_process_bgm();	
	if (bgm != 0)
		return bgm;
	
	bgm = get_current_stage_bgm();
	uint32_t current_stage = get_current_stage();
	
	/*auto it = hash_to_stage.find(current_stage);
	if (it != hash_to_stage.end())
	{
		DPRINTF("get_current_stage_bgm %s: 0x%08x\n", it->second.c_str(), bgm);
	}
	else
	{
		DPRINTF("get_current_stage_bgm 0x%08x 0x%08x\n", current_stage, bgm);
	}*/
	
	Layer2StageSlot *slot = get_ss(current_stage);
	if (slot)
	{
		Layer2Mod *mod = slot->GetCurrentMod();
		if (mod && mod->bgm != 0)
		{
			return mod->bgm;
		}
	}
	
	return bgm;
}

PUBLIC bool IsSurvivalPatchNeeded()
{
	std::string stage;	
	
	bool ret = true;
	
	if (ini.GetStringValue("Misc", "survival_stage", stage) && stage.length() > 0)
	{
		uint32_t hash = hash_func(Utils::ToUpperCase(stage));
		if (!stage_exists(hash))
		{
			// Then assume it is a mod
			if (!Utils::DirExists(Utils::MakePathString(myself_path + "REDELBE/Layer2", stage)))
			{
				DPRINTF("Warning: Misc:survival_stage_mod: mod \"%s\" not found.\n", stage.c_str());
				ret = false;
			}
			else
			{
				survival_stage_mod_str = stage;
			}			
		}
		else if (hash == 0x17a511b2) // Colosseum)
		{
			ret = false;
		}
		else
		{
			survival_stage = hash;
		}
	}
	else
	{
		ret = false;
	}	
	
	return ret;
}

PUBLIC void OnSurvivalStageLocated(uint32_t *survival_stage)
{
	p_survival_stage = survival_stage;
}

PUBLIC bool OnCharacterBreakPatched(void *pthis)
{
	uint8_t player_index = PatchUtils::Read8(pthis, 0x3560); 
	bool transform = (player_index == 0) ? transform_p1 : transform_p2;
	
	if (transform)
	{
		uintptr_t ptr = PatchUtils::Read64(pthis, 0x35A8) + 4;
		PatchUtils::WriteData64(pthis, ptr, 0x35A8);	
		
		return true;
	}
	
	return OnCharacterBreak(pthis);
}

PUBLIC bool OnCharacterTransformPatched(void *pthis)
{
	typedef struct
	{
		uint64_t u1, u2;
	} UnkStruct;
	CHECK_STRUCT_SIZE(UnkStruct, 0x10);
	
	uint8_t player_index = PatchUtils::Read8(pthis, 0x3560); 
	bool transform = (player_index == 0) ? transform_p1 : transform_p2;
	
	if (!transform)	// Replace by if not transform
		return OnCharacterTransform(pthis);		
	
	uintptr_t ptr = PatchUtils::Read64(pthis, 0x35A8) + 2;
	PatchUtils::WriteData64(pthis, ptr, 0x35A8);	
		
	void *player = get_player_mao(player_index);
	if (!player)
		return true;
	
	/*uint32_t data = PatchUtils::Read16((void *)ptr);
	PatchUtils::InvokeVirtualRegisterFunction(player, 0x50, data);*/
	
	void *obj = ((uint8_t *)player) + 0x1AD0;
	uint8_t x;
	UnkStruct st;
	
	break_requirement1(&x, (void *)PatchUtils::Read64(obj, 8));
	break_requirement2(&st, x);	
	
	void *dce = *pdamaged_character_event_object;
	uint64_t val = st.u1;
	
	while (dce)
	{
		PatchUtils::InvokeVirtualRegisterFunction(dce, 8, (uintptr_t)&val);
		dce = (void *)PatchUtils::Read64(dce, 8);
	}	
	
	return true;
}
PUBLIC void OnGetPlayerMAOLocated(void *addr)
{
	get_player_mao = (GPMAOType)GetAddrFromRel(addr);
}

PUBLIC void OnBR1Located(void *addr)
{
	break_requirement1 = (BR1Type)GetAddrFromRel(addr);
}

PUBLIC void OnBR2Located(void *addr)
{
	break_requirement2 = (BR2Type)GetAddrFromRel(addr);
}

PUBLIC void OnDCELocated(void *addr)
{
	pdamaged_character_event_object = (void **)GetAddrFromRel(addr);
}

///// Added in 3.1
PUBLIC void SetupDefaults(GRFType orig)
{
	get_related_face = orig;
	
	if (ini.LoadFromFile("REDELBE/defaults.ini"))
	{
		std::vector<std::string> names, values;
		size_t num = ini.GetAllStringsValues("Face", names, values);
		
		for (size_t i = 0; i < num; i++)
		{
			uint32_t costume = hash_func(names[i]);
			uint32_t face = hash_func(values[i]);
			
			auto it = hash_to_costume.find(costume);
			if (it == hash_to_costume.end())			
			{
				FTPRINTF(false, "Error: costume \"%s\" specified in defaults.ini doesn't exist.\n", names[i].c_str());
				return;
			}
			
			auto it2 = hash_to_face.find(face);
			if (it2 == hash_to_face.end())			
			{
				FTPRINTF(false, "Error: face \"%s\" specified in defaults.ini doesn't exist.\n", values[i].c_str());
				return;
			}
			
			defaults_faces[costume] = face;
		}
		
		num = ini.GetAllStringsValues("Hair", names, values);
		
		for (size_t i = 0; i < num; i++)
		{
			uint32_t costume = hash_func(names[i]);
			uint32_t hair = hash_func(values[i]);
			
			auto it = hash_to_costume.find(costume);
			if (it == hash_to_costume.end())			
			{
				FTPRINTF(false, "Warning: costume \"%s\" specified in defaults.ini doesn't exist.\n", names[i].c_str());
				return;
			}
			
			auto it2 = hash_to_hair.find(hair);
			if (it2 == hash_to_hair.end())			
			{
				FTPRINTF(false, "Warning: hair \"%s\" specified in defaults.ini doesn't exist.\n", values[i].c_str());
				return;
			}
			
			defaults_hairs[costume] = hair;
		}
	}
}

PUBLIC void SetupGRH(GRHType orig)
{
	get_related_hair = orig;
}

PUBLIC void SetupLC(LCType orig)
{
	load_costumes = orig;
}

void patch_costumes_list()
{
	//DPRINTF("Begin dump.\n");	
	
	for (uint32_t i = CHAR_ZAC; i < CHAR_NUM; i++)
	{
		void *data1 = (void *)PatchUtils::Read64(0x257C0F0);
		if (!data1)
			return;
		
		CostumeLinkedList *list = (CostumeLinkedList *)PatchUtils::Read64(data1, 0x90); // rbx
		if (!list)
			return;
		
		CostumeLinkedList *list2 = list; // r15
		
		CostumeLinkedList **pnext2 = &list->next2; // r9
		CostumeLinkedList *next2 = list->next2; // rax
		
		uint32_t char_hash = PatchUtils::Read32(data1, i*4);
		//DPRINTF("Char = 0x%08x\n", char_hash);
		
		while (next2->unk_19 == 0)
		{
			if (next2->char_hash < char_hash)
			{
				next2 = next2->next3;
			}
			else 
			{
				if (list2->unk_19 != 0 && char_hash < next2->char_hash)
				{
					list2 = next2;	
				}
				
				list = next2;
				next2 = next2->next;
			}			
		}
		
		next2 = list2;
		
		CostumeLinkedList *list3; // rcx
		
		if (list2->unk_19 != 0)
		{
			list3 = *pnext2;
		}
		else
		{
			list3 = next2->next;
		}	

		while (list3->unk_19 == 0)
		{
			if (char_hash < list3->char_hash)
			{
				list2 = list3;
				list3 = list3->next;
			}
			else
			{
				list3 = list3->next3;
			}
		}
		
		while (list != list2)
		{
			//DPRINTF("%s %s %s %08x\n", get_costume_name(list->costume_hash).c_str(), get_face_name(list->face_hash).c_str(), get_hair_name(list->hair_hash).c_str(), list->unk_30);
			if (true)
			{
				auto it = defaults_hairs.find(list->costume_hash);
				if (it != defaults_hairs.end())
				{
					//DPRINTF("(In list) Changed costume %s hair from %s to %s\n", get_costume_name(list->costume_hash).c_str(), get_hair_name(list->hair_hash).c_str(), get_hair_name(it->second).c_str());
					list->hair_hash = it->second;					
				}
				
				auto it2 = defaults_faces.find(list->costume_hash);
				if (it2 != defaults_faces.end())
				{
					//DPRINTF("(In list) Changed costume %s face from %s to %s\n", get_costume_name(list->costume_hash).c_str(), get_face_name(list->face_hash).c_str(), get_face_name(it2->second).c_str());
					list->face_hash = it2->second;					
				}
			}
			
			if (list->unk_19 == 0)
			{
				next2 = list->next3;
				
				if (next2->unk_19 == 0)
				{
					list = next2;
					next2 = next2->next;
					
					while (next2->unk_19 == 0)
					{
						list = next2;
						next2 = next2->next;
					}
				}
				else
				{
					next2 = list->next2;
					
					while (next2->unk_19 == 0 && list == next2->next3)
					{
						list = next2;
						next2 = next2->next2;
					}
					
					list = next2;
				}
			}
			
		} // end while
	}
	
	//DPRINTF("End dump.\n");
}

PUBLIC void *load_costumes_patched(void *param)
{
	void *ret = load_costumes(param);
	patch_costumes_list();
	return ret;
}

// Not really layer2... but let's put it in this file
PUBLIC uint32_t get_related_face_patched(void *pthis, uint32_t costume, int idx)
{
	costume = UnmapPrivSlot(costume);
	uint32_t ret = get_related_face(pthis, costume, idx);
	
	if (idx == 0)
	{	
		auto it = defaults_faces.find(costume);
		if (it != defaults_faces.end())
		{
			uint32_t face = it->second;
			if (face != ret)
			{
				//DPRINTF("Changing face from %s to %s (costume %s)\n", get_face_name(ret).c_str(), get_face_name(face).c_str(), get_costume_name(costume).c_str());
				mapped_face[face] = ret;
				ret = face;
			}			
		}
	}
		
	return ret;
}

PUBLIC uint32_t get_related_hair_patched(void *pthis, uint32_t costume, uint32_t face, int idx)
{
	costume = UnmapPrivSlot(costume);
	face = UnmapPrivSlot(face);
	uint32_t ret = get_related_hair(pthis, costume, face, idx);
	
	if (idx == 0)
	{	
		auto it = defaults_hairs.find(costume);
		if (it != defaults_hairs.end())
		{
			uint32_t hair = it->second;
			if (hair != ret)
			{
				//DPRINTF("Changing hair from %s to %s (costume %s)\n", get_hair_name(ret).c_str(), get_hair_name(hair).c_str(), get_costume_name(costume).c_str());
				ret = hair;
			}			
		}
		else if (ret == 0) // This is caused by defaults_faces. But 0 can't be returned or crash will happen
		{
			auto it2 = mapped_face.find(face);
			if (it2 != mapped_face.end())
			{
				uint32_t old_face = it2->second;
				//DPRINTF("Notice: had to change the face specified in get_related_hair from %s to %s\n", get_face_name(face).c_str(), get_face_name(old_face).c_str());
				ret = get_related_hair(pthis, costume, old_face, idx);
			}
		}
	}
	
	return ret;
}


/////
	
} // extern C

