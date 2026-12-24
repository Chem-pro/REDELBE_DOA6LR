#include "camera_tool.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xinput.h>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <unordered_map>
#include <string>
#include <vector>

#include "imgui/imgui.h"
#include "PatchUtils.h"
#include "IniFile.h"
#include "ui.h"
#include "debug.h"
#include "extra_overlay.h"

namespace
{

static const float kPi = 3.14159265358979323846f;
static const float kDegToRad = kPi / 180.0f;
static const float kRadToDeg = 180.0f / kPi;
static const char *kFreeCamIniPath = "REDELBE/freecam.ini";
static const char *kCamRulesPath = "REDELBE/cam_rules.ini";
static const char *kCamDumpPath = "REDELBE/cam_dump.txt";
static const char *kCamIpcPath = "REDELBE/cam_ipc.txt";

struct Vec3
{
	float x, y, z;
};

static inline Vec3 v_add(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static inline Vec3 v_sub(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static inline Vec3 v_scale(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static inline float v_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 v_cross(Vec3 a, Vec3 b)
{
	return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
static inline float v_len(Vec3 a) { return sqrtf(v_dot(a, a)); }
static inline Vec3 v_norm(Vec3 a, Vec3 fallback)
{
	float l = v_len(a);
	if (l < 1e-6f || !isfinite(l))
		return fallback;
	return v_scale(a, 1.0f / l);
}
static inline float clampf(float v, float lo, float hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}
static inline bool finite3(Vec3 v)
{
	return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}
static inline bool nearly_eq(Vec3 a, Vec3 b, float eps = 1e-3f)
{
	return fabsf(a.x - b.x) <= eps && fabsf(a.y - b.y) <= eps && fabsf(a.z - b.z) <= eps;
}

// Verified KTGL::Camera layout in DOA6LR.exe (0x15F9110 / 0x15F9EF0)
struct KtglCamera
{
	void   *vtable;         // +0x00
	uint8_t pad08[0x08];    // +0x08
	float   eye[4];         // +0x10
	float   at[4];          // +0x20
	float   up[4];          // +0x30
	float   view[16];       // +0x40
	float   view_roll[16];  // +0x80
	float   proj[16];       // +0xC0
	float   view_proj[16];  // +0x100
	float   near_clip;      // +0x140
	float   far_clip;       // +0x144
	float   fov_y;          // +0x148 (radians)
	float   aspect;         // +0x14C
	float   roll;           // +0x150 (radians)
	float   ortho_height;   // +0x154
	uint32_t flags;         // +0x158 (bit 0 = ortho, bit 1 = reversed-Z)
	uint8_t pad15C[0x04];   // +0x15C
	uint8_t dirty_view;     // +0x160
	uint8_t dirty_proj;     // +0x161
};

enum CamRole
{
	CAM_ROLE_AUTO = 0,
	CAM_ROLE_MAIN = 1,
	CAM_ROLE_BG   = 2,
	CAM_ROLE_IGNORE = 3,
};

#pragma pack(push, 1)
struct CamIpcSlot
{
	uint64_t ptr;
	uint64_t caller_rva;
	uint64_t total_hits;
	uint64_t last_seen_ms;
	uint32_t hits_per_sec;
	uint32_t flags;
	uint32_t from_view_only;
	uint32_t active_flag;
	float    eye[3];
	float    at[3];
	float    up[3];
	float    fov_deg;
	float    aspect;
	float    near_clip;
	float    far_clip;
	float    roll_deg;
	uint32_t role;
	uint32_t pad;
};

struct CamIpcBlock
{
	char     magic[8];        // "DCAMTRC1"
	uint32_t version;         // 1
	uint32_t slot_count;      // 16
	uint32_t seq;
	uint32_t hook_update_ok;
	uint32_t hook_view_ok;
	uint32_t pad0;
	uint64_t hook_update_rva;
	uint64_t hook_view_rva;
	uint64_t active_cam_ptr;
	int32_t  auto_cam_idx;
	uint32_t enabled;
	uint32_t lock_base;
	int32_t  selected_slot;

	// Command mailbox written by tools/camera_tracer.py
	// 1=set_enabled, 2=set_slot, 3=set_offsets, 4=reset, 5=nudge_slot,
	// 6=stop_nudge, 7=set_lock_base, 8=recapture, 9=reload_rules
	uint32_t cmd_seq;
	uint32_t cmd_ack;
	uint32_t cmd_type;
	int32_t  cmd_arg_i;
	float    cmd_yaw_deg;
	float    cmd_pitch_deg;
	float    cmd_roll_deg;
	float    cmd_zoom_scale;
	float    cmd_zoom_offset;
	float    cmd_pan_x;
	float    cmd_pan_y;
	float    cmd_pan_z;
	uint32_t cmd_override_fov;
	float    cmd_fov_deg;

	// Mirror of current FreeCam offsets
	float    cur_yaw_deg;
	float    cur_pitch_deg;
	float    cur_roll_deg;
	float    cur_zoom_scale;
	float    cur_zoom_offset;
	float    cur_pan_x;
	float    cur_pan_y;
	float    cur_pan_z;
	uint32_t cur_override_fov;
	float    cur_fov_deg;
	float    cur_base_dist;

	// Active nudge state (for single-step camera identification)
	int32_t  nudge_slot;
	float    nudge_yaw_deg;
	float    nudge_zoom_scale;
	float    nudge_fov_add_deg;

	CamIpcSlot slots[16];
};
#pragma pack(pop)

using PFN_CameraUpdate = void (*)(KtglCamera *self, uint8_t force_view, uint8_t force_proj);
using PFN_CameraUpdateView = void (*)(KtglCamera *self);

static PFN_CameraUpdate g_orig_cam_update = nullptr;
static PFN_CameraUpdateView g_orig_cam_update_view = nullptr;
static uintptr_t g_exe_base = 0;
static uintptr_t g_exe_end = 0;
static uintptr_t g_text_start = 0;
static uintptr_t g_text_end = 0;
static bool g_hook_update_ok = false;
static bool g_hook_view_ok = false;
static bool g_inited = false;
static uintptr_t g_hook_update_rva = 0;
static uintptr_t g_hook_view_rva = 0;

struct CameraRecord
{
	KtglCamera *ptr = nullptr;
	uintptr_t caller_rva = 0;
	bool from_view_only = false;
	Vec3 eye = { 0, 0, 0 };
	Vec3 at = { 0, 0, 0 };
	Vec3 up = { 0, 1, 0 };
	float fov_y = 0.7f;
	float aspect = 1.7777f;
	float near_clip = 0.1f;
	float far_clip = 1000.0f;
	float roll = 0.0f;
	uint32_t flags = 0;
	uint64_t total_hits = 0;
	uint32_t window_hits = 0;
	uint32_t hits_per_sec = 0;
	ULONGLONG last_seen_ms = 0;
	ULONGLONG rate_ts_ms = 0;

	// Per-camera override & restore state (supports P1 + P2 sharing caller 0x307900a!)
	bool has_base = false;
	Vec3 base_eye = { 0, 0, 0 };
	Vec3 base_at = { 0, 0, 0 };
	Vec3 base_up = { 0, 1, 0 };
	float base_fov_y = 0.7f;
	float base_roll = 0.0f;
	bool has_last_written = false;
	Vec3 last_written_eye = { 0, 0, 0 };
	Vec3 last_written_at = { 0, 0, 0 };
	float last_written_fov_y = 0.7f;
	float last_written_roll = 0.0f;
	bool restore_pending = false;

	bool has_base_near = false;
	float base_near_clip = 0.1f;
	bool has_written_near = false;
	float last_written_near = 0.1f;
	bool near_restore_pending = false;
};

struct FreeCamOffsets
{
	float yaw_deg = 0.0f;
	float pitch_deg = 0.0f;
	float roll_deg = 0.0f;
	float zoom_scale = 1.0f;
	float zoom_offset = 0.0f;
	float pan_x = 0.0f;
	float pan_y = 0.0f;
	float pan_z = 0.0f;
	bool override_fov = false;
	float fov_deg = 38.0f;
};

struct UserPreset
{
	bool valid = false;
	FreeCamOffsets off;
};

static const int kMaxCamRecords = 16;
static const int kNumUserPresets = 4;

static CamIpcBlock g_ipc = {};
static std::mutex g_cam_mutex;
static CameraRecord g_cams[kMaxCamRecords];
static std::unordered_map<uint64_t, int> g_caller_roles; // caller_rva -> CamRole
static int g_selected_cam_slot = -1; // -1 = Auto (Main Perspective), -2 = Both/All Main
static bool g_target_all_main = true; // Move all active MAIN (e.g. 0x307900a Left+Right) cameras together when Auto
static KtglCamera *g_active_cam_ptr = nullptr;

static std::atomic<bool> g_enabled(false);
static std::atomic<bool> g_capture_input(true);
static bool g_lock_base = true;
static bool g_invert_y = true;
static bool g_mouse_numpad_only = true; // Conflict-free Mouse + Numpad (disables WASD/Q/E/Z/C/R by default)
static bool g_enable_gamepad = false;
static bool g_beep_enabled = true;
static std::atomic<bool> g_override_near_clip(false);
static float g_near_clip_value = 0.05f;
static bool g_quick_zoom_active = false;
static float g_quick_zoom_fov = 16.0f;

static float g_orbit_speed = 0.30f;      // deg per pixel
static float g_pan_speed = 1.25f;        // relative to dist/sec for keys
static float g_drag_pan_speed = 0.0025f; // units/px scaled by dist
static float g_zoom_step = 0.10f;        // multiplicative per wheel notch
static float g_roll_speed = 45.0f;       // deg/sec

static FreeCamOffsets g_off;
static UserPreset g_user_presets[kNumUserPresets];

// Captured baseline pose for anti-drift override & safe restore
static bool g_has_base = false;
static KtglCamera *g_last_overridden_cam = nullptr;
static Vec3 g_base_eye = { 0, 0, 0 };
static Vec3 g_base_at = { 0, 0, 0 };
static Vec3 g_base_up = { 0, 1, 0 };
static float g_base_fov_y = 0.7f;
static float g_base_roll = 0.0f;

static bool g_has_last_written = false;
static Vec3 g_last_written_eye = { 0, 0, 0 };
static Vec3 g_last_written_at = { 0, 0, 0 };
static float g_last_written_fov_y = 0.7f;
static float g_last_written_roll = 0.0f;
static bool g_restore_pending = false;
static bool g_has_any_restore = false;
static bool g_has_any_near_restore = false;

// Single-step nudge state (driven by camera_tracer.py)
static int g_nudge_slot = -1;
static float g_nudge_yaw_deg = 0.0f;
static float g_nudge_zoom_scale = 0.65f;
static float g_nudge_fov_add_deg = 0.0f;
static KtglCamera *g_nudge_cam_ptr = nullptr;
static bool g_nudge_has_base = false;
static Vec3 g_nudge_base_eye = { 0, 0, 0 };
static Vec3 g_nudge_base_at = { 0, 0, 0 };
static Vec3 g_nudge_base_up = { 0, 1, 0 };
static float g_nudge_base_fov_y = 0.7f;
static float g_nudge_base_roll = 0.0f;
static bool g_nudge_has_written = false;
static Vec3 g_nudge_written_eye = { 0, 0, 0 };
static bool g_nudge_restore_pending = false;

static std::atomic<int> g_pending_wheel(0);
static bool g_was_dragging_l = false;
static bool g_was_dragging_rm = false;
static POINT g_last_cursor = { 0, 0 };
static ULONGLONG g_last_tick_ms = 0;
static ULONGLONG g_last_ipc_publish_ms = 0;
static bool g_was_l3_down = false;
static char g_status_msg[128] = "";

// ============================================================================
// Menu / Select Screen Animation Pause & Pose/Action Changer (ModelDisplay @ 0x22E20B0)
// ============================================================================
using PFN_ModelDisplayUpdateSlot = uint64_t (*)(
	void *a1, void *a2, uint8_t *slot, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);
using PFN_MdSetMotion = void (*)(uint8_t *mgr, uint8_t slot_idx, uint32_t hash_130, uint32_t param_134);
using PFN_MdPlayTempMotion = void (*)(uint8_t *mgr, uint8_t slot_idx, uint32_t hash_138, uint32_t param_13c);
using PFN_KodbGetRowCount = uint32_t (*)(uint32_t table_id);
using PFN_KodbGetRowKey = uint32_t (*)(uint32_t table_id, int32_t row_idx);
using PFN_KodbLookupRow = int32_t (*)(uint8_t *kodb_map, uint32_t table_id, uint32_t row_key);
using PFN_KodbGetU32 = uint32_t (*)(uint8_t *kodb_map, uint32_t table_id, uint32_t col_id, int32_t row_idx);
using PFN_Obj58GetHash40 = uint32_t (*)(uint8_t *obj58);
using PFN_ResLookup = void *(*)(uint8_t *res_mgr, uint8_t *res_ctx, uint32_t hash, uint32_t flags);
using PFN_ResLoadReq = void *(*)(uint8_t *res_mgr, uint8_t *res_ctx, void *parent_obj, uint64_t *out_handle, uint32_t hash);
using PFN_ResHandleGetObj = uint8_t *(*)(void *h);
using PFN_ResHandleRelease = void (*)(void *h, uint8_t *res_ctx, uint8_t *res_mgr);
using PFN_DbLookup = void *(*)(void *res_mgr_db_map, uint32_t db_hash);
using PFN_DbGetTbl = void *(*)(void *obj_db, uint8_t *res_mgr);
using PFN_DbPin = uint32_t (*)(void *obj_db, uint8_t *res_mgr, void *pin_params_0x18);
using PFN_DbUnpin = void (*)(void *obj_db, uint8_t *res_mgr);
using PFN_ResBuild = uint8_t *(*)(
	uint8_t *res_mgr, uint8_t *res_ctx, void *obj_db, uint32_t hash_oid,
	void *out_extra_nullable, void *parent_nullable, void *params_0x18);
using PFN_ResLoadDeps = uint8_t (*)(uint8_t *res_obj, uint8_t *res_ctx, uint8_t *res_mgr, void *opt_node_nullable);
using PFN_BodyEval3012670 = uint8_t (*)(
	uint8_t *anim_obj, uint8_t *res_ctx, uint8_t *res_mgr,
	uint32_t seq_hash, float time_sec, void *arg6, void *arg7);
using PFN_PmSetAction = void (*)(int32_t action_id, uint8_t player_idx);
using PFN_PmGetCurAction = int32_t (*)(uint8_t player_idx);

static const uint32_t kDbCe1Motor          = 0x2082ad97u; // CE1CommonResource.motor.kidsobjdb (0xd186ceeb banks)
static const uint32_t kDbCe1MotorSingleton = 0x285cb0c3u; // CE1CommonResource.motor.kidssingletondb.kidsobjdb (0x11a85121 seqs)
static const uint32_t kTypeSeqPlayer       = 0x11a85121u;

static const uint32_t kMenuMotionTableId = 0xCFA03112u;
static const uint32_t kMenuMotionColMain = 0x3B155BCDu;
static const uint32_t kMenuMotionColSub  = 0x1153A5D1u;
static const char *kMotionDumpPath = "REDELBE/menu_motions.txt";
static const char *kMotionNamesPath = "REDELBE/motion_names.txt";
static const char *kMotionDbPath = "REDELBE/motion_db.txt";
static const char *kMoveCombosPath = "REDELBE/move_combos.txt";
static const char *kMotionResMgrPath = "REDELBE/motion_res_mgr.txt";
static const char *kAnimDiagPath = "REDELBE/anim_diag.txt";
static const char *kPmTracePath = "REDELBE/photomode_trace.txt";

static PFN_ModelDisplayUpdateSlot g_orig_model_display_update_slot = nullptr;
static PFN_Obj58GetHash40         g_orig_obj58_get_hash40 = nullptr;
static PFN_BodyEval3012670        g_orig_body_eval_3012670 = nullptr;
static PFN_PmSetAction            g_orig_pm_set_action = nullptr;
static PFN_PmGetCurAction         g_fn_pm_get_cur_action = nullptr;
static PFN_MdSetMotion            g_fn_md_set_motion = nullptr;
static PFN_MdPlayTempMotion       g_fn_md_play_temp_motion = nullptr;
static PFN_KodbGetRowCount        g_fn_kodb_row_count = nullptr;
static PFN_KodbGetRowKey          g_fn_kodb_row_key = nullptr;
static PFN_KodbLookupRow          g_fn_kodb_lookup_row = nullptr;
static PFN_KodbGetU32             g_fn_kodb_get_u32 = nullptr;
static PFN_ResLookup              g_fn_res_lookup = nullptr;
static PFN_ResLoadReq             g_fn_res_load_req = nullptr;
static PFN_ResHandleGetObj        g_fn_res_get_obj = nullptr;
static PFN_ResHandleRelease       g_fn_res_release = nullptr;
static PFN_DbLookup               g_fn_db_lookup = nullptr;
static PFN_DbGetTbl               g_fn_db_get_tbl = nullptr;
static PFN_DbPin                  g_fn_db_pin = nullptr;
static PFN_DbUnpin                g_fn_db_unpin = nullptr;
static PFN_ResBuild               g_fn_res_build = nullptr;
static PFN_ResLoadDeps            g_fn_res_load_deps = nullptr;

static uintptr_t g_hook_anim_rva = 0;
static uintptr_t g_hook_obj58_rva = 0;
static uintptr_t g_hook_body_eval_rva = 0;
static uintptr_t g_hook_pm_set_rva = 0;
static bool g_hook_anim_ok = false;
static bool g_hook_obj58_ok = false;
static bool g_hook_body_eval_ok = false;
static bool g_hook_pm_set_ok = false;
static bool g_pm_get_cur_ok = false;
static bool g_res_load_api_ok = false;
static bool g_res_build_api_ok = false;
static bool g_md_motion_api_ok = false;
static bool g_kodb_motion_api_ok = false;
static uint8_t **g_pp_model_display_mgr = nullptr;
static uint8_t **g_pp_kodb_root = nullptr;

static std::atomic<bool> g_anim_pause_enabled(false);
static std::atomic<int>  g_anim_pause_target(0); // 0=Both, 1=P1/Main, 2=P2
static std::atomic<bool> g_anim_cmd_pending(false);
static std::atomic<bool> g_anim_override_active(false);
static std::atomic<bool> g_anim_diag_probe(false);
static std::atomic<bool> g_anim_force_body_eval(false);
static std::atomic<uint8_t *> g_anim_singleton_db_missing_mgr(nullptr);
static uint8_t *g_anim_built_banks_mgr = nullptr;
static std::vector<uint32_t> g_anim_built_banks; // accessed on game thread inside ModelDisplayUpdateSlot_Patched
static std::atomic<uint32_t> g_anim_diag_body_hits(0);
static std::atomic<uint32_t> g_anim_diag_face_hits(0);
static std::atomic<uint32_t> g_anim_diag_body_last_ret(0);
static std::atomic<uint32_t> g_anim_diag_face_last_ret(0);
static std::atomic<uint32_t> g_anim_diag_eval_calls(0);
static std::atomic<uint32_t> g_anim_diag_eval_hash(0);
static std::atomic<uint32_t> g_anim_diag_eval_prev78(0);
static std::atomic<uint32_t> g_anim_diag_eval_post78(0);
static std::atomic<float>    g_anim_diag_eval_time(0.0f);
static std::atomic<int>      g_anim_diag_eval_ret(-1);
static std::atomic<uint32_t> g_anim_diag_last_g1a(0);
static std::atomic<int>      g_anim_diag_last_seq_ready(-1);
static std::atomic<float>    g_anim_diag_last_seq_dur(-1.0f);
static std::atomic<uint32_t> g_anim_diag_last_child_type(0);
static std::atomic<uint32_t> g_anim_diag_last_type_id(0);
static std::atomic<uint32_t> g_anim_diag_last_robj_flags(0);
static std::atomic<uint64_t> g_anim_diag_last_robj18(0);
static std::atomic<uint64_t> g_anim_diag_last_robj20(0);
static std::atomic<int>      g_anim_diag_last_db_s_ok(-1);
static std::atomic<int>      g_anim_diag_last_db_m_ok(-1);
static std::atomic<int>      g_anim_diag_last_tbl_ok(-1);
static std::atomic<int>      g_anim_diag_last_build_path(0); // 0=none, 1=existing_deps, 2=singleton_db, 3=motor_bank
static std::atomic<uint64_t> g_anim_diag_last_build_obj(0);
static std::atomic<int>      g_anim_diag_last_deps_ret(-1);
static std::atomic<uint32_t> g_anim_diag_last_bank_oid(0);
static std::atomic<bool>     g_pm_trace_log_file(true);
static int g_pm_player_sel = 0; // 0=P1, 1=P2
static int g_pm_manual_aid = 0;
static int g_pm_last_aid[2] = { -1, -1 };
static int g_pm_last_cur[2] = { -1, -1 };
static int g_pm_step_mode_aid = 0;

struct PmTraceEvent
{
	ULONGLONG ms = 0;
	uint8_t   player = 0;
	int32_t   action_id = 0;
	int32_t   cur_idx = -1;
	uint32_t  oid = 0;
	uint32_t  g1a = 0;
	char      name[64] = {};
};
static constexpr int kPmTraceMax = 16;
static PmTraceEvent g_pm_trace[kPmTraceMax];
static int g_pm_trace_count = 0;
static int g_pm_trace_head = 0;
static std::mutex g_anim_mutex;

static thread_local uint8_t *t_body_obj58 = nullptr;
static thread_local uint8_t *t_face_obj58 = nullptr;
static thread_local uint32_t t_override_body_seq = 0;
static thread_local uint32_t t_override_face_seq = 0;

struct MotionEntry
{
	uint32_t hash = 0;
	uint32_t sub = 0;
	uint32_t row_key = 0;
	int32_t  action_id = -1;
	char     kind = '?'; // 'B'=Body, 'F'=Face, 'N'=None, '?'=Unknown
	bool     collides = false;
	bool     in_slot_tree = false;
	bool     in_kodb = false;
	bool     in_obj58 = false;
	std::string label;
};

struct MotionMeta
{
	int32_t     action_id = -1;
	char        kind = '?';
	bool        collides = false;
	bool        has_cam = false;
	uint32_t    g1a_hash = 0;
	std::string name;
};

struct AnimMotionCmd
{
	bool     pending = false;
	bool     is_temp = false;
	bool     clear_temp = false;
	bool     scan_only = false;
	bool     set_body_ovr = false;
	bool     set_face_ovr = false;
	bool     clear_body_ovr = false;
	bool     clear_face_ovr = false;
	bool     start_combo = false;
	bool     restart_combo = false;
	bool     clear_combo = false;
	int      combo_idx = -1;
	int      combo_step_mode = 0;
	bool     combo_loop = true;
	uint32_t hash = 0;
	uint32_t param = 0;
};

struct ComboStep
{
	uint32_t    hash = 0;
	uint16_t    frames = 0;
	std::string name;
};

struct MoveCombo
{
	std::string            char_code;
	int                    cat_id = 0;
	std::string            cat_name;
	std::string            cmd;
	std::string            ac_name;
	std::vector<ComboStep> steps;
	uint32_t               total_frames = 0;
	std::string            search_low;
};

struct AnimPauseSlotState
{
	uint8_t *slot_ptr = nullptr;
	uint8_t *body_mp = nullptr;
	uint8_t *res_mgr = nullptr;
	void    *seq_vtable = nullptr;
	uint32_t action_id = 0;
	uint32_t sub_id = 0;
	uint32_t temp_id = 0;
	uint32_t temp_sub_id = 0;
	int32_t  action_num = -1; // slot+0x140 (resolved ActionID from SequentialPlayer)
	int32_t  obj58_cur_idx = -1;
	uint32_t obj58_count = 0;
	uint32_t orig_action_id = 0;
	uint32_t orig_sub_id = 0;
	bool     has_orig_action = false;
	bool     frozen_valid = false;
	float    frozen_body_time = 0.0f;
	float    step_delta = 0.0f;
	bool     recapture_req = false;
	bool     scan_req = true;

	// Independent Body / Face SequentialPlayer overrides (hooked at 0x2D59580)
	uint32_t ovr_body_seq = 0;
	uint32_t ovr_face_seq = 0;
	uint32_t pend_body_seq = 0;
	uint32_t pend_face_seq = 0;
	int      pend_body_frames = 0;
	int      pend_face_frames = 0;
	bool     body_load_issued = false;
	bool     face_load_issued = false;
	bool     body_deps_retry = false;
	bool     face_deps_retry = false;

	// Photo Mode combo sequencer state
	bool                  combo_active = false;
	int                   combo_idx = -1;
	int                   combo_step = 0;
	int                   combo_step_mode = 0; // 0=All steps, 1..N=single step (1-based)
	bool                  combo_loop = true;
	bool                  combo_hold_end = false;
	bool                  combo_wait_load = false;
	bool                  combo_need_rewind = false;
	float                 combo_prev_bt = -1.0f;
	float                 combo_accum_bt = 0.0f;
	ULONGLONG             combo_last_ms = 0;
	int                   combo_preloaded_idx = -1;
	std::vector<uint32_t> combo_steps_seq;
	std::vector<uint16_t> combo_steps_frames;
	std::vector<std::string> combo_steps_names;

	// Universal playback speed (shared across Poses, Combos, Face, Moves, All, and Slot!)
	float                 anim_speed = 1.0f;
	float                 ovr_body_dur_sec = 0.0f;
	bool                  speed_init = false;
	float                 speed_accum_bt = 0.0f;
	float                 speed_prev_bt = -1.0f;
	uint32_t              speed_track_seq = 0;
	uint32_t              speed_track_act = 0;
	uint8_t              *speed_track_mp = nullptr;
	ULONGLONG             speed_last_ms = 0;

	// Res-tree scan diagnostics
	int      tree_visited = 0;
	int      tree_max_depth = 0;
	int      tree_skipped_cnt = 0;
	int      tree_skipped_read = 0;
	int      tree_skipped_val = 0;

	// Live telemetry for UI readout (mp+0x28 is FPS, e.g. 60; clip frames can exceed 60!)
	float    cur_body_time = 0.0f;
	float    cur_body_fps = 60.0f;
	float    observed_max_frame = 120.0f;
	ULONGLONG last_seen_ms = 0;

	// Discovered motions for this slot
	std::vector<MotionEntry> motions;
	uint32_t loaded_motion_count = 0;
	uint32_t kodb_motion_count = 0;
	int      selected_motion_idx = -1;
	AnimMotionCmd cmd;
};

struct LibraryMotion
{
	uint32_t    hash = 0;
	uint32_t    g1a_hash = 0;
	int32_t     action_id = -1;
	char        kind = '?';
	int         cat = 2; // 0=Pose (aid>=7000, non-facial), 1=Face, 2=Move
	int         sort_rank = 100;
	bool        is_chrsel1 = false;
	bool        is_chrsel2 = false;
	bool        is_dup_g1a = false;
	bool        collides = false;
	bool        has_cam = false;
	char        hash_hex[10] = {};
	std::string char_code;
	std::string name;
	std::string name_low;
};

static AnimPauseSlotState g_anim_slots[2];
static std::unordered_map<uint32_t, std::string> g_motion_names;
static std::unordered_map<uint32_t, MotionMeta> g_motion_meta;
static std::unordered_map<uint32_t, uint32_t> g_g1a_to_seq;
static std::vector<LibraryMotion> g_motion_library;
static std::vector<MoveCombo> g_move_combos;
static std::vector<std::string> g_motion_chars;
static bool g_motion_names_loaded = false;
static bool g_motion_db_loaded = false;
static bool g_move_combos_loaded = false;
static int  g_anim_ui_slot = 0;
static int  g_anim_apply_mode = 0;  // When pause target=Both & both slots active: 0=P1/Main, 1=P2, 2=Both
static int  g_anim_play_mode = 0;   // 0=Loop (SetMotion), 1=Temp/Override (PlayTemp)
static int  g_anim_filter_mode = 3; // 0=All (Slot), 1=Loaded, 2=Menu Table, 3=Library
static int  g_anim_cat_filter = 0;  // 0=Poses, 1=Face, 2=Moves, 3=All, 4=Combos
static bool g_anim_unique_only = true;
static int  g_anim_char_idx = 0;    // 0=ALL, 1..N=prefix in g_motion_chars
static int  g_anim_lib_sel = -1;
static int  g_anim_combo_group = 0; // index into kComboGroups
static int  g_anim_combo_sel = -1;
static int  g_anim_combo_step_mode = 0; // 0=All, 1..N=single step
static bool g_anim_combo_loop = true;
static char g_anim_char_filter[32] = "";
static char g_anim_search_buf[48] = "";
static bool g_anim_lib_cache_valid = false;
static int  g_anim_lib_cache_char = -1;
static int  g_anim_lib_cache_cat = -1;
static bool g_anim_lib_cache_uniq = true;
static std::string g_anim_lib_cache_search;
static std::vector<int> g_anim_lib_filtered;
static size_t g_anim_lib_total_match = 0;
static bool g_anim_combo_cache_valid = false;
static int  g_anim_combo_cache_char = -1;
static int  g_anim_combo_cache_group = -1;
static std::string g_anim_combo_cache_search;
static std::vector<int> g_anim_combo_filtered;
static std::vector<int> g_anim_slot_filtered;
static char g_anim_hash_buf[24] = "";
static char g_anim_sub_buf[24] = "0x0";
static char g_anim_motion_status[160] = "";
static uint8_t *g_saved_res_mgr[2] = { nullptr, nullptr };

static const char *const kComboGroups[] = { "All", "Strikes", "Back", "Throws", "Holds", "Ground", "Special", "Stance", "Fatal" };
static constexpr int kComboGroupCount = (int)(sizeof(kComboGroups) / sizeof(kComboGroups[0]));
static const float kComboSpeeds[] = { 0.25f, 0.5f, 1.0f, 2.0f };

// ============================================================================
// Spectator / WatchCamera Extender (WatchCamera::Update @ 0x3A1D820)
// ============================================================================
using PFN_WatchCameraUpdate = void (*)(uint8_t *watch_cam, void *battle_state, void *cam_matrix);
using PFN_WatchCamClampCamFloor = void (*)(uint8_t *watch_cam, void *a2, uint32_t a3, uint32_t a4, float a5);
using PFN_PhotoModeClampFloor = void (*)(uint8_t *watch_cam, float a2, uint32_t a3, uint32_t a4, float a5);
using PFN_WatchCamClampTargetFloor = void (*)(uint8_t *watch_cam, void *a2);
using PFN_WatchCamClampWall = void (*)(uint8_t *watch_cam);
using PFN_WatchCamExpandBounds = void (*)(uint8_t player_idx, void *mat, float *min_x, float *max_x, float *min_y, float *max_y);
using PFN_WatchCamBodySphere = float (*)(uint8_t player_idx, float dist, const float *eye, const float *at, float blend);
using PFN_FloorRay = float (*)(const float *pos, float ray_len, float up_off);

static PFN_WatchCameraUpdate        g_orig_watch_update = nullptr;
static PFN_WatchCamClampCamFloor    g_orig_watch_clamp_cam_floor = nullptr;
static PFN_PhotoModeClampFloor      g_orig_pm_clamp_floor = nullptr;
static PFN_WatchCamClampTargetFloor g_orig_watch_clamp_target_floor = nullptr;
static PFN_WatchCamClampWall        g_orig_watch_clamp_wall_free = nullptr;
static PFN_WatchCamClampWall        g_orig_watch_clamp_wall_locked = nullptr;
static PFN_WatchCamBodySphere       g_orig_body_sphere_28 = nullptr; // 0x3A1CE30 (cfg+0x28)
static PFN_WatchCamBodySphere       g_orig_body_sphere_20 = nullptr; // 0x3A17C70 (cfg+0x20)
static PFN_WatchCamExpandBounds     g_orig_watch_expand_bounds = nullptr;
static PFN_FloorRay                 g_orig_floor_ray = nullptr;

static bool g_hook_watch_update_ok = false;
static bool g_hook_watch_floor_ok = false;
static bool g_hook_watch_pm_floor_ok = false;
static bool g_hook_watch_target_floor_ok = false;
static bool g_hook_watch_wall_free_ok = false;
static bool g_hook_watch_wall_locked_ok = false;
static bool g_hook_body_sphere_28_ok = false;
static bool g_hook_body_sphere_20_ok = false;
static bool g_hook_watch_bounds_ok = false;
static bool g_hook_battle_floor_ok = false;
static uintptr_t g_hook_watch_update_rva = 0;
static uintptr_t g_battle_floor_rets[4] = {};
static int g_battle_floor_ret_count = 0;
static std::atomic<ULONGLONG> g_battle_floor_last_ms(0);

static std::atomic<uint32_t> g_hit_wfree(0);
static std::atomic<uint32_t> g_hit_wlock(0);
static std::atomic<uint32_t> g_hit_bs28(0);
static std::atomic<uint32_t> g_hit_bs20(0);
static std::atomic<uint32_t> g_hit_wfloor(0);
static std::atomic<uint32_t> g_hit_pmfloor(0);

static uint8_t **g_pp_watch_cfg_root = nullptr;
static uint8_t **g_pp_photomode_mgr = nullptr;
static uint8_t **g_pp_watch_skip_flag = nullptr;
static uint8_t **g_pp_watch_mode_byte = nullptr;

static std::atomic<bool> g_spec_ext_enabled(false); // OFF by default (enable only when needed)
static std::atomic<bool> g_watch_modified_atomic(false);
static std::atomic<bool> g_spec_auto_yield(true);
static std::atomic<bool> g_spec_extend_photomode(false);
static std::atomic<bool> g_spec_mouse_numpad(true);
static std::atomic<bool> g_spec_unlock_zoom(true);
static std::atomic<bool> g_spec_unlock_pan(true);
static std::atomic<bool> g_spec_unlock_walls(true);
static std::atomic<bool> g_spec_unlock_floor(true);
static std::atomic<bool> g_spec_unlock_battle_floor(false);
static std::atomic<bool> g_spec_unlock_pitch(true);
static std::atomic<bool> g_spec_unlock_fov(true);

static bool  g_spec_was_drag_l = false;
static bool  g_spec_was_drag_rm = false;
static POINT g_spec_last_cursor = { 0, 0 };

static float g_spec_move_speed_mult = 1.0f;
static float g_spec_zoom_speed_mult = 1.0f;
static float g_spec_orbit_speed_mult = 1.0f;
static float g_spec_fov_speed_mult = 1.0f;
static float g_spec_locked_dist_mult = 1.0f;
static bool  g_spec_override_roll_smooth = false;
static float g_spec_roll_smooth = 0.25f;

// Editable unlock limits (applied when corresponding Unlock checkbox is ON)
static float g_spec_zoom_off_min = -999.0f;      // +0x34 (vanilla -200)
static float g_spec_zoom_off_max = 999.0f;       // +0x38 (vanilla +300)
static float g_spec_dist_min = 0.05f;            // +0x3C (vanilla 160)
static float g_spec_dist_max = 999.0f;           // +0x40 (vanilla 900)
static std::atomic<float> g_spec_pan_bound_limit(9999.0f); // +0x08 & ExpandBounds (vanilla 100)
static float g_spec_pan_margin = 0.0f;           // +0x04 (vanilla 5)
static float g_spec_pitch_min_deg = -89.5f;      // +0x4C (vanilla -60)
static float g_spec_pitch_max_deg = 89.5f;       // +0x50 (vanilla +60)
static float g_spec_fov_delta_min_deg = -120.0f; // +0x58 (vanilla -30)
static float g_spec_fov_delta_max_deg = 120.0f;  // +0x5C (vanilla 0)
static float g_spec_fov_min_deg = 2.0f;          // +0x60 (vanilla 10)

static constexpr size_t kWatchTuningFloats = 0x78 / sizeof(float); // 30 floats (+0x00..+0x74)
static float *g_watch_tuning_ptr = nullptr;
static float  g_watch_orig_tuning[kWatchTuningFloats] = {};
static float  g_watch_cur_tuning[kWatchTuningFloats] = {};
static bool   g_watch_extra_override[kWatchTuningFloats] = {};
static float  g_watch_extra_val[kWatchTuningFloats] = {};
static bool   g_watch_has_orig = false;
static bool   g_watch_modified = false;
static std::mutex g_watch_mutex;

static std::atomic<ULONGLONG> g_watch_update_last_ms(0);
static std::atomic<ULONGLONG> g_watch_clamp_last_ms(0);
static std::atomic<ULONGLONG> g_watch_spec_active_ms(0);
static std::atomic<ULONGLONG> g_watch_pm_active_ms(0);
static std::atomic<int>       g_watch_last_mode(0);
static std::atomic<uint8_t>   g_watch_last_paused(0);
static std::atomic<float>     g_watch_last_fov_deg(0.0f);
static std::atomic<float>     g_watch_last_dfov_deg(0.0f);
static std::atomic<float>     g_watch_last_zoom_off(0.0f);
static std::atomic<float>     g_watch_last_roll_deg(0.0f);
static std::atomic<float>     g_watch_last_roll_tgt_deg(0.0f);
static std::atomic<float>     g_watch_last_blend(0.0f);
static std::atomic<int>       g_watch_last_level94(10);
static std::atomic<uint8_t>   g_watch_last_target_a0(0xFF);
static std::atomic<float>     g_watch_last_pan_x(0.0f);
static std::atomic<float>     g_watch_last_pan_y(0.0f);
static std::atomic<float>     g_watch_last_yaw_deg(0.0f);
static std::atomic<float>     g_watch_last_pitch_deg(0.0f);
static std::atomic<float>     g_watch_last_eye_x(0.0f);
static std::atomic<float>     g_watch_last_eye_y(0.0f);
static std::atomic<float>     g_watch_last_eye_z(0.0f);
static std::atomic<float>     g_watch_last_at_x(0.0f);
static std::atomic<float>     g_watch_last_at_y(0.0f);
static std::atomic<float>     g_watch_last_at_z(0.0f);
static std::atomic<ULONGLONG> g_anim_last_ui_sample_ms[2];

// Queued one-shot writes to WatchCamera pose fields (applied safely on game thread)
enum WatchCmdBit : uint32_t
{
	WCMD_MODE       = 1u << 0,
	WCMD_PAN_X      = 1u << 1,
	WCMD_PAN_Y      = 1u << 2,
	WCMD_YAW        = 1u << 3,
	WCMD_PITCH      = 1u << 4,
	WCMD_ZOOM       = 1u << 5,
	WCMD_DFOV       = 1u << 6,
	WCMD_ROLL       = 1u << 7,
	WCMD_ROLL_TGT   = 1u << 8,
	WCMD_BLEND      = 1u << 9,
	WCMD_LEVEL94    = 1u << 10,
	WCMD_TARGET_A0  = 1u << 11,
	WCMD_PAUSED     = 1u << 12,
	WCMD_ABS_FOV    = 1u << 13,
};
static uint32_t g_watch_cmd_mask = 0;
static int      g_watch_cmd_mode = 0;
static float    g_watch_cmd_pan_x = 0.0f;
static float    g_watch_cmd_pan_y = 0.0f;
static float    g_watch_cmd_yaw_deg = 0.0f;
static float    g_watch_cmd_pitch_deg = 0.0f;
static float    g_watch_cmd_zoom_off = 0.0f;
static float    g_watch_cmd_dfov_deg = 0.0f;
static float    g_watch_cmd_abs_fov_deg = 0.0f;
static float    g_watch_cmd_roll_deg = 0.0f;
static float    g_watch_cmd_roll_tgt_deg = 0.0f;
static float    g_watch_cmd_blend = 0.0f;
static int      g_watch_cmd_level94 = 10;
static uint8_t  g_watch_cmd_target_a0 = 0xFF;
static uint8_t  g_watch_cmd_paused = 0;

// Additive deltas from Spectator / Photo Mode Mouse + Numpad control
static bool     g_watch_has_deltas = false;
static float    g_watch_d_yaw_rad = 0.0f;
static float    g_watch_d_pitch_rad = 0.0f;
static float    g_watch_d_roll_rad = 0.0f;
static float    g_watch_d_zoom = 0.0f;
static float    g_watch_d_px = 0.0f;
static float    g_watch_d_py = 0.0f;
static float    g_watch_d_dfov_rad = 0.0f;

// Persistent roll lock (prevents WatchCamera from decaying +0x6C / +0x44 back to 0)
static bool     g_watch_roll_lock = false;
static float    g_watch_roll_lock_rad = 0.0f;

// Stage (Free Fly) detached camera mode (no tether to P1 / P2)
static std::atomic<bool> g_watch_stage_free(false);
static bool     g_stage_cam_init = false;
static bool     g_stage_has_orig = false;
static bool     g_stage_reset_req = false;
static Vec3     g_stage_eye = { 0.0f, 120.0f, 400.0f };
static float    g_stage_yaw_deg = 180.0f;
static float    g_stage_pitch_deg = 0.0f;
static float    g_stage_roll_deg = 0.0f;
static float    g_stage_fov_deg = 40.0f;
static Vec3     g_stage_orig_eye = { 0.0f, 120.0f, 400.0f };
static float    g_stage_orig_yaw_deg = 180.0f;
static float    g_stage_orig_pitch_deg = 0.0f;
static float    g_stage_orig_roll_deg = 0.0f;
static float    g_stage_orig_fov_deg = 40.0f;

static thread_local bool t_in_watch_update = false;
static thread_local bool t_watch_is_photomode = false;

// Small thread-local region cache to avoid calling VirtualQuery every frame.
struct CachedMemRegion
{
	uintptr_t base;
	uintptr_t end;
	bool      writable;
	ULONGLONG ts_ms;
};
static constexpr size_t kMemCacheSize = 16;
static thread_local CachedMemRegion t_mem_cache[kMemCacheSize] = {};
static thread_local size_t t_mem_cache_next = 0;

static bool CheckRangeCached(const void *ptr, size_t size, bool need_write)
{
	if (!ptr || size == 0)
		return false;
	uintptr_t start = (uintptr_t)ptr;
	if (start < 0x10000 || start >= 0x00007FFFFFFFFFFFULL || start + size < start || start + size > 0x00007FFFFFFFFFFFULL)
		return false;
	uintptr_t end = start + size;
	ULONGLONG now_ms = GetTickCount64();

	for (size_t i = 0; i < kMemCacheSize; i++)
	{
		const CachedMemRegion &r = t_mem_cache[i];
		if (r.base != 0 && start >= r.base && end <= r.end && (!need_write || r.writable) && (now_ms - r.ts_ms) <= 1000)
			return true;
	}

	uintptr_t cur = start;
	while (cur < end)
	{
		MEMORY_BASIC_INFORMATION mbi{};
		if (VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi)) == 0)
			return false;
		if (mbi.State != MEM_COMMIT)
			return false;
		DWORD prot = mbi.Protect & 0xFF;
		if (mbi.Protect & PAGE_GUARD)
			return false;
		bool writable = (prot == PAGE_READWRITE || prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY);
		bool readable = (writable || prot == PAGE_READONLY || prot == PAGE_EXECUTE_READ);
		if (need_write ? !writable : !readable)
			return false;
		uintptr_t rbase = (uintptr_t)mbi.BaseAddress;
		uintptr_t rend = rbase + mbi.RegionSize;
		if (rend <= cur)
			return false;
		t_mem_cache[t_mem_cache_next] = { rbase, rend, writable, now_ms };
		t_mem_cache_next = (t_mem_cache_next + 1) % kMemCacheSize;
		cur = rend;
	}
	return true;
}

static inline bool IsReadableRange(const void *ptr, size_t size)
{
	return CheckRangeCached(ptr, size, false);
}

static inline bool IsWritableRange(const void *ptr, size_t size)
{
	return CheckRangeCached(ptr, size, true);
}

static uint8_t *DecodeRipTarget(uint8_t *ins, size_t disp_off, size_t ins_len)
{
	if (!ins || !IsReadableRange(ins + disp_off, 4))
		return nullptr;
	int32_t disp = 0;
	memcpy(&disp, ins + disp_off, 4);
	return ins + ins_len + (ptrdiff_t)disp;
}

static uint8_t *DecodeRelCallTarget(uint8_t *call_ins)
{
	if (!call_ins || !IsReadableRange(call_ins, 5) || call_ins[0] != 0xE8)
		return nullptr;
	int32_t rel = 0;
	memcpy(&rel, call_ins + 1, 4);
	return call_ins + 5 + (ptrdiff_t)rel;
}

static uint8_t *GetMotionPlayerFromSlotEntry(uint8_t *slot, size_t entry_off)
{
	if (!slot || !IsReadableRange(slot + entry_off, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *entry = *(uint8_t **)(slot + entry_off);
	if (!entry || !IsReadableRange(entry + 0x60, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *mp = *(uint8_t **)(entry + 0x60);
	if (!mp || !IsReadableRange(mp + 0x24, 8))
		return nullptr;
	return mp;
}

static bool ReadMpTimeDur(uint8_t *mp, float &out_t, float &out_fps)
{
	if (!mp || !IsReadableRange(mp + 0x24, 8))
		return false;
	float t = *(const float *)(mp + 0x24);
	float fps = *(const float *)(mp + 0x28);
	if (!isfinite(t) || !isfinite(fps) || fps < 0.0f || fps > 10000.0f)
		return false;
	if (t < -10.0f || t > 1000000.0f)
		return false;
	out_t = t;
	out_fps = fps;
	return true;
}

static void WriteMpTime(uint8_t *mp, float t)
{
	if (!mp || !isfinite(t) || !IsWritableRange(mp + 0x24, 4))
		return;
	if (*(const float *)(mp + 0x24) != t)
		*(float *)(mp + 0x24) = t;
}

static inline float ClampMpFrame(float t)
{
	if (!isfinite(t) || t < 0.0f) return 0.0f;
	if (t > 100000.0f) return 100000.0f;
	return t;
}

static void SaveResMgrPointersLocked()
{
	if (g_saved_res_mgr[0] == g_anim_slots[0].res_mgr && g_saved_res_mgr[1] == g_anim_slots[1].res_mgr)
		return;
	g_saved_res_mgr[0] = g_anim_slots[0].res_mgr;
	g_saved_res_mgr[1] = g_anim_slots[1].res_mgr;
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kMotionResMgrPath, "wb");
	if (!fp)
		return;
	fprintf(fp, "slot0=0x%llx\n", (unsigned long long)(uintptr_t)g_saved_res_mgr[0]);
	fprintf(fp, "slot1=0x%llx\n", (unsigned long long)(uintptr_t)g_saved_res_mgr[1]);
	fclose(fp);
}

static int ComputeLibrarySortRank(const LibraryMotion &lm)
{
	if (lm.cat == 0)
	{
		if (lm.is_chrsel1 || lm.name_low.find("07000_chrsel") != std::string::npos) return 0;
		if (lm.is_chrsel2 || lm.name_low.find("07001_chrsel") != std::string::npos) return 1;
		if (lm.name_low.find("07010_ent") != std::string::npos || lm.name_low.find("_ent") != std::string::npos) return 10;
		if (lm.name_low.find("07020_win") != std::string::npos || lm.name_low.find("_win") != std::string::npos) return 20;
		if (lm.name_low.find("07030_lose") != std::string::npos || lm.name_low.find("_lose") != std::string::npos) return 30;
		if (lm.name_low.find("menu_stand") != std::string::npos) return 40;
		return 100;
	}
	if (lm.cat == 1)
	{
		if (lm.name_low.find("000_default") != std::string::npos) return 0;
		if (lm.name_low.find("7000_chrsel") != std::string::npos) return 1;
		if (lm.name_low.find("7001_chrsel") != std::string::npos) return 2;
		if (lm.name_low.find("_160_") != std::string::npos || lm.name_low.find("_161_") != std::string::npos ||
			lm.name_low.find("_162_") != std::string::npos || lm.name_low.find("_163_") != std::string::npos ||
			lm.name_low.find("_eye_up") != std::string::npos || lm.name_low.find("_eye_down") != std::string::npos ||
			lm.name_low.find("_eye_left") != std::string::npos || lm.name_low.find("_eye_right") != std::string::npos)
			return 10;
		if (lm.name_low.find("170_eye_wink") != std::string::npos || lm.name_low.find("_wink") != std::string::npos) return 15;
		return 100;
	}
	return 100;
}

static void ClearSlotComboLocked(AnimPauseSlotState &st)
{
	st.combo_active = false;
	st.combo_idx = -1;
	st.combo_step = 0;
	st.combo_hold_end = false;
	st.combo_wait_load = false;
	st.combo_need_rewind = false;
	st.combo_prev_bt = -1.0f;
	st.combo_accum_bt = 0.0f;
	st.combo_preloaded_idx = -1;
	st.combo_steps_seq.clear();
	st.combo_steps_frames.clear();
	st.combo_steps_names.clear();
}

static void LoadMoveCombosLocked(std::unordered_map<std::string, bool> &char_seen)
{
	g_move_combos.clear();
	g_anim_combo_filtered.clear();
	g_anim_combo_cache_valid = false;
	g_anim_combo_sel = -1;
	g_move_combos_loaded = false;

	FILE *cf = fopen(kMoveCombosPath, "rb");
	if (!cf)
		return;
	g_move_combos.reserve(4100);
	char line[1024];
	while (fgets(line, sizeof(line), cf))
	{
		std::string t(line);
		while (!t.empty() && (t.back() == '\r' || t.back() == '\n'))
			t.pop_back();
		if (t.empty() || t[0] == '#')
			continue;
		// Columns: Char\tCatID\tCatName\tCmd\tAcName\tSteps(seq_hex:frames:name|...)
		std::string cols[6];
		int nc = 0;
		size_t pos = 0;
		while (nc < 6)
		{
			size_t tab = t.find('\t', pos);
			if (tab == std::string::npos)
			{
				cols[nc++] = t.substr(pos);
				break;
			}
			cols[nc++] = t.substr(pos, tab - pos);
			pos = tab + 1;
		}
		if (nc < 6 || cols[5].empty())
			continue;
		MoveCombo mc;
		mc.char_code = cols[0];
		for (char &ch : mc.char_code) ch = (char)toupper((unsigned char)ch);
		mc.cat_id = (int)strtol(cols[1].c_str(), nullptr, 10);
		mc.cat_name = cols[2];
		mc.cmd = cols[3];
		mc.ac_name = cols[4];

		size_t spos = 0;
		while (spos < cols[5].size())
		{
			size_t bar = cols[5].find('|', spos);
			std::string tok = (bar == std::string::npos) ? cols[5].substr(spos) : cols[5].substr(spos, bar - spos);
			spos = (bar == std::string::npos) ? cols[5].size() : (bar + 1);
			if (tok.empty()) continue;
			size_t c1 = tok.find(':');
			size_t c2 = (c1 == std::string::npos) ? std::string::npos : tok.find(':', c1 + 1);
			if (c1 == std::string::npos) continue;
			ComboStep cs;
			cs.hash = (uint32_t)strtoul(tok.substr(0, c1).c_str(), nullptr, 16);
			if (cs.hash == 0) continue;
			if (c2 != std::string::npos)
			{
				cs.frames = (uint16_t)strtoul(tok.substr(c1 + 1, c2 - c1 - 1).c_str(), nullptr, 10);
				cs.name = tok.substr(c2 + 1);
			}
			else
			{
				cs.frames = (uint16_t)strtoul(tok.substr(c1 + 1).c_str(), nullptr, 10);
			}
			mc.total_frames += cs.frames;
			mc.steps.push_back(std::move(cs));
		}
		if (mc.steps.empty())
			continue;
		if (mc.char_code.size() == 3 && !char_seen[mc.char_code])
		{
			char_seen[mc.char_code] = true;
			g_motion_chars.push_back(mc.char_code);
		}
		mc.search_low = mc.cmd + " " + mc.ac_name + " " + mc.cat_name;
		for (const ComboStep &cs : mc.steps)
		{
			mc.search_low += " ";
			mc.search_low += cs.name;
		}
		for (char &ch : mc.search_low) ch = (char)tolower((unsigned char)ch);
		g_move_combos.push_back(std::move(mc));
	}
	fclose(cf);
	g_move_combos_loaded = !g_move_combos.empty();
	DPRINTF("camera_tool: loaded %u Photo Mode combos from %s\n", (unsigned)g_move_combos.size(), kMoveCombosPath);
}

static void LoadMotionNamesLocked()
{
	g_motion_names.clear();
	g_motion_meta.clear();
	g_g1a_to_seq.clear();
	g_motion_library.clear();
	g_move_combos.clear();
	g_motion_chars.clear();
	g_anim_lib_filtered.clear();
	g_anim_combo_filtered.clear();
	g_anim_lib_total_match = 0;
	g_anim_lib_cache_valid = false;
	g_anim_combo_cache_valid = false;
	g_motion_names_loaded = true;
	g_motion_db_loaded = false;
	g_move_combos_loaded = false;
	for (int i = 0; i < 2; i++)
		ClearSlotComboLocked(g_anim_slots[i]);

	std::unordered_map<std::string, bool> char_seen;
	auto AddCharCode = [&](const std::string &name) -> std::string {
		if (name.empty())
			return std::string();
		size_t pref_len = (name.size() >= 3) ? 3 : name.size();
		std::string cc = name.substr(0, pref_len);
		for (char &ch : cc) ch = (char)toupper((unsigned char)ch);
		if (cc.size() == 3 && !char_seen[cc])
		{
			char_seen[cc] = true;
			g_motion_chars.push_back(cc);
		}
		return cc;
	};

	// Prefer enriched REDELBE/motion_db.txt (generated by tools/motion_tracer.py db export)
	FILE *dbf = fopen(kMotionDbPath, "rb");
	if (dbf)
	{
		g_motion_names.reserve(22000);
		g_motion_meta.reserve(22000);
		g_g1a_to_seq.reserve(16000);
		g_motion_library.reserve(22000);
		std::unordered_map<int32_t, uint8_t> id_kinds; // bit0=B, bit1=F
		char line[512];
		while (fgets(line, sizeof(line), dbf))
		{
			std::string t(line);
			while (!t.empty() && (t.back() == '\r' || t.back() == '\n'))
				t.pop_back();
			if (t.empty() || t[0] == '#')
				continue;
			// Columns: OID\tActionID\tKind\tG1A_Hash\tHasCam\tName\tPkg
			std::string cols[7];
			int nc = 0;
			size_t pos = 0;
			while (nc < 7)
			{
				size_t tab = t.find('\t', pos);
				if (tab == std::string::npos)
				{
					cols[nc++] = t.substr(pos);
					break;
				}
				cols[nc++] = t.substr(pos, tab - pos);
				pos = tab + 1;
			}
			if (nc < 6)
				continue;
			uint32_t h = (uint32_t)strtoul(cols[0].c_str(), nullptr, 16);
			if (h == 0)
				continue;
			int32_t aid = (int32_t)strtol(cols[1].c_str(), nullptr, 10);
			char kind = cols[2].empty() ? '?' : cols[2][0];
			uint32_t g1a = (uint32_t)strtoul(cols[3].c_str(), nullptr, 16);
			bool has_cam = (!cols[4].empty() && cols[4][0] == '1');
			std::string name = cols[5];
			if (aid >= 0)
			{
				if (kind == 'B') id_kinds[aid] |= 1;
				else if (kind == 'F') id_kinds[aid] |= 2;
			}
			MotionMeta mm;
			mm.action_id = aid;
			mm.kind = kind;
			mm.has_cam = has_cam;
			mm.g1a_hash = g1a;
			mm.name = name;
			g_motion_meta[h] = mm;
			if (!name.empty())
				g_motion_names[h] = name;
			if (g1a != 0 && g_g1a_to_seq.find(g1a) == g_g1a_to_seq.end())
				g_g1a_to_seq[g1a] = h;

			LibraryMotion lm;
			lm.hash = h;
			lm.g1a_hash = g1a;
			lm.action_id = aid;
			lm.kind = kind;
			lm.has_cam = has_cam;
			snprintf(lm.hash_hex, sizeof(lm.hash_hex), "%08x", h);
			lm.name = name.empty() ? (std::string("seq_") + lm.hash_hex) : name;
			lm.name_low = lm.name;
			for (char &ch : lm.name_low) ch = (char)tolower((unsigned char)ch);
			bool is_face = (kind == 'F') || (lm.name_low.find("_facial_") != std::string::npos);
			lm.cat = is_face ? 1 : ((aid >= 7000) ? 0 : 2);
			lm.is_chrsel1 = (!is_face && lm.name_low.find("07000_chrsel") != std::string::npos);
			lm.is_chrsel2 = (!is_face && lm.name_low.find("07001_chrsel") != std::string::npos);
			lm.sort_rank = ComputeLibrarySortRank(lm);
			lm.char_code = name.empty() ? std::string() : AddCharCode(name);
			g_motion_library.push_back(std::move(lm));
		}
		fclose(dbf);
		std::unordered_map<std::string, size_t> best_by_g1a;
		best_by_g1a.reserve(g_motion_library.size());
		for (size_t i = 0; i < g_motion_library.size(); i++)
		{
			LibraryMotion &lm = g_motion_library[i];
			if (lm.action_id >= 0 && (id_kinds[lm.action_id] & 3) == 3)
				lm.collides = true;
			if (lm.g1a_hash == 0)
				continue;
			char kbuf[40];
			snprintf(kbuf, sizeof(kbuf), "%s|%d|%08x", lm.char_code.c_str(), lm.cat, lm.g1a_hash);
			auto it = best_by_g1a.find(kbuf);
			if (it == best_by_g1a.end())
			{
				best_by_g1a[kbuf] = i;
			}
			else
			{
				const LibraryMotion &prev = g_motion_library[it->second];
				bool prefer_new = (lm.sort_rank < prev.sort_rank) ||
					(lm.sort_rank == prev.sort_rank && lm.action_id >= 0 && (prev.action_id < 0 || lm.action_id < prev.action_id));
				if (prefer_new)
				{
					g_motion_library[it->second].is_dup_g1a = true;
					it->second = i;
				}
				else
				{
					lm.is_dup_g1a = true;
				}
			}
		}
		for (auto &kv : g_motion_meta)
		{
			if (kv.second.action_id >= 0 && (id_kinds[kv.second.action_id] & 3) == 3)
				kv.second.collides = true;
		}
		std::sort(g_motion_library.begin(), g_motion_library.end(), [](const LibraryMotion &a, const LibraryMotion &b) {
			if (a.cat != b.cat) return a.cat < b.cat;
			if (a.sort_rank != b.sort_rank) return a.sort_rank < b.sort_rank;
			if (a.char_code != b.char_code) return a.char_code < b.char_code;
			if (a.action_id != b.action_id) return a.action_id < b.action_id;
			return a.name < b.name;
		});
		LoadMoveCombosLocked(char_seen);
		std::sort(g_motion_chars.begin(), g_motion_chars.end());
		g_motion_db_loaded = true;
		g_anim_lib_sel = -1;
		g_anim_char_idx = 0;
		return;
	}

	FILE *fp = fopen(kMotionNamesPath, "rb");
	if (!fp)
		return;
	g_motion_names.reserve(20000);
	g_motion_library.reserve(20000);
	char line[320];
	while (fgets(line, sizeof(line), fp))
	{
		std::string t(line);
		while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ' || t.back() == '\t'))
			t.pop_back();
		size_t s = 0;
		while (s < t.size() && (t[s] == ' ' || t[s] == '\t')) s++;
		t.erase(0, s);
		if (t.empty() || t[0] == '#' || t[0] == ';')
			continue;
		size_t eq = t.find('=');
		if (eq == std::string::npos)
			continue;
		uint32_t h = (uint32_t)strtoul(t.substr(0, eq).c_str(), nullptr, 0);
		if (h == 0)
			continue;
		std::string name = t.substr(eq + 1);
		size_t ns = 0;
		while (ns < name.size() && (name[ns] == ' ' || name[ns] == '\t')) ns++;
		name.erase(0, ns);
		if (!name.empty())
		{
			g_motion_names[h] = name;
			LibraryMotion lm;
			lm.hash = h;
			snprintf(lm.hash_hex, sizeof(lm.hash_hex), "%08x", h);
			lm.name = name;
			lm.name_low = name;
			for (char &ch : lm.name_low) ch = (char)tolower((unsigned char)ch);
			lm.cat = (lm.name_low.find("_facial_") != std::string::npos) ? 1 : 0;
			lm.is_chrsel1 = (lm.cat == 0 && lm.name_low.find("07000_chrsel") != std::string::npos);
			lm.is_chrsel2 = (lm.cat == 0 && lm.name_low.find("07001_chrsel") != std::string::npos);
			lm.sort_rank = ComputeLibrarySortRank(lm);
			lm.char_code = AddCharCode(name);
			g_motion_library.push_back(std::move(lm));
		}
	}
	fclose(fp);
	std::sort(g_motion_library.begin(), g_motion_library.end(), [](const LibraryMotion &a, const LibraryMotion &b) {
		if (a.cat != b.cat) return a.cat < b.cat;
		if (a.sort_rank != b.sort_rank) return a.sort_rank < b.sort_rank;
		if (a.char_code != b.char_code) return a.char_code < b.char_code;
		return a.name < b.name;
	});
	LoadMoveCombosLocked(char_seen);
	std::sort(g_motion_chars.begin(), g_motion_chars.end());
	g_anim_lib_sel = -1;
	g_anim_char_idx = 0;
}

static bool ReadResTreeEntryVtable(uint8_t *entry_val, void *&out_vt)
{
	out_vt = nullptr;
	if (!entry_val || !IsReadableRange(entry_val + 0x08, 8))
		return false;
	uint8_t *rbp = *(uint8_t **)(entry_val + 0x08);
	if (!rbp || !IsReadableRange(rbp + 0x08, 0x20))
		return false;
	if (*(uint64_t *)(rbp + 0x20) == 0)
		return false;
	uint8_t *rbx = *(uint8_t **)(rbp + 0x08);
	if (!rbx || !IsReadableRange(rbx + 0x18, 8))
		return false;
	uint8_t *obj = *(uint8_t **)(rbx + 0x18);
	if (!obj || !IsReadableRange(obj, 8))
		return false;
	out_vt = *(void **)obj;
	return out_vt != nullptr;
}

static void *LookupResTreeVtable(uint8_t *node, uint32_t key, int depth)
{
	if (!node || depth > 18 || !IsReadableRange(node, 0x1BC))
		return nullptr;
	uint32_t cnt = *(const uint32_t *)(node + 0x1B8);
	if (cnt > 18)
		return nullptr;
	for (uint32_t i = 0; i < cnt; i++)
	{
		uint32_t k = *(const uint32_t *)(node + (size_t)i * 0x10);
		if (key < k)
		{
			uint8_t *child = *(uint8_t *const *)(node + 0x120 + (size_t)i * 8);
			return LookupResTreeVtable(child, key, depth + 1);
		}
		if (key == k)
		{
			uint8_t *val = *(uint8_t *const *)(node + (size_t)i * 0x10 + 8);
			void *vt = nullptr;
			return ReadResTreeEntryVtable(val, vt) ? vt : nullptr;
		}
	}
	uint8_t *child = *(uint8_t *const *)(node + 0x120 + (size_t)cnt * 8);
	return LookupResTreeVtable(child, key, depth + 1);
}

struct ResTreeScanDiag
{
	int visited = 0;
	int max_depth = 0;
	int skipped_cnt = 0;
	int skipped_read = 0;
	int skipped_val = 0;
};

static void CollectResTreeKeys(uint8_t *node, void *match_vt, std::vector<uint32_t> &out_keys, int depth, ResTreeScanDiag &diag)
{
	if (!node)
		return;
	if (depth > diag.max_depth)
		diag.max_depth = depth;
	if (depth > 24 || diag.visited >= 65536 || out_keys.size() >= 8192)
		return;
	if (!IsReadableRange(node, 0x1BC))
	{
		diag.skipped_read++;
		return;
	}
	diag.visited++;
	uint32_t cnt = *(const uint32_t *)(node + 0x1B8);
	if (cnt > 18)
	{
		diag.skipped_cnt++;
		return;
	}
	for (uint32_t i = 0; i < cnt; i++)
	{
		uint8_t *child = *(uint8_t *const *)(node + 0x120 + (size_t)i * 8);
		if (child)
			CollectResTreeKeys(child, match_vt, out_keys, depth + 1, diag);
		uint32_t k = *(const uint32_t *)(node + (size_t)i * 0x10);
		if (k != 0)
		{
			uint8_t *val = *(uint8_t *const *)(node + (size_t)i * 0x10 + 8);
			void *vt = nullptr;
			if (!ReadResTreeEntryVtable(val, vt))
				diag.skipped_val++;
			else if (match_vt && vt == match_vt)
				out_keys.push_back(k);
		}
	}
	uint8_t *last_child = *(uint8_t *const *)(node + 0x120 + (size_t)cnt * 8);
	if (last_child)
		CollectResTreeKeys(last_child, match_vt, out_keys, depth + 1, diag);
}

static uint8_t *GetObj58FromSlotEntry(uint8_t *slot, size_t entry_off)
{
	if (!slot || !IsReadableRange(slot + entry_off, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *entry = *(uint8_t **)(slot + entry_off);
	if (!entry || !IsReadableRange(entry + 0x58, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *obj58 = *(uint8_t **)(entry + 0x58);
	if (!obj58 || !IsReadableRange(obj58, 0x78))
		return nullptr;
	return obj58;
}

static uint32_t Obj58GetHash40_Patched(uint8_t *obj58)
{
	if (obj58)
	{
		if (t_override_body_seq != 0 && obj58 == t_body_obj58)
		{
			g_anim_diag_body_hits.fetch_add(1, std::memory_order_relaxed);
			g_anim_diag_body_last_ret.store(t_override_body_seq, std::memory_order_relaxed);
			return t_override_body_seq;
		}
		if (t_override_face_seq != 0 && obj58 == t_face_obj58)
		{
			g_anim_diag_face_hits.fetch_add(1, std::memory_order_relaxed);
			g_anim_diag_face_last_ret.store(t_override_face_seq, std::memory_order_relaxed);
			return t_override_face_seq;
		}
	}
	return g_orig_obj58_get_hash40(obj58);
}

static uint8_t BodyEval3012670_Patched(
	uint8_t *anim_obj, uint8_t *res_ctx, uint8_t *res_mgr,
	uint32_t seq_hash, float time_sec, void *arg6, void *arg7)
{
	bool probe_on = g_anim_diag_probe.load(std::memory_order_relaxed);
	// Use thread-local t_override_body_seq so Force Swap Eval Hash stays strictly per-slot (never leaks P2 -> P1).
	bool force_on = g_anim_force_body_eval.load(std::memory_order_relaxed) && (t_override_body_seq != 0);
	if (!probe_on && !force_on)
		return g_orig_body_eval_3012670(anim_obj, res_ctx, res_mgr, seq_hash, time_sec, arg6, arg7);

	uint32_t use_hash = force_on ? t_override_body_seq : seq_hash;
	if (!probe_on)
		return g_orig_body_eval_3012670(anim_obj, res_ctx, res_mgr, use_hash, time_sec, arg6, arg7);

	uint32_t prev78 = (anim_obj && IsReadableRange(anim_obj + 0x78, 4)) ? *(const uint32_t *)(anim_obj + 0x78) : 0;
	uint8_t ret = g_orig_body_eval_3012670(anim_obj, res_ctx, res_mgr, use_hash, time_sec, arg6, arg7);
	uint32_t post78 = (anim_obj && IsReadableRange(anim_obj + 0x78, 4)) ? *(const uint32_t *)(anim_obj + 0x78) : 0;
	g_anim_diag_eval_calls.fetch_add(1, std::memory_order_relaxed);
	g_anim_diag_eval_hash.store(use_hash, std::memory_order_relaxed);
	g_anim_diag_eval_prev78.store(prev78, std::memory_order_relaxed);
	g_anim_diag_eval_post78.store(post78, std::memory_order_relaxed);
	g_anim_diag_eval_time.store(time_sec, std::memory_order_relaxed);
	g_anim_diag_eval_ret.store((int)ret, std::memory_order_relaxed);
	return ret;
}

static uint32_t LookupMotionG1aLocked(uint32_t seq_hash)
{
	auto mit = g_motion_meta.find(seq_hash);
	if (mit != g_motion_meta.end())
		return mit->second.g1a_hash;
	return 0;
}

static void LookupMotionCharCodeLocked(uint32_t seq_hash, char out_cc[4])
{
	out_cc[0] = '\0';
	auto mit = g_motion_meta.find(seq_hash);
	if (mit != g_motion_meta.end() && mit->second.name.size() >= 3)
	{
		for (int i = 0; i < 3; i++)
			out_cc[i] = (char)toupper((unsigned char)mit->second.name[i]);
		out_cc[3] = '\0';
	}
}

static void LookupBestMotionByActionIdLocked(int32_t action_id, char kind_pref, uint32_t &out_oid, uint32_t &out_g1a, char *out_name, size_t out_sz)
{
	out_oid = 0;
	out_g1a = 0;
	if (out_name && out_sz) out_name[0] = '\0';
	for (const LibraryMotion &lm : g_motion_library)
	{
		if (lm.action_id != action_id) continue;
		if (kind_pref && lm.kind != kind_pref) continue;
		out_oid = lm.hash;
		out_g1a = lm.g1a_hash;
		if (out_name && out_sz) snprintf(out_name, out_sz, "%s", lm.name.c_str());
		return;
	}
}

static void PmSetAction_Patched(int32_t action_id, uint8_t player_idx)
{
	g_orig_pm_set_action(action_id, player_idx);
	int32_t cur_idx = (g_pm_get_cur_ok && g_fn_pm_get_cur_action) ? g_fn_pm_get_cur_action(player_idx) : -1;
	ULONGLONG now_ms = GetTickCount64();
	PmTraceEvent ev;
	ev.ms = now_ms;
	ev.player = player_idx;
	ev.action_id = action_id;
	ev.cur_idx = cur_idx;
	bool write_file = g_pm_trace_log_file.load(std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		if (player_idx < 2)
		{
			g_pm_last_aid[player_idx] = action_id;
			g_pm_last_cur[player_idx] = cur_idx;
		}
		LookupBestMotionByActionIdLocked(action_id, 'F', ev.oid, ev.g1a, ev.name, sizeof(ev.name));
		g_pm_trace[g_pm_trace_head] = ev;
		g_pm_trace_head = (g_pm_trace_head + 1) % kPmTraceMax;
		if (g_pm_trace_count < kPmTraceMax) g_pm_trace_count++;
	}
	if (write_file)
	{
		CreateDirectoryA("REDELBE", nullptr);
		FILE *fp = fopen(kPmTracePath, "ab");
		if (fp)
		{
			fprintf(fp, "%llu\tP%u\tFACE\tActionID=%d\tcur_idx=%d\tOID=0x%08x\tG1A=0x%08x\t%s\n",
				(unsigned long long)now_ms, (unsigned)(player_idx + 1), action_id, cur_idx,
				ev.oid, ev.g1a, ev.name);
			fclose(fp);
		}
	}
	DPRINTF("camera_tool: PM_SetAction(FACE) P%u action_id=%d cur_idx=%d oid=0x%08x g1a=0x%08x %s\n",
		(unsigned)(player_idx + 1), action_id, cur_idx, ev.oid, ev.g1a, ev.name);
}

struct ScopedObj58Override
{
	ScopedObj58Override(uint8_t *b_obj, uint32_t b_seq, uint8_t *f_obj, uint32_t f_seq)
	{
		t_body_obj58 = (b_seq != 0) ? b_obj : nullptr;
		t_override_body_seq = (b_obj != nullptr) ? b_seq : 0;
		bool valid_f = (f_seq != 0 && f_obj != nullptr && f_obj != b_obj);
		t_face_obj58 = valid_f ? f_obj : nullptr;
		t_override_face_seq = valid_f ? f_seq : 0;
	}
	~ScopedObj58Override()
	{
		t_body_obj58 = nullptr;
		t_override_body_seq = 0;
		t_face_obj58 = nullptr;
		t_override_face_seq = 0;
	}
};

static void EnsureExeBounds()
{
	if (g_exe_end != 0 || g_exe_base == 0)
		return;
	const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)g_exe_base;
	if (!IsReadableRange(dos, sizeof(*dos)) || dos->e_magic != IMAGE_DOS_SIGNATURE)
		return;
	const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(g_exe_base + dos->e_lfanew);
	if (!IsReadableRange(nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE)
		return;
	g_exe_end = g_exe_base + nt->OptionalHeader.SizeOfImage;
	const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
	for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
	{
		if (!IsReadableRange(sec, sizeof(*sec)))
			break;
		if (memcmp(sec->Name, ".text", 5) == 0)
		{
			g_text_start = g_exe_base + sec->VirtualAddress;
			g_text_end = g_text_start + sec->Misc.VirtualSize;
			break;
		}
	}
}

static char LookupMotionKindLocked(uint32_t hash)
{
	auto mit = g_motion_meta.find(hash);
	if (mit == g_motion_meta.end())
	{
		auto git = g_g1a_to_seq.find(hash);
		if (git != g_g1a_to_seq.end())
			mit = g_motion_meta.find(git->second);
	}
	if (mit != g_motion_meta.end())
	{
		if (mit->second.kind == 'F') return 'F';
		if (mit->second.name.find("_FACIAL_") != std::string::npos || mit->second.name.find("_facial_") != std::string::npos)
			return 'F';
		if (mit->second.kind == 'B') return 'B';
	}
	auto nit = g_motion_names.find(hash);
	if (nit != g_motion_names.end())
	{
		if (nit->second.find("_FACIAL_") != std::string::npos || nit->second.find("_facial_") != std::string::npos)
			return 'F';
	}
	return '?';
}

// Validates that a loaded SequentialPlayer is safe to feed to Body (0x3012670) or Face (0x22E5310 -> 0x2DDFA70).
// Prevents 0x2ddfb13 crashes caused by passing a Body track (raw data at +0x20) to the Face evaluator.
static bool ValidateSeqForChannel(uint8_t *res_mgr, uint8_t *res_ctx, uint32_t seq_hash, bool is_face, const char *&out_reason)
{
	out_reason = nullptr;
	char kind = '?';
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		kind = LookupMotionKindLocked(seq_hash);
	}
	if (is_face && kind == 'B')
	{
		out_reason = "body motion cannot play on Face";
		return false;
	}
	if (!is_face && kind == 'F')
	{
		out_reason = "face motion cannot play on Body";
		return false;
	}
	if (!is_face)
		return true;

	EnsureExeBounds();
	if (!g_res_load_api_ok || !res_mgr || !res_ctx || g_exe_end == 0 || g_text_end == 0)
		return true;

	void *h = g_fn_res_lookup(res_mgr, res_ctx, seq_hash, 8);
	if (!h)
	{
		out_reason = "resource lookup failed";
		return false;
	}
	bool ok = true;
	uint8_t *res_obj = g_fn_res_get_obj(h);
	if (!res_obj || !IsReadableRange(res_obj + 0x20, 8))
	{
		ok = false;
		out_reason = "missing res_obj";
	}
	else
	{
		uint8_t *seq = *(uint8_t **)(res_obj + 0x20);
		if (!seq || !IsReadableRange(seq, 0x40))
		{
			ok = false;
			out_reason = "missing seq header";
		}
		else
		{
			uint32_t cnt = *(const uint32_t *)(seq + 0x10);
			if (cnt > 256)
			{
				ok = false;
				out_reason = "invalid track count";
			}
			else if (cnt > 0)
			{
				uint8_t *const *arr = *(uint8_t *const *const *)(seq + 0x38);
				if (!arr || !IsReadableRange(arr, (size_t)cnt * sizeof(uint8_t *)))
				{
					ok = false;
					out_reason = "unreadable track array";
				}
				else
				{
					for (uint32_t i = 0; i < cnt; i++)
					{
						uint8_t *r = arr[i];
						if (!r || !IsReadableRange(r + 0x20, 8)) continue;
						uint8_t *inner = *(uint8_t **)(r + 0x20);
						if (!inner || !IsReadableRange(inner + 0x18, 8)) continue;
						uint8_t *mid = *(uint8_t **)(inner + 0x18);
						if (!mid || !IsReadableRange(mid + 0x20, 8)) continue;
						uint8_t *eval_obj = *(uint8_t **)(mid + 0x20);
						if (!eval_obj) continue;
						if ((((uintptr_t)eval_obj) & 7u) != 0 || !IsReadableRange(eval_obj, 8))
						{
							ok = false;
							out_reason = "unaligned face evaluator";
							break;
						}
						uintptr_t vt = *(const uintptr_t *)eval_obj;
						if ((vt & 7u) != 0 || vt < g_exe_base || vt + 0x50 > g_exe_end || !IsReadableRange((const void *)vt, 0x50))
						{
							ok = false;
							out_reason = "invalid face vtable";
							break;
						}
						uintptr_t fn38 = *(const uintptr_t *)(vt + 0x38);
						uintptr_t fn48 = *(const uintptr_t *)(vt + 0x48);
						if (fn38 < g_text_start || fn38 >= g_text_end ||
							(fn48 != 0 && (fn48 < g_text_start || fn48 >= g_text_end)))
						{
							ok = false;
							out_reason = "invalid face vtable method";
							break;
						}
					}
				}
			}
		}
	}
	g_fn_res_release(h, res_ctx, res_mgr);
	return ok;
}

static bool TryCheckResLoaded(uint8_t *res_mgr, uint8_t *res_ctx, uint32_t hash)
{
	if (!g_res_load_api_ok || !res_mgr || !res_ctx || hash == 0)
		return false;
	void *h = g_fn_res_lookup(res_mgr, res_ctx, hash, 8);
	if (!h)
		return false;
	// h+0x20 is a shared resource-info pointer (non-zero even for registered-but-unloaded entries).
	// The real loaded object is h+0x08 (what res_get_obj 0xfa4700 returns). Require both.
	bool ready = IsReadableRange((uint8_t *)h + 0x08, 0x20) &&
		(*(const uint64_t *)((uint8_t *)h + 0x20) != 0) &&
		(*(const uint64_t *)((uint8_t *)h + 0x08) != 0);
	g_fn_res_release(h, res_ctx, res_mgr);
	return ready;
}

struct CharMotionBankEntry
{
	const char *char3;
	uint32_t    bank_oid;
};

// Fighter 0xd186ceeb motion banks extracted from CE1CommonResource.motor.kidsobjdb (0x2082ad97).
// Battle banks come first so combat/combo clips hit immediately; MENU_STAND / CHRSEL / FACIAL follow.
static const CharMotionBankEntry kCharMotionBanks[] = {
	// Battle / primary banks (36)
	{ "ARD", 0x2722502du }, { "ARD", 0x3f843f1bu }, { "ARD", 0xf7c06315u },
	{ "AYA", 0x058297b1u }, { "BAS", 0x970079dcu }, { "BAY", 0x14752b62u },
	{ "BRA", 0x2a19cad9u }, { "CMN", 0x5fdc808cu }, { "CRI", 0xfaaff162u },
	{ "DGO", 0x9a092794u }, { "ELI", 0x4943b4aau }, { "HEL", 0xff350997u },
	{ "HON", 0x2fc54e4fu }, { "HTM", 0x1e3be029u }, { "HYT", 0xb3f8b40bu },
	{ "JAN", 0x78f3b49fu },
	{ "KAS", 0x0acf8265u }, { "KAS", 0x28d300f5u }, { "KAS", 0xce457ef6u },
	{ "KOK", 0x6cfaa30fu }, { "LEI", 0x65ba42d8u }, { "LIS", 0x3984c3deu },
	{ "MAI", 0x8c5778ddu }, { "MAR", 0x48868326u }, { "MIL", 0xd0772e98u },
	{ "MNT", 0x7b1ccabbu }, { "MOM", 0xe96bfc93u }, { "NIC", 0x3d9808d0u },
	{ "NYO", 0x434c25ccu }, { "RAC", 0xdd723ddcu }, { "RIG", 0x367abbd8u },
	{ "RYU", 0x66006956u }, { "SKD", 0x22699ed4u }, { "SNK", 0xb6cd1b78u },
	{ "TIN", 0x1b77fea1u }, { "ZAC", 0x27f161e4u },
	// MENU_STAND banks (11)
	{ "AYA", 0x2249c1e1u }, { "BAS", 0xb3c7a40cu }, { "DGO", 0xb6d051c4u },
	{ "HON", 0x4c8c787fu }, { "HTM", 0x3b030a59u }, { "KOK", 0x89c1cd3fu },
	{ "LIS", 0x564bee0eu }, { "MAR", 0x654dad56u }, { "NYO", 0x60134ffcu },
	{ "RID", 0x14878d45u }, { "TIN", 0x383f28d1u },
	// CHRSEL / FACIAL banks (80)
	{ "ARD", 0x9460848fu }, { "AYA", 0x3f9156f4u }, { "AYA", 0xa222b92bu },
	{ "BAS", 0x33a09b56u }, { "BAS", 0xd10f391fu }, { "BAY", 0x313c5592u },
	{ "BAY", 0x4e83eaa5u }, { "BAY", 0xb1154cdcu }, { "BRA", 0x46e0f509u },
	{ "BRA", 0x64288a1cu }, { "BRA", 0xc6b9ec53u }, { "CMN", 0x1dc2cdaeu },
	{ "CRI", 0x17771b92u }, { "CRI", 0x34beb0a5u }, { "CRI", 0x975012dcu },
	{ "DGO", 0x36a9490eu }, { "DGO", 0xd417e6d7u }, { "ELI", 0x660adedau },
	{ "ELI", 0x835273edu }, { "ELI", 0xe5e3d624u }, { "HEL", 0x1bfc33c7u },
	{ "HEL", 0x3943c8dau }, { "HEL", 0x9bd52b11u }, { "HON", 0x69d40d92u },
	{ "HON", 0xcc656fc9u }, { "HTM", 0x584a9f6cu }, { "HTM", 0xbadc01a3u },
	{ "HYT", 0x5098d585u }, { "HYT", 0xd0bfde3bu }, { "HYT", 0xee07734eu },
	{ "JAN", 0x1593d619u }, { "JAN", 0x95badecfu }, { "JAN", 0xb30273e2u },
	{ "KAS", 0x2796ac95u }, { "KAS", 0x44de41a8u }, { "KAS", 0xa76fa3dfu },
	{ "KOK", 0x099ac489u }, { "KOK", 0xa7096252u }, { "LEI", 0x025a6452u },
	{ "LEI", 0x82816d08u }, { "LEI", 0x9fc9021bu }, { "LIS", 0x73938321u },
	{ "LIS", 0xd624e558u }, { "MAI", 0x28f79a57u }, { "MAI", 0xc6663820u },
	{ "MAR", 0x82954269u }, { "MAR", 0xe526a4a0u }, { "MIL", 0x0a85eddbu },
	{ "MIL", 0x6d175012u }, { "MIL", 0xed3e58c8u }, { "MNT", 0x17bcec35u },
	{ "MNT", 0xb52b89feu }, { "MOM", 0x237abbd6u }, { "MOM", 0x860c1e0du },
	{ "MPP", 0x6ae5a070u }, { "NIC", 0x5a5f3300u }, { "NIC", 0x77a6c813u },
	{ "NIC", 0xda382a4au }, { "NYO", 0x7d5ae50fu }, { "NYO", 0xceb7cf97u },
	{ "NYO", 0xdfec4746u }, { "PHF", 0x08543e39u }, { "RAC", 0x1780fd1fu },
	{ "RAC", 0x7a125f56u }, { "RID", 0x31cf2258u }, { "RIG", 0x5341e608u },
	{ "RIG", 0x70897b1bu }, { "RIG", 0xd31add52u }, { "RYU", 0x02a08ad0u },
	{ "RYU", 0x82c79386u }, { "RYU", 0xa00f2899u }, { "SKD", 0x5c785e17u },
	{ "SKD", 0xbf09c04eu }, { "SNK", 0x536d3cf2u }, { "SNK", 0xf0dbdabbu },
	{ "TIN", 0x5586bde4u }, { "TIN", 0xb818201bu }, { "ZAC", 0x44b88c14u },
	{ "ZAC", 0x62002127u }, { "ZAC", 0xc491835eu },
};

static bool InspectResObjPtr(
	uint8_t *robj, uint32_t &out_flags, uintptr_t &out_iface, uintptr_t &out_data20,
	uint32_t &out_vt18, uint32_t &out_type_id, float &out_seq_dur)
{
	out_flags = 0;
	out_iface = 0;
	out_data20 = 0;
	out_vt18 = 0;
	out_type_id = 0;
	out_seq_dur = -1.0f;
	if (!robj || !IsReadableRange(robj + 0x10, 0x18))
		return false;
	EnsureExeBounds();
	out_flags = *(const uint32_t *)(robj + 0x10);
	out_iface = (uintptr_t)*(const uint64_t *)(robj + 0x18);
	out_data20 = (uintptr_t)*(const uint64_t *)(robj + 0x20);
	if (out_iface && IsReadableRange((const void *)out_iface, 8))
	{
		uintptr_t vt = *(const uintptr_t *)out_iface;
		out_vt18 = (uint32_t)(vt & 0xFFFFFFFFu);
		if (g_exe_end && g_text_end && (vt & 7u) == 0 && vt >= g_exe_base && vt + 0x28 <= g_exe_end &&
			IsReadableRange((const void *)(vt + 0x20), 8))
		{
			uintptr_t fn20 = *(const uintptr_t *)(vt + 0x20);
			if (fn20 >= g_text_start && fn20 < g_text_end)
			{
				using PFN_GetTypeId = uint32_t (*)(void *);
				out_type_id = ((PFN_GetTypeId)fn20)((void *)out_iface);
			}
		}
	}
	if (out_data20 && IsReadableRange((const void *)(out_data20 + 0x08), 4))
		out_seq_dur = *(const float *)(out_data20 + 0x08);
	return true;
}

static bool InspectResObjState(
	uint8_t *res_mgr, uint8_t *res_ctx, uint32_t hash,
	uint8_t *&out_robj, uint32_t &out_flags, uintptr_t &out_iface, uintptr_t &out_data20,
	uint32_t &out_vt18, uint32_t &out_type_id, float &out_seq_dur)
{
	out_robj = nullptr;
	out_flags = 0;
	out_iface = 0;
	out_data20 = 0;
	out_vt18 = 0;
	out_type_id = 0;
	out_seq_dur = -1.0f;
	if (!g_res_load_api_ok || !res_mgr || !res_ctx || hash == 0)
		return false;
	void *h = g_fn_res_lookup(res_mgr, res_ctx, hash, 8);
	if (!h)
		return false;
	bool ready = IsReadableRange((uint8_t *)h + 0x08, 0x20) &&
		(*(const uint64_t *)((uint8_t *)h + 0x20) != 0) &&
		(*(const uint64_t *)((uint8_t *)h + 0x08) != 0);
	if (ready)
	{
		out_robj = g_fn_res_get_obj(h);
		InspectResObjPtr(out_robj, out_flags, out_iface, out_data20, out_vt18, out_type_id, out_seq_dur);
	}
	g_fn_res_release(h, res_ctx, res_mgr);
	return ready;
}

// Guarded wrapper for 0x89fcc0: prevents null-deref at 0x89fde0 if robj+0x18 is null and bit 0x1c isn't set.
static int SafeCallResLoadDeps(uint8_t *robj, uint8_t *res_ctx, uint8_t *res_mgr)
{
	if (!g_fn_res_load_deps || !robj || !res_ctx || !res_mgr || !IsReadableRange(robj + 0x10, 0x18))
		return -1;
	EnsureExeBounds();
	uint32_t flags = *(const uint32_t *)(robj + 0x10);
	uintptr_t iface = (uintptr_t)*(const uint64_t *)(robj + 0x18);
	uintptr_t data20 = (uintptr_t)*(const uint64_t *)(robj + 0x20);
	bool has_build_bit = ((flags & (1u << 28)) != 0) && (data20 != 0);
	if (iface != 0)
	{
		if (!IsReadableRange((const void *)iface, 8))
			return -1;
		uintptr_t vt = *(const uintptr_t *)iface;
		if (!g_exe_end || !g_text_end || (vt & 7u) != 0 || vt < g_exe_base || vt + 0xD8 > g_exe_end ||
			!IsReadableRange((const void *)(vt + 0xD0), 8))
			return -1;
		uintptr_t fn_d0 = *(const uintptr_t *)(vt + 0xD0);
		if (fn_d0 < g_text_start || fn_d0 >= g_text_end)
			return -1;
	}
	else if (!has_build_bit)
	{
		return -1;
	}
	return g_fn_res_load_deps(robj, res_ctx, res_mgr, nullptr) ? 1 : 0;
}

static void LogSeqChildrenOnFail(int slot_idx, uint32_t hash_oid, uintptr_t data20)
{
	if (!data20 || !IsReadableRange((const void *)data20, 0x48))
		return;
	uint32_t c10 = *(const uint32_t *)(data20 + 0x10);
	uint32_t c14 = *(const uint32_t *)(data20 + 0x14);
	uintptr_t a38 = (uintptr_t)*(const uint64_t *)(data20 + 0x38);
	uintptr_t a40 = (uintptr_t)*(const uint64_t *)(data20 + 0x40);
	uint64_t c38_0 = 0, c40_0 = 0;
	uint32_t c38_fl = 0, c40_fl = 0;
	uintptr_t c38_r18 = 0, c38_r20 = 0, c40_r18 = 0, c40_r20 = 0;
	if (c10 > 0 && a38 && IsReadableRange((const void *)a38, 8))
	{
		c38_0 = *(const uint64_t *)a38;
		if (c38_0 && IsReadableRange((const void *)(c38_0 + 0x10), 0x18))
		{
			c38_fl = *(const uint32_t *)(c38_0 + 0x10);
			c38_r18 = (uintptr_t)*(const uint64_t *)(c38_0 + 0x18);
			c38_r20 = (uintptr_t)*(const uint64_t *)(c38_0 + 0x20);
		}
	}
	if (c14 > 0 && a40 && IsReadableRange((const void *)a40, 8))
	{
		c40_0 = *(const uint64_t *)a40;
		if (c40_0 && IsReadableRange((const void *)(c40_0 + 0x10), 0x18))
		{
			c40_fl = *(const uint32_t *)(c40_0 + 0x10);
			c40_r18 = (uintptr_t)*(const uint64_t *)(c40_0 + 0x18);
			c40_r20 = (uintptr_t)*(const uint64_t *)(c40_0 + 0x20);
		}
	}
	DPRINTF("camera_tool: slot=%d deps_fail_children 0x%08x c10=%u c38[0]=0x%llx(fl=0x%x r18=0x%llx r20=0x%llx) c14=%u c40[0]=0x%llx(fl=0x%x r18=0x%llx r20=0x%llx)\n",
		slot_idx, hash_oid, c10, (unsigned long long)c38_0, c38_fl, (unsigned long long)c38_r18, (unsigned long long)c38_r20,
		c14, (unsigned long long)c40_0, c40_fl, (unsigned long long)c40_r18, (unsigned long long)c40_r20);
}

static bool SeqHasRetryableChild(uintptr_t data20)
{
	if (!data20 || !IsReadableRange((const void *)data20, 0x48))
		return false;
	uint32_t c10 = *(const uint32_t *)(data20 + 0x10);
	uint32_t c14 = *(const uint32_t *)(data20 + 0x14);
	uintptr_t a38 = (uintptr_t)*(const uint64_t *)(data20 + 0x38);
	uintptr_t a40 = (uintptr_t)*(const uint64_t *)(data20 + 0x40);
	if (c14 > 0 && a40 && IsReadableRange((const void *)a40, 8) && *(const uint64_t *)a40 != 0)
		return true;
	if (c10 > 0 && a38 && IsReadableRange((const void *)a38, 8) && *(const uint64_t *)a38 != 0)
		return true;
	return false;
}

static bool TryBuildAndLoadResource(
	int slot_idx, uint8_t *res_mgr, uint8_t *res_ctx, uint32_t hash_oid,
	bool is_face, const char *char_hint,
	bool is_retry = false, bool *out_retryable = nullptr)
{
	if (out_retryable)
		*out_retryable = false;
	if (!g_res_build_api_ok || !res_mgr || !res_ctx || hash_oid == 0)
		return false;

	if (g_anim_built_banks_mgr != res_mgr)
	{
		g_anim_built_banks_mgr = res_mgr;
		g_anim_built_banks.clear();
	}

	int db_s_ok = -1, db_m_ok = -1, tbl_ok = -1, deps_ret = -1, path_used = 0;
	uint64_t built_obj_val = 0;
	uint32_t bank_used = 0;

	// Path 1 (fast path): Existing resource shell already in res_mgr -> invoke 0x89fcc0 directly while holding handle.
	void *eh = g_fn_res_lookup(res_mgr, res_ctx, hash_oid, 8);
	if (eh)
	{
		uint8_t *robj = IsReadableRange((uint8_t *)eh + 0x08, 0x20) ? g_fn_res_get_obj(eh) : nullptr;
		uint32_t fl = 0, vt18 = 0, tid = 0;
		uintptr_t iface = 0, d20 = 0;
		float dur = -1.0f;
		if (robj && InspectResObjPtr(robj, fl, iface, d20, vt18, tid, dur))
		{
			if (!is_face && dur > 0.001f && iface != 0)
			{
				g_fn_res_release(eh, res_ctx, res_mgr);
				g_anim_diag_last_build_path.store(1, std::memory_order_relaxed);
				g_anim_diag_last_build_obj.store((uint64_t)(uintptr_t)robj, std::memory_order_relaxed);
				g_anim_diag_last_deps_ret.store(1, std::memory_order_relaxed);
				return true;
			}
			deps_ret = SafeCallResLoadDeps(robj, res_ctx, res_mgr);
			uint32_t pfl = 0, pvt = 0, ptid = 0;
			uintptr_t pi = 0, pd20 = 0;
			float pdur = -1.0f;
			InspectResObjPtr(robj, pfl, pi, pd20, pvt, ptid, pdur);
			bool retryable = (deps_ret <= 0) && SeqHasRetryableChild(pd20);
			if (retryable && out_retryable)
				*out_retryable = true;
			if (deps_ret <= 0 && !is_retry)
				LogSeqChildrenOnFail(slot_idx, hash_oid, pd20);
			g_fn_res_release(eh, res_ctx, res_mgr);
			g_anim_diag_last_build_path.store(1, std::memory_order_relaxed);
			g_anim_diag_last_build_obj.store((uint64_t)(uintptr_t)robj, std::memory_order_relaxed);
			g_anim_diag_last_deps_ret.store(deps_ret, std::memory_order_relaxed);
			g_anim_diag_last_robj_flags.store(pfl, std::memory_order_relaxed);
			g_anim_diag_last_robj18.store((uint64_t)pi, std::memory_order_relaxed);
			g_anim_diag_last_robj20.store((uint64_t)pd20, std::memory_order_relaxed);
			g_anim_diag_last_type_id.store(ptid, std::memory_order_relaxed);
			g_anim_diag_last_child_type.store(pvt, std::memory_order_relaxed);
			g_anim_diag_last_seq_dur.store(pdur, std::memory_order_relaxed);
			bool ready_now = (deps_ret == 1 && (is_face || pdur > 0.001f || pi != 0));
			if (!is_retry || ready_now)
			{
				DPRINTF("camera_tool: slot=%d build[%s] 0x%08x robj=0x%llx fl=0x%x->0x%x tid=0x%08x->0x%08x dur=%.3f->%.3f deps=%d\n",
					slot_idx, is_retry ? "retry" : "existing", hash_oid,
					(unsigned long long)(uintptr_t)robj, fl, pfl, tid, ptid, dur, pdur, deps_ret);
			}
			if (ready_now)
				return true;
			if (is_retry)
				return false;
			// Do NOT return false early on deps_ret <= 0: fall through to Path 3 fighter bank (0x2082ad97)
			// so the character's 0xd186ceeb bank is built/initialized before retrying the clip!
		}
		else
		{
			if (!is_retry)
			{
				DPRINTF("camera_tool: slot=%d build[existing] 0x%08x empty handle robj=0x%llx\n",
					slot_idx, hash_oid, (unsigned long long)(uintptr_t)robj);
			}
			g_fn_res_release(eh, res_ctx, res_mgr);
			if (is_retry)
				return false;
		}
	}
	else if (is_retry)
	{
		return false;
	}

	uint32_t pin_params[6]   = { 0xFFFFFFFFu, 8u, 0u, 0u, 0u, 0u };
	uint32_t build_params[6] = { 0xFFFFFFFFu, 8u, hash_oid, 0u, 0u, 0u };

	// Path 2: Direct resource-build via singleton DB (0x285cb0c3). Cache miss per res_mgr to avoid thrashing.
	if (g_anim_singleton_db_missing_mgr.load(std::memory_order_relaxed) != res_mgr)
	{
		void *db_s = g_fn_db_lookup(res_mgr + 0x200, kDbCe1MotorSingleton);
		db_s_ok = db_s ? 1 : 0;
		if (db_s)
		{
			// 0x89dc80 checks pin refcount > 0 at 0x89dcae, so pin FIRST (matching 0x2d5b340).
			g_fn_db_pin(db_s, res_mgr, pin_params);
			void *tbl_s = g_fn_db_get_tbl(db_s, res_mgr);
			tbl_ok = tbl_s ? 1 : 0;
			uint8_t *built = nullptr;
			if (tbl_s)
			{
				built = g_fn_res_build(res_mgr, res_ctx, db_s, hash_oid, nullptr, nullptr, build_params);
				built_obj_val = (uint64_t)(uintptr_t)built;
				if (built)
				{
					path_used = 2;
					deps_ret = SafeCallResLoadDeps(built, res_ctx, res_mgr);
					uint32_t pfl = 0, pvt = 0, ptid = 0;
					uintptr_t pi = 0, pd20 = 0;
					float pdur = -1.0f;
					InspectResObjPtr(built, pfl, pi, pd20, pvt, ptid, pdur);
					g_anim_diag_last_robj_flags.store(pfl, std::memory_order_relaxed);
					g_anim_diag_last_robj18.store((uint64_t)pi, std::memory_order_relaxed);
					g_anim_diag_last_robj20.store((uint64_t)pd20, std::memory_order_relaxed);
					g_anim_diag_last_type_id.store(ptid, std::memory_order_relaxed);
					g_anim_diag_last_child_type.store(pvt, std::memory_order_relaxed);
					g_anim_diag_last_seq_dur.store(pdur, std::memory_order_relaxed);
					DPRINTF("camera_tool: slot=%d build[singleton 0x%08x] 0x%08x built=0x%llx deps=%d fl=0x%x tid=0x%08x dur=%.3f\n",
						slot_idx, kDbCe1MotorSingleton, hash_oid,
						(unsigned long long)(uintptr_t)built, deps_ret, pfl, ptid, pdur);
				}
			}
			else
			{
				g_anim_singleton_db_missing_mgr.store(res_mgr, std::memory_order_relaxed);
				DPRINTF("camera_tool: slot=%d singleton DB 0x%08x tbl=NULL for res_mgr=0x%llx (cached skip)\n",
					slot_idx, kDbCe1MotorSingleton, (unsigned long long)(uintptr_t)res_mgr);
			}
			g_fn_db_unpin(db_s, res_mgr);
			if (built && deps_ret != 0)
			{
				g_anim_diag_last_db_s_ok.store(db_s_ok, std::memory_order_relaxed);
				g_anim_diag_last_db_m_ok.store(db_m_ok, std::memory_order_relaxed);
				g_anim_diag_last_tbl_ok.store(tbl_ok, std::memory_order_relaxed);
				g_anim_diag_last_build_path.store(path_used, std::memory_order_relaxed);
				g_anim_diag_last_build_obj.store(built_obj_val, std::memory_order_relaxed);
				g_anim_diag_last_deps_ret.store(deps_ret, std::memory_order_relaxed);
				g_anim_diag_last_bank_oid.store(0, std::memory_order_relaxed);
				return true;
			}
		}
		else
		{
			g_anim_singleton_db_missing_mgr.store(res_mgr, std::memory_order_relaxed);
		}
	}
	else
	{
		db_s_ok = 0;
	}

	// Path 3: Motor DB (0x2082ad97) 0xd186ceeb bank loader fallback (matches 0x2d5b2c0..0x2d5b606).
	// Cache built bank OIDs per res_mgr so each fighter bank is only built once (fast, no thrashing).
	void *db_m = g_fn_db_lookup(res_mgr + 0x200, kDbCe1Motor);
	db_m_ok = db_m ? 1 : 0;
	bool bank_ok = false;
	if (db_m && char_hint && char_hint[0])
	{
		bool need_any_bank = false;
		for (const CharMotionBankEntry &be : kCharMotionBanks)
		{
			if (_stricmp(be.char3, char_hint) != 0)
				continue;
			if (std::find(g_anim_built_banks.begin(), g_anim_built_banks.end(), be.bank_oid) == g_anim_built_banks.end())
			{
				need_any_bank = true;
				break;
			}
		}
		if (need_any_bank)
		{
			g_fn_db_pin(db_m, res_mgr, pin_params);
			void *tbl_m = g_fn_db_get_tbl(db_m, res_mgr);
			tbl_ok = tbl_m ? 1 : 0;
			if (tbl_m)
			{
				for (const CharMotionBankEntry &be : kCharMotionBanks)
				{
					if (_stricmp(be.char3, char_hint) != 0)
						continue;
					if (std::find(g_anim_built_banks.begin(), g_anim_built_banks.end(), be.bank_oid) != g_anim_built_banks.end())
						continue;
					uint32_t bparams[6] = { 0xFFFFFFFFu, 8u, be.bank_oid, 0u, 0u, 0u };
					uint8_t *bank_ro = g_fn_res_build(res_mgr, res_ctx, db_m, be.bank_oid, nullptr, nullptr, bparams);
					if (!bank_ro)
						continue;
					g_anim_built_banks.push_back(be.bank_oid);
					int bdr = SafeCallResLoadDeps(bank_ro, res_ctx, res_mgr);
					bank_used = be.bank_oid;
					built_obj_val = (uint64_t)(uintptr_t)bank_ro;
					deps_ret = bdr;
					path_used = 3;
					void *ch = g_fn_res_lookup(res_mgr, res_ctx, hash_oid, 8);
					if (ch)
					{
						uint8_t *cro = IsReadableRange((uint8_t *)ch + 0x08, 0x20) ? g_fn_res_get_obj(ch) : nullptr;
						uint32_t cfl = 0, cvt = 0, ctid = 0;
						uintptr_t ci = 0, cd20 = 0;
						float cdur = -1.0f;
						if (cro)
						{
							deps_ret = SafeCallResLoadDeps(cro, res_ctx, res_mgr);
							InspectResObjPtr(cro, cfl, ci, cd20, cvt, ctid, cdur);
							if (deps_ret <= 0)
							{
								if (out_retryable && SeqHasRetryableChild(cd20))
									*out_retryable = true;
								LogSeqChildrenOnFail(slot_idx, hash_oid, cd20);
							}
						}
						g_fn_res_release(ch, res_ctx, res_mgr);
						bank_ok = (deps_ret == 1) || (is_face || cdur > 0.001f);
						DPRINTF("camera_tool: slot=%d build[bank 0x%08x %s] 0x%08x bdr=%d child_deps=%d fl=0x%x dur=%.3f robj=0x%llx\n",
							slot_idx, be.bank_oid, be.char3, hash_oid, bdr, deps_ret, cfl, cdur, (unsigned long long)(uintptr_t)cro);
						if (bank_ok)
							break;
						continue;
					}
					void *bank_parent = nullptr;
					if (IsReadableRange(bank_ro + 0x20, 8))
					{
						uint8_t *bdata = *(uint8_t **)(bank_ro + 0x20);
						if (bdata && IsReadableRange(bdata + 0x38, 8))
							bank_parent = *(void **)(bdata + 0x38);
					}
					void *req_ret = nullptr;
					if (bank_parent && IsReadableRange(bank_parent, 0x48))
					{
						uint64_t out_h = 0;
						req_ret = g_fn_res_load_req(res_mgr, res_ctx, bank_parent, &out_h, hash_oid);
						if (req_ret)
							bank_ok = true;
					}
					DPRINTF("camera_tool: slot=%d build[bank 0x%08x %s] 0x%08x bdr=%d bank_par=0x%llx req=0x%llx\n",
						slot_idx, be.bank_oid, be.char3, hash_oid, bdr,
						(unsigned long long)(uintptr_t)bank_parent, (unsigned long long)(uintptr_t)req_ret);
					if (bank_ok)
						break;
				}
			}
			else
			{
				DPRINTF("camera_tool: slot=%d build[motor 0x%08x] tbl=NULL after pin\n", slot_idx, kDbCe1Motor);
			}
			g_fn_db_unpin(db_m, res_mgr);
		}
	}

	g_anim_diag_last_db_s_ok.store(db_s_ok, std::memory_order_relaxed);
	g_anim_diag_last_db_m_ok.store(db_m_ok, std::memory_order_relaxed);
	g_anim_diag_last_tbl_ok.store(tbl_ok, std::memory_order_relaxed);
	g_anim_diag_last_build_path.store(path_used, std::memory_order_relaxed);
	g_anim_diag_last_build_obj.store(built_obj_val, std::memory_order_relaxed);
	g_anim_diag_last_deps_ret.store(deps_ret, std::memory_order_relaxed);
	g_anim_diag_last_bank_oid.store(bank_used, std::memory_order_relaxed);
	return bank_ok;
}

static void UpdateAnimOverrideActiveFlagLocked()
{
	bool any = (g_anim_slots[0].ovr_body_seq != 0 || g_anim_slots[0].ovr_face_seq != 0 ||
		g_anim_slots[0].pend_body_seq != 0 || g_anim_slots[0].pend_face_seq != 0 ||
		g_anim_slots[0].combo_active || fabsf(g_anim_slots[0].anim_speed - 1.0f) > 0.001f ||
		g_anim_slots[1].ovr_body_seq != 0 || g_anim_slots[1].ovr_face_seq != 0 ||
		g_anim_slots[1].pend_body_seq != 0 || g_anim_slots[1].pend_face_seq != 0 ||
		g_anim_slots[1].combo_active || fabsf(g_anim_slots[1].anim_speed - 1.0f) > 0.001f);
	g_anim_override_active.store(any, std::memory_order_relaxed);
}

static void ScanSlotMotionsOnGameThread(int slot_idx, void *a2, uint8_t *slot, uint32_t act_id, uint32_t tmp_id)
{
	uint8_t *res_mgr = nullptr;
	uint8_t *tree_root = nullptr;
	if (a2 && IsReadableRange(a2, 8))
	{
		res_mgr = *(uint8_t **)a2;
		if (res_mgr && IsReadableRange(res_mgr + 0x2E8, 8))
		{
			uint8_t *tree_obj = *(uint8_t **)(res_mgr + 0x2E8);
			if (tree_obj && IsReadableRange(tree_obj, 8))
				tree_root = *(uint8_t **)tree_obj;
		}
	}

	uint32_t sub_id = (slot && IsReadableRange(slot + 0x134, 4)) ? *(const uint32_t *)(slot + 0x134) : 0;
	int32_t action_num = (slot && IsReadableRange(slot + 0x140, 4)) ? *(const int32_t *)(slot + 0x140) : -1;

	void *learned_vt = nullptr;
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		learned_vt = g_anim_slots[slot_idx].seq_vtable;
	}
	if (tree_root && !learned_vt)
	{
		uint32_t probes[] = { tmp_id, act_id, sub_id, 0xa734b322u, 0xb885a3a2u, 0xd5c8c058u, 0x03a15ab7u, 0x02d17208u };
		for (uint32_t p : probes)
		{
			if (p != 0)
			{
				learned_vt = LookupResTreeVtable(tree_root, p, 0);
				if (learned_vt) break;
			}
		}
	}

	std::vector<uint32_t> loaded_keys;
	ResTreeScanDiag tree_diag;
	if (tree_root && learned_vt)
	{
		CollectResTreeKeys(tree_root, learned_vt, loaded_keys, 0, tree_diag);
		DPRINTF("camera_tool: res_tree slot=%d vt=0x%llx keys=%u visited=%d max_depth=%d skip_cnt=%d skip_read=%d skip_val=%d\n",
			slot_idx, (unsigned long long)(uintptr_t)learned_vt, (unsigned)loaded_keys.size(),
			tree_diag.visited, tree_diag.max_depth, tree_diag.skipped_cnt, tree_diag.skipped_read, tree_diag.skipped_val);
	}

	// Read mp->obj_58 sorted ActionID -> hash table (slot+0x00 -> +0x58)
	struct Obj58Pair { int32_t aid; uint32_t hash; };
	std::vector<Obj58Pair> obj58_entries;
	int32_t obj58_cur_idx = -1;
	uint32_t obj58_total = 0;
	if (slot && IsReadableRange(slot, 8))
	{
		uint8_t *entry = *(uint8_t **)slot;
		if (entry && IsReadableRange(entry + 0x58, 8))
		{
			uint8_t *obj58 = *(uint8_t **)(entry + 0x58);
			if (obj58 && IsReadableRange(obj58, 0x78))
			{
				uint32_t n_h40 = *(const uint32_t *)(obj58 + 0x0C);
				obj58_cur_idx = *(const int32_t *)(obj58 + 0x1C);
				const uint32_t *h40 = *(const uint32_t *const *)(obj58 + 0x40);
				const uint32_t *vals = *(const uint32_t *const *)(obj58 + 0x60);
				const int32_t  *keys = *(const int32_t *const *)(obj58 + 0x68);
				uint32_t n_map = *(const uint32_t *)(obj58 + 0x70);
				if (n_map > 0 && n_map <= 4096 && n_h40 > 0 && n_h40 <= 4096 &&
					h40 && vals && keys &&
					IsReadableRange(h40, (size_t)n_h40 * 4) &&
					IsReadableRange(vals, (size_t)n_map * 4) &&
					IsReadableRange(keys, (size_t)n_map * 4))
				{
					obj58_total = n_map;
					obj58_entries.reserve(n_map);
					for (uint32_t i = 0; i < n_map; i++)
					{
						uint32_t idx = vals[i];
						uint32_t hh = (idx < n_h40) ? h40[idx] : 0;
						if (hh != 0)
							obj58_entries.push_back({ keys[i], hh });
					}
				}
			}
		}
	}

	std::vector<MotionEntry> list;
	std::unordered_map<uint32_t, size_t> index_by_hash;
	auto Upsert = [&](uint32_t h, uint32_t sub, uint32_t row_key, int32_t aid_hint, bool in_tree, bool in_kodb, bool in_o58) {
		if (h == 0)
			return;
		auto it = index_by_hash.find(h);
		if (it != index_by_hash.end())
		{
			MotionEntry &e = list[it->second];
			if (in_tree) e.in_slot_tree = true;
			if (in_o58) e.in_obj58 = true;
			if (aid_hint >= 0 && e.action_id < 0) e.action_id = aid_hint;
			if (in_kodb)
			{
				e.in_kodb = true;
				if (e.sub == 0 && sub != 0) e.sub = sub;
				if (e.row_key == 0 && row_key != 0) e.row_key = row_key;
			}
			return;
		}
		MotionEntry e;
		e.hash = h;
		e.sub = sub;
		e.row_key = row_key;
		e.action_id = aid_hint;
		e.in_slot_tree = in_tree;
		e.in_kodb = in_kodb;
		e.in_obj58 = in_o58;
		index_by_hash[h] = list.size();
		list.push_back(e);
	};

	for (uint32_t k : loaded_keys)
		Upsert(k, 0, 0, -1, true, false, false);
	for (const Obj58Pair &op : obj58_entries)
		Upsert(op.hash, 0, 0, op.aid, false, false, true);

	if (g_kodb_motion_api_ok && g_pp_kodb_root && IsReadableRange(g_pp_kodb_root, 8))
	{
		uint8_t *kodb_root = *g_pp_kodb_root;
		if (kodb_root && IsReadableRange(kodb_root + 0x78, 0x30))
		{
			uint8_t *kodb_map = kodb_root + 0x78;
			uint32_t rc = g_fn_kodb_row_count(kMenuMotionTableId);
			if (rc > 512) rc = 512;
			for (uint32_t r = 1; r < rc; r++)
			{
				uint32_t rkey = g_fn_kodb_row_key(kMenuMotionTableId, (int32_t)r);
				int32_t idx = g_fn_kodb_lookup_row(kodb_map, kMenuMotionTableId, rkey);
				if (idx < 0)
					continue;
				uint32_t h130 = g_fn_kodb_get_u32(kodb_map, kMenuMotionTableId, kMenuMotionColMain, idx);
				uint32_t h134 = g_fn_kodb_get_u32(kodb_map, kMenuMotionTableId, kMenuMotionColSub, idx);
				if (h130 != 0)
					Upsert(h130, h134, rkey, -1, false, true, false);
			}
		}
	}

	uint32_t loaded_cnt = 0;
	uint32_t kodb_cnt = 0;
	std::lock_guard<std::mutex> lk(g_anim_mutex);
	if (!g_motion_names_loaded)
		LoadMotionNamesLocked();
	for (MotionEntry &e : list)
	{
		if (e.in_slot_tree || e.in_obj58) loaded_cnt++;
		if (e.in_kodb) kodb_cnt++;
		auto mit = g_motion_meta.find(e.hash);
		if (mit == g_motion_meta.end())
		{
			auto git = g_g1a_to_seq.find(e.hash);
			if (git != g_g1a_to_seq.end())
				mit = g_motion_meta.find(git->second);
		}
		if (mit != g_motion_meta.end())
		{
			if (e.action_id < 0) e.action_id = mit->second.action_id;
			e.kind = mit->second.kind;
			e.collides = mit->second.collides;
			if (!mit->second.name.empty()) e.label = mit->second.name;
		}
		if (e.label.empty())
		{
			auto nit = g_motion_names.find(e.hash);
			if (nit != g_motion_names.end())
				e.label = nit->second;
		}
	}
	AnimPauseSlotState &st = g_anim_slots[slot_idx];
	st.res_mgr = res_mgr;
	st.action_num = action_num;
	st.obj58_cur_idx = obj58_cur_idx;
	st.obj58_count = obj58_total;
	st.tree_visited = tree_diag.visited;
	st.tree_max_depth = tree_diag.max_depth;
	st.tree_skipped_cnt = tree_diag.skipped_cnt;
	st.tree_skipped_read = tree_diag.skipped_read;
	st.tree_skipped_val = tree_diag.skipped_val;
	if (learned_vt) st.seq_vtable = learned_vt;
	st.motions.swap(list);
	st.loaded_motion_count = loaded_cnt;
	st.kodb_motion_count = kodb_cnt;
	st.scan_req = false;
	st.selected_motion_idx = -1;
	for (size_t i = 0; i < st.motions.size(); i++)
	{
		if (st.motions[i].hash == act_id)
		{
			st.selected_motion_idx = (int)i;
			break;
		}
	}
	SaveResMgrPointersLocked();
	snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
		"Slot %d: %u loaded (tree=%u obj58=%u), %u menu (%u total)",
		slot_idx, loaded_cnt, (unsigned)loaded_keys.size(), obj58_total, kodb_cnt, (unsigned)st.motions.size());
}

static bool DumpMotionsToFileLocked(int slot_idx)
{
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kMotionDumpPath, "wb");
	if (!fp)
		return false;
	const AnimPauseSlotState &st = g_anim_slots[slot_idx];
	fprintf(fp, "# DOA6LR Menu / Select Screen Motions (Slot %d)\n", slot_idx);
	fprintf(fp, "# Current: act=0x%08x sub=0x%08x tmp=0x%08x tmpSub=0x%08x action_id=%d obj58=%u(cur=%d)\n",
		st.action_id, st.sub_id, st.temp_id, st.temp_sub_id, st.action_num, st.obj58_count, st.obj58_cur_idx);
	fprintf(fp, "# Loaded=%u KODB=%u Total=%u\n",
		st.loaded_motion_count, st.kodb_motion_count, (unsigned)st.motions.size());
	fprintf(fp, "# TreeDiag: visited=%d max_depth=%d skip_cnt=%d skip_read=%d skip_val=%d\n",
		st.tree_visited, st.tree_max_depth, st.tree_skipped_cnt, st.tree_skipped_read, st.tree_skipped_val);
	fprintf(fp, "# Override: body=0x%08x (pend=0x%08x) face=0x%08x (pend=0x%08x)\n\n",
		st.ovr_body_seq, st.pend_body_seq, st.ovr_face_seq, st.pend_face_seq);
	for (const MotionEntry &e : st.motions)
	{
		fprintf(fp, "0x%08x  id=%5d  %c%c  sub=0x%08x  key=0x%08x  [%s%s%s]%s%s\n",
			e.hash, e.action_id, e.kind, e.collides ? '!' : ' ', e.sub, e.row_key,
			e.in_slot_tree ? "L" : "-",
			e.in_obj58 ? "O" : "-",
			e.in_kodb ? "T" : "-",
			e.label.empty() ? "" : "  ",
			e.label.c_str());
	}
	fclose(fp);
	snprintf(g_anim_motion_status, sizeof(g_anim_motion_status), "Dumped %u motion(s) -> %s",
		(unsigned)st.motions.size(), kMotionDumpPath);
	return true;
}

static bool DumpAnimDiagToFileLocked(int slot_idx)
{
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kAnimDiagPath, "wb");
	if (!fp)
		return false;
	const AnimPauseSlotState &st = g_anim_slots[slot_idx];
	fprintf(fp, "# DOA6LR Animation Override & Photo Mode Diagnostic\n");
	fprintf(fp, "slot=%d act=0x%08x sub=0x%08x tmp=0x%08x action_num=%d bt=%.3f fps=%.1f\n",
		slot_idx, st.action_id, st.sub_id, st.temp_id, st.action_num, st.cur_body_time, st.cur_body_fps);
	fprintf(fp, "ovr_body=0x%08x pend_body=0x%08x ovr_face=0x%08x pend_face=0x%08x\n",
		st.ovr_body_seq, st.pend_body_seq, st.ovr_face_seq, st.pend_face_seq);
	fprintf(fp, "hooks: anim=%d obj58=%d body_eval=%d pm_set=%d pm_get=%d res_api=%d build_api=%d\n",
		g_hook_anim_ok ? 1 : 0, g_hook_obj58_ok ? 1 : 0, g_hook_body_eval_ok ? 1 : 0,
		g_hook_pm_set_ok ? 1 : 0, g_pm_get_cur_ok ? 1 : 0, g_res_load_api_ok ? 1 : 0, g_res_build_api_ok ? 1 : 0);
	fprintf(fp, "obj58_hits: body=%u (last=0x%08x) face=%u (last=0x%08x)\n",
		g_anim_diag_body_hits.load(), g_anim_diag_body_last_ret.load(),
		g_anim_diag_face_hits.load(), g_anim_diag_face_last_ret.load());
	fprintf(fp, "body_eval_3012670: calls=%u hash=0x%08x ret=%d prev78=0x%08x post78=0x%08x t=%.4f\n",
		g_anim_diag_eval_calls.load(), g_anim_diag_eval_hash.load(), g_anim_diag_eval_ret.load(),
		g_anim_diag_eval_prev78.load(), g_anim_diag_eval_post78.load(), g_anim_diag_eval_time.load());
	fprintf(fp, "last_load: seq_ready=%d seq_dur=%.3f robj_flags=0x%08x type_id=0x%08x child_vt=0x%08x r18=0x%llx r20=0x%llx g1a=0x%08x\n",
		g_anim_diag_last_seq_ready.load(), g_anim_diag_last_seq_dur.load(),
		g_anim_diag_last_robj_flags.load(), g_anim_diag_last_type_id.load(), g_anim_diag_last_child_type.load(),
		(unsigned long long)g_anim_diag_last_robj18.load(), (unsigned long long)g_anim_diag_last_robj20.load(),
		g_anim_diag_last_g1a.load());
	fprintf(fp, "last_build: path=%d dbS=%d dbM=%d tbl=%d deps=%d bank=0x%08x obj=0x%llx\n",
		g_anim_diag_last_build_path.load(),
		g_anim_diag_last_db_s_ok.load(), g_anim_diag_last_db_m_ok.load(), g_anim_diag_last_tbl_ok.load(),
		g_anim_diag_last_deps_ret.load(), g_anim_diag_last_bank_oid.load(),
		(unsigned long long)g_anim_diag_last_build_obj.load());
	fprintf(fp, "pm_last: P1 aid=%d cur=%d | P2 aid=%d cur=%d\n\n",
		g_pm_last_aid[0], g_pm_last_cur[0], g_pm_last_aid[1], g_pm_last_cur[1]);
	fprintf(fp, "[pm_trace] count=%d\n", g_pm_trace_count);
	int start = (g_pm_trace_count < kPmTraceMax) ? 0 : g_pm_trace_head;
	for (int i = 0; i < g_pm_trace_count; i++)
	{
		const PmTraceEvent &ev = g_pm_trace[(start + i) % kPmTraceMax];
		fprintf(fp, "  %llu P%u aid=%d cur=%d oid=0x%08x g1a=0x%08x %s\n",
			(unsigned long long)ev.ms, (unsigned)(ev.player + 1), ev.action_id, ev.cur_idx,
			ev.oid, ev.g1a, ev.name);
	}
	fclose(fp);
	snprintf(g_anim_motion_status, sizeof(g_anim_motion_status), "Dumped diag -> %s", kAnimDiagPath);
	return true;
}

static uint64_t ModelDisplayUpdateSlot_Patched(
	void *a1, void *a2, uint8_t *slot, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7)
{
	bool pause_on = g_anim_pause_enabled.load(std::memory_order_relaxed);
	bool overlay_on = extra_overlay_is_open();
	bool cmd_pend = g_anim_cmd_pending.load(std::memory_order_relaxed);
	bool ovr_on = g_anim_override_active.load(std::memory_order_relaxed);
	if (!pause_on && !overlay_on && !cmd_pend && !ovr_on)
		return g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);

	ULONGLONG now_ms = GetTickCount64();

	uint8_t *mgr = nullptr;
	int slot_idx = -1;
	if (slot && g_pp_model_display_mgr && IsReadableRange(g_pp_model_display_mgr, sizeof(uint8_t *)))
	{
		mgr = *g_pp_model_display_mgr;
		if (mgr)
		{
			if (slot == mgr + 0x98) slot_idx = 0;
			else if (slot == mgr + 0x98 + 0x2D8) slot_idx = 1;
		}
	}

	if (slot_idx < 0)
		return g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);

	if (!pause_on && !cmd_pend && !ovr_on && (now_ms - g_anim_last_ui_sample_ms[slot_idx].load(std::memory_order_relaxed)) < 120)
		return g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);

	if (!IsReadableRange(slot, 0x148))
		return g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);

	// Process any queued motion-change / scan command safely on the game thread
	AnimMotionCmd cmd;
	bool need_scan = false;
	uint8_t *cur_res_mgr = (a2 && IsReadableRange(a2, 8)) ? *(uint8_t **)a2 : nullptr;
	uint8_t *cur_res_ctx = (a2 && IsReadableRange((uint8_t *)a2 + 8, 8)) ? *(uint8_t **)((uint8_t *)a2 + 8) : nullptr;
	uint8_t *body_obj58 = GetObj58FromSlotEntry(slot, 0x00);
	uint8_t *face_obj58 = GetObj58FromSlotEntry(slot, 0x38);
	if (face_obj58 == body_obj58)
		face_obj58 = nullptr;

	uint32_t ovr_body_seq = 0, ovr_face_seq = 0;
	uint32_t pend_body_seq = 0, pend_face_seq = 0;
	bool body_load_issued = false, face_load_issued = false;
	bool body_deps_retry = false, face_deps_retry = false;
	int pend_body_frames = 0, pend_face_frames = 0;
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		AnimPauseSlotState &st = g_anim_slots[slot_idx];
		if (st.cmd.pending)
		{
			cmd = st.cmd;
			st.cmd = AnimMotionCmd();
		}
		if (st.res_mgr != cur_res_mgr)
		{
			st.res_mgr = cur_res_mgr;
			st.seq_vtable = nullptr;
			st.scan_req = true;
			st.has_orig_action = false;
			st.ovr_body_seq = 0;
			st.ovr_face_seq = 0;
			st.pend_body_seq = 0;
			st.pend_face_seq = 0;
			st.pend_body_frames = 0;
			st.pend_face_frames = 0;
			st.body_load_issued = false;
			st.face_load_issued = false;
			st.body_deps_retry = false;
			st.face_deps_retry = false;
			ClearSlotComboLocked(st);
			st.anim_speed = 1.0f;
			st.ovr_body_dur_sec = 0.0f;
			st.speed_init = false;
			st.speed_prev_bt = -1.0f;
			g_anim_singleton_db_missing_mgr.store(nullptr, std::memory_order_relaxed);
			UpdateAnimOverrideActiveFlagLocked();
		}
		ovr_body_seq = st.ovr_body_seq;
		ovr_face_seq = st.ovr_face_seq;
		pend_body_seq = st.pend_body_seq;
		pend_face_seq = st.pend_face_seq;
		body_load_issued = st.body_load_issued;
		face_load_issued = st.face_load_issued;
		body_deps_retry = st.body_deps_retry;
		face_deps_retry = st.face_deps_retry;
		pend_body_frames = st.pend_body_frames;
		pend_face_frames = st.pend_face_frames;
		need_scan = (overlay_on && st.scan_req) || cmd.scan_only;
		if (!g_anim_slots[0].cmd.pending && !g_anim_slots[1].cmd.pending)
			g_anim_cmd_pending.store(false, std::memory_order_relaxed);
	}

	uint32_t act_id = *(const uint32_t *)(slot + 0x130);
	uint32_t sub_id = *(const uint32_t *)(slot + 0x134);
	uint32_t tmp_id = *(const uint32_t *)(slot + 0x138);
	uint32_t tmp_sub_id = *(const uint32_t *)(slot + 0x13C);
	int32_t  action_num = *(const int32_t *)(slot + 0x140);

	std::vector<uint32_t> combo_preload_seqs;
	uint32_t combo_preload_active_step_seq = 0;
	if (cmd.pending && !cmd.scan_only)
	{
		char status_buf[160] = "";
		bool reset_hold = false;
		if (cmd.clear_body_ovr || cmd.clear_face_ovr || cmd.set_body_ovr || cmd.set_face_ovr ||
			cmd.start_combo || cmd.restart_combo || cmd.clear_combo)
		{
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (cmd.clear_body_ovr || cmd.clear_combo)
			{
				ClearSlotComboLocked(st);
				if (cmd.clear_body_ovr)
				{
					st.ovr_body_seq = 0;
					st.pend_body_seq = 0;
					st.pend_body_frames = 0;
					st.body_load_issued = false;
					st.body_deps_retry = false;
					ovr_body_seq = 0;
					pend_body_seq = 0;
					st.ovr_body_dur_sec = 0.0f;
					st.speed_init = false;
					reset_hold = true;
					snprintf(status_buf, sizeof(status_buf), "Slot %d: cleared body override", slot_idx);
					DPRINTF("camera_tool: slot=%d clear body ovr\n", slot_idx);
				}
			}
			if (cmd.clear_face_ovr)
			{
				st.ovr_face_seq = 0;
				st.pend_face_seq = 0;
				st.pend_face_frames = 0;
				st.face_load_issued = false;
				st.face_deps_retry = false;
				ovr_face_seq = 0;
				pend_face_seq = 0;
				snprintf(status_buf, sizeof(status_buf), "Slot %d: cleared face override", slot_idx);
				DPRINTF("camera_tool: slot=%d clear face ovr\n", slot_idx);
			}
			if (cmd.set_body_ovr && cmd.hash != 0)
			{
				ClearSlotComboLocked(st);
				st.pend_body_seq = cmd.hash;
				st.pend_body_frames = 0;
				st.body_load_issued = false;
				st.body_deps_retry = false;
				pend_body_seq = cmd.hash;
				pend_body_frames = 0;
				body_load_issued = false;
				body_deps_retry = false;
				snprintf(status_buf, sizeof(status_buf), "Slot %d: loading body 0x%08x...", slot_idx, cmd.hash);
			}
			if (cmd.start_combo && cmd.combo_idx >= 0 && cmd.combo_idx < (int)g_move_combos.size())
			{
				const MoveCombo &mc = g_move_combos[cmd.combo_idx];
				bool need_preload = (st.combo_preloaded_idx != cmd.combo_idx);
				st.combo_active = true;
				st.combo_idx = cmd.combo_idx;
				st.combo_step_mode = cmd.combo_step_mode;
				st.combo_loop = cmd.combo_loop;
				st.combo_hold_end = false;
				st.combo_wait_load = true;
				st.combo_need_rewind = true;
				st.combo_prev_bt = -1.0f;
				st.combo_accum_bt = 0.0f;
				st.combo_last_ms = now_ms;
				st.combo_steps_seq.clear();
				st.combo_steps_frames.clear();
				st.combo_steps_names.clear();
				for (const ComboStep &cs : mc.steps)
				{
					st.combo_steps_seq.push_back(cs.hash);
					st.combo_steps_frames.push_back(cs.frames);
					st.combo_steps_names.push_back(cs.name);
				}
				int nsteps = (int)st.combo_steps_seq.size();
				st.combo_step = (cmd.combo_step_mode > 0 && cmd.combo_step_mode <= nsteps) ? (cmd.combo_step_mode - 1) : 0;
				uint32_t first_seq = st.combo_steps_seq[st.combo_step];
				st.pend_body_seq = first_seq;
				st.pend_body_frames = 0;
				st.body_load_issued = false;
				st.body_deps_retry = false;
				pend_body_seq = first_seq;
				pend_body_frames = 0;
				body_load_issued = false;
				body_deps_retry = false;
				if (need_preload)
				{
					st.combo_preloaded_idx = cmd.combo_idx;
					combo_preload_active_step_seq = first_seq;
					for (uint32_t sq : st.combo_steps_seq)
					{
						if (std::find(combo_preload_seqs.begin(), combo_preload_seqs.end(), sq) == combo_preload_seqs.end())
							combo_preload_seqs.push_back(sq);
					}
				}
				snprintf(status_buf, sizeof(status_buf), "Slot %d: combo %s %s (step %d/%d)",
					slot_idx, mc.char_code.c_str(), mc.cmd.c_str(), st.combo_step + 1, nsteps);
			}
			else if (cmd.restart_combo && st.combo_active && !st.combo_steps_seq.empty())
			{
				int nsteps = (int)st.combo_steps_seq.size();
				st.combo_step = (st.combo_step_mode > 0 && st.combo_step_mode <= nsteps) ? (st.combo_step_mode - 1) : 0;
				st.combo_hold_end = false;
				st.combo_wait_load = true;
				st.combo_need_rewind = true;
				st.combo_prev_bt = -1.0f;
				st.combo_accum_bt = 0.0f;
				st.combo_last_ms = now_ms;
				uint32_t first_seq = st.combo_steps_seq[st.combo_step];
				st.pend_body_seq = first_seq;
				st.pend_body_frames = 0;
				st.body_load_issued = false;
				st.body_deps_retry = false;
				pend_body_seq = first_seq;
				pend_body_frames = 0;
				body_load_issued = false;
				body_deps_retry = false;
				snprintf(status_buf, sizeof(status_buf), "Slot %d: restart step %d/%d", slot_idx, st.combo_step + 1, nsteps);
			}
			if (cmd.set_face_ovr && cmd.hash != 0)
			{
				st.pend_face_seq = cmd.hash;
				st.pend_face_frames = 0;
				st.face_load_issued = false;
				st.face_deps_retry = false;
				pend_face_seq = cmd.hash;
				pend_face_frames = 0;
				face_load_issued = false;
				face_deps_retry = false;
				snprintf(status_buf, sizeof(status_buf), "Slot %d: loading face 0x%08x...", slot_idx, cmd.hash);
			}
			UpdateAnimOverrideActiveFlagLocked();
			if (reset_hold)
			{
				st.frozen_valid = false;
				st.recapture_req = pause_on;
				st.step_delta = 0.0f;
			}
			if (status_buf[0])
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status), "%s", status_buf);
		}
		if (!cmd.set_body_ovr && !cmd.set_face_ovr && !cmd.start_combo && !cmd.restart_combo &&
			(cmd.clear_temp || cmd.hash != 0) && mgr && g_md_motion_api_ok)
		{
			if (cmd.clear_temp)
			{
				g_fn_md_play_temp_motion(mgr, (uint8_t)slot_idx, 0, 0);
				snprintf(status_buf, sizeof(status_buf), "Slot %d: cleared temp override", slot_idx);
			}
			else if (cmd.is_temp)
			{
				g_fn_md_play_temp_motion(mgr, (uint8_t)slot_idx, cmd.hash, cmd.param);
				snprintf(status_buf, sizeof(status_buf), "Slot %d: PlayTemp 0x%08x (sub=0x%x)", slot_idx, cmd.hash, cmd.param);
			}
			else
			{
				g_fn_md_set_motion(mgr, (uint8_t)slot_idx, cmd.hash, cmd.param);
				snprintf(status_buf, sizeof(status_buf), "Slot %d: SetMotion 0x%08x (sub=0x%x)", slot_idx, cmd.hash, cmd.param);
			}
			{
				std::lock_guard<std::mutex> lk(g_anim_mutex);
				AnimPauseSlotState &st = g_anim_slots[slot_idx];
				st.frozen_valid = false;
				st.recapture_req = pause_on;
				st.step_delta = 0.0f;
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status), "%s", status_buf);
			}
			act_id = *(const uint32_t *)(slot + 0x130);
			sub_id = *(const uint32_t *)(slot + 0x134);
			tmp_id = *(const uint32_t *)(slot + 0x138);
			tmp_sub_id = *(const uint32_t *)(slot + 0x13C);
			action_num = *(const int32_t *)(slot + 0x140);
		}
	}

	// Preload all unique steps of a newly selected Photo Mode combo once (off-lock)
	if (!combo_preload_seqs.empty() && g_res_build_api_ok && cur_res_mgr && cur_res_ctx)
	{
		bool active_issued = false;
		bool active_retry = false;
		for (uint32_t sq : combo_preload_seqs)
		{
			if (sq == 0)
				continue;
			char cc[4] = {};
			{
				std::lock_guard<std::mutex> lk(g_anim_mutex);
				LookupMotionCharCodeLocked(sq, cc);
			}
			bool pre_retry = false;
			bool ok_pre = TryBuildAndLoadResource(slot_idx, cur_res_mgr, cur_res_ctx, sq, false, cc, false, &pre_retry);
			if (sq == combo_preload_active_step_seq && (ok_pre || pre_retry))
			{
				active_issued = true;
				active_retry = (!ok_pre && pre_retry);
			}
		}
		if (active_issued)
		{
			body_load_issued = true;
			body_deps_retry = active_retry;
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			g_anim_slots[slot_idx].body_load_issued = true;
			g_anim_slots[slot_idx].body_deps_retry = active_retry;
		}
	}

	// Process pending on-demand SequentialPlayer loads for Body & Face
	auto ServicePendingOverride = [&](bool is_face, uint32_t &pend_seq, uint32_t &ovr_seq, int &pend_frames, bool &load_issued, bool &deps_retry) {
		if (pend_seq == 0)
			return;
		uint8_t *robj = nullptr;
		uint32_t robj_flags = 0, child_type = 0, type_id = 0;
		uintptr_t robj18 = 0, robj20 = 0;
		float seq_dur = -1.0f;
		bool seq_ready = InspectResObjState(cur_res_mgr, cur_res_ctx, pend_seq,
			robj, robj_flags, robj18, robj20, child_type, type_id, seq_dur);
		uint32_t g1a_hash = 0;
		char char_hint[4] = {};
		{
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			if (!is_face)
				g1a_hash = LookupMotionG1aLocked(pend_seq);
			LookupMotionCharCodeLocked(pend_seq, char_hint);
		}
		if (!is_face)
		{
			g_anim_diag_last_seq_ready.store(seq_ready ? 1 : 0, std::memory_order_relaxed);
			g_anim_diag_last_seq_dur.store(seq_dur, std::memory_order_relaxed);
			g_anim_diag_last_robj_flags.store(robj_flags, std::memory_order_relaxed);
			g_anim_diag_last_type_id.store(type_id, std::memory_order_relaxed);
			g_anim_diag_last_child_type.store(child_type, std::memory_order_relaxed);
			g_anim_diag_last_robj18.store((uint64_t)robj18, std::memory_order_relaxed);
			g_anim_diag_last_robj20.store((uint64_t)robj20, std::memory_order_relaxed);
			g_anim_diag_last_g1a.store(g1a_hash, std::memory_order_relaxed);
		}

		bool body_dur_ok = (is_face || (robj18 != 0 && seq_dur > 0.001f));
		if (seq_ready && body_dur_ok)
		{
			uint32_t seq = pend_seq;
			const char *reject_reason = nullptr;
			if (!ValidateSeqForChannel(cur_res_mgr, cur_res_ctx, seq, is_face, reject_reason))
			{
				std::lock_guard<std::mutex> lk(g_anim_mutex);
				AnimPauseSlotState &st = g_anim_slots[slot_idx];
				if (is_face) { st.pend_face_seq = 0; st.pend_face_frames = 0; st.face_load_issued = false; st.face_deps_retry = false; }
				else { st.pend_body_seq = 0; st.pend_body_frames = 0; st.body_load_issued = false; st.body_deps_retry = false; ClearSlotComboLocked(st); }
				UpdateAnimOverrideActiveFlagLocked();
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: rejected %s 0x%08x (%s)", slot_idx, is_face ? "face" : "body", seq,
					reject_reason ? reject_reason : "incompatible");
				DPRINTF("camera_tool: slot=%d REJECTED %s 0x%08x (%s)\n",
					slot_idx, is_face ? "face" : "body", seq, reject_reason ? reject_reason : "incompatible");
				pend_seq = 0;
				pend_frames = 0;
				load_issued = false;
				deps_retry = false;
				return;
			}
			ovr_seq = seq;
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (is_face)
			{
				st.ovr_face_seq = seq;
				st.pend_face_seq = 0;
				st.pend_face_frames = 0;
				st.face_load_issued = false;
				st.face_deps_retry = false;
			}
			else
			{
				st.ovr_body_seq = seq;
				st.ovr_body_dur_sec = seq_dur;
				st.speed_init = false;
				st.pend_body_seq = 0;
				st.pend_body_frames = 0;
				st.body_load_issued = false;
				st.body_deps_retry = false;
				st.frozen_valid = false;
				st.recapture_req = pause_on;
				st.step_delta = 0.0f;
				if (st.combo_active && st.combo_wait_load)
				{
					st.combo_wait_load = false;
					st.combo_need_rewind = true;
					st.combo_prev_bt = -1.0f;
					st.combo_accum_bt = 0.0f;
					st.combo_last_ms = now_ms;
				}
			}
			UpdateAnimOverrideActiveFlagLocked();
			if (!is_face)
			{
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: body 0x%08x (%df) dur=%.2fs",
					slot_idx, seq, pend_frames, seq_dur);
				DPRINTF("camera_tool: slot=%d body ready 0x%08x frames=%d dur=%.3f body_obj58=0x%llx face_obj58=0x%llx\n",
					slot_idx, seq, pend_frames, seq_dur,
					(unsigned long long)(uintptr_t)body_obj58, (unsigned long long)(uintptr_t)face_obj58);
			}
			else
			{
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: playing face 0x%08x (%df)", slot_idx, seq, pend_frames);
				DPRINTF("camera_tool: slot=%d face ready 0x%08x frames=%d body_obj58=0x%llx face_obj58=0x%llx\n",
					slot_idx, seq, pend_frames,
					(unsigned long long)(uintptr_t)body_obj58, (unsigned long long)(uintptr_t)face_obj58);
			}
			pend_seq = 0;
			pend_frames = 0;
			load_issued = false;
			deps_retry = false;
			return;
		}
		if (!load_issued)
		{
			load_issued = true;
			bool retryable = false;
			bool ok_any = TryBuildAndLoadResource(slot_idx, cur_res_mgr, cur_res_ctx, pend_seq, is_face, char_hint, false, &retryable);
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (!ok_any && !retryable)
			{
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: load %s 0x%08x failed (p=%d dbS=%d dbM=%d tbl=%d deps=%d)",
					slot_idx, is_face ? "face" : "body", pend_seq,
					g_anim_diag_last_build_path.load(), g_anim_diag_last_db_s_ok.load(),
					g_anim_diag_last_db_m_ok.load(), g_anim_diag_last_tbl_ok.load(),
					g_anim_diag_last_deps_ret.load());
				if (is_face) { st.pend_face_seq = 0; st.face_load_issued = false; st.face_deps_retry = false; }
				else { st.pend_body_seq = 0; st.body_load_issued = false; st.body_deps_retry = false; ClearSlotComboLocked(st); }
				UpdateAnimOverrideActiveFlagLocked();
				pend_seq = 0;
				deps_retry = false;
				return;
			}
			deps_retry = (!ok_any && retryable);
			if (is_face) { st.face_load_issued = true; st.face_deps_retry = deps_retry; }
			else { st.body_load_issued = true; st.body_deps_retry = deps_retry; }
			if (deps_retry)
			{
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: waiting %s 0x%08x (streaming deps...)", slot_idx, is_face ? "face" : "body", pend_seq);
			}
		}
		else if (deps_retry && pend_frames > 0 && (pend_frames % 10) == 0)
		{
			bool retryable = false;
			bool ok_any = TryBuildAndLoadResource(slot_idx, cur_res_mgr, cur_res_ctx, pend_seq, is_face, char_hint, true, &retryable);
			if (ok_any)
			{
				deps_retry = false;
				std::lock_guard<std::mutex> lk(g_anim_mutex);
				if (is_face) g_anim_slots[slot_idx].face_deps_retry = false;
				else g_anim_slots[slot_idx].body_deps_retry = false;
			}
			else if (!retryable)
			{
				std::lock_guard<std::mutex> lk(g_anim_mutex);
				AnimPauseSlotState &st = g_anim_slots[slot_idx];
				snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
					"Slot %d: load %s 0x%08x failed (deps lost)", slot_idx, is_face ? "face" : "body", pend_seq);
				if (is_face) { st.pend_face_seq = 0; st.pend_face_frames = 0; st.face_load_issued = false; st.face_deps_retry = false; }
				else { st.pend_body_seq = 0; st.pend_body_frames = 0; st.body_load_issued = false; st.body_deps_retry = false; ClearSlotComboLocked(st); }
				UpdateAnimOverrideActiveFlagLocked();
				pend_seq = 0;
				pend_frames = 0;
				load_issued = false;
				deps_retry = false;
				return;
			}
		}
		pend_frames++;
		if (pend_frames > 180)
		{
			uint32_t seq = pend_seq;
			DPRINTF("camera_tool: slot=%d %s load TIMEOUT 0x%08x f=%d rdy=%d robj=0x%llx fl=0x%x r18=0x%llx dur=%.3f mgr=0x%llx ctx=0x%llx\n",
				slot_idx, is_face ? "face" : "body", seq, pend_frames, seq_ready ? 1 : 0,
				(unsigned long long)(uintptr_t)robj, robj_flags, (unsigned long long)robj18, seq_dur,
				(unsigned long long)(uintptr_t)cur_res_mgr, (unsigned long long)(uintptr_t)cur_res_ctx);
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (is_face) { st.pend_face_seq = 0; st.pend_face_frames = 0; st.face_load_issued = false; st.face_deps_retry = false; }
			else { st.pend_body_seq = 0; st.pend_body_frames = 0; st.body_load_issued = false; st.body_deps_retry = false; ClearSlotComboLocked(st); }
			UpdateAnimOverrideActiveFlagLocked();
			snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
				"Slot %d: %s 0x%08x not loaded (dur=%.2fs)", slot_idx, is_face ? "face" : "body", seq, seq_dur);
			pend_seq = 0;
			deps_retry = false;
			return;
		}
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		AnimPauseSlotState &st = g_anim_slots[slot_idx];
		if (is_face) st.pend_face_frames = pend_frames;
		else st.pend_body_frames = pend_frames;
	};

	if (pend_body_seq != 0)
		ServicePendingOverride(false, pend_body_seq, ovr_body_seq, pend_body_frames, body_load_issued, body_deps_retry);
	if (pend_face_seq != 0)
		ServicePendingOverride(true, pend_face_seq, ovr_face_seq, pend_face_frames, face_load_issued, face_deps_retry);

	if (need_scan && cur_res_mgr)
		ScanSlotMotionsOnGameThread(slot_idx, a2, slot, act_id, tmp_id);

	int target = g_anim_pause_target.load(std::memory_order_relaxed);
	bool pause_this = pause_on && (target == 0 || target == (slot_idx + 1));

	uint8_t *body_mp = GetMotionPlayerFromSlotEntry(slot, 0x00);
	float bt = 0.0f, bfps = 60.0f;
	bool has_b = ReadMpTimeDur(body_mp, bt, bfps);

	if (!pause_this)
	{
		// Photo Mode combo sequencer: advance multi-step chains & slow-motion pacing
		bool combo_pin_body = false;
		float combo_pin_t = 0.0f;
		bool combo_post_rewind = false;
		uint32_t next_step_check_seq = 0;
		bool next_step_loop_wrap = false;
		int next_step_idx = -1;
		{
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (st.combo_active && !st.combo_wait_load && !st.combo_steps_seq.empty())
			{
				int nsteps = (int)st.combo_steps_seq.size();
				if (st.combo_step < 0 || st.combo_step >= nsteps)
					st.combo_step = 0;
				float dur = (st.combo_step < (int)st.combo_steps_frames.size()) ? (float)st.combo_steps_frames[st.combo_step] : 0.0f;
				float fps_eff = (has_b && bfps > 1.0f) ? bfps : 60.0f;
				if (st.combo_need_rewind)
				{
					st.combo_need_rewind = false;
					st.combo_prev_bt = 0.0f;
					st.combo_accum_bt = 0.0f;
					st.combo_last_ms = now_ms;
					combo_post_rewind = true;
					if (fabsf(st.anim_speed - 1.0f) > 0.001f)
					{
						combo_pin_body = has_b;
						combo_pin_t = 0.0f;
					}
				}
				else if (st.combo_hold_end)
				{
					combo_pin_body = has_b;
					combo_pin_t = (dur > 1.0f) ? (dur - 1.0f) : bt;
				}
				else if (has_b)
				{
					float cur_t = bt;
					if (fabsf(st.anim_speed - 1.0f) > 0.001f)
					{
						float dt_s = (now_ms >= st.combo_last_ms) ? ((float)(now_ms - st.combo_last_ms) * 0.001f) : 0.0f;
						if (dt_s > 0.1f) dt_s = 0.1f;
						st.combo_last_ms = now_ms;
						st.combo_accum_bt += dt_s * fps_eff * st.anim_speed;
						if (st.combo_accum_bt < 0.0f) st.combo_accum_bt = 0.0f;
						if (dur > 0.0f && st.combo_accum_bt > dur) st.combo_accum_bt = dur;
						cur_t = st.combo_accum_bt;
						combo_pin_body = true;
						combo_pin_t = st.combo_accum_bt;
					}
					else
					{
						st.combo_last_ms = now_ms;
					}

					bool step_ended = (dur > 2.0f && cur_t >= dur - 2.0f) ||
						(st.combo_prev_bt > 4.0f && cur_t + 1.0f < st.combo_prev_bt);
					st.combo_prev_bt = cur_t;

					if (step_ended)
					{
						if (st.combo_step_mode == 0)
						{
							if (st.combo_step + 1 < nsteps)
							{
								next_step_idx = st.combo_step + 1;
								next_step_check_seq = st.combo_steps_seq[next_step_idx];
							}
							else if (st.combo_loop)
							{
								next_step_idx = 0;
								next_step_check_seq = st.combo_steps_seq[0];
								next_step_loop_wrap = true;
							}
							else
							{
								st.combo_hold_end = true;
								combo_pin_body = true;
								combo_pin_t = (dur > 1.0f) ? (dur - 1.0f) : cur_t;
							}
						}
						else
						{
							// Single-step mode: loop back to 0 or hold final frame
							if (st.combo_loop)
							{
								st.combo_need_rewind = false;
								st.combo_prev_bt = 0.0f;
								st.combo_accum_bt = 0.0f;
								combo_post_rewind = true;
								if (fabsf(st.anim_speed - 1.0f) > 0.001f)
									combo_pin_t = 0.0f;
							}
							else
							{
								st.combo_hold_end = true;
								combo_pin_body = true;
								combo_pin_t = (dur > 1.0f) ? (dur - 1.0f) : cur_t;
							}
						}
					}
				}
			}
			else if (has_b && fabsf(st.anim_speed - 1.0f) > 0.001f)
			{
				// Universal playback speed for non-combo animations (Poses / Face / Moves / All / Slot)
				float fps_eff = (bfps > 1.0f) ? bfps : 60.0f;
				bool track_changed = (!st.speed_init || st.speed_track_mp != body_mp ||
					st.speed_track_seq != ovr_body_seq || st.speed_track_act != act_id ||
					(st.speed_prev_bt > 4.0f && bt + 2.0f < st.speed_prev_bt));
				st.speed_prev_bt = bt;
				if (track_changed)
				{
					st.speed_init = true;
					st.speed_track_mp = body_mp;
					st.speed_track_seq = ovr_body_seq;
					st.speed_track_act = act_id;
					st.speed_accum_bt = bt;
					st.speed_last_ms = now_ms;
				}
				else
				{
					float dt_s = (now_ms >= st.speed_last_ms) ? ((float)(now_ms - st.speed_last_ms) * 0.001f) : 0.0f;
					if (dt_s > 0.1f) dt_s = 0.1f;
					st.speed_last_ms = now_ms;
					st.speed_accum_bt += dt_s * fps_eff * st.anim_speed;
					if (st.speed_accum_bt < 0.0f) st.speed_accum_bt = 0.0f;
					float dur_f = (ovr_body_seq != 0 && st.ovr_body_dur_sec > 0.01f)
						? (st.ovr_body_dur_sec * fps_eff) : 0.0f;
					if (dur_f > 2.0f && st.speed_accum_bt >= dur_f)
						st.speed_accum_bt = fmodf(st.speed_accum_bt, dur_f);
				}
				combo_pin_body = true;
				combo_pin_t = st.speed_accum_bt;
			}
			else
			{
				st.speed_init = false;
				st.speed_prev_bt = bt;
				st.speed_last_ms = now_ms;
			}
		}

		// Transition to next combo step off-lock (instant swap if already preloaded!)
		if (next_step_idx >= 0 && next_step_check_seq != 0)
		{
			bool ready = TryCheckResLoaded(cur_res_mgr, cur_res_ctx, next_step_check_seq);
			const char *rej = nullptr;
			bool valid = ready && ValidateSeqForChannel(cur_res_mgr, cur_res_ctx, next_step_check_seq, false, rej);
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			if (st.combo_active)
			{
				st.combo_step = next_step_idx;
				st.combo_prev_bt = 0.0f;
				st.combo_accum_bt = 0.0f;
				st.combo_last_ms = now_ms;
				st.combo_hold_end = false;
				if (ready && valid)
				{
					st.ovr_body_seq = next_step_check_seq;
					st.pend_body_seq = 0;
					st.pend_body_frames = 0;
					st.body_load_issued = false;
					st.body_deps_retry = false;
					st.combo_wait_load = false;
					ovr_body_seq = next_step_check_seq;
					combo_post_rewind = true;
					if (fabsf(st.anim_speed - 1.0f) > 0.001f)
					{
						combo_pin_body = has_b;
						combo_pin_t = 0.0f;
					}
					(void)next_step_loop_wrap;
				}
				else if (ready && !valid)
				{
					ClearSlotComboLocked(st);
					snprintf(g_anim_motion_status, sizeof(g_anim_motion_status),
						"Slot %d: combo step rejected (%s)", slot_idx, rej ? rej : "invalid");
					UpdateAnimOverrideActiveFlagLocked();
				}
				else
				{
					st.pend_body_seq = next_step_check_seq;
					st.pend_body_frames = 0;
					st.body_load_issued = false;
					st.body_deps_retry = false;
					st.combo_wait_load = true;
					UpdateAnimOverrideActiveFlagLocked();
				}
			}
		}

		g_anim_last_ui_sample_ms[slot_idx].store(now_ms, std::memory_order_relaxed);
		if (overlay_on)
		{
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			AnimPauseSlotState &st = g_anim_slots[slot_idx];
			bool reset_max = (st.body_mp != body_mp || st.action_id != act_id || st.temp_id != tmp_id);
			if (!st.has_orig_action && act_id != 0)
			{
				st.orig_action_id = act_id;
				st.orig_sub_id = sub_id;
				st.has_orig_action = true;
			}
			st.slot_ptr = slot;
			st.body_mp = body_mp;
			st.action_id = act_id;
			st.sub_id = sub_id;
			st.temp_id = tmp_id;
			st.temp_sub_id = tmp_sub_id;
			st.action_num = action_num;
			st.last_seen_ms = now_ms;
			st.frozen_valid = false;
			st.step_delta = 0.0f;
			st.recapture_req = false;
			if (has_b)
			{
				st.cur_body_time = combo_pin_body ? combo_pin_t : bt;
				st.cur_body_fps = (bfps > 0.0f) ? bfps : 60.0f;
				float step_dur = (st.combo_active && st.combo_step < (int)st.combo_steps_frames.size())
					? (float)st.combo_steps_frames[st.combo_step] : 0.0f;
				if (step_dur > 0.0f)
					st.observed_max_frame = step_dur;
				else if (reset_max)
					st.observed_max_frame = std::max(120.0f, bt);
				else if (bt > st.observed_max_frame)
					st.observed_max_frame = bt;
			}
		}
		if (combo_pin_body)
			WriteMpTime(body_mp, combo_pin_t);
		uint64_t ret = 0;
		{
			ScopedObj58Override guard(body_obj58, ovr_body_seq, face_obj58, ovr_face_seq);
			ret = g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);
		}
		uint8_t *post_mp = GetMotionPlayerFromSlotEntry(slot, 0x00);
		if (combo_post_rewind && post_mp)
			WriteMpTime(post_mp, 0.0f);
		else if (combo_pin_body && post_mp == body_mp)
			WriteMpTime(body_mp, combo_pin_t);
		return ret;
	}

	bool pinned_body = false;
	float pin_b = 0.0f;
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		AnimPauseSlotState &st = g_anim_slots[slot_idx];
		bool act_changed = (st.action_id != act_id || st.temp_id != tmp_id);
		bool mp_changed = (st.body_mp != body_mp);
		if (!st.has_orig_action && act_id != 0)
		{
			st.orig_action_id = act_id;
			st.orig_sub_id = sub_id;
			st.has_orig_action = true;
		}
		st.slot_ptr = slot;
		st.action_id = act_id;
		st.sub_id = sub_id;
		st.temp_id = tmp_id;
		st.temp_sub_id = tmp_sub_id;
		st.action_num = action_num;
		st.last_seen_ms = now_ms;
		if (has_b)
		{
			st.cur_body_time = bt;
			st.cur_body_fps = (bfps > 0.0f) ? bfps : 60.0f;
			if (act_changed || mp_changed)
				st.observed_max_frame = std::max(120.0f, bt);
			else if (bt > st.observed_max_frame)
				st.observed_max_frame = bt;
		}

		if (!st.frozen_valid || st.recapture_req || mp_changed || act_changed)
		{
			st.body_mp = body_mp;
			st.frozen_body_time = has_b ? ClampMpFrame(bt) : 0.0f;
			st.frozen_valid = has_b;
			st.recapture_req = false;
		}

		if (st.step_delta != 0.0f && has_b && st.frozen_valid)
		{
			st.frozen_body_time = ClampMpFrame(st.frozen_body_time + st.step_delta);
			st.step_delta = 0.0f;
		}

		if (st.frozen_valid && has_b)
		{
			st.frozen_body_time = ClampMpFrame(st.frozen_body_time);
			if (st.frozen_body_time > st.observed_max_frame)
				st.observed_max_frame = st.frozen_body_time;
			pin_b = st.frozen_body_time;
			pinned_body = true;
			st.cur_body_time = pin_b;
		}
	}

	if (pinned_body)
		WriteMpTime(body_mp, pin_b);

	uint64_t ret = 0;
	{
		ScopedObj58Override guard(body_obj58, ovr_body_seq, face_obj58, ovr_face_seq);
		ret = g_orig_model_display_update_slot(a1, a2, slot, a4, a5, a6, a7);
	}

	if (pinned_body && GetMotionPlayerFromSlotEntry(slot, 0x00) == body_mp)
		WriteMpTime(body_mp, pin_b);
	return ret;
}

static bool IsPhotoModeActive()
{
	if (!g_pp_photomode_mgr || !IsReadableRange(g_pp_photomode_mgr, sizeof(uint8_t *)))
		return false;
	uint8_t *pm = *g_pp_photomode_mgr;
	if (!pm || !IsReadableRange(pm + 0x47E5, 1))
		return false;
	return pm[0x47E5] != 0;
}

static float *ResolveWatchTuningPtr()
{
	if (!g_pp_watch_cfg_root || !IsReadableRange(g_pp_watch_cfg_root, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *r0 = *g_pp_watch_cfg_root;
	if (!r0 || !IsReadableRange(r0 + 0xD0, sizeof(uint8_t *)))
		return nullptr;
	uint8_t *r1 = *(uint8_t **)(r0 + 0xD0);
	if (!r1 || !IsReadableRange(r1 + 0x28, sizeof(uint8_t *)))
		return nullptr;
	float *t = *(float **)(r1 + 0x28);
	if (!t || !IsWritableRange(t, kWatchTuningFloats * sizeof(float)))
		return nullptr;
	return t;
}

static void RestoreWatchTuningLocked()
{
	if (!g_watch_has_orig || !g_watch_modified)
		return;
	float *t = ResolveWatchTuningPtr();
	if (t && t == g_watch_tuning_ptr)
	{
		for (size_t i = 0; i < kWatchTuningFloats; i++)
		{
			t[i] = g_watch_orig_tuning[i];
			g_watch_cur_tuning[i] = g_watch_orig_tuning[i];
		}
	}
	g_watch_modified = false;
	g_watch_modified_atomic.store(false, std::memory_order_relaxed);
}

static void ApplyWatchTuningLocked(bool active)
{
	float *t = ResolveWatchTuningPtr();
	if (!t)
		return;

	if (!g_watch_has_orig || g_watch_tuning_ptr != t)
	{
		for (size_t i = 0; i < kWatchTuningFloats; i++)
		{
			g_watch_orig_tuning[i] = t[i];
			g_watch_cur_tuning[i] = t[i];
		}
		g_watch_tuning_ptr = t;
		g_watch_has_orig = true;
		g_watch_modified = false;
		g_watch_modified_atomic.store(false, std::memory_order_relaxed);
	}

	if (!active)
	{
		if (g_watch_modified)
			RestoreWatchTuningLocked();
		return;
	}

	float next[kWatchTuningFloats];
	memcpy(next, g_watch_orig_tuning, sizeof(next));

	// Extra directly-editable floats (+0x0C..+0x2C, +0x68..+0x74)
	for (size_t i = 0; i < kWatchTuningFloats; i++)
	{
		if (g_watch_extra_override[i] && isfinite(g_watch_extra_val[i]))
			next[i] = g_watch_extra_val[i];
	}

	next[0x00 / 4] = g_watch_orig_tuning[0x00 / 4] * clampf(g_spec_move_speed_mult, 0.01f, 50.0f);
	next[0x30 / 4] = g_watch_orig_tuning[0x30 / 4] * clampf(g_spec_zoom_speed_mult, 0.01f, 50.0f);
	next[0x48 / 4] = g_watch_orig_tuning[0x48 / 4] * clampf(g_spec_orbit_speed_mult, 0.01f, 50.0f);
	next[0x54 / 4] = g_watch_orig_tuning[0x54 / 4] * clampf(g_spec_fov_speed_mult, 0.01f, 50.0f);
	next[0x44 / 4] = g_watch_orig_tuning[0x44 / 4] * clampf(g_spec_locked_dist_mult, 0.05f, 20.0f);
	if (g_spec_override_roll_smooth)
		next[0x64 / 4] = clampf(g_spec_roll_smooth, 0.01f, 1.0f);

	if (g_spec_unlock_pan.load())
	{
		float pan_lim = isfinite(g_spec_pan_bound_limit.load()) ? g_spec_pan_bound_limit.load() : 9999.0f;
		if (pan_lim < 0.0f) pan_lim = 0.0f;
		next[0x04 / 4] = isfinite(g_spec_pan_margin) ? g_spec_pan_margin : 0.0f;
		next[0x08 / 4] = pan_lim;
	}
	if (g_spec_unlock_zoom.load())
	{
		float zmin = isfinite(g_spec_zoom_off_min) ? g_spec_zoom_off_min : -999.0f;
		float zmax = isfinite(g_spec_zoom_off_max) ? g_spec_zoom_off_max : 999.0f;
		if (zmin > zmax) std::swap(zmin, zmax);
		float dmin = isfinite(g_spec_dist_min) ? g_spec_dist_min : 0.05f;
		float dmax = isfinite(g_spec_dist_max) ? g_spec_dist_max : 999.0f;
		if (dmin < 0.001f) dmin = 0.001f;
		if (dmin > dmax) std::swap(dmin, dmax);
		next[0x34 / 4] = zmin;
		next[0x38 / 4] = zmax;
		next[0x3C / 4] = dmin;
		next[0x40 / 4] = dmax;
	}
	if (g_spec_unlock_pitch.load())
	{
		float pmin = isfinite(g_spec_pitch_min_deg) ? g_spec_pitch_min_deg : -89.5f;
		float pmax = isfinite(g_spec_pitch_max_deg) ? g_spec_pitch_max_deg : 89.5f;
		if (pmin > pmax) std::swap(pmin, pmax);
		next[0x4C / 4] = pmin;
		next[0x50 / 4] = pmax;
	}
	if (g_spec_unlock_fov.load())
	{
		float fmin_d = isfinite(g_spec_fov_delta_min_deg) ? g_spec_fov_delta_min_deg : -120.0f;
		float fmax_d = isfinite(g_spec_fov_delta_max_deg) ? g_spec_fov_delta_max_deg : 120.0f;
		if (fmin_d > fmax_d) std::swap(fmin_d, fmax_d);
		float fmin = isfinite(g_spec_fov_min_deg) ? g_spec_fov_min_deg : 2.0f;
		if (fmin < 0.1f) fmin = 0.1f;
		next[0x58 / 4] = fmin_d;
		next[0x5C / 4] = fmax_d;
		next[0x60 / 4] = fmin;
	}

	for (size_t i = 0; i < kWatchTuningFloats; i++)
	{
		if (isfinite(next[i]))
		{
			t[i] = next[i];
			g_watch_cur_tuning[i] = next[i];
		}
	}
	g_watch_modified = true;
	g_watch_modified_atomic.store(true, std::memory_order_relaxed);
}

static bool ShouldBypassWatchClamp(bool unlock_flag)
{
	if (!g_spec_ext_enabled.load() || !unlock_flag)
		return false;
	bool pm = t_in_watch_update ? t_watch_is_photomode : IsPhotoModeActive();
	if (pm)
		return g_spec_extend_photomode.load();
	return true;
}

static void WatchCamClampCamFloor_Patched(uint8_t *watch_cam, void *a2, uint32_t a3, uint32_t a4, float a5)
{
	g_hit_wfloor.fetch_add(1, std::memory_order_relaxed);
	if (!t_watch_is_photomode)
		g_watch_clamp_last_ms.store(GetTickCount64());
	if (ShouldBypassWatchClamp(g_spec_unlock_floor.load()))
		return;
	g_orig_watch_clamp_cam_floor(watch_cam, a2, a3, a4, a5);
}

static void PhotoModeClampFloor_Patched(uint8_t *watch_cam, float a2, uint32_t a3, uint32_t a4, float a5)
{
	g_hit_pmfloor.fetch_add(1, std::memory_order_relaxed);
	if (ShouldBypassWatchClamp(g_spec_unlock_floor.load(std::memory_order_relaxed)))
		return;
	g_orig_pm_clamp_floor(watch_cam, a2, a3, a4, a5);
}

static float BodySphere28_Patched(uint8_t player_idx, float dist, const float *eye, const float *at, float blend)
{
	g_hit_bs28.fetch_add(1, std::memory_order_relaxed);
	if (ShouldBypassWatchClamp(g_spec_unlock_walls.load(std::memory_order_relaxed)))
		return dist;
	return g_orig_body_sphere_28(player_idx, dist, eye, at, blend);
}

static float BodySphere20_Patched(uint8_t player_idx, float dist, const float *eye, const float *at, float blend)
{
	g_hit_bs20.fetch_add(1, std::memory_order_relaxed);
	if (ShouldBypassWatchClamp(g_spec_unlock_walls.load(std::memory_order_relaxed)))
		return dist;
	return g_orig_body_sphere_20(player_idx, dist, eye, at, blend);
}

static float FloorRay_Patched(const float *pos, float ray_len, float up_off)
{
	if (g_spec_unlock_battle_floor.load(std::memory_order_relaxed))
	{
		uintptr_t ret = (uintptr_t)__builtin_return_address(0);
		for (int i = 0; i < g_battle_floor_ret_count; i++)
		{
			if (ret == g_battle_floor_rets[i])
			{
				g_battle_floor_last_ms.store(GetTickCount64(), std::memory_order_relaxed);
				return -100000.0f;
			}
		}
	}
	return g_orig_floor_ray(pos, ray_len, up_off);
}

static void WatchCamClampTargetFloor_Patched(uint8_t *watch_cam, void *a2)
{
	if (!t_watch_is_photomode)
		g_watch_clamp_last_ms.store(GetTickCount64());
	if (ShouldBypassWatchClamp(g_spec_unlock_floor.load()))
		return;
	g_orig_watch_clamp_target_floor(watch_cam, a2);
}

static void WatchCamClampWallFree_Patched(uint8_t *watch_cam)
{
	g_hit_wfree.fetch_add(1, std::memory_order_relaxed);
	if (!t_watch_is_photomode)
		g_watch_clamp_last_ms.store(GetTickCount64());
	if (ShouldBypassWatchClamp(g_spec_unlock_walls.load()))
		return;
	g_orig_watch_clamp_wall_free(watch_cam);
}

static void WatchCamClampWallLocked_Patched(uint8_t *watch_cam)
{
	g_hit_wlock.fetch_add(1, std::memory_order_relaxed);
	if (!t_watch_is_photomode)
		g_watch_clamp_last_ms.store(GetTickCount64());
	if (ShouldBypassWatchClamp(g_spec_unlock_walls.load()))
		return;
	g_orig_watch_clamp_wall_locked(watch_cam);
}

static void WatchCamExpandBounds_Patched(uint8_t player_idx, void *mat, float *min_x, float *max_x, float *min_y, float *max_y)
{
	if (!t_watch_is_photomode)
		g_watch_clamp_last_ms.store(GetTickCount64(), std::memory_order_relaxed);
	if (ShouldBypassWatchClamp(g_spec_unlock_pan.load(std::memory_order_relaxed)))
	{
		float lim = g_spec_pan_bound_limit.load(std::memory_order_relaxed);
		if (!isfinite(lim) || lim < 0.0f) lim = 9999.0f;
		if (min_x && IsWritableRange(min_x, 4)) *min_x = -lim;
		if (max_x && IsWritableRange(max_x, 4)) *max_x = lim;
		if (min_y && IsWritableRange(min_y, 4)) *min_y = -lim;
		if (max_y && IsWritableRange(max_y, 4)) *max_y = lim;
		return;
	}
	g_orig_watch_expand_bounds(player_idx, mat, min_x, max_x, min_y, max_y);
}

static void WatchCameraUpdate_Patched(uint8_t *watch_cam, void *battle_state, void *cam_matrix)
{
	ULONGLONG now_ms = GetTickCount64();
	g_watch_update_last_ms.store(now_ms, std::memory_order_relaxed);

	bool spec_ext_on = g_spec_ext_enabled.load(std::memory_order_relaxed);
	bool mod_on = g_watch_modified_atomic.load(std::memory_order_relaxed);
	bool stage_on = g_watch_stage_free.load(std::memory_order_relaxed);
	if (!spec_ext_on && !mod_on && !stage_on)
	{
		// Extender OFF & clean vanilla tuning: zero mutex/tuning/override overhead!
		g_orig_watch_update(watch_cam, battle_state, cam_matrix);
		bool is_pm_fast = IsPhotoModeActive();
		if (is_pm_fast)
			g_watch_pm_active_ms.store(now_ms, std::memory_order_relaxed);
		else if ((now_ms - g_watch_clamp_last_ms.load(std::memory_order_relaxed)) <= 900)
			g_watch_spec_active_ms.store(now_ms, std::memory_order_relaxed);
		if (extra_overlay_is_open() && watch_cam && IsReadableRange(watch_cam, 0xB4))
		{
			g_watch_last_mode.store(*(const int *)(watch_cam + 0x50), std::memory_order_relaxed);
			g_watch_last_paused.store(watch_cam[0xB1], std::memory_order_relaxed);
			g_watch_last_target_a0.store(watch_cam[0xA0], std::memory_order_relaxed);
			g_watch_last_fov_deg.store(*(const float *)(watch_cam + 0x40) * kRadToDeg, std::memory_order_relaxed);
		}
		return;
	}

	bool is_pm = IsPhotoModeActive();
	bool skip = false;
	if (g_pp_watch_skip_flag && IsReadableRange(g_pp_watch_skip_flag, sizeof(uint8_t *)))
	{
		uint8_t *sf = *g_pp_watch_skip_flag;
		if (sf && IsReadableRange(sf + 0x510, 4))
			skip = ((*(const uint32_t *)(sf + 0x510) >> 5) & 1u) != 0;
	}
	bool mode_off = false;
	if (g_pp_watch_mode_byte && IsReadableRange(g_pp_watch_mode_byte, sizeof(uint8_t *)))
	{
		uint8_t *mb = *g_pp_watch_mode_byte;
		if (mb && IsReadableRange(mb + 0x58, 1))
			mode_off = (mb[0x58] == 0xFF);
	}

	if (is_pm)
		g_watch_pm_active_ms.store(now_ms, std::memory_order_relaxed);

	bool clamp_recent = (now_ms - g_watch_clamp_last_ms.load(std::memory_order_relaxed)) <= 900;
	bool was_paused = (g_watch_last_paused.load(std::memory_order_relaxed) != 0);
	bool spec_live = !is_pm && !skip && !mode_off && (clamp_recent || was_paused || stage_on);
	if (spec_live)
		g_watch_spec_active_ms.store(now_ms, std::memory_order_relaxed);

	bool apply_tuning = spec_ext_on && (spec_live || (is_pm && g_spec_extend_photomode.load(std::memory_order_relaxed)));
	bool ctrl_live = spec_ext_on && (spec_live || (is_pm && g_spec_extend_photomode.load(std::memory_order_relaxed)));
	if (skip || mode_off || !spec_ext_on)
	{
		if (!spec_ext_on && stage_on)
			g_watch_stage_free.store(false, std::memory_order_relaxed);
		stage_on = false;
		std::lock_guard<std::mutex> lk(g_watch_mutex);
		g_stage_cam_init = false;
		g_stage_has_orig = false;
		if (!spec_ext_on)
		{
			g_watch_roll_lock = false;
			g_watch_cmd_mask = 0;
			g_watch_has_deltas = false;
		}
	}
	uint32_t cmd_mask = 0;
	int cmd_mode = 0, cmd_level94 = 10;
	uint8_t cmd_target_a0 = 0xFF, cmd_paused = 0;
	float cmd_px = 0, cmd_py = 0, cmd_yaw = 0, cmd_pitch = 0, cmd_zoom = 0, cmd_dfov = 0, cmd_abs_fov = 0;
	float cmd_roll = 0, cmd_roll_tgt = 0, cmd_blend = 0;
	bool has_d = false;
	float d_yaw = 0, d_pitch = 0, d_roll = 0, d_zoom = 0, d_px = 0, d_py = 0, d_dfov = 0;
	bool roll_lock = false;
	float roll_lock_rad = 0.0f;
	if (apply_tuning || g_watch_modified || g_watch_cmd_mask != 0 || g_watch_has_deltas || g_watch_roll_lock || stage_on)
	{
		std::lock_guard<std::mutex> lk(g_watch_mutex);
		if (apply_tuning || g_watch_modified)
			ApplyWatchTuningLocked(apply_tuning);
		if (ctrl_live)
		{
			if (g_watch_cmd_mask != 0)
			{
				cmd_mask = g_watch_cmd_mask;
				cmd_mode = g_watch_cmd_mode;
				cmd_px = g_watch_cmd_pan_x;
				cmd_py = g_watch_cmd_pan_y;
				cmd_yaw = g_watch_cmd_yaw_deg;
				cmd_pitch = g_watch_cmd_pitch_deg;
				cmd_zoom = g_watch_cmd_zoom_off;
				cmd_dfov = g_watch_cmd_dfov_deg;
				cmd_abs_fov = g_watch_cmd_abs_fov_deg;
				cmd_roll = g_watch_cmd_roll_deg;
				cmd_roll_tgt = g_watch_cmd_roll_tgt_deg;
				cmd_blend = g_watch_cmd_blend;
				cmd_level94 = g_watch_cmd_level94;
				cmd_target_a0 = g_watch_cmd_target_a0;
				cmd_paused = g_watch_cmd_paused;
				g_watch_cmd_mask = 0;
			}
			if (g_watch_has_deltas)
			{
				has_d = true;
				d_yaw = g_watch_d_yaw_rad;
				d_pitch = g_watch_d_pitch_rad;
				d_roll = g_watch_d_roll_rad;
				d_zoom = g_watch_d_zoom;
				d_px = g_watch_d_px;
				d_py = g_watch_d_py;
				d_dfov = g_watch_d_dfov_rad;
				g_watch_d_yaw_rad = 0.0f;
				g_watch_d_pitch_rad = 0.0f;
				g_watch_d_roll_rad = 0.0f;
				g_watch_d_zoom = 0.0f;
				g_watch_d_px = 0.0f;
				g_watch_d_py = 0.0f;
				g_watch_d_dfov_rad = 0.0f;
				g_watch_has_deltas = false;
			}
			roll_lock = g_watch_roll_lock;
			roll_lock_rad = g_watch_roll_lock_rad;
		}
		else if (g_watch_has_deltas)
		{
			g_watch_d_yaw_rad = g_watch_d_pitch_rad = g_watch_d_roll_rad = 0.0f;
			g_watch_d_zoom = g_watch_d_px = g_watch_d_py = g_watch_d_dfov_rad = 0.0f;
			g_watch_has_deltas = false;
		}
	}

	// Stage (Free Fly) detached camera mode: completely untethered from P1 / P2
	if (stage_on && ctrl_live && watch_cam && IsWritableRange(watch_cam, 0xB4))
	{
		if (cmd_mask & WCMD_PAUSED)
			watch_cam[0xB1] = cmd_paused ? 1 : 0;

		std::lock_guard<std::mutex> lk(g_watch_mutex);
		if (!g_stage_cam_init)
		{
			Vec3 se = { *(float *)(watch_cam + 0x10), *(float *)(watch_cam + 0x14), *(float *)(watch_cam + 0x18) };
			Vec3 sa = { *(float *)(watch_cam + 0x20), *(float *)(watch_cam + 0x24), *(float *)(watch_cam + 0x28) };
			Vec3 d = v_norm(v_sub(sa, se), { 0.0f, 0.0f, -1.0f });
			if (finite3(se)) g_stage_eye = se;
			g_stage_yaw_deg = atan2f(d.x, d.z) * kRadToDeg;
			g_stage_pitch_deg = asinf(clampf(d.y, -0.9999f, 0.9999f)) * kRadToDeg;
			float sr = *(float *)(watch_cam + 0x44);
			g_stage_roll_deg = g_watch_roll_lock ? (g_watch_roll_lock_rad * kRadToDeg) : (isfinite(sr) ? sr * kRadToDeg : 0.0f);
			float sf = *(float *)(watch_cam + 0x40);
			g_stage_fov_deg = (isfinite(sf) && sf > 0.01f && sf < 3.1f) ? (sf * kRadToDeg) : 40.0f;
			g_stage_orig_eye = g_stage_eye;
			g_stage_orig_yaw_deg = g_stage_yaw_deg;
			g_stage_orig_pitch_deg = g_stage_pitch_deg;
			g_stage_orig_roll_deg = g_stage_roll_deg;
			g_stage_orig_fov_deg = g_stage_fov_deg;
			g_stage_has_orig = true;
			g_stage_cam_init = true;
			g_stage_reset_req = false;
		}
		else if (g_stage_reset_req)
		{
			if (g_stage_has_orig)
			{
				g_stage_eye = g_stage_orig_eye;
				g_stage_yaw_deg = g_stage_orig_yaw_deg;
				g_stage_pitch_deg = g_stage_orig_pitch_deg;
				g_stage_roll_deg = g_stage_orig_roll_deg;
				g_stage_fov_deg = g_stage_orig_fov_deg;
			}
			g_watch_roll_lock = false;
			g_watch_roll_lock_rad = 0.0f;
			g_stage_reset_req = false;
		}
		if (has_d)
		{
			g_stage_yaw_deg += d_yaw * kRadToDeg;
			g_stage_pitch_deg = clampf(g_stage_pitch_deg - d_pitch * kRadToDeg, -89.5f, 89.5f);
			g_stage_roll_deg += d_roll * kRadToDeg;
			while (g_stage_yaw_deg > 180.0f) g_stage_yaw_deg -= 360.0f;
			while (g_stage_yaw_deg < -180.0f) g_stage_yaw_deg += 360.0f;
			while (g_stage_roll_deg > 180.0f) g_stage_roll_deg -= 360.0f;
			while (g_stage_roll_deg < -180.0f) g_stage_roll_deg += 360.0f;
			g_stage_fov_deg = clampf(g_stage_fov_deg + d_dfov * kRadToDeg, 1.0f, 160.0f);
			float yr = g_stage_yaw_deg * kDegToRad;
			float pr = g_stage_pitch_deg * kDegToRad;
			Vec3 fwd = { cosf(pr) * sinf(yr), sinf(pr), cosf(pr) * cosf(yr) };
			Vec3 right = v_norm(v_cross(fwd, { 0.0f, 1.0f, 0.0f }), { 1.0f, 0.0f, 0.0f });
			// d_zoom < 0 = zoom in / fly forward; d_px = strafe right; d_py = world up
			g_stage_eye = v_add(g_stage_eye, v_scale(fwd, -d_zoom));
			g_stage_eye = v_add(g_stage_eye, v_scale(right, d_px));
			g_stage_eye.y += d_py;
		}
		if (cmd_mask & WCMD_ROLL)
			g_stage_roll_deg = cmd_roll;
		if (cmd_mask & WCMD_ABS_FOV)
			g_stage_fov_deg = clampf(cmd_abs_fov, 1.0f, 160.0f);

		float yr = g_stage_yaw_deg * kDegToRad;
		float pr = g_stage_pitch_deg * kDegToRad;
		float rr = g_stage_roll_deg * kDegToRad;
		Vec3 fwd = { cosf(pr) * sinf(yr), sinf(pr), cosf(pr) * cosf(yr) };
		Vec3 sat = v_add(g_stage_eye, v_scale(fwd, 150.0f));
		*(float *)(watch_cam + 0x10) = g_stage_eye.x;
		*(float *)(watch_cam + 0x14) = g_stage_eye.y;
		*(float *)(watch_cam + 0x18) = g_stage_eye.z;
		*(float *)(watch_cam + 0x1C) = 1.0f;
		*(float *)(watch_cam + 0x20) = sat.x;
		*(float *)(watch_cam + 0x24) = sat.y;
		*(float *)(watch_cam + 0x28) = sat.z;
		*(float *)(watch_cam + 0x2C) = 1.0f;
		*(float *)(watch_cam + 0x40) = g_stage_fov_deg * kDegToRad;
		*(float *)(watch_cam + 0x44) = rr;
		*(float *)(watch_cam + 0x6C) = rr;

		g_watch_last_paused.store(watch_cam[0xB1], std::memory_order_relaxed);
		g_watch_last_fov_deg.store(g_stage_fov_deg, std::memory_order_relaxed);
		g_watch_last_roll_deg.store(g_stage_roll_deg, std::memory_order_relaxed);
		g_watch_last_roll_tgt_deg.store(g_stage_roll_deg, std::memory_order_relaxed);
		g_watch_last_yaw_deg.store(g_stage_yaw_deg, std::memory_order_relaxed);
		g_watch_last_pitch_deg.store(g_stage_pitch_deg, std::memory_order_relaxed);
		g_watch_last_eye_x.store(g_stage_eye.x, std::memory_order_relaxed);
		g_watch_last_eye_y.store(g_stage_eye.y, std::memory_order_relaxed);
		g_watch_last_eye_z.store(g_stage_eye.z, std::memory_order_relaxed);
		g_watch_last_at_x.store(sat.x, std::memory_order_relaxed);
		g_watch_last_at_y.store(sat.y, std::memory_order_relaxed);
		g_watch_last_at_z.store(sat.z, std::memory_order_relaxed);
		return;
	}

	if ((cmd_mask != 0 || has_d || roll_lock) && watch_cam && IsWritableRange(watch_cam, 0xB4))
	{
		if (cmd_mask & WCMD_MODE)      *(int *)(watch_cam + 0x50) = (cmd_mode == 1 ? 1 : (cmd_mode == 2 ? 2 : 0));
		if (cmd_mask & WCMD_PAN_X)     *(float *)(watch_cam + 0x54) = cmd_px;
		if (cmd_mask & WCMD_PAN_Y)     *(float *)(watch_cam + 0x58) = cmd_py;
		if (cmd_mask & WCMD_YAW)       *(float *)(watch_cam + 0x5C) = cmd_yaw * kDegToRad;
		if (cmd_mask & WCMD_PITCH)     *(float *)(watch_cam + 0x60) = cmd_pitch * kDegToRad;
		if (cmd_mask & WCMD_ZOOM)      *(float *)(watch_cam + 0x64) = cmd_zoom;
		if (cmd_mask & WCMD_DFOV)      *(float *)(watch_cam + 0x68) = cmd_dfov * kDegToRad;
		if (cmd_mask & WCMD_ABS_FOV)
		{
			float base_fov = *(float *)(watch_cam + 0x40) - *(float *)(watch_cam + 0x68);
			*(float *)(watch_cam + 0x68) = cmd_abs_fov * kDegToRad - base_fov;
		}
		if (cmd_mask & WCMD_ROLL)
		{
			float rr = cmd_roll * kDegToRad;
			*(float *)(watch_cam + 0x6C) = rr;
			*(float *)(watch_cam + 0x44) = rr;
			roll_lock_rad = rr;
		}
		if (cmd_mask & WCMD_ROLL_TGT)  *(float *)(watch_cam + 0x6C) = cmd_roll_tgt * kDegToRad;
		if (cmd_mask & WCMD_BLEND)     *(float *)(watch_cam + 0x70) = clampf(cmd_blend, 0.0f, 1.0f);
		if (cmd_mask & WCMD_LEVEL94)
		{
			*(int *)(watch_cam + 0x94) = (cmd_level94 < 0) ? 0 : (cmd_level94 > 10 ? 10 : cmd_level94);
			watch_cam[0x98] = 1;
		}
		if (cmd_mask & WCMD_TARGET_A0) watch_cam[0xA0] = cmd_target_a0;
		if (cmd_mask & WCMD_PAUSED)    watch_cam[0xB1] = cmd_paused ? 1 : 0;

		if (has_d)
		{
			if (d_px != 0.0f) *(float *)(watch_cam + 0x54) += d_px;
			if (d_py != 0.0f) *(float *)(watch_cam + 0x58) += d_py;
			if (d_yaw != 0.0f) *(float *)(watch_cam + 0x5C) += d_yaw;
			if (d_pitch != 0.0f)
			{
				float pmin = (g_spec_unlock_pitch.load(std::memory_order_relaxed) ? g_spec_pitch_min_deg : -60.0f) * kDegToRad;
				float pmax = (g_spec_unlock_pitch.load(std::memory_order_relaxed) ? g_spec_pitch_max_deg : 60.0f) * kDegToRad;
				if (pmin > pmax) std::swap(pmin, pmax);
				*(float *)(watch_cam + 0x60) = clampf(*(float *)(watch_cam + 0x60) + d_pitch, pmin, pmax);
			}
			if (d_zoom != 0.0f) *(float *)(watch_cam + 0x64) += d_zoom;
			if (d_dfov != 0.0f) *(float *)(watch_cam + 0x68) += d_dfov;
			if (d_roll != 0.0f)
			{
				float base_r = roll_lock ? roll_lock_rad : *(float *)(watch_cam + 0x44);
				float rr = base_r + d_roll;
				while (rr > kPi) rr -= 2.0f * kPi;
				while (rr < -kPi) rr += 2.0f * kPi;
				*(float *)(watch_cam + 0x6C) = rr;
				*(float *)(watch_cam + 0x44) = rr;
				roll_lock = true;
				roll_lock_rad = rr;
				std::lock_guard<std::mutex> lk(g_watch_mutex);
				g_watch_roll_lock = true;
				g_watch_roll_lock_rad = rr;
			}
		}
		else if (roll_lock)
		{
			*(float *)(watch_cam + 0x6C) = roll_lock_rad;
			*(float *)(watch_cam + 0x44) = roll_lock_rad;
		}
	}

	// Temporarily freeze WatchCamera's Roll Smoothing (+0x64) while Roll Lock is active
	// so WatchCamera::Update (0x3A1DC2C) does not decay +0x6C / +0x44 back toward 0.
	float *t_roll_ptr = nullptr;
	float  saved_rsm = 0.0f;
	if (roll_lock && ctrl_live)
	{
		float *tp = ResolveWatchTuningPtr();
		if (tp)
		{
			t_roll_ptr = &tp[0x64 / 4];
			saved_rsm = *t_roll_ptr;
			*t_roll_ptr = 0.0f;
		}
	}

	bool prev_in = t_in_watch_update;
	bool prev_pm = t_watch_is_photomode;
	t_in_watch_update = true;
	t_watch_is_photomode = is_pm;

	g_orig_watch_update(watch_cam, battle_state, cam_matrix);

	t_in_watch_update = prev_in;
	t_watch_is_photomode = prev_pm;

	if (t_roll_ptr)
		*t_roll_ptr = saved_rsm;
	if (roll_lock && ctrl_live && watch_cam && IsWritableRange(watch_cam, 0x70))
	{
		*(float *)(watch_cam + 0x6C) = roll_lock_rad;
		*(float *)(watch_cam + 0x44) = roll_lock_rad;
	}

	// Catch first frame where clamp helpers fired inside orig() and read post-update state
	ULONGLONG after_ms = GetTickCount64();
	bool fired_now = !is_pm && !skip && !mode_off && (after_ms - g_watch_clamp_last_ms.load(std::memory_order_relaxed)) <= 100;
	if (fired_now)
		g_watch_spec_active_ms.store(after_ms, std::memory_order_relaxed);

	if ((spec_live || fired_now || is_pm) && watch_cam && IsReadableRange(watch_cam, 0xB4))
	{
		g_watch_last_mode.store(*(const int *)(watch_cam + 0x50), std::memory_order_relaxed);
		g_watch_last_paused.store(watch_cam[0xB1], std::memory_order_relaxed);
		g_watch_last_target_a0.store(watch_cam[0xA0], std::memory_order_relaxed);
		g_watch_last_fov_deg.store(*(const float *)(watch_cam + 0x40) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_pan_x.store(*(const float *)(watch_cam + 0x54), std::memory_order_relaxed);
		g_watch_last_pan_y.store(*(const float *)(watch_cam + 0x58), std::memory_order_relaxed);
		g_watch_last_yaw_deg.store(*(const float *)(watch_cam + 0x5C) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_pitch_deg.store(*(const float *)(watch_cam + 0x60) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_zoom_off.store(*(const float *)(watch_cam + 0x64), std::memory_order_relaxed);
		g_watch_last_dfov_deg.store(*(const float *)(watch_cam + 0x68) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_roll_deg.store(*(const float *)(watch_cam + 0x44) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_roll_tgt_deg.store(*(const float *)(watch_cam + 0x6C) * kRadToDeg, std::memory_order_relaxed);
		g_watch_last_blend.store(*(const float *)(watch_cam + 0x70), std::memory_order_relaxed);
		g_watch_last_level94.store(*(const int *)(watch_cam + 0x94), std::memory_order_relaxed);
		g_watch_last_eye_x.store(*(const float *)(watch_cam + 0x10), std::memory_order_relaxed);
		g_watch_last_eye_y.store(*(const float *)(watch_cam + 0x14), std::memory_order_relaxed);
		g_watch_last_eye_z.store(*(const float *)(watch_cam + 0x18), std::memory_order_relaxed);
		g_watch_last_at_x.store(*(const float *)(watch_cam + 0x20), std::memory_order_relaxed);
		g_watch_last_at_y.store(*(const float *)(watch_cam + 0x24), std::memory_order_relaxed);
		g_watch_last_at_z.store(*(const float *)(watch_cam + 0x28), std::memory_order_relaxed);
	}
}

static DWORD WINAPI CamBeepThread(LPVOID param)
{
	uint64_t p = (uint64_t)(uintptr_t)param;
	Beep((DWORD)(p >> 32), (DWORD)(p & 0xFFFFFFFFu));
	return 0;
}

static void AsyncCamBeep(DWORD freq_hz, DWORD dur_ms)
{
	if (!g_beep_enabled)
		return;
	HANDLE h = CreateThread(nullptr, 0, CamBeepThread, (void *)(uintptr_t)((uint64_t)dur_ms | ((uint64_t)freq_hz << 32)), 0, nullptr);
	if (h)
		CloseHandle(h);
}

static const char *RoleLabel(int role)
{
	switch (role)
	{
		case CAM_ROLE_MAIN:   return "MAIN";
		case CAM_ROLE_BG:     return "BG";
		case CAM_ROLE_IGNORE: return "IGN";
		default:              return "";
	}
}

static int GetCallerRoleLocked(uint64_t caller_rva)
{
	auto it = g_caller_roles.find(caller_rva);
	return (it != g_caller_roles.end()) ? it->second : CAM_ROLE_AUTO;
}

static void LoadRulesLocked()
{
	g_caller_roles.clear();
	FILE *fp = fopen(kCamRulesPath, "rb");
	if (!fp)
		return;
	char line[256];
	std::string section;
	while (fgets(line, sizeof(line), fp))
	{
		std::string t(line);
		while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ' || t.back() == '\t'))
			t.pop_back();
		size_t s = 0;
		while (s < t.size() && (t[s] == ' ' || t[s] == '\t')) s++;
		t.erase(0, s);
		if (t.empty() || t[0] == ';' || t[0] == '#')
			continue;
		if (t.front() == '[' && t.back() == ']')
		{
			section = t.substr(1, t.size() - 2);
			for (char &ch : section) ch = (char)tolower((unsigned char)ch);
			continue;
		}
		if (section != "roles")
			continue;
		size_t eq = t.find('=');
		if (eq == std::string::npos)
			continue;
		std::string k = t.substr(0, eq);
		std::string v = t.substr(eq + 1);
		while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
		size_t vs = 0;
		while (vs < v.size() && (v[vs] == ' ' || v[vs] == '\t')) vs++;
		v.erase(0, vs);
		for (char &ch : v) ch = (char)tolower((unsigned char)ch);

		uint64_t rva = strtoull(k.c_str(), nullptr, 0);
		if (rva == 0)
			continue;
		int role = CAM_ROLE_AUTO;
		if (v == "main") role = CAM_ROLE_MAIN;
		else if (v == "bg" || v == "background") role = CAM_ROLE_BG;
		else if (v == "ignore" || v == "ign" || v == "skip") role = CAM_ROLE_IGNORE;
		if (role != CAM_ROLE_AUTO)
			g_caller_roles[rva] = role;
	}
	fclose(fp);
	DPRINTF("camera_tool: loaded %u camera role rule(s) from %s\n",
		(unsigned)g_caller_roles.size(), kCamRulesPath);
}

static void WriteIpcHandshakeFile()
{
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kCamIpcPath, "wb");
	if (!fp)
		return;
	fprintf(fp, "pid=%lu\naddr=0x%llx\n",
		(unsigned long)GetCurrentProcessId(),
		(unsigned long long)(uintptr_t)&g_ipc);
	fclose(fp);
	DPRINTF("camera_tool: IPC block at %p (pid=%lu) -> %s\n",
		&g_ipc, (unsigned long)GetCurrentProcessId(), kCamIpcPath);
}

// Helpers to locate code pattern inside the PE .text section safely
static size_t FindAllPatternsInText(const char *pattern, uint8_t **out_hits, size_t max_hits)
{
	if (!pattern || !out_hits || max_hits == 0)
		return 0;
	HMODULE mod = GetModuleHandleA(nullptr);
	if (!mod)
		return 0;
	uint8_t *base = (uint8_t *)mod;
	IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return 0;
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return 0;

	IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
	uint8_t *text_start = nullptr;
	size_t text_size = 0;
	for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++)
	{
		if (memcmp(sec[i].Name, ".text", 5) == 0)
		{
			text_start = base + sec[i].VirtualAddress;
			text_size = sec[i].Misc.VirtualSize;
			break;
		}
	}
	if (!text_start || text_size == 0)
		return 0;

	uint8_t bytes[96];
	uint8_t mask[96];
	size_t plen = 0;
	const char *p = pattern;
	while (*p && plen < sizeof(bytes))
	{
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		if (*p == '?')
		{
			bytes[plen] = 0;
			mask[plen] = 0;
			p++;
			if (*p == '?') p++;
		}
		else
		{
			char *endp = nullptr;
			unsigned long v = strtoul(p, &endp, 16);
			if (endp == p) break;
			bytes[plen] = (uint8_t)(v & 0xFF);
			mask[plen] = 1;
			p = endp;
		}
		plen++;
	}
	if (plen == 0 || text_size < plen)
		return 0;

	size_t found = 0;
	size_t limit = text_size - plen;
	for (size_t i = 0; i <= limit; i++)
	{
		if (mask[0] && text_start[i] != bytes[0])
			continue;
		bool match = true;
		for (size_t j = 1; j < plen; j++)
		{
			if (mask[j] && text_start[i + j] != bytes[j])
			{
				match = false;
				break;
			}
		}
		if (match)
		{
			out_hits[found++] = text_start + i;
			if (found >= max_hits)
				break;
		}
	}
	return found;
}

static uint8_t *FindPatternInText(const char *pattern)
{
	uint8_t *hit = nullptr;
	return FindAllPatternsInText(pattern, &hit, 1) > 0 ? hit : nullptr;
}

static bool IsReadableCamera(const KtglCamera *cam)
{
	if (!cam)
		return false;
	return finite3({ cam->eye[0], cam->eye[1], cam->eye[2] }) &&
		finite3({ cam->at[0], cam->at[1], cam->at[2] }) &&
		finite3({ cam->up[0], cam->up[1], cam->up[2] }) &&
		isfinite(cam->fov_y) && isfinite(cam->aspect) && isfinite(cam->roll);
}

static int RecordCameraLocked(KtglCamera *cam, uintptr_t caller_rva, bool from_view_only, ULONGLONG now_ms)
{
	int idx = -1;
	int oldest = 0;
	ULONGLONG oldest_ms = (ULONGLONG)-1;
	for (int i = 0; i < kMaxCamRecords; i++)
	{
		if (g_cams[i].ptr == cam)
		{
			idx = i;
			break;
		}
		if (g_cams[i].ptr == nullptr)
		{
			idx = i;
			break;
		}
		if (g_cams[i].last_seen_ms < oldest_ms)
		{
			oldest_ms = g_cams[i].last_seen_ms;
			oldest = i;
		}
	}
	if (idx < 0)
		idx = oldest;

	CameraRecord &rec = g_cams[idx];
	if (rec.ptr != cam)
	{
		rec = CameraRecord();
		rec.ptr = cam;
		rec.rate_ts_ms = now_ms;
	}
	rec.caller_rva = caller_rva;
	rec.from_view_only = from_view_only;
	rec.eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
	rec.at = { cam->at[0], cam->at[1], cam->at[2] };
	rec.up = { cam->up[0], cam->up[1], cam->up[2] };
	rec.fov_y = cam->fov_y;
	rec.aspect = cam->aspect;
	rec.near_clip = cam->near_clip;
	rec.far_clip = cam->far_clip;
	rec.roll = cam->roll;
	rec.flags = cam->flags;
	rec.total_hits++;
	rec.window_hits++;
	rec.last_seen_ms = now_ms;
	if (rec.rate_ts_ms == 0)
		rec.rate_ts_ms = now_ms;
	else if (now_ms - rec.rate_ts_ms >= 1000)
	{
		rec.hits_per_sec = rec.window_hits;
		rec.window_hits = 0;
		rec.rate_ts_ms = now_ms;
	}
	return idx;
}

static int PickBestCameraIndexLocked(ULONGLONG now_ms)
{
	if (g_selected_cam_slot >= 0 && g_selected_cam_slot < kMaxCamRecords)
	{
		const CameraRecord &r = g_cams[g_selected_cam_slot];
		if (r.ptr && now_ms - r.last_seen_ms <= 2500)
			return g_selected_cam_slot;
	}

	int best = -1;
	int best_score = -1000000;
	for (int i = 0; i < kMaxCamRecords; i++)
	{
		const CameraRecord &r = g_cams[i];
		if (!r.ptr || now_ms - r.last_seen_ms > 1500)
			continue;

		float dist = v_len(v_sub(r.at, r.eye));
		float eye_mag = v_len(r.eye);
		float fov_deg = r.fov_y * kRadToDeg;
		int role = GetCallerRoleLocked(r.caller_rva);

		int score = 0;
		if (role == CAM_ROLE_MAIN) score += 5000;
		else if (role == CAM_ROLE_BG) score -= 800;
		else if (role == CAM_ROLE_IGNORE) score -= 10000;

		if ((r.flags & 1u) == 0) score += 1000; // Perspective (not ortho)
		else score -= 800;
		if ((r.flags & 2u) != 0) score += 450;  // Reversed-Z main 3D scene camera
		if (r.aspect >= 0.55f && r.aspect <= 3.6f) score += 200; // Allow CSS 8:9 split (0.8889) & 16:9
		if (fov_deg >= 10.0f && fov_deg <= 115.0f) score += 200;
		if (dist > 1.0f && dist < 5000.0f) score += 250;
		if (eye_mag < 5000.0f) score += 250;    // Prefer character-scale camera over far dummy/sky camera
		else score -= 350;
		if (r.near_clip > 0.001f && r.far_clip > r.near_clip + 1.0f) score += 100;
		if (!r.from_view_only) score += 80;
		if (r.hits_per_sec >= 20) score += 200;
		score += (int)((r.hits_per_sec > 250) ? 250 : r.hits_per_sec);
		if (r.ptr == g_last_overridden_cam) score += 40;

		if (score > best_score)
		{
			best_score = score;
			best = i;
		}
	}
	return best;
}

static Vec3 RotateAroundAxis(Vec3 v, Vec3 axis, float rad)
{
	Vec3 k = v_norm(axis, { 0, 1, 0 });
	float c = cosf(rad);
	float s = sinf(rad);
	float kdv = v_dot(k, v);
	Vec3 kcv = v_cross(k, v);
	return {
		v.x * c + kcv.x * s + k.x * kdv * (1.0f - c),
		v.y * c + kcv.y * s + k.y * kdv * (1.0f - c),
		v.z * c + kcv.z * s + k.z * kdv * (1.0f - c)
	};
}

static void CaptureRecordBaseLocked(CameraRecord &rec, const KtglCamera *cam)
{
	rec.base_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
	rec.base_at = { cam->at[0], cam->at[1], cam->at[2] };
	rec.base_up = v_norm({ cam->up[0], cam->up[1], cam->up[2] }, { 0, 1, 0 });
	rec.base_fov_y = clampf(cam->fov_y, 5.0f * kDegToRad, 130.0f * kDegToRad);
	rec.base_roll = isfinite(cam->roll) ? cam->roll : 0.0f;
	rec.has_base = true;
}

static void CaptureBaseLocked(const KtglCamera *cam)
{
	g_base_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
	g_base_at = { cam->at[0], cam->at[1], cam->at[2] };
	g_base_up = v_norm({ cam->up[0], cam->up[1], cam->up[2] }, { 0, 1, 0 });
	g_base_fov_y = clampf(cam->fov_y, 5.0f * kDegToRad, 130.0f * kDegToRad);
	g_base_roll = isfinite(cam->roll) ? cam->roll : 0.0f;
	g_has_base = true;
	for (int i = 0; i < kMaxCamRecords; i++)
	{
		if (g_cams[i].ptr == cam)
		{
			CaptureRecordBaseLocked(g_cams[i], cam);
			break;
		}
	}
}

static bool IsRecordTargetedLocked(int idx, int best_idx, ULONGLONG now_ms)
{
	if (idx < 0 || idx >= kMaxCamRecords)
		return false;
	const CameraRecord &r = g_cams[idx];
	if (!r.ptr || now_ms - r.last_seen_ms > 2500)
		return false;
	if (g_selected_cam_slot >= 0)
		return idx == g_selected_cam_slot;
	if (g_target_all_main && GetCallerRoleLocked(r.caller_rva) == CAM_ROLE_MAIN)
		return (r.flags & 1u) == 0;
	return idx == best_idx;
}

static void ClearAllBasesLocked()
{
	g_has_base = false;
	g_has_last_written = false;
	for (int i = 0; i < kMaxCamRecords; i++)
	{
		g_cams[i].has_base = false;
		g_cams[i].has_last_written = false;
	}
}

static void RestoreRecordIfPendingLocked(CameraRecord &rec, KtglCamera *cam, bool &out_fv, bool &out_fp)
{
	if (!rec.restore_pending || !rec.has_base || !rec.has_last_written)
		return;
	Vec3 cur_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
	if (nearly_eq(cur_eye, rec.last_written_eye, 0.1f))
	{
		cam->eye[0] = rec.base_eye.x; cam->eye[1] = rec.base_eye.y; cam->eye[2] = rec.base_eye.z;
		cam->at[0] = rec.base_at.x;   cam->at[1] = rec.base_at.y;   cam->at[2] = rec.base_at.z;
		cam->up[0] = rec.base_up.x;   cam->up[1] = rec.base_up.y;   cam->up[2] = rec.base_up.z;
		cam->fov_y = rec.base_fov_y;
		cam->roll = rec.base_roll;
		cam->dirty_view = 1;
		cam->dirty_proj = 1;
		out_fv = true;
		out_fp = true;
	}
	rec.restore_pending = false;
	rec.has_last_written = false;
	rec.has_base = false;
}

static void ComputePoseFromBase(
	const Vec3 &base_eye, const Vec3 &base_at, const Vec3 &base_up, float base_fov_y, float base_roll,
	const FreeCamOffsets &off, bool quick_zoom, float quick_zoom_fov_deg,
	Vec3 &out_eye, Vec3 &out_at, Vec3 &out_up, float &out_fov_y, float &out_roll)
{
	Vec3 base_fwd = v_sub(base_at, base_eye);
	float base_dist = v_len(base_fwd);
	if (base_dist < 0.05f || !isfinite(base_dist))
	{
		base_fwd = { 0, 0, -1 };
		base_dist = 200.0f;
	}
	else
	{
		base_fwd = v_scale(base_fwd, 1.0f / base_dist);
	}

	Vec3 world_up = v_norm(base_up, { 0, 1, 0 });
	if (fabsf(v_dot(base_fwd, world_up)) > 0.98f)
		world_up = { 0, 1, 0 };

	Vec3 base_right = v_norm(v_cross(base_fwd, world_up), { 1, 0, 0 });
	Vec3 base_cam_up = v_norm(v_cross(base_right, base_fwd), world_up);

	Vec3 dir_to_eye = v_scale(base_fwd, -1.0f);
	float yaw_rad = off.yaw_deg * kDegToRad;
	float pitch_rad = clampf(off.pitch_deg, -89.0f, 89.0f) * kDegToRad;

	Vec3 orbited = RotateAroundAxis(dir_to_eye, world_up, yaw_rad);
	Vec3 yawed_right = v_norm(v_cross(v_scale(orbited, -1.0f), world_up), base_right);
	orbited = RotateAroundAxis(orbited, yawed_right, pitch_rad);
	orbited = v_norm(orbited, dir_to_eye);

	Vec3 out_fwd = v_scale(orbited, -1.0f);
	Vec3 out_right = v_norm(v_cross(out_fwd, world_up), yawed_right);
	Vec3 cam_up = v_norm(v_cross(out_right, out_fwd), base_cam_up);

	Vec3 pan_world = v_add(
		v_add(v_scale(out_right, off.pan_x), v_scale(cam_up, off.pan_y)),
		v_scale(out_fwd, off.pan_z));

	float dist = base_dist * clampf(off.zoom_scale, 0.05f, 10.0f) + off.zoom_offset;
	if (dist < 0.05f) dist = 0.05f;

	out_at = v_add(base_at, pan_world);
	out_eye = v_add(out_at, v_scale(orbited, dist));
	out_up = cam_up;

	if (quick_zoom)
		out_fov_y = clampf(quick_zoom_fov_deg, 5.0f, 130.0f) * kDegToRad;
	else if (off.override_fov)
		out_fov_y = clampf(off.fov_deg, 5.0f, 130.0f) * kDegToRad;
	else
		out_fov_y = base_fov_y;

	out_roll = base_roll + off.roll_deg * kDegToRad;
}

static void RestoreNudgeLocked(KtglCamera *cam, bool &out_fv, bool &out_fp)
{
	if (g_nudge_restore_pending && cam == g_nudge_cam_ptr && g_nudge_has_base && g_nudge_has_written)
	{
		Vec3 cur_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
		if (nearly_eq(cur_eye, g_nudge_written_eye, 0.1f))
		{
			cam->eye[0] = g_nudge_base_eye.x; cam->eye[1] = g_nudge_base_eye.y; cam->eye[2] = g_nudge_base_eye.z;
			cam->at[0] = g_nudge_base_at.x;   cam->at[1] = g_nudge_base_at.y;   cam->at[2] = g_nudge_base_at.z;
			cam->up[0] = g_nudge_base_up.x;   cam->up[1] = g_nudge_base_up.y;   cam->up[2] = g_nudge_base_up.z;
			cam->fov_y = g_nudge_base_fov_y;
			cam->roll = g_nudge_base_roll;
			cam->dirty_view = 1;
			cam->dirty_proj = 1;
			out_fv = true;
			out_fp = true;
		}
		g_nudge_restore_pending = false;
		g_nudge_has_written = false;
		g_nudge_has_base = false;
		g_nudge_cam_ptr = nullptr;
	}
}

static void ApplyOverrideIfTargetLocked(
	KtglCamera *cam, uintptr_t caller_rva, bool from_view_only,
	bool &out_force_view, bool &out_force_proj)
{
	ULONGLONG now_ms = GetTickCount64();
	int cam_idx = RecordCameraLocked(cam, caller_rva, from_view_only, now_ms);

	bool fc_en = g_enabled.load(std::memory_order_relaxed);
	bool ov_near = g_override_near_clip.load(std::memory_order_relaxed);
	// Fast idle path: skip PickBestCameraIndexLocked (16x sqrtf + role map lookups) when nothing is overriding
	if (!fc_en && !ov_near && !g_has_any_near_restore && g_nudge_slot < 0 &&
		!g_restore_pending && !g_has_any_restore && !g_nudge_restore_pending)
	{
		return;
	}

	// 1. Single-step nudge mode (used by tools/camera_tracer.py even when FreeCam is OFF)
	if (!fc_en && g_nudge_slot >= 0 && g_nudge_slot < kMaxCamRecords)
	{
		if (g_cams[g_nudge_slot].ptr == cam)
		{
			if (!g_nudge_has_base || g_nudge_cam_ptr != cam)
			{
				g_nudge_base_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
				g_nudge_base_at = { cam->at[0], cam->at[1], cam->at[2] };
				g_nudge_base_up = v_norm({ cam->up[0], cam->up[1], cam->up[2] }, { 0, 1, 0 });
				g_nudge_base_fov_y = clampf(cam->fov_y, 5.0f * kDegToRad, 130.0f * kDegToRad);
				g_nudge_base_roll = isfinite(cam->roll) ? cam->roll : 0.0f;
				g_nudge_cam_ptr = cam;
				g_nudge_has_base = true;
			}
			FreeCamOffsets noff;
			noff.yaw_deg = g_nudge_yaw_deg;
			noff.zoom_scale = g_nudge_zoom_scale;
			if (fabsf(g_nudge_fov_add_deg) > 0.01f)
			{
				noff.override_fov = true;
				noff.fov_deg = clampf(g_nudge_base_fov_y * kRadToDeg + g_nudge_fov_add_deg, 5.0f, 130.0f);
			}
			Vec3 oe, oa, ou;
			float ofv, orl;
			ComputePoseFromBase(
				g_nudge_base_eye, g_nudge_base_at, g_nudge_base_up, g_nudge_base_fov_y, g_nudge_base_roll,
				noff, false, 20.0f, oe, oa, ou, ofv, orl);
			if (finite3(oe) && finite3(oa) && finite3(ou) && isfinite(ofv))
			{
				cam->eye[0] = oe.x; cam->eye[1] = oe.y; cam->eye[2] = oe.z;
				cam->at[0] = oa.x;  cam->at[1] = oa.y;  cam->at[2] = oa.z;
				cam->up[0] = ou.x;  cam->up[1] = ou.y;  cam->up[2] = ou.z;
				cam->fov_y = ofv;
				cam->roll = orl;
				cam->dirty_view = 1;
				cam->dirty_proj = 1;
				g_nudge_written_eye = oe;
				g_nudge_has_written = true;
				g_nudge_restore_pending = true;
				out_force_view = true;
				out_force_proj = true;
			}
			return;
		}
		else if (g_nudge_restore_pending && cam == g_nudge_cam_ptr)
		{
			RestoreNudgeLocked(cam, out_force_view, out_force_proj);
		}
	}
	else if (g_nudge_restore_pending && cam == g_nudge_cam_ptr)
	{
		RestoreNudgeLocked(cam, out_force_view, out_force_proj);
	}

	int best_idx = PickBestCameraIndexLocked(now_ms);

	// Independent near-clip plane override (works in FreeCam, Spectator, Photo Mode, and Battle)
	if (cam_idx >= 0)
	{
		CameraRecord &nrec = g_cams[cam_idx];
		bool near_target = ov_near &&
			((cam->flags & 1u) == 0) &&
			(cam_idx == best_idx || IsRecordTargetedLocked(cam_idx, best_idx, now_ms));
		if (near_target)
		{
			float nv = isfinite(g_near_clip_value) ? clampf(g_near_clip_value, 0.0001f, 100.0f) : 0.05f;
			if (!nrec.has_base_near || (nrec.has_written_near && fabsf(cam->near_clip - nrec.last_written_near) > 1e-5f))
			{
				nrec.base_near_clip = cam->near_clip;
				nrec.has_base_near = true;
			}
			if (fabsf(cam->near_clip - nv) > 1e-6f)
			{
				cam->near_clip = nv;
				cam->dirty_proj = 1;
				out_force_proj = true;
			}
			nrec.last_written_near = nv;
			nrec.has_written_near = true;
			nrec.near_restore_pending = true;
			g_has_any_near_restore = true;
		}
		else if (nrec.near_restore_pending && nrec.has_base_near && nrec.has_written_near)
		{
			if (fabsf(cam->near_clip - nrec.last_written_near) <= 1e-5f)
			{
				cam->near_clip = nrec.base_near_clip;
				cam->dirty_proj = 1;
				out_force_proj = true;
			}
			nrec.near_restore_pending = false;
			nrec.has_written_near = false;
			nrec.has_base_near = false;
			bool any_n = false;
			for (int i = 0; i < kMaxCamRecords; i++)
				if (g_cams[i].near_restore_pending) { any_n = true; break; }
			g_has_any_near_restore = any_n;
		}
	}

	if (!fc_en || camera_tool_is_yielding_to_spectator())
	{
		if (cam_idx >= 0 && g_cams[cam_idx].restore_pending)
		{
			RestoreRecordIfPendingLocked(g_cams[cam_idx], cam, out_force_view, out_force_proj);
			bool any_r = false;
			for (int i = 0; i < kMaxCamRecords; i++)
				if (g_cams[i].restore_pending) { any_r = true; break; }
			g_has_any_restore = any_r;
		}
		if (g_restore_pending && cam == g_last_overridden_cam)
		{
			g_restore_pending = false;
			g_has_last_written = false;
			g_last_overridden_cam = nullptr;
			g_has_base = false;
		}
		return;
	}

	if (cam_idx < 0 || !IsRecordTargetedLocked(cam_idx, best_idx, now_ms))
	{
		if (cam_idx >= 0 && g_cams[cam_idx].restore_pending)
		{
			RestoreRecordIfPendingLocked(g_cams[cam_idx], cam, out_force_view, out_force_proj);
			bool any_r = false;
			for (int i = 0; i < kMaxCamRecords; i++)
				if (g_cams[i].restore_pending) { any_r = true; break; }
			g_has_any_restore = any_r;
		}
		return;
	}

	CameraRecord &rec = g_cams[cam_idx];
	if (cam_idx == best_idx || !g_active_cam_ptr)
		g_active_cam_ptr = cam;

	Vec3 inc_eye = { cam->eye[0], cam->eye[1], cam->eye[2] };
	Vec3 inc_at = { cam->at[0], cam->at[1], cam->at[2] };
	if (!rec.has_base)
	{
		CaptureRecordBaseLocked(rec, cam);
		rec.has_last_written = false;
	}
	else if (!g_lock_base)
	{
		if (!rec.has_last_written ||
			!nearly_eq(inc_eye, rec.last_written_eye, 0.05f) ||
			!nearly_eq(inc_at, rec.last_written_at, 0.05f) ||
			fabsf(cam->fov_y - rec.last_written_fov_y) > 1e-4f ||
			fabsf(cam->roll - rec.last_written_roll) > 1e-4f)
		{
			CaptureRecordBaseLocked(rec, cam);
		}
	}

	if (cam_idx == best_idx || !g_has_base)
	{
		g_base_eye = rec.base_eye;
		g_base_at = rec.base_at;
		g_base_up = rec.base_up;
		g_base_fov_y = rec.base_fov_y;
		g_base_roll = rec.base_roll;
		g_has_base = true;
		g_last_overridden_cam = cam;
	}

	Vec3 out_eye, out_at, out_up;
	float out_fov_y, out_roll;
	ComputePoseFromBase(
		rec.base_eye, rec.base_at, rec.base_up, rec.base_fov_y, rec.base_roll,
		g_off, g_quick_zoom_active, g_quick_zoom_fov,
		out_eye, out_at, out_up, out_fov_y, out_roll);
	if (!finite3(out_eye) || !finite3(out_at) || !finite3(out_up) || !isfinite(out_fov_y) || !isfinite(out_roll))
		return;

	cam->eye[0] = out_eye.x; cam->eye[1] = out_eye.y; cam->eye[2] = out_eye.z;
	cam->at[0] = out_at.x;   cam->at[1] = out_at.y;   cam->at[2] = out_at.z;
	cam->up[0] = out_up.x;   cam->up[1] = out_up.y;   cam->up[2] = out_up.z;
	cam->fov_y = out_fov_y;
	cam->roll = out_roll;
	cam->dirty_view = 1;
	cam->dirty_proj = 1;

	rec.last_written_eye = out_eye;
	rec.last_written_at = out_at;
	rec.last_written_fov_y = out_fov_y;
	rec.last_written_roll = out_roll;
	rec.has_last_written = true;
	rec.restore_pending = true;
	g_has_any_restore = true;

	if (cam_idx == best_idx)
	{
		g_last_written_eye = out_eye;
		g_last_written_at = out_at;
		g_last_written_fov_y = out_fov_y;
		g_last_written_roll = out_roll;
		g_has_last_written = true;
		g_restore_pending = true;
	}

	out_force_view = true;
	out_force_proj = true;
}

static void CameraUpdate_Patched(KtglCamera *self, uint8_t force_view, uint8_t force_proj)
{
	bool fv = (force_view != 0);
	bool fp = (force_proj != 0);
	if (IsReadableCamera(self))
	{
		uintptr_t ret = (uintptr_t)__builtin_return_address(0);
		uintptr_t rva = (g_exe_base && ret > g_exe_base) ? (ret - g_exe_base) : 0;
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		ApplyOverrideIfTargetLocked(self, rva, false, fv, fp);
	}
	g_orig_cam_update(self, fv ? 1 : 0, fp ? 1 : 0);
}

static void CameraUpdateView_Patched(KtglCamera *self)
{
	if (IsReadableCamera(self))
	{
		bool fv = false, fp = false;
		uintptr_t ret = (uintptr_t)__builtin_return_address(0);
		uintptr_t rva = (g_exe_base && ret > g_exe_base) ? (ret - g_exe_base) : 0;
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		ApplyOverrideIfTargetLocked(self, rva, true, fv, fp);
	}
	g_orig_cam_update_view(self);
}

static void LoadSettingsLocked()
{
	IniFile cfg;
	if (!cfg.LoadFromFile(kFreeCamIniPath, false))
		return;
	cfg.GetBooleanValue("Settings", "lock_base", &g_lock_base, true);
	cfg.GetBooleanValue("Settings", "target_all_main", &g_target_all_main, true);
	cfg.GetBooleanValue("Settings", "invert_y", &g_invert_y, true);
	cfg.GetBooleanValue("Settings", "mouse_numpad_only", &g_mouse_numpad_only, true);
	cfg.GetBooleanValue("Settings", "enable_gamepad", &g_enable_gamepad, false);
	cfg.GetBooleanValue("Settings", "beep", &g_beep_enabled, true);
	bool ov_near = false;
	cfg.GetBooleanValue("Settings", "override_near_clip", &ov_near, false);
	g_override_near_clip.store(ov_near);
	cfg.GetFloatValue("Settings", "near_clip_value", &g_near_clip_value, 0.05f);
	cfg.GetFloatValue("Settings", "orbit_speed", &g_orbit_speed, 0.30f);
	cfg.GetFloatValue("Settings", "pan_speed", &g_pan_speed, 1.25f);
	cfg.GetFloatValue("Settings", "drag_pan_speed", &g_drag_pan_speed, 0.0025f);
	cfg.GetFloatValue("Settings", "zoom_step", &g_zoom_step, 0.10f);
	cfg.GetFloatValue("Settings", "roll_speed", &g_roll_speed, 45.0f);
	cfg.GetFloatValue("Settings", "quick_zoom_fov", &g_quick_zoom_fov, 16.0f);

	for (int i = 0; i < kNumUserPresets; i++)
	{
		char sec[32];
		snprintf(sec, sizeof(sec), "Preset%d", i + 1);
		bool valid = false;
		cfg.GetBooleanValue(sec, "valid", &valid, false);
		if (!valid) continue;
		g_user_presets[i].valid = true;
		cfg.GetFloatValue(sec, "yaw", &g_user_presets[i].off.yaw_deg, 0.0f);
		cfg.GetFloatValue(sec, "pitch", &g_user_presets[i].off.pitch_deg, 0.0f);
		cfg.GetFloatValue(sec, "roll", &g_user_presets[i].off.roll_deg, 0.0f);
		cfg.GetFloatValue(sec, "zoom_scale", &g_user_presets[i].off.zoom_scale, 1.0f);
		cfg.GetFloatValue(sec, "zoom_offset", &g_user_presets[i].off.zoom_offset, 0.0f);
		cfg.GetFloatValue(sec, "pan_x", &g_user_presets[i].off.pan_x, 0.0f);
		cfg.GetFloatValue(sec, "pan_y", &g_user_presets[i].off.pan_y, 0.0f);
		cfg.GetFloatValue(sec, "pan_z", &g_user_presets[i].off.pan_z, 0.0f);
		cfg.GetBooleanValue(sec, "override_fov", &g_user_presets[i].off.override_fov, false);
		cfg.GetFloatValue(sec, "fov", &g_user_presets[i].off.fov_deg, 38.0f);
	}

	int pause_tgt = 0;
	cfg.GetIntegerValue("Animation", "pause_target", &pause_tgt, 0);
	g_anim_pause_target.store((pause_tgt < 0 || pause_tgt > 2) ? 0 : pause_tgt);

	bool sb = false;
	cfg.GetBooleanValue("Spectator", "enabled", &sb, false); g_spec_ext_enabled.store(sb);
	cfg.GetBooleanValue("Spectator", "auto_yield", &sb, true); g_spec_auto_yield.store(sb);
	cfg.GetBooleanValue("Spectator", "extend_photomode", &sb, false); g_spec_extend_photomode.store(sb);
	cfg.GetBooleanValue("Spectator", "mouse_numpad", &sb, true); g_spec_mouse_numpad.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_zoom", &sb, true); g_spec_unlock_zoom.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_pan", &sb, true); g_spec_unlock_pan.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_walls", &sb, true); g_spec_unlock_walls.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_floor", &sb, true); g_spec_unlock_floor.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_battle_floor", &sb, false); g_spec_unlock_battle_floor.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_pitch", &sb, true); g_spec_unlock_pitch.store(sb);
	cfg.GetBooleanValue("Spectator", "unlock_fov", &sb, true); g_spec_unlock_fov.store(sb);
	cfg.GetFloatValue("Spectator", "move_speed_mult", &g_spec_move_speed_mult, 1.0f);
	cfg.GetFloatValue("Spectator", "zoom_speed_mult", &g_spec_zoom_speed_mult, 1.0f);
	cfg.GetFloatValue("Spectator", "orbit_speed_mult", &g_spec_orbit_speed_mult, 1.0f);
	cfg.GetFloatValue("Spectator", "fov_speed_mult", &g_spec_fov_speed_mult, 1.0f);
	cfg.GetFloatValue("Spectator", "locked_dist_mult", &g_spec_locked_dist_mult, 1.0f);
	cfg.GetBooleanValue("Spectator", "override_roll_smooth", &g_spec_override_roll_smooth, false);
	cfg.GetFloatValue("Spectator", "roll_smooth", &g_spec_roll_smooth, 0.25f);
	cfg.GetFloatValue("Spectator", "zoom_off_min", &g_spec_zoom_off_min, -999.0f);
	cfg.GetFloatValue("Spectator", "zoom_off_max", &g_spec_zoom_off_max, 999.0f);
	cfg.GetFloatValue("Spectator", "dist_min", &g_spec_dist_min, 0.05f);
	cfg.GetFloatValue("Spectator", "dist_max", &g_spec_dist_max, 999.0f);
	float pbl = 9999.0f;
	cfg.GetFloatValue("Spectator", "pan_bound_limit", &pbl, 9999.0f);
	g_spec_pan_bound_limit.store(pbl);
	cfg.GetFloatValue("Spectator", "pan_margin", &g_spec_pan_margin, 0.0f);
	cfg.GetFloatValue("Spectator", "pitch_min_deg", &g_spec_pitch_min_deg, -89.5f);
	cfg.GetFloatValue("Spectator", "pitch_max_deg", &g_spec_pitch_max_deg, 89.5f);
	cfg.GetFloatValue("Spectator", "fov_delta_min_deg", &g_spec_fov_delta_min_deg, -120.0f);
	cfg.GetFloatValue("Spectator", "fov_delta_max_deg", &g_spec_fov_delta_max_deg, 120.0f);
	cfg.GetFloatValue("Spectator", "fov_min_deg", &g_spec_fov_min_deg, 2.0f);

	static const size_t kExtraOffs[] = {
		0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x2C, 0x68, 0x6C, 0x70, 0x74
	};
	for (size_t off : kExtraOffs)
	{
		char key[24];
		snprintf(key, sizeof(key), "tune_%02x", (unsigned)off);
		float val = 0.0f;
		if (cfg.GetFloatValue("Spectator", key, &val, 0.0f) && isfinite(val))
		{
			g_watch_extra_override[off / 4] = true;
			g_watch_extra_val[off / 4] = val;
		}
	}
}

static void SaveSettingsLocked()
{
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kFreeCamIniPath, "wb");
	if (!fp)
	{
		snprintf(g_status_msg, sizeof(g_status_msg), "Failed to save %s", kFreeCamIniPath);
		return;
	}
	fprintf(fp, "[Settings]\n");
	fprintf(fp, "lock_base = %d\n", g_lock_base ? 1 : 0);
	fprintf(fp, "target_all_main = %d\n", g_target_all_main ? 1 : 0);
	fprintf(fp, "invert_y = %d\n", g_invert_y ? 1 : 0);
	fprintf(fp, "mouse_numpad_only = %d\n", g_mouse_numpad_only ? 1 : 0);
	fprintf(fp, "enable_gamepad = %d\n", g_enable_gamepad ? 1 : 0);
	fprintf(fp, "beep = %d\n", g_beep_enabled ? 1 : 0);
	fprintf(fp, "override_near_clip = %d\n", g_override_near_clip.load() ? 1 : 0);
	fprintf(fp, "near_clip_value = %.5f\n", g_near_clip_value);
	fprintf(fp, "orbit_speed = %.4f\n", g_orbit_speed);
	fprintf(fp, "pan_speed = %.4f\n", g_pan_speed);
	fprintf(fp, "drag_pan_speed = %.5f\n", g_drag_pan_speed);
	fprintf(fp, "zoom_step = %.4f\n", g_zoom_step);
	fprintf(fp, "roll_speed = %.2f\n", g_roll_speed);
	fprintf(fp, "quick_zoom_fov = %.2f\n", g_quick_zoom_fov);

	for (int i = 0; i < kNumUserPresets; i++)
	{
		if (!g_user_presets[i].valid) continue;
		const FreeCamOffsets &o = g_user_presets[i].off;
		fprintf(fp, "\n[Preset%d]\n", i + 1);
		fprintf(fp, "valid = 1\n");
		fprintf(fp, "yaw = %.3f\n", o.yaw_deg);
		fprintf(fp, "pitch = %.3f\n", o.pitch_deg);
		fprintf(fp, "roll = %.3f\n", o.roll_deg);
		fprintf(fp, "zoom_scale = %.4f\n", o.zoom_scale);
		fprintf(fp, "zoom_offset = %.4f\n", o.zoom_offset);
		fprintf(fp, "pan_x = %.4f\n", o.pan_x);
		fprintf(fp, "pan_y = %.4f\n", o.pan_y);
		fprintf(fp, "pan_z = %.4f\n", o.pan_z);
		fprintf(fp, "override_fov = %d\n", o.override_fov ? 1 : 0);
		fprintf(fp, "fov = %.2f\n", o.fov_deg);
	}

	fprintf(fp, "\n[Animation]\n");
	fprintf(fp, "pause_target = %d\n", g_anim_pause_target.load());

	fprintf(fp, "\n[Spectator]\n");
	fprintf(fp, "enabled = %d\n", g_spec_ext_enabled.load() ? 1 : 0);
	fprintf(fp, "auto_yield = %d\n", g_spec_auto_yield.load() ? 1 : 0);
	fprintf(fp, "extend_photomode = %d\n", g_spec_extend_photomode.load() ? 1 : 0);
	fprintf(fp, "mouse_numpad = %d\n", g_spec_mouse_numpad.load() ? 1 : 0);
	fprintf(fp, "unlock_zoom = %d\n", g_spec_unlock_zoom.load() ? 1 : 0);
	fprintf(fp, "unlock_pan = %d\n", g_spec_unlock_pan.load() ? 1 : 0);
	fprintf(fp, "unlock_walls = %d\n", g_spec_unlock_walls.load() ? 1 : 0);
	fprintf(fp, "unlock_floor = %d\n", g_spec_unlock_floor.load() ? 1 : 0);
	fprintf(fp, "unlock_battle_floor = %d\n", g_spec_unlock_battle_floor.load() ? 1 : 0);
	fprintf(fp, "unlock_pitch = %d\n", g_spec_unlock_pitch.load() ? 1 : 0);
	fprintf(fp, "unlock_fov = %d\n", g_spec_unlock_fov.load() ? 1 : 0);
	fprintf(fp, "move_speed_mult = %.4f\n", g_spec_move_speed_mult);
	fprintf(fp, "zoom_speed_mult = %.4f\n", g_spec_zoom_speed_mult);
	fprintf(fp, "orbit_speed_mult = %.4f\n", g_spec_orbit_speed_mult);
	fprintf(fp, "fov_speed_mult = %.4f\n", g_spec_fov_speed_mult);
	fprintf(fp, "locked_dist_mult = %.4f\n", g_spec_locked_dist_mult);
	fprintf(fp, "override_roll_smooth = %d\n", g_spec_override_roll_smooth ? 1 : 0);
	fprintf(fp, "roll_smooth = %.4f\n", g_spec_roll_smooth);
	fprintf(fp, "zoom_off_min = %.4f\n", g_spec_zoom_off_min);
	fprintf(fp, "zoom_off_max = %.4f\n", g_spec_zoom_off_max);
	fprintf(fp, "dist_min = %.4f\n", g_spec_dist_min);
	fprintf(fp, "dist_max = %.4f\n", g_spec_dist_max);
	fprintf(fp, "pan_bound_limit = %.4f\n", g_spec_pan_bound_limit.load());
	fprintf(fp, "pan_margin = %.4f\n", g_spec_pan_margin);
	fprintf(fp, "pitch_min_deg = %.4f\n", g_spec_pitch_min_deg);
	fprintf(fp, "pitch_max_deg = %.4f\n", g_spec_pitch_max_deg);
	fprintf(fp, "fov_delta_min_deg = %.4f\n", g_spec_fov_delta_min_deg);
	fprintf(fp, "fov_delta_max_deg = %.4f\n", g_spec_fov_delta_max_deg);
	fprintf(fp, "fov_min_deg = %.4f\n", g_spec_fov_min_deg);
	{
		static const size_t kExtraOffs[] = {
			0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x2C, 0x68, 0x6C, 0x70, 0x74
		};
		std::lock_guard<std::mutex> wlk(g_watch_mutex);
		for (size_t off : kExtraOffs)
		{
			size_t idx = off / 4;
			if (g_watch_extra_override[idx] && isfinite(g_watch_extra_val[idx]))
				fprintf(fp, "tune_%02x = %.5f\n", (unsigned)off, g_watch_extra_val[idx]);
		}
	}

	fclose(fp);
	snprintf(g_status_msg, sizeof(g_status_msg), "Saved %s", kFreeCamIniPath);
}

static float GetActiveBaseDistLocked()
{
	if (!g_has_base)
	{
		ULONGLONG now_ms = GetTickCount64();
		int idx = PickBestCameraIndexLocked(now_ms);
		if (idx >= 0 && g_cams[idx].ptr)
		{
			float d = v_len(v_sub(g_cams[idx].at, g_cams[idx].eye));
			if (d >= 0.05f && isfinite(d)) return d;
		}
		return 200.0f;
	}
	float d = v_len(v_sub(g_base_at, g_base_eye));
	return (d >= 0.05f && isfinite(d)) ? d : 200.0f;
}

static void ApplyQuickPresetLocked(const char *name, float yaw, float pitch, float roll, float zoom, float pan_y_frac, bool ov_fov, float fov)
{
	float d = GetActiveBaseDistLocked();
	g_off.yaw_deg = yaw;
	g_off.pitch_deg = pitch;
	g_off.roll_deg = roll;
	g_off.zoom_scale = zoom;
	g_off.zoom_offset = 0.0f;
	g_off.pan_x = 0.0f;
	g_off.pan_y = pan_y_frac * d;
	g_off.pan_z = 0.0f;
	g_off.override_fov = ov_fov;
	if (ov_fov) g_off.fov_deg = fov;
	g_quick_zoom_active = false;
	snprintf(g_status_msg, sizeof(g_status_msg), "Preset: %s", name);
}

static void ApplyForceRefreshToActiveCamLocked()
{
	if (!g_enabled.load())
		return;
	ULONGLONG now_ms = GetTickCount64();
	int best_idx = PickBestCameraIndexLocked(now_ms);
	for (int i = 0; i < kMaxCamRecords; i++)
	{
		if (!IsRecordTargetedLocked(i, best_idx, now_ms))
			continue;
		CameraRecord &rec = g_cams[i];
		if (!rec.ptr || !rec.has_base || !IsReadableCamera(rec.ptr))
			continue;
		Vec3 out_eye, out_at, out_up;
		float out_fov_y, out_roll;
		ComputePoseFromBase(
			rec.base_eye, rec.base_at, rec.base_up, rec.base_fov_y, rec.base_roll,
			g_off, g_quick_zoom_active, g_quick_zoom_fov,
			out_eye, out_at, out_up, out_fov_y, out_roll);
		if (!finite3(out_eye) || !finite3(out_at) || !finite3(out_up))
			continue;
		rec.ptr->eye[0] = out_eye.x; rec.ptr->eye[1] = out_eye.y; rec.ptr->eye[2] = out_eye.z;
		rec.ptr->at[0] = out_at.x;   rec.ptr->at[1] = out_at.y;   rec.ptr->at[2] = out_at.z;
		rec.ptr->up[0] = out_up.x;   rec.ptr->up[1] = out_up.y;   rec.ptr->up[2] = out_up.z;
		rec.ptr->fov_y = out_fov_y;
		rec.ptr->roll = out_roll;
		rec.ptr->dirty_view = 1;
		rec.ptr->dirty_proj = 1;
	}
}

static void ApplyZoomNotchesLocked(float notches)
{
	float factor = powf(1.0f - clampf(g_zoom_step, 0.01f, 0.4f), notches);
	g_off.zoom_scale = clampf(g_off.zoom_scale * factor, 0.05f, 10.0f);
}

static void ProcessIpcCommandsAndPublishLocked(ULONGLONG now_ms)
{
	if (g_ipc.cmd_seq != g_ipc.cmd_ack)
	{
		uint32_t t = g_ipc.cmd_type;
		if (t == 1) // set_enabled
		{
			bool en = (g_ipc.cmd_arg_i != 0);
			bool prev = g_enabled.exchange(en);
			if (en && !prev)
			{
				g_nudge_slot = -1;
				int idx = PickBestCameraIndexLocked(now_ms);
				if (idx >= 0 && g_cams[idx].ptr && IsReadableCamera(g_cams[idx].ptr))
				{
					CaptureBaseLocked(g_cams[idx].ptr);
					g_last_overridden_cam = g_cams[idx].ptr;
					g_active_cam_ptr = g_cams[idx].ptr;
				}
				else
				{
					g_has_base = false;
					g_last_overridden_cam = nullptr;
				}
				g_has_last_written = false;
				g_restore_pending = true;
			}
			else if (!en && prev)
			{
				g_restore_pending = true;
			}
		}
		else if (t == 2) // set_slot
		{
			int s = g_ipc.cmd_arg_i;
			if (s < -1) s = -1;
			if (s >= kMaxCamRecords) s = kMaxCamRecords - 1;
			g_selected_cam_slot = s;
			g_has_base = false;
			g_has_last_written = false;
			if (s >= 0 && g_cams[s].ptr)
				g_active_cam_ptr = g_cams[s].ptr;
			snprintf(g_status_msg, sizeof(g_status_msg),
				(s < 0) ? "Target: Auto" : "Target: Cam #%d", s);
		}
		else if (t == 3) // set_offsets
		{
			g_off.yaw_deg = g_ipc.cmd_yaw_deg;
			g_off.pitch_deg = clampf(g_ipc.cmd_pitch_deg, -89.0f, 89.0f);
			g_off.roll_deg = g_ipc.cmd_roll_deg;
			g_off.zoom_scale = clampf(g_ipc.cmd_zoom_scale, 0.05f, 10.0f);
			g_off.zoom_offset = g_ipc.cmd_zoom_offset;
			g_off.pan_x = g_ipc.cmd_pan_x;
			g_off.pan_y = g_ipc.cmd_pan_y;
			g_off.pan_z = g_ipc.cmd_pan_z;
			g_off.override_fov = (g_ipc.cmd_override_fov != 0);
			g_off.fov_deg = clampf(g_ipc.cmd_fov_deg, 5.0f, 130.0f);
			ApplyForceRefreshToActiveCamLocked();
		}
		else if (t == 4) // reset
		{
			g_off = FreeCamOffsets();
			g_quick_zoom_active = false;
			ApplyForceRefreshToActiveCamLocked();
		}
		else if (t == 5) // nudge_slot
		{
			int s = g_ipc.cmd_arg_i;
			if (s >= 0 && s < kMaxCamRecords)
			{
				if (g_nudge_slot != s)
				{
					g_nudge_has_base = false;
					g_nudge_slot = s;
				}
				g_nudge_yaw_deg = g_ipc.cmd_yaw_deg;
				g_nudge_zoom_scale = (g_ipc.cmd_zoom_scale > 0.05f) ? g_ipc.cmd_zoom_scale : 0.65f;
				g_nudge_fov_add_deg = g_ipc.cmd_fov_deg;
			}
		}
		else if (t == 6) // stop_nudge
		{
			g_nudge_slot = -1;
		}
		else if (t == 7) // set_lock_base
		{
			g_lock_base = (g_ipc.cmd_arg_i != 0);
		}
		else if (t == 8) // recapture base
		{
			int idx = PickBestCameraIndexLocked(now_ms);
			if (idx >= 0 && g_cams[idx].ptr && IsReadableCamera(g_cams[idx].ptr))
			{
				CaptureBaseLocked(g_cams[idx].ptr);
				g_last_overridden_cam = g_cams[idx].ptr;
				g_has_last_written = false;
				ApplyForceRefreshToActiveCamLocked();
			}
		}
		else if (t == 9) // reload_rules
		{
			LoadRulesLocked();
		}
		g_ipc.cmd_ack = g_ipc.cmd_seq;
	}

	if (now_ms - g_last_ipc_publish_ms < 50)
		return;
	g_last_ipc_publish_ms = now_ms;

	int best = PickBestCameraIndexLocked(now_ms);
	g_ipc.hook_update_ok = g_hook_update_ok ? 1u : 0u;
	g_ipc.hook_view_ok = g_hook_view_ok ? 1u : 0u;
	g_ipc.hook_update_rva = (uint64_t)g_hook_update_rva;
	g_ipc.hook_view_rva = (uint64_t)g_hook_view_rva;
	g_ipc.active_cam_ptr = (uint64_t)(uintptr_t)g_active_cam_ptr;
	g_ipc.auto_cam_idx = best;
	g_ipc.enabled = g_enabled.load() ? 1u : 0u;
	g_ipc.lock_base = g_lock_base ? 1u : 0u;
	g_ipc.selected_slot = g_selected_cam_slot;

	g_ipc.cur_yaw_deg = g_off.yaw_deg;
	g_ipc.cur_pitch_deg = g_off.pitch_deg;
	g_ipc.cur_roll_deg = g_off.roll_deg;
	g_ipc.cur_zoom_scale = g_off.zoom_scale;
	g_ipc.cur_zoom_offset = g_off.zoom_offset;
	g_ipc.cur_pan_x = g_off.pan_x;
	g_ipc.cur_pan_y = g_off.pan_y;
	g_ipc.cur_pan_z = g_off.pan_z;
	g_ipc.cur_override_fov = g_off.override_fov ? 1u : 0u;
	g_ipc.cur_fov_deg = g_off.fov_deg;
	g_ipc.cur_base_dist = GetActiveBaseDistLocked();

	g_ipc.nudge_slot = g_nudge_slot;
	g_ipc.nudge_yaw_deg = g_nudge_yaw_deg;
	g_ipc.nudge_zoom_scale = g_nudge_zoom_scale;
	g_ipc.nudge_fov_add_deg = g_nudge_fov_add_deg;

	for (int i = 0; i < kMaxCamRecords; i++)
	{
		const CameraRecord &r = g_cams[i];
		CamIpcSlot &s = g_ipc.slots[i];
		if (!r.ptr)
		{
			s.active_flag = 0;
			s.ptr = 0;
			continue;
		}
		s.active_flag = 1;
		s.ptr = (uint64_t)(uintptr_t)r.ptr;
		s.caller_rva = (uint64_t)r.caller_rva;
		s.total_hits = r.total_hits;
		s.last_seen_ms = r.last_seen_ms;
		s.hits_per_sec = r.hits_per_sec;
		s.flags = r.flags;
		s.from_view_only = r.from_view_only ? 1u : 0u;
		s.eye[0] = r.eye.x; s.eye[1] = r.eye.y; s.eye[2] = r.eye.z;
		s.at[0] = r.at.x;   s.at[1] = r.at.y;   s.at[2] = r.at.z;
		s.up[0] = r.up.x;   s.up[1] = r.up.y;   s.up[2] = r.up.z;
		s.fov_deg = r.fov_y * kRadToDeg;
		s.aspect = r.aspect;
		s.near_clip = r.near_clip;
		s.far_clip = r.far_clip;
		s.roll_deg = r.roll * kRadToDeg;
		s.role = (uint32_t)GetCallerRoleLocked(r.caller_rva);
	}
	g_ipc.seq++;
}

using PFN_XInputGetState = DWORD (WINAPI *)(DWORD, XINPUT_STATE *);
static PFN_XInputGetState ResolveXInputGetState()
{
	static PFN_XInputGetState s_fn = nullptr;
	static bool s_tried = false;
	if (s_tried)
		return s_fn;
	s_tried = true;
	const char *mods[] = { "XINPUTUAP.dll", "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
	for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); i++)
	{
		HMODULE h = GetModuleHandleA(mods[i]);
		if (!h && i > 0)
			h = LoadLibraryA(mods[i]);
		if (h)
		{
			s_fn = (PFN_XInputGetState)GetProcAddress(h, "XInputGetState");
			if (s_fn)
				break;
		}
	}
	return s_fn;
}

static float StickDeadzone(SHORT raw, SHORT dz)
{
	float v = (float)raw;
	if (fabsf(v) < (float)dz)
		return 0.0f;
	float sign = (v < 0.0f) ? -1.0f : 1.0f;
	return sign * (fabsf(v) - (float)dz) / (32767.0f - (float)dz);
}

} // namespace

void camera_tool_init()
{
	if (g_inited)
		return;
	g_inited = true;
	g_exe_base = (uintptr_t)GetModuleHandleA(nullptr);

	memset(&g_ipc, 0, sizeof(g_ipc));
	memcpy(g_ipc.magic, "DCAMTRC1", 8);
	g_ipc.version = 1;
	g_ipc.slot_count = kMaxCamRecords;
	g_ipc.auto_cam_idx = -1;
	g_ipc.selected_slot = -1;
	g_ipc.nudge_slot = -1;

	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		LoadSettingsLocked();
		LoadRulesLocked();
	}

	// Masked pattern for KTGL::Camera::Update (0x15F9110 in DOA6LR.exe)
	const char *pat_update =
		"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 "
		"41 56 48 83 EC 50 48 8B D9 41 0F B6 E8 48 8D 0D ?? ?? ?? ?? 0F B6 FA E8 ?? ?? ?? ??";
	uint8_t *addr_upd = FindPatternInText(pat_update);
	if (addr_upd)
	{
		g_hook_update_rva = (uintptr_t)(addr_upd - g_exe_base);
		g_hook_update_ok = PatchUtils::Hook(addr_upd, (void **)&g_orig_cam_update, (void *)CameraUpdate_Patched);
		DPRINTF("camera_tool: Camera::Update hook %s at RVA 0x%llx\n",
			g_hook_update_ok ? "OK" : "FAILED", (unsigned long long)g_hook_update_rva);
	}
	else
	{
		DPRINTF("camera_tool: WARNING - Camera::Update pattern not found.\n");
	}

	// Masked pattern for KTGL::Camera::UpdateViewOnly (0x15F9EF0 in DOA6LR.exe)
	const char *pat_view =
		"40 53 48 83 EC 20 48 8B D9 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? "
		"0F 10 43 10 0F 10 53 30 0F 28 C8 0F 5C 4B 20 E8 ?? ?? ?? ??";
	uint8_t *addr_view = FindPatternInText(pat_view);
	if (addr_view)
	{
		g_hook_view_rva = (uintptr_t)(addr_view - g_exe_base);
		g_hook_view_ok = PatchUtils::Hook(addr_view, (void **)&g_orig_cam_update_view, (void *)CameraUpdateView_Patched);
		DPRINTF("camera_tool: Camera::UpdateViewOnly hook %s at RVA 0x%llx\n",
			g_hook_view_ok ? "OK" : "FAILED", (unsigned long long)g_hook_view_rva);
	}
	else
	{
		DPRINTF("camera_tool: WARNING - Camera::UpdateViewOnly pattern not found.\n");
	}

	WriteIpcHandshakeFile();

	// ------------------------------------------------------------------------
	// Menu / Select Screen Animation Pause (ModelDisplay::UpdateSlot)
	// ------------------------------------------------------------------------
	const char *pat_md_mgr =
		"48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D7 "
		"48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D7 "
		"48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 05";
	if (uint8_t *site_md = FindPatternInText(pat_md_mgr))
	{
		g_pp_model_display_mgr = (uint8_t **)DecodeRipTarget(site_md, 3, 7);
		DPRINTF("camera_tool: ModelDisplayMgr ptr at RVA 0x%llx\n",
			(unsigned long long)((uintptr_t)g_pp_model_display_mgr - g_exe_base));
	}

	const char *pat_anim_slot =
		"48 8B C4 55 53 56 57 41 54 41 55 41 56 41 57 "
		"48 8D A8 88 F7 FF FF 48 81 EC 38 09 00 00 "
		"48 C7 85 90 05 00 00 FE FF FF FF 0F 29 70 A8 0F 29 78 98";
	if (uint8_t *addr_anim = FindPatternInText(pat_anim_slot))
	{
		g_hook_anim_rva = (uintptr_t)(addr_anim - g_exe_base);
		g_hook_anim_ok = PatchUtils::Hook(addr_anim, (void **)&g_orig_model_display_update_slot, (void *)ModelDisplayUpdateSlot_Patched);
		DPRINTF("camera_tool: ModelDisplay::UpdateSlot hook %s at RVA 0x%llx\n",
			g_hook_anim_ok ? "OK" : "FAILED", (unsigned long long)g_hook_anim_rva);
	}
	else
	{
		DPRINTF("camera_tool: WARNING - ModelDisplay::UpdateSlot pattern not found.\n");
	}

	// ModelDisplayMgr::SetMotion (0x22DEB80) & PlayTempMotion (0x22DEC20)
	const char *pat_md_set_motion =
		"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 "
		"48 8B E9 41 8B F1 48 8D 0D ?? ?? ?? ?? 41 8B F8 0F B6 DA "
		"E8 ?? ?? ?? ?? 80 FB FF 74 4E";
	g_fn_md_set_motion = (PFN_MdSetMotion)FindPatternInText(pat_md_set_motion);

	const char *pat_md_play_temp =
		"48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 30 "
		"48 8B F9 41 8B F1 48 8D 0D ?? ?? ?? ?? 41 8B E8 0F B6 DA "
		"E8 ?? ?? ?? ?? 80 FB FF";
	g_fn_md_play_temp_motion = (PFN_MdPlayTempMotion)FindPatternInText(pat_md_play_temp);
	g_md_motion_api_ok = (g_fn_md_set_motion != nullptr && g_fn_md_play_temp_motion != nullptr && g_pp_model_display_mgr != nullptr);

	// KODB Menu Motion Table (0xCFA03112) lookup helpers
	const char *pat_kodb_site =
		"48 8B 0D ?? ?? ?? ?? 48 83 C1 78 44 8B C6 BA 12 31 A0 CF E8 ?? ?? ?? ?? 8B D8";
	if (uint8_t *site = FindPatternInText(pat_kodb_site))
	{
		g_pp_kodb_root = (uint8_t **)DecodeRipTarget(site, 3, 7);
		g_fn_kodb_lookup_row = (PFN_KodbLookupRow)DecodeRelCallTarget(site + 19);
	}
	const char *pat_kodb_rc = "B9 12 31 A0 CF E8 ?? ?? ?? ?? 44 8B F0 BE 01 00 00 00";
	if (uint8_t *site = FindPatternInText(pat_kodb_rc))
		g_fn_kodb_row_count = (PFN_KodbGetRowCount)DecodeRelCallTarget(site + 5);
	const char *pat_kodb_rk = "8B D6 B9 12 31 A0 CF E8 ?? ?? ?? ?? 8B D8 89 45 50";
	if (uint8_t *site = FindPatternInText(pat_kodb_rk))
		g_fn_kodb_row_key = (PFN_KodbGetRowKey)DecodeRelCallTarget(site + 7);
	const char *pat_kodb_u32 = "44 8B CB BA 12 31 A0 CF 41 B8 CD 5B 15 3B E8 ?? ?? ?? ?? 8B F0";
	if (uint8_t *site = FindPatternInText(pat_kodb_u32))
		g_fn_kodb_get_u32 = (PFN_KodbGetU32)DecodeRelCallTarget(site + 14);
	g_kodb_motion_api_ok = (g_pp_kodb_root && g_fn_kodb_lookup_row && g_fn_kodb_row_count && g_fn_kodb_row_key && g_fn_kodb_get_u32);

	DPRINTF("camera_tool: ModelDisplay motion API: set=%d temp=%d kodb=%d\n",
		g_fn_md_set_motion ? 1 : 0, g_fn_md_play_temp_motion ? 1 : 0, g_kodb_motion_api_ok ? 1 : 0);

	// On-demand SequentialPlayer loader + obj_58 hash override hook
	const char *pat_obj58_get =
		"48 8B C1 8B 49 1C 3B 48 0C 72 03 33 C0 C3 48 8B 40 40 8B 04 88 C3";
	if (uint8_t *addr_o58 = FindPatternInText(pat_obj58_get))
	{
		g_hook_obj58_rva = (uintptr_t)(addr_o58 - g_exe_base);
		g_hook_obj58_ok = PatchUtils::Hook(addr_o58, (void **)&g_orig_obj58_get_hash40, (void *)Obj58GetHash40_Patched);
		DPRINTF("camera_tool: obj58_get_hash40 hook %s at RVA 0x%llx\n",
			g_hook_obj58_ok ? "OK" : "FAILED", (unsigned long long)g_hook_obj58_rva);
	}
	else
	{
		DPRINTF("camera_tool: WARNING - obj58_get_hash40 pattern not found.\n");
	}

	const char *pat_res_lookup =
		"48 89 4C 24 08 53 56 57 41 55 48 83 EC 78 48 8B F9 33 F6 48";
	g_fn_res_lookup = (PFN_ResLookup)FindPatternInText(pat_res_lookup);

	const char *pat_res_load_req =
		"48 89 6C 24 20 57 41 56 41 57 48 83 EC 30 4C 8B F1 4D 8B F9 48 8D";
	g_fn_res_load_req = (PFN_ResLoadReq)FindPatternInText(pat_res_load_req);

	const char *pat_res_get_obj =
		"40 53 48 83 EC 20 48 8B D9 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? "
		"48 83 7B 20 00 75 08 33 C0 48 83 C4 20 5B C3 "
		"48 8B 43 08 48 83 C4 20 5B C3 CC CC "
		"40 53 48 83 EC 20 48 8B D9 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 43 38";
	g_fn_res_get_obj = (PFN_ResHandleGetObj)FindPatternInText(pat_res_get_obj);

	const char *pat_res_release =
		"48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B D9 49 8B F8 "
		"48 8D 0D ?? ?? ?? ?? 48 8B F2 E8 ?? ?? ?? ?? 48 8B 43 20 83 38 00 7C";
	g_fn_res_release = (PFN_ResHandleRelease)FindPatternInText(pat_res_release);

	g_res_load_api_ok = (g_fn_res_lookup != nullptr && g_fn_res_load_req != nullptr &&
		g_fn_res_get_obj != nullptr && g_fn_res_release != nullptr);
	DPRINTF("camera_tool: res_load API ok=%d lookup=0x%llx req=0x%llx get=0x%llx rel=0x%llx\n",
		g_res_load_api_ok ? 1 : 0,
		g_fn_res_lookup ? (unsigned long long)((uintptr_t)g_fn_res_lookup - g_exe_base) : 0ULL,
		g_fn_res_load_req ? (unsigned long long)((uintptr_t)g_fn_res_load_req - g_exe_base) : 0ULL,
		g_fn_res_get_obj ? (unsigned long long)((uintptr_t)g_fn_res_get_obj - g_exe_base) : 0ULL,
		g_fn_res_release ? (unsigned long long)((uintptr_t)g_fn_res_release - g_exe_base) : 0ULL);

	// Resource-build loader API (Option A): 0x89e760 / 0x89dc80 / 0x89dea0 / 0x89e190 / 0xfb23f0 / 0x89fcc0
	const char *pat_db_lookup =
		"48 89 5C 24 08 57 48 83 EC 20 48 8B D9 8B FA 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 FF 74 10 48 8D 4B 08";
	g_fn_db_lookup = (PFN_DbLookup)FindPatternInText(pat_db_lookup);

	const char *pat_db_get_tbl =
		"48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B F1 48 89 5C 24 30 48 8D 0D ?? ?? ?? ?? 48 8B DA E8 ?? ?? ?? ?? 33 ED 33 C0 F0 0F B1 2E";
	g_fn_db_get_tbl = (PFN_DbGetTbl)FindPatternInText(pat_db_get_tbl);

	const char *pat_db_pin =
		"40 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 70 48 C7 44 24 40 FE FF FF FF 48 89 9C 24 C8 00 00 00";
	g_fn_db_pin = (PFN_DbPin)FindPatternInText(pat_db_pin);

	const char *pat_db_unpin =
		"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 48 8B D9 48 8B F2 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 ED 33 C0 F0 0F B1 2B";
	g_fn_db_unpin = (PFN_DbUnpin)FindPatternInText(pat_db_unpin);

	const char *pat_res_build =
		"40 53 55 56 57 41 54 41 55 41 56 41 57 48 81 EC F8 01 00 00 48 C7 44 24 48 FE FF FF FF";
	g_fn_res_build = (PFN_ResBuild)FindPatternInText(pat_res_build);

	const char *pat_res_load_deps =
		"48 8B C4 57 41 54 41 55 41 56 41 57 48 83 EC 60 48 C7 40 B0 FE FF FF FF 48 89 58 10 48 89 68 18 48 89 70 20 4D 8B E1";
	g_fn_res_load_deps = (PFN_ResLoadDeps)FindPatternInText(pat_res_load_deps);

	g_res_build_api_ok = (g_res_load_api_ok && g_fn_db_lookup != nullptr && g_fn_db_get_tbl != nullptr &&
		g_fn_db_pin != nullptr && g_fn_db_unpin != nullptr &&
		g_fn_res_build != nullptr && g_fn_res_load_deps != nullptr);
	DPRINTF("camera_tool: res_build API ok=%d db_lk=0x%llx db_tbl=0x%llx db_pin=0x%llx db_unpin=0x%llx build=0x%llx deps=0x%llx\n",
		g_res_build_api_ok ? 1 : 0,
		g_fn_db_lookup ? (unsigned long long)((uintptr_t)g_fn_db_lookup - g_exe_base) : 0ULL,
		g_fn_db_get_tbl ? (unsigned long long)((uintptr_t)g_fn_db_get_tbl - g_exe_base) : 0ULL,
		g_fn_db_pin ? (unsigned long long)((uintptr_t)g_fn_db_pin - g_exe_base) : 0ULL,
		g_fn_db_unpin ? (unsigned long long)((uintptr_t)g_fn_db_unpin - g_exe_base) : 0ULL,
		g_fn_res_build ? (unsigned long long)((uintptr_t)g_fn_res_build - g_exe_base) : 0ULL,
		g_fn_res_load_deps ? (unsigned long long)((uintptr_t)g_fn_res_load_deps - g_exe_base) : 0ULL);

	// BodyEval (0x3012670) diagnostic probe + optional hash swap
	const char *pat_body_eval =
		"40 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 50 FF FF FF 48 81 EC B0 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 70";
	if (uint8_t *addr_be = FindPatternInText(pat_body_eval))
	{
		g_hook_body_eval_rva = (uintptr_t)(addr_be - g_exe_base);
		g_hook_body_eval_ok = PatchUtils::Hook(addr_be, (void **)&g_orig_body_eval_3012670, (void *)BodyEval3012670_Patched);
		DPRINTF("camera_tool: BodyEval_3012670 hook %s at RVA 0x%llx\n",
			g_hook_body_eval_ok ? "OK" : "FAILED", (unsigned long long)g_hook_body_eval_rva);
	}

	// Photo Mode animation hooks (0x3B12580 SetAction / 0x3B12750 GetCurAction)
	const char *pat_pm_set =
		"48 8B C4 57 41 56 41 57 48 83 EC 70 48 C7 40 A0 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 18 0F B6 DA 44 8B F9 C7 40 98 00 00 00 00";
	if (uint8_t *addr_ps = FindPatternInText(pat_pm_set))
	{
		g_hook_pm_set_rva = (uintptr_t)(addr_ps - g_exe_base);
		g_hook_pm_set_ok = PatchUtils::Hook(addr_ps, (void **)&g_orig_pm_set_action, (void *)PmSetAction_Patched);
		DPRINTF("camera_tool: PM_SetAction hook %s at RVA 0x%llx\n",
			g_hook_pm_set_ok ? "OK" : "FAILED", (unsigned long long)g_hook_pm_set_rva);
	}
	const char *pat_pm_get =
		"40 53 48 83 EC 40 48 C7 44 24 20 FE FF FF FF 0F B6 D9 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 0F B6 D3 48 8D 4C 24 28 E8";
	if (uint8_t *addr_pg = FindPatternInText(pat_pm_get))
	{
		g_fn_pm_get_cur_action = (PFN_PmGetCurAction)addr_pg;
		g_pm_get_cur_ok = true;
		DPRINTF("camera_tool: PM_GetCurAction OK at RVA 0x%llx\n", (unsigned long long)(addr_pg - g_exe_base));
	}

	// ------------------------------------------------------------------------
	// Spectator / Native WatchCamera Extender
	// ------------------------------------------------------------------------
	const char *pat_watch_cfg =
		"75 19 48 8B 05 ?? ?? ?? ?? 48 8B 88 D0 00 00 00 "
		"48 8B 41 28 F3 0F 10 50 38 EB 06 F3 41 0F 10 56 38";
	if (uint8_t *site = FindPatternInText(pat_watch_cfg))
		g_pp_watch_cfg_root = (uint8_t **)DecodeRipTarget(site + 2, 3, 7);

	const char *pat_pm_mgr =
		"48 8B 05 ?? ?? ?? ?? 48 85 C0 74 1C 80 B8 E5 47 00 00 00 "
		"74 13 4C 8B C3 48 8B D7 48 8B CE E8";
	if (uint8_t *site = FindPatternInText(pat_pm_mgr))
		g_pp_photomode_mgr = (uint8_t **)DecodeRipTarget(site, 3, 7);

	const char *pat_skip_flag =
		"48 8B 05 ?? ?? ?? ?? 8B 88 10 05 00 00 C1 E9 05 80 E1 01 "
		"0F 85 ?? ?? ?? ?? 38 8E B1 00 00 00";
	if (uint8_t *site = FindPatternInText(pat_skip_flag))
		g_pp_watch_skip_flag = (uint8_t **)DecodeRipTarget(site, 3, 7);

	const char *pat_mode_byte =
		"48 8B 05 ?? ?? ?? ?? 0F B6 50 58 80 FA FF "
		"0F 84 ?? ?? ?? ?? 48 8B 0D";
	if (uint8_t *site = FindPatternInText(pat_mode_byte))
		g_pp_watch_mode_byte = (uint8_t **)DecodeRipTarget(site, 3, 7);

	const char *pat_watch_upd =
		"48 8B C4 55 41 54 41 55 41 56 41 57 "
		"48 8D A8 48 FA FF FF 48 81 EC 90 06 00 00 "
		"48 C7 85 10 04 00 00 FE FF FF FF 48 89 58 08 48 89 70 10 48 89 78 18";
	if (uint8_t *addr_wu = FindPatternInText(pat_watch_upd))
	{
		g_hook_watch_update_rva = (uintptr_t)(addr_wu - g_exe_base);
		g_hook_watch_update_ok = PatchUtils::Hook(addr_wu, (void **)&g_orig_watch_update, (void *)WatchCameraUpdate_Patched);
		DPRINTF("camera_tool: WatchCamera::Update hook %s at RVA 0x%llx\n",
			g_hook_watch_update_ok ? "OK" : "FAILED", (unsigned long long)g_hook_watch_update_rva);
	}
	else
	{
		DPRINTF("camera_tool: WARNING - WatchCamera::Update pattern not found.\n");
	}

	// Unique call-site patterns inside WatchCamera::Update (avoids duplicate prologue matches!)
	const char *pat_call_cam_floor =
		"44 8B 8D AC 00 00 00 44 8B 85 B0 00 00 00 48 8B CE "
		"E8 ?? ?? ?? ?? F6 45 F4 40 75 0C 44 38 66 79";
	if (uint8_t *site = FindPatternInText(pat_call_cam_floor))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 17))
			g_hook_watch_floor_ok = PatchUtils::Hook(fn, (void **)&g_orig_watch_clamp_cam_floor, (void *)WatchCamClampCamFloor_Patched);
	}

	const char *pat_call_tw =
		"48 8D 95 D0 03 00 00 48 8B CE E8 ?? ?? ?? ?? "
		"44 38 64 24 3C 74 1A 48 8B CE E8 ?? ?? ?? ?? "
		"8B 46 50 FF C8 83 F8 01 77 08 48 8B CE E8";
	if (uint8_t *site = FindPatternInText(pat_call_tw))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 10))
			g_hook_watch_target_floor_ok = PatchUtils::Hook(fn, (void **)&g_orig_watch_clamp_target_floor, (void *)WatchCamClampTargetFloor_Patched);
		if (uint8_t *fn = DecodeRelCallTarget(site + 25))
			g_hook_watch_wall_free_ok = PatchUtils::Hook(fn, (void **)&g_orig_watch_clamp_wall_free, (void *)WatchCamClampWallFree_Patched);
		if (uint8_t *fn = DecodeRelCallTarget(site + 43))
			g_hook_watch_wall_locked_ok = PatchUtils::Hook(fn, (void **)&g_orig_watch_clamp_wall_locked, (void *)WatchCamClampWallLocked_Patched);
	}

	const char *pat_call_bounds =
		"4C 8D 4C 24 48 4C 8D 44 24 4C 48 8D 95 30 04 00 00 33 C9 "
		"E8 ?? ?? ?? ?? 0F B6 86 A0 00 00 00 84 C0";
	if (uint8_t *site = FindPatternInText(pat_call_bounds))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 19))
			g_hook_watch_bounds_ok = PatchUtils::Hook(fn, (void **)&g_orig_watch_expand_bounds, (void *)WatchCamExpandBounds_Patched);
	}

	// Photo Mode camera floor clamp (0x3A1BD00, called uniquely from 0x3A1ACFB)
	const char *pat_call_pm_floor =
		"F3 44 0F 11 54 24 34 44 8B 44 24 34 0F 29 5C 24 40 66 0F 7F 5E 10 E8 ?? ?? ?? ??";
	if (uint8_t *site = FindPatternInText(pat_call_pm_floor))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 22))
			g_hook_watch_pm_floor_ok = PatchUtils::Hook(fn, (void **)&g_orig_pm_clamp_floor, (void *)PhotoModeClampFloor_Patched);
	}

	// Direct fighter-body sphere push-out hooks (0x3A1CE30 cfg+0x28 & 0x3A17C70 cfg+0x20)
	const char *pat_bs28_call =
		"41 0F 28 CB 4C 8D 4F 20 F3 0F 5C 4F 70 4C 8D 47 10 0F B6 CB "
		"F3 0F 11 4C 24 20 41 0F 28 CA E8";
	if (uint8_t *site = FindPatternInText(pat_bs28_call))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 30))
			g_hook_body_sphere_28_ok = PatchUtils::Hook(fn, (void **)&g_orig_body_sphere_28, (void *)BodySphere28_Patched);
	}
	const char *pat_bs20_call =
		"41 0F 28 CC F3 0F 5C 8E 50 01 00 00 F3 0F 11 4C 24 20 "
		"4C 8D 4E 20 4C 8D 46 10 41 0F 28 CA 0F B6 CB E8";
	if (uint8_t *site = FindPatternInText(pat_bs20_call))
	{
		if (uint8_t *fn = DecodeRelCallTarget(site + 33))
			g_hook_body_sphere_20_ok = PatchUtils::Hook(fn, (void **)&g_orig_body_sphere_20, (void *)BodySphere20_Patched);
	}

	// Battle / Replay camera floor+water clamp (0x3975EB0, 3 verified BattleCamMgr sites)
	uint8_t *floor_ray_fn = nullptr;
	g_battle_floor_ret_count = 0;
	const char *pat_bc12 =
		"E8 ?? ?? ?? ?? 0F 57 F6 84 C0 75 4E F3 0F 10 15 ?? ?? ?? ?? "
		"48 8D 8F 60 0C 00 00 F3 0F 10 0D ?? ?? ?? ?? E8 ?? ?? ?? ??";
	uint8_t *bc12_hits[4] = {};
	size_t bc12_cnt = FindAllPatternsInText(pat_bc12, bc12_hits, 4);
	for (size_t i = 0; i < bc12_cnt; i++)
	{
		uint8_t *call_ins = bc12_hits[i] + 35;
		uint8_t *tgt = DecodeRelCallTarget(call_ins);
		if (tgt)
		{
			if (!floor_ray_fn) floor_ray_fn = tgt;
			if (tgt == floor_ray_fn && g_battle_floor_ret_count < 4)
				g_battle_floor_rets[g_battle_floor_ret_count++] = (uintptr_t)(call_ins + 5);
		}
	}
	const char *pat_bc3 =
		"E8 ?? ?? ?? ?? 84 C0 75 4F F3 0F 10 15 ?? ?? ?? ?? "
		"F3 0F 10 0D ?? ?? ?? ?? 48 8D 8B 60 0C 00 00 E8 ?? ?? ?? ??";
	if (uint8_t *bc3_hit = FindPatternInText(pat_bc3))
	{
		uint8_t *call_ins = bc3_hit + 32;
		uint8_t *tgt = DecodeRelCallTarget(call_ins);
		if (tgt)
		{
			if (!floor_ray_fn) floor_ray_fn = tgt;
			if (tgt == floor_ray_fn && g_battle_floor_ret_count < 4)
				g_battle_floor_rets[g_battle_floor_ret_count++] = (uintptr_t)(call_ins + 5);
		}
	}
	if (floor_ray_fn && g_battle_floor_ret_count > 0)
		g_hook_battle_floor_ok = PatchUtils::Hook(floor_ray_fn, (void **)&g_orig_floor_ray, (void *)FloorRay_Patched);

	DPRINTF("camera_tool: WatchCam clamp hooks: floor=%d tgtFloor=%d pmFloor=%d bodyFree=%d bodyLock=%d bs28=%d bs20=%d bounds=%d battleFloor=%d(%d) (cfg=%d pm=%d skip=%d mode=%d)\n",
		g_hook_watch_floor_ok ? 1 : 0, g_hook_watch_target_floor_ok ? 1 : 0,
		g_hook_watch_pm_floor_ok ? 1 : 0,
		g_hook_watch_wall_free_ok ? 1 : 0, g_hook_watch_wall_locked_ok ? 1 : 0,
		g_hook_body_sphere_28_ok ? 1 : 0, g_hook_body_sphere_20_ok ? 1 : 0,
		g_hook_watch_bounds_ok ? 1 : 0,
		g_hook_battle_floor_ok ? 1 : 0, g_battle_floor_ret_count,
		g_pp_watch_cfg_root ? 1 : 0, g_pp_photomode_mgr ? 1 : 0,
		g_pp_watch_skip_flag ? 1 : 0, g_pp_watch_mode_byte ? 1 : 0);
}

void camera_tool_reload_rules()
{
	std::lock_guard<std::mutex> lk(g_cam_mutex);
	LoadRulesLocked();
	g_has_base = false;
	snprintf(g_status_msg, sizeof(g_status_msg), "Reloaded %u role rule(s)", (unsigned)g_caller_roles.size());
}

static bool IsSpecMouseNumpadActive()
{
	if (!g_spec_ext_enabled.load(std::memory_order_relaxed) || !g_spec_mouse_numpad.load(std::memory_order_relaxed))
		return false;
	if (camera_tool_is_spectator_active())
		return true;
	ULONGLONG now_ms = GetTickCount64();
	ULONGLONG pm_last = g_watch_pm_active_ms.load(std::memory_order_relaxed);
	bool pm_act = (pm_last != 0 && now_ms >= pm_last && (now_ms - pm_last <= 600));
	return pm_act && g_spec_extend_photomode.load(std::memory_order_relaxed);
}

static void TickSpectatorMouseNumpad(HWND hwnd, float dt)
{
	if (!IsSpecMouseNumpadActive())
	{
		g_spec_was_drag_l = false;
		g_spec_was_drag_rm = false;
		return;
	}

	bool fg = (!hwnd || GetForegroundWindow() == hwnd);
	bool want_mouse_ok = fg && !extra_overlay_wants_mouse();
	bool want_kb_ok = fg && !extra_overlay_wants_keyboard();

	POINT cur = { 0, 0 };
	GetCursorPos(&cur);
	bool lbtn = want_mouse_ok && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	bool rbtn = want_mouse_ok && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
	bool mbtn = want_mouse_ok && (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
	bool rmbtn = rbtn || mbtn;

	int dx = 0, dy = 0;
	if ((lbtn && g_spec_was_drag_l) || (rmbtn && g_spec_was_drag_rm))
	{
		dx = cur.x - g_spec_last_cursor.x;
		dy = cur.y - g_spec_last_cursor.y;
	}
	g_spec_was_drag_l = lbtn;
	g_spec_was_drag_rm = rmbtn;
	g_spec_last_cursor = cur;

	int wheel = g_pending_wheel.exchange(0, std::memory_order_relaxed);

	float speed_mult = 1.0f;
	if (want_kb_ok)
	{
		if (GetAsyncKeyState(VK_SHIFT) & 0x8000) speed_mult = 3.0f;
		else if (GetAsyncKeyState(VK_MENU) & 0x8000) speed_mult = 0.25f;
	}

	float d_yaw_deg = 0.0f, d_pitch_deg = 0.0f, d_roll_deg = 0.0f;
	float d_zoom = 0.0f, d_px = 0.0f, d_py = 0.0f, d_dfov_deg = 0.0f;
	bool do_reset = false;

	if (wheel != 0 && want_mouse_ok)
	{
		float notches = (float)wheel / (float)WHEEL_DELTA;
		d_zoom -= notches * 25.0f * clampf(g_spec_zoom_speed_mult, 0.1f, 20.0f) * speed_mult;
	}

	if (lbtn && (dx != 0 || dy != 0))
	{
		float y_sign = g_invert_y ? -1.0f : 1.0f;
		float os = g_orbit_speed * clampf(g_spec_orbit_speed_mult, 0.1f, 20.0f) * speed_mult;
		d_yaw_deg -= (float)dx * os;
		d_pitch_deg += (float)dy * os * y_sign;
	}

	if (rmbtn && (dx != 0 || dy != 0))
	{
		float ps = 0.45f * clampf(g_spec_move_speed_mult, 0.1f, 20.0f) * speed_mult;
		d_px -= (float)dx * ps;
		d_py += (float)dy * ps;
	}

	if (want_kb_ok)
	{
		float pan_step = 180.0f * clampf(g_spec_move_speed_mult, 0.1f, 20.0f) * speed_mult * dt;
		float zoom_step = 260.0f * clampf(g_spec_zoom_speed_mult, 0.1f, 20.0f) * speed_mult * dt;
		float rot_step = 75.0f * clampf(g_spec_orbit_speed_mult, 0.1f, 20.0f) * speed_mult * dt;
		float fov_step = 35.0f * clampf(g_spec_fov_speed_mult, 0.1f, 20.0f) * speed_mult * dt;

		if (GetAsyncKeyState(VK_NUMPAD8) & 0x8000) d_zoom -= zoom_step;
		if (GetAsyncKeyState(VK_NUMPAD2) & 0x8000) d_zoom += zoom_step;
		if (GetAsyncKeyState(VK_NUMPAD4) & 0x8000) d_px -= pan_step;
		if (GetAsyncKeyState(VK_NUMPAD6) & 0x8000) d_px += pan_step;
		if (GetAsyncKeyState(VK_NUMPAD9) & 0x8000) d_py += pan_step;
		if (GetAsyncKeyState(VK_NUMPAD7) & 0x8000) d_py -= pan_step;
		if (GetAsyncKeyState(VK_NUMPAD1) & 0x8000) d_roll_deg -= rot_step;
		if (GetAsyncKeyState(VK_NUMPAD3) & 0x8000) d_roll_deg += rot_step;
		if (GetAsyncKeyState(VK_DIVIDE) & 0x8000)  d_yaw_deg -= rot_step;
		if (GetAsyncKeyState(VK_MULTIPLY) & 0x8000) d_yaw_deg += rot_step;
		if (GetAsyncKeyState(VK_SUBTRACT) & 0x8000) d_dfov_deg += fov_step;
		if (GetAsyncKeyState(VK_ADD) & 0x8000)      d_dfov_deg -= fov_step;
		if ((GetAsyncKeyState(VK_NUMPAD5) & 0x8000) || (GetAsyncKeyState(VK_NUMPAD0) & 0x8000))
			do_reset = true;
	}

	if (do_reset)
	{
		std::lock_guard<std::mutex> lk(g_watch_mutex);
		if (g_watch_stage_free.load(std::memory_order_relaxed))
		{
			g_stage_reset_req = true;
		}
		g_watch_roll_lock = false;
		g_watch_roll_lock_rad = 0.0f;
		g_watch_cmd_pan_x = 0.0f; g_watch_cmd_pan_y = 0.0f;
		g_watch_cmd_yaw_deg = 0.0f; g_watch_cmd_pitch_deg = 0.0f;
		g_watch_cmd_zoom_off = 0.0f; g_watch_cmd_dfov_deg = 0.0f;
		g_watch_cmd_roll_deg = 0.0f;
		g_watch_cmd_mask |= (WCMD_PAN_X | WCMD_PAN_Y | WCMD_YAW | WCMD_PITCH | WCMD_ZOOM | WCMD_DFOV | WCMD_ROLL);
		g_watch_d_yaw_rad = g_watch_d_pitch_rad = g_watch_d_roll_rad = 0.0f;
		g_watch_d_zoom = g_watch_d_px = g_watch_d_py = g_watch_d_dfov_rad = 0.0f;
		g_watch_has_deltas = false;
		return;
	}

	if (d_yaw_deg != 0.0f || d_pitch_deg != 0.0f || d_roll_deg != 0.0f ||
		d_zoom != 0.0f || d_px != 0.0f || d_py != 0.0f || d_dfov_deg != 0.0f)
	{
		std::lock_guard<std::mutex> lk(g_watch_mutex);
		g_watch_d_yaw_rad += d_yaw_deg * kDegToRad;
		g_watch_d_pitch_rad += d_pitch_deg * kDegToRad;
		g_watch_d_roll_rad += d_roll_deg * kDegToRad;
		g_watch_d_zoom += d_zoom;
		g_watch_d_px += d_px;
		g_watch_d_py += d_py;
		g_watch_d_dfov_rad += d_dfov_deg * kDegToRad;
		g_watch_has_deltas = true;
	}
}

void camera_tool_tick(HWND hwnd)
{
	ULONGLONG now_ms = GetTickCount64();
	float dt = (g_last_tick_ms == 0) ? 0.016f : clampf((float)(now_ms - g_last_tick_ms) * 0.001f, 0.001f, 0.1f);
	g_last_tick_ms = now_ms;

	ULONGLONG ipc_interval = (g_enabled.load(std::memory_order_relaxed) || extra_overlay_is_open() || g_spec_ext_enabled.load(std::memory_order_relaxed)) ? 50 : 250;
	if (*(volatile uint32_t *)&g_ipc.cmd_seq != g_ipc.cmd_ack || (now_ms - g_last_ipc_publish_ms) >= ipc_interval)
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		ProcessIpcCommandsAndPublishLocked(now_ms);
	}

	if (IsSpecMouseNumpadActive())
	{
		g_was_dragging_l = false;
		g_was_dragging_rm = false;
		TickSpectatorMouseNumpad(hwnd, dt);
		return;
	}
	g_spec_was_drag_l = false;
	g_spec_was_drag_rm = false;

	if (!g_enabled.load(std::memory_order_relaxed) || !g_capture_input.load(std::memory_order_relaxed) || camera_tool_is_yielding_to_spectator())
	{
		g_was_dragging_l = false;
		g_was_dragging_rm = false;
		g_pending_wheel.store(0, std::memory_order_relaxed);
		return;
	}

	bool fg = (!hwnd || GetForegroundWindow() == hwnd);
	bool want_mouse_ok = fg && !extra_overlay_wants_mouse();
	bool want_kb_ok = fg && !extra_overlay_wants_keyboard();

	POINT cur = { 0, 0 };
	GetCursorPos(&cur);
	bool lbtn = want_mouse_ok && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	bool rbtn = want_mouse_ok && (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
	bool mbtn = want_mouse_ok && (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
	bool rmbtn = rbtn || mbtn;

	int dx = 0, dy = 0;
	if ((lbtn && g_was_dragging_l) || (rmbtn && g_was_dragging_rm))
	{
		dx = cur.x - g_last_cursor.x;
		dy = cur.y - g_last_cursor.y;
	}
	g_was_dragging_l = lbtn;
	g_was_dragging_rm = rmbtn;
	g_last_cursor = cur;

	bool changed = false;
	std::lock_guard<std::mutex> lk(g_cam_mutex);

	int pending_w = g_pending_wheel.exchange(0, std::memory_order_relaxed);
	if (pending_w != 0)
	{
		float notches = (float)pending_w / (float)WHEEL_DELTA;
		if (want_mouse_ok)
		{
			ApplyZoomNotchesLocked(notches);
			changed = true;
		}
	}

	float speed_mult = 1.0f;
	if (want_kb_ok)
	{
		if (GetAsyncKeyState(VK_SHIFT) & 0x8000) speed_mult = 3.0f;
		else if (GetAsyncKeyState(VK_MENU) & 0x8000) speed_mult = 0.25f;
	}

	if (lbtn && (dx != 0 || dy != 0))
	{
		float y_sign = g_invert_y ? -1.0f : 1.0f;
		g_off.yaw_deg -= (float)dx * g_orbit_speed * speed_mult;
		g_off.pitch_deg = clampf(g_off.pitch_deg + (float)dy * g_orbit_speed * speed_mult * y_sign, -89.0f, 89.0f);
		while (g_off.yaw_deg > 180.0f) g_off.yaw_deg -= 360.0f;
		while (g_off.yaw_deg < -180.0f) g_off.yaw_deg += 360.0f;
		changed = true;
	}

	if (rmbtn && (dx != 0 || dy != 0))
	{
		float cur_dist = GetActiveBaseDistLocked() * clampf(g_off.zoom_scale, 0.05f, 10.0f);
		float s = cur_dist * g_drag_pan_speed * speed_mult;
		g_off.pan_x -= (float)dx * s;
		g_off.pan_y += (float)dy * s;
		changed = true;
	}

	if (want_kb_ok)
	{
		float ps = g_pan_speed * speed_mult * dt * (GetActiveBaseDistLocked() * 0.45f);
		float rs = g_roll_speed * speed_mult * dt;

		// Numpad controls (always active — conflict-free with in-game FreeCam)
		if (GetAsyncKeyState(VK_NUMPAD8) & 0x8000) { g_off.pan_z += ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD2) & 0x8000) { g_off.pan_z -= ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD4) & 0x8000) { g_off.pan_x -= ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD6) & 0x8000) { g_off.pan_x += ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD9) & 0x8000) { g_off.pan_y += ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD7) & 0x8000) { g_off.pan_y -= ps; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD1) & 0x8000) { g_off.roll_deg -= rs; changed = true; }
		if (GetAsyncKeyState(VK_NUMPAD3) & 0x8000) { g_off.roll_deg += rs; changed = true; }
		if (GetAsyncKeyState(VK_SUBTRACT) & 0x8000)
		{
			ApplyZoomNotchesLocked(-6.0f * dt * speed_mult);
			changed = true;
		}
		if (GetAsyncKeyState(VK_ADD) & 0x8000)
		{
			ApplyZoomNotchesLocked(6.0f * dt * speed_mult);
			changed = true;
		}
		if (GetAsyncKeyState(VK_DIVIDE) & 0x8000)
		{
			g_off.yaw_deg -= rs;
			while (g_off.yaw_deg < -180.0f) g_off.yaw_deg += 360.0f;
			changed = true;
		}
		if (GetAsyncKeyState(VK_MULTIPLY) & 0x8000)
		{
			g_off.yaw_deg += rs;
			while (g_off.yaw_deg > 180.0f) g_off.yaw_deg -= 360.0f;
			changed = true;
		}
		if ((GetAsyncKeyState(VK_NUMPAD5) & 0x8000) || (GetAsyncKeyState(VK_NUMPAD0) & 0x8000))
		{
			g_off = FreeCamOffsets();
			g_quick_zoom_active = false;
			changed = true;
		}

		// Legacy WASD/Q/E/Z/C/R controls (disabled by default to avoid conflicting with in-game FreeCam)
		if (!g_mouse_numpad_only)
		{
			if (GetAsyncKeyState('W') & 0x8000) { g_off.pan_z += ps; changed = true; }
			if (GetAsyncKeyState('S') & 0x8000) { g_off.pan_z -= ps; changed = true; }
			if (GetAsyncKeyState('A') & 0x8000) { g_off.pan_x -= ps; changed = true; }
			if (GetAsyncKeyState('D') & 0x8000) { g_off.pan_x += ps; changed = true; }
			if (GetAsyncKeyState('E') & 0x8000) { g_off.pan_y += ps; changed = true; }
			if (GetAsyncKeyState('Q') & 0x8000) { g_off.pan_y -= ps; changed = true; }
			if (GetAsyncKeyState('Z') & 0x8000) { g_off.roll_deg -= rs; changed = true; }
			if (GetAsyncKeyState('C') & 0x8000) { g_off.roll_deg += rs; changed = true; }
			if (GetAsyncKeyState(VK_OEM_MINUS) & 0x8000)
			{
				ApplyZoomNotchesLocked(-6.0f * dt * speed_mult);
				changed = true;
			}
			if (GetAsyncKeyState(VK_OEM_PLUS) & 0x8000)
			{
				ApplyZoomNotchesLocked(6.0f * dt * speed_mult);
				changed = true;
			}
			if (GetAsyncKeyState(VK_OEM_4) & 0x8000)
			{
				if (!g_off.override_fov) { g_off.override_fov = true; g_off.fov_deg = g_base_fov_y * kRadToDeg; }
				g_off.fov_deg = clampf(g_off.fov_deg - 25.0f * dt * speed_mult, 5.0f, 130.0f);
				changed = true;
			}
			if (GetAsyncKeyState(VK_OEM_6) & 0x8000)
			{
				if (!g_off.override_fov) { g_off.override_fov = true; g_off.fov_deg = g_base_fov_y * kRadToDeg; }
				g_off.fov_deg = clampf(g_off.fov_deg + 25.0f * dt * speed_mult, 5.0f, 130.0f);
				changed = true;
			}
			if ((GetAsyncKeyState('R') & 0x8000) && !(GetAsyncKeyState(VK_CONTROL) & 0x8000))
			{
				g_off = FreeCamOffsets();
				g_quick_zoom_active = false;
				changed = true;
			}
		}
		if (g_off.roll_deg > 180.0f) g_off.roll_deg -= 360.0f;
		if (g_off.roll_deg < -180.0f) g_off.roll_deg += 360.0f;
	}

	if (g_enable_gamepad && fg)
	{
		PFN_XInputGetState pfn_xi = ResolveXInputGetState();
		XINPUT_STATE xs = {};
		if (pfn_xi && pfn_xi(0, &xs) == ERROR_SUCCESS)
		{
			float rx = StickDeadzone(xs.Gamepad.sThumbRX, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
			float ry = StickDeadzone(xs.Gamepad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
			float lx = StickDeadzone(xs.Gamepad.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
			float ly = StickDeadzone(xs.Gamepad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
			float lt = (xs.Gamepad.bLeftTrigger > 25) ? (float)xs.Gamepad.bLeftTrigger / 255.0f : 0.0f;
			float rt = (xs.Gamepad.bRightTrigger > 25) ? (float)xs.Gamepad.bRightTrigger / 255.0f : 0.0f;

			float gmult = (xs.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) ? 2.5f : 1.0f;
			if (rx != 0.0f || ry != 0.0f)
			{
				float y_sign = g_invert_y ? -1.0f : 1.0f;
				g_off.yaw_deg -= rx * 95.0f * dt * gmult;
				g_off.pitch_deg = clampf(g_off.pitch_deg - ry * 75.0f * dt * gmult * y_sign, -89.0f, 89.0f);
				changed = true;
			}
			if (lx != 0.0f || ly != 0.0f)
			{
				float ps = g_pan_speed * dt * gmult * (GetActiveBaseDistLocked() * 0.45f);
				g_off.pan_x += lx * ps;
				g_off.pan_z += ly * ps;
				changed = true;
			}
			if (lt > 0.0f || rt > 0.0f)
			{
				ApplyZoomNotchesLocked((rt - lt) * 6.0f * dt * gmult);
				changed = true;
			}
			if (xs.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER)
			{
				g_off.roll_deg -= g_roll_speed * dt * gmult;
				changed = true;
			}
			if (xs.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER)
			{
				g_off.roll_deg += g_roll_speed * dt * gmult;
				changed = true;
			}
			bool l3 = (xs.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
			if (l3 && !g_was_l3_down)
			{
				g_quick_zoom_active = !g_quick_zoom_active;
				changed = true;
			}
			g_was_l3_down = l3;
		}
	}

	if (changed)
		ApplyForceRefreshToActiveCamLocked();
}

bool camera_tool_is_enabled()
{
	return g_enabled.load();
}

void camera_tool_set_enabled(bool enabled)
{
	bool prev = g_enabled.exchange(enabled);
	if (prev == enabled)
		return;
	bool play_beep = false;
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		play_beep = g_beep_enabled;
		if (enabled)
		{
			g_nudge_slot = -1;
			ClearAllBasesLocked();
			ULONGLONG now_ms = GetTickCount64();
			int idx = PickBestCameraIndexLocked(now_ms);
			for (int i = 0; i < kMaxCamRecords; i++)
			{
				if (IsRecordTargetedLocked(i, idx, now_ms) && g_cams[i].ptr && IsReadableCamera(g_cams[i].ptr))
				{
					CaptureRecordBaseLocked(g_cams[i], g_cams[i].ptr);
					g_cams[i].has_last_written = false;
					g_cams[i].restore_pending = true;
					g_has_any_restore = true;
				}
			}
			if (idx >= 0 && g_cams[idx].ptr && IsReadableCamera(g_cams[idx].ptr))
			{
				CaptureBaseLocked(g_cams[idx].ptr);
				g_last_overridden_cam = g_cams[idx].ptr;
				g_active_cam_ptr = g_cams[idx].ptr;
			}
			else
			{
				g_last_overridden_cam = nullptr;
			}
			g_restore_pending = true;
			g_quick_zoom_active = false;
			snprintf(g_status_msg, sizeof(g_status_msg), "FreeCam ON (F3: Input %s)", g_capture_input.load() ? "ON" : "OFF");
		}
		else
		{
			g_quick_zoom_active = false;
			g_restore_pending = true;
			snprintf(g_status_msg, sizeof(g_status_msg), "FreeCam OFF (restored)");
		}
	}
	if (play_beep)
		AsyncCamBeep(enabled ? 740 : 520, 50);
}

void camera_tool_toggle_enabled()
{
	camera_tool_set_enabled(!camera_tool_is_enabled());
}

bool camera_tool_is_capturing_input()
{
	return g_capture_input.load();
}

void camera_tool_set_capturing_input(bool capture)
{
	bool prev = g_capture_input.exchange(capture);
	bool play_beep = false;
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		play_beep = (prev != capture) && g_beep_enabled;
		snprintf(g_status_msg, sizeof(g_status_msg), "Input Capture %s", capture ? "ON" : "OFF");
	}
	if (play_beep)
		AsyncCamBeep(capture ? 1560 : 1100, 35);
}

void camera_tool_toggle_capture()
{
	camera_tool_set_capturing_input(!camera_tool_is_capturing_input());
}

bool camera_tool_is_anim_paused()
{
	return g_anim_pause_enabled.load();
}

void camera_tool_set_anim_paused(bool paused)
{
	bool prev = g_anim_pause_enabled.exchange(paused);
	if (prev == paused)
		return;
	{
		std::lock_guard<std::mutex> lk(g_anim_mutex);
		for (int i = 0; i < 2; i++)
		{
			g_anim_slots[i].frozen_valid = false;
			g_anim_slots[i].recapture_req = paused;
			g_anim_slots[i].step_delta = 0.0f;
		}
	}
	bool play_beep = false;
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		play_beep = g_beep_enabled;
		snprintf(g_status_msg, sizeof(g_status_msg), "Menu/CSS Body Anim: %s", paused ? "PAUSED" : "PLAYING");
	}
	if (play_beep)
		AsyncCamBeep(paused ? 620 : 880, 40);
}

void camera_tool_toggle_anim_paused()
{
	camera_tool_set_anim_paused(!camera_tool_is_anim_paused());
}

bool camera_tool_is_spectator_active()
{
	ULONGLONG now_ms = GetTickCount64();
	ULONGLONG last = g_watch_spec_active_ms.load();
	return last != 0 && (now_ms >= last) && (now_ms - last <= 600);
}

bool camera_tool_is_yielding_to_spectator()
{
	return g_spec_auto_yield.load() && camera_tool_is_spectator_active();
}

void camera_tool_reset_offsets()
{
	std::lock_guard<std::mutex> lk(g_cam_mutex);
	g_off = FreeCamOffsets();
	g_quick_zoom_active = false;
	ApplyForceRefreshToActiveCamLocked();
	snprintf(g_status_msg, sizeof(g_status_msg), "Offsets reset");
}

bool camera_tool_wants_mouse()
{
	return IsSpecMouseNumpadActive() || (g_enabled.load() && g_capture_input.load() && !camera_tool_is_yielding_to_spectator());
}

bool camera_tool_wants_keyboard()
{
	return g_enabled.load() && g_capture_input.load() && !camera_tool_is_yielding_to_spectator();
}

void camera_tool_on_mouse_wheel(int wheel_delta)
{
	g_pending_wheel.fetch_add(wheel_delta, std::memory_order_relaxed);
}

bool camera_tool_dump_cameras(char *out_path, size_t out_sz, int *out_count)
{
	CreateDirectoryA("REDELBE", nullptr);
	FILE *fp = fopen(kCamDumpPath, "wb");
	if (!fp)
		return false;

	ULONGLONG now_ms = GetTickCount64();
	int active_cnt = 0;
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		int best = PickBestCameraIndexLocked(now_ms);
		fprintf(fp, "# DOA6LR Camera Dump (UpdateRVA=0x%llx ok=%d | ViewRVA=0x%llx ok=%d)\n",
			(unsigned long long)g_hook_update_rva, g_hook_update_ok ? 1 : 0,
			(unsigned long long)g_hook_view_rva, g_hook_view_ok ? 1 : 0);
		for (int i = 0; i < kMaxCamRecords; i++)
		{
			const CameraRecord &r = g_cams[i];
			if (!r.ptr) continue;
			ULONGLONG age = (now_ms >= r.last_seen_ms) ? (now_ms - r.last_seen_ms) : 0;
			int role = GetCallerRoleLocked(r.caller_rva);
			char role_tag[16] = "";
			if (role != CAM_ROLE_AUTO)
				snprintf(role_tag, sizeof(role_tag), " [%s]", RoleLabel(role));
			active_cnt++;
			fprintf(fp, "\n[Cam %d]%s%s ptr=%p caller=0x%llx %s age=%llums hits=%llu rate=%u/s flags=0x%x\n",
				i,
				(i == best) ? " [AUTO-MAIN]" : "",
				role_tag,
				r.ptr, (unsigned long long)r.caller_rva,
				r.from_view_only ? "VIEW_ONLY" : "FULL_UPDATE",
				(unsigned long long)age, (unsigned long long)r.total_hits,
				r.hits_per_sec, r.flags);
			fprintf(fp, "  eye=(%.4f, %.4f, %.4f) at=(%.4f, %.4f, %.4f) up=(%.4f, %.4f, %.4f)\n",
				r.eye.x, r.eye.y, r.eye.z, r.at.x, r.at.y, r.at.z, r.up.x, r.up.y, r.up.z);
			fprintf(fp, "  fovY=%.2f deg (%.5f rad) aspect=%.4f near=%.4f far=%.4f roll=%.2f deg\n",
				r.fov_y * kRadToDeg, r.fov_y, r.aspect, r.near_clip, r.far_clip, r.roll * kRadToDeg);
		}
	}
	fclose(fp);
	if (out_path && out_sz > 0)
		snprintf(out_path, out_sz, "%s", kCamDumpPath);
	if (out_count)
		*out_count = active_cnt;
	return true;
}

void camera_tool_render_imgui()
{
	auto RenderSliderRow = [](const char *id, const char *label, float *val, float smin, float smax, const char *sl_fmt, const char *in_fmt, float hard_min, float hard_max, ImGuiSliderFlags flags, float def_val, bool *out_reset = nullptr) -> bool {
		bool mod = false;
		ImGui::PushID(id);
		ImGui::PushItemWidth(160.0f);
		if (ImGui::SliderFloat("##sl", val, smin, smax, sl_fmt, flags))
			mod = true;
		ImGui::PopItemWidth();
		ImGui::SameLine(0.0f, 5.0f);
		ImGui::PushItemWidth(68.0f);
		if (ImGui::InputFloat("##in", val, 0.0f, 0.0f, in_fmt, ImGuiInputTextFlags_AutoSelectAll))
		{
			if (isfinite(*val))
			{
				*val = clampf(*val, hard_min, hard_max);
				mod = true;
			}
		}
		ImGui::PopItemWidth();
		ImGui::SameLine(0.0f, 4.0f);
		if (ImGui::SmallButton("R"))
		{
			*val = def_val;
			mod = true;
			if (out_reset) *out_reset = true;
		}
		if (label && label[0])
		{
			ImGui::SameLine(0.0f, 8.0f);
			ImGui::TextUnformatted(label);
		}
		ImGui::PopID();
		return mod;
	};

	// ------------------------------------------------------------------------
	// 1. Menu / Select Screen Animation Pause
	// ------------------------------------------------------------------------
	if (ImGui::CollapsingHeader("Menu / Select Screen Animation Pause", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (!g_hook_anim_ok || !g_pp_model_display_mgr)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f),
				"ModelDisplay animation hook not available (check redelbe_log.txt).");
		}
		else
		{
			bool ap = g_anim_pause_enabled.load();
			if (ImGui::Checkbox("Pause Animation [Pause]", &ap))
				camera_tool_set_anim_paused(ap);

			int tgt = g_anim_pause_target.load();
			ImGui::TextUnformatted("Target:");
			ImGui::SameLine();
			if (ImGui::RadioButton("Both (Main/P1 + P2)", tgt == 0)) g_anim_pause_target.store(0);
			ImGui::SameLine();
			if (ImGui::RadioButton("P1 / Main", tgt == 1)) g_anim_pause_target.store(1);
			ImGui::SameLine();
			if (ImGui::RadioButton("P2 Only", tgt == 2)) g_anim_pause_target.store(2);

			ULONGLONG anow = GetTickCount64();
			std::lock_guard<std::mutex> lk(g_anim_mutex);
			for (int i = 0; i < 2; i++)
			{
				AnimPauseSlotState &st = g_anim_slots[i];
				bool active = (st.last_seen_ms != 0 && anow - st.last_seen_ms <= 2000);
				if (!active)
				{
					ImGui::TextDisabled("Slot %d (%s): inactive", i, i == 0 ? "Main/P1" : "P2");
					continue;
				}
				ImGui::PushID(i + 900);
				float max_f = std::max(st.observed_max_frame, st.cur_body_time);
				if (max_f < 60.0f) max_f = 60.0f;
				ImGui::Text("Slot %d (%s): act=0x%x | %.2f / %.0f (%.0f fps)",
					i, i == 0 ? "Main/P1" : "P2", st.action_id,
					st.cur_body_time, max_f, st.cur_body_fps);
				bool is_tgt = ap && (tgt == 0 || tgt == (i + 1));
				if (is_tgt && st.frozen_valid)
				{
					ImGui::PushItemWidth(160.0f);
					if (ImGui::SliderFloat("##pf", &st.frozen_body_time, 0.0f, max_f, "%.2f"))
						st.frozen_body_time = ClampMpFrame(st.frozen_body_time);
					ImGui::PopItemWidth();
					ImGui::SameLine(0.0f, 5.0f);
					ImGui::PushItemWidth(68.0f);
					if (ImGui::InputFloat("##pfin", &st.frozen_body_time, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_AutoSelectAll))
					{
						st.frozen_body_time = ClampMpFrame(st.frozen_body_time);
						if (st.frozen_body_time > st.observed_max_frame)
							st.observed_max_frame = st.frozen_body_time;
					}
					ImGui::PopItemWidth();
					ImGui::SameLine(0.0f, 4.0f);
					if (ImGui::SmallButton("R")) st.frozen_body_time = 0.0f;
					ImGui::SameLine();
					if (ImGui::SmallButton("-1f")) st.step_delta -= 1.0f;
					ImGui::SameLine();
					if (ImGui::SmallButton("+1f")) st.step_delta += 1.0f;
					ImGui::SameLine();
					if (ImGui::SmallButton("Re-Hold")) st.recapture_req = true;
				}
				ImGui::PopID();
			}
			ImGui::TextDisabled("Leaves eye blinking & physics running.");

			// Pose & Animation Change sub-section
			if (ImGui::TreeNodeEx("Pose & Animation Change", ImGuiTreeNodeFlags_DefaultOpen))
			{
				if (!g_md_motion_api_ok)
				{
					ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.35f, 1.0f),
						"ModelDisplay SetMotion / PlayTemp API not found (check redelbe_log.txt).");
				}
				else
				{
					bool s0_act = (g_anim_slots[0].last_seen_ms != 0 && anow - g_anim_slots[0].last_seen_ms <= 2000);
					bool s1_act = (g_anim_slots[1].last_seen_ms != 0 && anow - g_anim_slots[1].last_seen_ms <= 2000);
					if (tgt == 1) g_anim_ui_slot = 0;
					else if (tgt == 2) g_anim_ui_slot = 1;
					else if (s0_act && s1_act)
					{
						if (g_anim_apply_mode == 0) g_anim_ui_slot = 0;
						else if (g_anim_apply_mode == 1) g_anim_ui_slot = 1;
					}
					else if (s1_act && !s0_act) g_anim_ui_slot = 1;
					else if (s0_act && !s1_act) g_anim_ui_slot = 0;

					if (tgt == 0 && s0_act && s1_act)
					{
						ImGui::TextUnformatted("Apply to:");
						ImGui::SameLine();
						if (ImGui::RadioButton("P1/Main##ms", g_anim_apply_mode == 0)) { g_anim_apply_mode = 0; g_anim_ui_slot = 0; }
						ImGui::SameLine();
						if (ImGui::RadioButton("P2##ms", g_anim_apply_mode == 1)) { g_anim_apply_mode = 1; g_anim_ui_slot = 1; }
						ImGui::SameLine();
						if (ImGui::RadioButton("Both##ms", g_anim_apply_mode == 2)) { g_anim_apply_mode = 2; }
					}

					int apply_mask = 1; // bit0=Slot0(P1), bit1=Slot1(P2)
					if (tgt == 1) apply_mask = 1;
					else if (tgt == 2) apply_mask = 2;
					else if (s0_act && s1_act)
					{
						if (g_anim_apply_mode == 0) apply_mask = 1;
						else if (g_anim_apply_mode == 1) apply_mask = 2;
						else apply_mask = 3;
					}
					else if (s1_act) apply_mask = 2;

					auto QueueMotionCmdEx = [&](uint32_t hash, uint32_t param, bool is_temp, bool clear_temp, bool scan_only,
						bool set_body_ovr, bool set_face_ovr, bool clear_body_ovr, bool clear_face_ovr) {
						auto ApplySlot = [&](int si) {
							AnimPauseSlotState &dst = g_anim_slots[si];
							dst.cmd = AnimMotionCmd();
							dst.cmd.pending = true;
							dst.cmd.is_temp = is_temp;
							dst.cmd.clear_temp = clear_temp;
							dst.cmd.scan_only = scan_only;
							dst.cmd.set_body_ovr = set_body_ovr;
							dst.cmd.set_face_ovr = set_face_ovr;
							dst.cmd.clear_body_ovr = clear_body_ovr;
							dst.cmd.clear_face_ovr = clear_face_ovr;
							dst.cmd.hash = hash;
							dst.cmd.param = param;
							if (scan_only) dst.scan_req = true;
						};
						if (scan_only) ApplySlot(g_anim_ui_slot);
						else
						{
							if (apply_mask & 1) ApplySlot(0);
							if (apply_mask & 2) ApplySlot(1);
						}
						g_anim_cmd_pending.store(true, std::memory_order_relaxed);
					};
					auto QueueMotionCmd = [&](uint32_t hash, uint32_t param, bool is_temp, bool clear_temp, bool scan_only) {
						QueueMotionCmdEx(hash, param, is_temp, clear_temp, scan_only, false, false, false, false);
					};
					auto QueueComboCmd = [&](int combo_idx, bool restart_only) {
						auto ApplySlot = [&](int si) {
							AnimPauseSlotState &dst = g_anim_slots[si];
							dst.cmd = AnimMotionCmd();
							dst.cmd.pending = true;
							dst.cmd.start_combo = !restart_only;
							dst.cmd.restart_combo = restart_only;
							dst.cmd.combo_idx = combo_idx;
							dst.cmd.combo_step_mode = g_anim_combo_step_mode;
							dst.cmd.combo_loop = g_anim_combo_loop;
						};
						if (apply_mask & 1) ApplySlot(0);
						if (apply_mask & 2) ApplySlot(1);
						g_anim_cmd_pending.store(true, std::memory_order_relaxed);
					};
					bool can_ovr = (g_res_load_api_ok && g_hook_obj58_ok);
					auto QueueSmartPlay = [&](uint32_t hash, uint32_t sub, bool is_face, bool is_tmp_fallback) {
						if (can_ovr)
							QueueMotionCmdEx(hash, sub, false, false, false, !is_face, is_face, false, false);
						else
							QueueMotionCmd(hash, sub, is_tmp_fallback, false, false);
					};

					AnimPauseSlotState &st = g_anim_slots[g_anim_ui_slot];
					if (st.combo_active)
					{
						g_anim_combo_loop = st.combo_loop;
						g_anim_combo_step_mode = st.combo_step_mode;
					}
					bool ui_act = (st.last_seen_ms != 0 && anow - st.last_seen_ms <= 2000);
					auto ApplyAnimSpeed = [&](float new_spd) {
						new_spd = clampf(new_spd, 0.0f, 10.0f);
						for (int si = 0; si < 2; si++)
						{
							if (!(apply_mask & (1 << si))) continue;
							AnimPauseSlotState &d = g_anim_slots[si];
							d.anim_speed = new_spd;
							d.speed_accum_bt = d.cur_body_time;
							d.speed_last_ms = anow;
							d.speed_init = true;
							d.combo_accum_bt = d.cur_body_time;
							d.combo_last_ms = anow;
						}
						UpdateAnimOverrideActiveFlagLocked();
					};
					if (!g_motion_names_loaded)
						LoadMotionNamesLocked();

					// Compact 1-line status + quick clear controls
					if (can_ovr)
					{
						ImGui::TextDisabled("act=0x%08x", st.action_id);
						ImGui::SameLine(0.0f, 8.0f);
						ImGui::Text("B:0x%08x%s  F:0x%08x%s",
							st.ovr_body_seq, st.pend_body_seq ? "*" : "",
							st.ovr_face_seq, st.pend_face_seq ? "*" : "");
						ImGui::SameLine(0.0f, 8.0f);
						ImGui::BeginDisabled(st.ovr_body_seq == 0 && st.pend_body_seq == 0 && !st.combo_active);
						if (ImGui::SmallButton("Clr B"))
							QueueMotionCmdEx(0, 0, false, false, false, false, false, true, false);
						ImGui::EndDisabled();
						ImGui::SameLine(0.0f, 3.0f);
						ImGui::BeginDisabled(st.ovr_face_seq == 0 && st.pend_face_seq == 0);
						if (ImGui::SmallButton("Clr F"))
							QueueMotionCmdEx(0, 0, false, false, false, false, false, false, true);
						ImGui::EndDisabled();
						ImGui::SameLine(0.0f, 3.0f);
						ImGui::BeginDisabled(!st.has_orig_action && st.ovr_body_seq == 0 && st.ovr_face_seq == 0 && st.pend_body_seq == 0 && st.pend_face_seq == 0 && !st.combo_active);
						if (ImGui::SmallButton("Orig"))
						{
							uint32_t oh = st.has_orig_action ? st.orig_action_id : 0;
							uint32_t os = st.has_orig_action ? st.orig_sub_id : 0;
							QueueMotionCmdEx(oh, os, false, false, false, false, false, true, true);
						}
						ImGui::EndDisabled();
					}
					else
					{
						ImGui::TextDisabled("act=0x%08x id=%d tmp=0x%08x | Loaded:%u Menu:%u Lib:%u",
							st.action_id, st.action_num, st.temp_id,
							st.loaded_motion_count, st.kodb_motion_count, (unsigned)g_motion_library.size());
					}

					bool pm_live_now = IsPhotoModeActive();
					if (pm_live_now || g_pm_trace_count > 0)
					{
						if (ImGui::TreeNodeEx("Photo Mode Face / Expression Control & Trace", pm_live_now ? ImGuiTreeNodeFlags_DefaultOpen : 0))
						{
							ImGui::TextColored(pm_live_now ? ImVec4(0.40f, 0.92f, 0.56f, 1.0f) : ImVec4(0.75f, 0.75f, 0.75f, 1.0f),
								pm_live_now ? "PHOTO MODE ACTIVE" : "Photo Mode idle (showing last trace)");
							ImGui::SameLine(0.0f, 10.0f);
							if (ImGui::RadioButton("P1##pmp", g_pm_player_sel == 0)) g_pm_player_sel = 0;
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("P2##pmp", g_pm_player_sel == 1)) g_pm_player_sel = 1;
							ImGui::SameLine(0.0f, 8.0f);
							bool lf = g_pm_trace_log_file.load();
							if (ImGui::Checkbox("Log File##pmlf", &lf)) g_pm_trace_log_file.store(lf);

							int cur_p = g_pm_player_sel;
							int cur_idx_live = (pm_live_now && g_pm_get_cur_ok && g_fn_pm_get_cur_action)
								? g_fn_pm_get_cur_action((uint8_t)cur_p) : g_pm_last_cur[cur_p];
							ImGui::TextDisabled("P%d last ActionID=%d | obj58_cur=%d | hook=%d get=%d",
								cur_p + 1, g_pm_last_aid[cur_p], cur_idx_live, g_hook_pm_set_ok ? 1 : 0, g_pm_get_cur_ok ? 1 : 0);

							if (g_hook_pm_set_ok && g_orig_pm_set_action)
							{
								ImGui::BeginDisabled(!pm_live_now);
								ImGui::TextUnformatted("ActionID:");
								ImGui::SameLine(0.0f, 4.0f);
								ImGui::PushItemWidth(90.0f);
								ImGui::InputInt("##pmaid", &g_pm_manual_aid, 1, 10);
								ImGui::PopItemWidth();
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::SmallButton("Set##pms"))
									g_orig_pm_set_action(g_pm_manual_aid, (uint8_t)cur_p);
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::SmallButton("Step -1##pmd"))
								{
									g_pm_step_mode_aid = (g_pm_manual_aid > 0) ? (g_pm_manual_aid - 1) : 0;
									g_pm_manual_aid = g_pm_step_mode_aid;
									g_orig_pm_set_action(g_pm_manual_aid, (uint8_t)cur_p);
								}
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::SmallButton("Step +1##pmu"))
								{
									g_pm_manual_aid++;
									g_orig_pm_set_action(g_pm_manual_aid, (uint8_t)cur_p);
								}
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::SmallButton("Reset(0)##pmr"))
								{
									g_pm_manual_aid = 0;
									g_orig_pm_set_action(0, (uint8_t)cur_p);
								}
								ImGui::EndDisabled();
							}

							if (g_pm_trace_count > 0)
							{
								ImGui::TextUnformatted("Recent Photo Mode switches:");
								int show = (g_pm_trace_count < 8) ? g_pm_trace_count : 8;
								int start = (g_pm_trace_count < kPmTraceMax) ? 0 : g_pm_trace_head;
								for (int i = g_pm_trace_count - show; i < g_pm_trace_count; i++)
								{
									const PmTraceEvent &ev = g_pm_trace[(start + i) % kPmTraceMax];
									ImGui::TextDisabled("  P%u aid=%5d cur=%3d 0x%08x %s",
										(unsigned)(ev.player + 1), ev.action_id, ev.cur_idx, ev.oid, ev.name);
								}
								if (ImGui::SmallButton("Clear Trace##pmct"))
								{
									g_pm_trace_count = 0;
									g_pm_trace_head = 0;
								}
								ImGui::SameLine(0.0f, 6.0f);
								if (ImGui::SmallButton("Dump Diag##pmdg"))
									DumpAnimDiagToFileLocked(g_anim_ui_slot);
							}
							ImGui::TreePop();
						}
					}

					if (!ui_act)
					{
						ImGui::TextDisabled("Open Main Menu, Character Select, or Photo Mode to browse poses & combos.");
					}
					else
					{
						bool is_lib = (g_anim_filter_mode == 3);
						ImGui::TextUnformatted("Source:");
						ImGui::SameLine(0.0f, 4.0f);
						if (ImGui::RadioButton("Library##src", is_lib)) g_anim_filter_mode = 3;
						ImGui::SameLine(0.0f, 6.0f);
						if (ImGui::RadioButton("Slot##src", !is_lib)) g_anim_filter_mode = 1;
						if (!is_lib)
						{
							ImGui::SameLine(0.0f, 10.0f);
							if (ImGui::RadioButton("Loaded##mf", g_anim_filter_mode == 1)) g_anim_filter_mode = 1;
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("Menu##mf", g_anim_filter_mode == 2)) g_anim_filter_mode = 2;
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("All##mf", g_anim_filter_mode == 0)) g_anim_filter_mode = 0;
						}

						bool is_tmp_mode = (g_anim_play_mode == 1);
						if (is_lib)
						{
							const char *cur_ch = (g_anim_char_idx == 0 || g_anim_char_idx > (int)g_motion_chars.size())
								? "ALL" : g_motion_chars[g_anim_char_idx - 1].c_str();
							ImGui::TextUnformatted("Char:");
							ImGui::SameLine(0.0f, 4.0f);
							ImGui::PushItemWidth(62.0f);
							if (ImGui::BeginCombo("##mchar", cur_ch))
							{
								if (ImGui::IsWindowAppearing())
									ImGui::SetKeyboardFocusHere();
								ImGui::PushItemWidth(-24.0f);
								bool char_enter = ImGui::InputTextWithHint("##mcharf", "Type char...", g_anim_char_filter, sizeof(g_anim_char_filter),
									ImGuiInputTextFlags_EnterReturnsTrue);
								ImGui::PopItemWidth();
								ImGui::SameLine(0.0f, 2.0f);
								if (ImGui::SmallButton("x##mcfclr"))
									g_anim_char_filter[0] = '\0';

								std::string ch_needle = g_anim_char_filter;
								for (char &c : ch_needle) c = (char)tolower((unsigned char)c);
								auto PickChar = [&](int new_idx) {
									g_anim_char_idx = new_idx;
									g_anim_lib_sel = -1;
									g_anim_combo_sel = -1;
									g_anim_combo_step_mode = 0;
									g_anim_char_filter[0] = '\0';
									g_anim_lib_cache_valid = false;
									g_anim_combo_cache_valid = false;
								};
								int first_match_idx = -1;
								bool show_all = ch_needle.empty() || (std::string("all").find(ch_needle) != std::string::npos);
								if (show_all)
								{
									first_match_idx = 0;
									if (ImGui::Selectable("ALL", g_anim_char_idx == 0))
										PickChar(0);
								}
								for (size_t ci = 0; ci < g_motion_chars.size(); ci++)
								{
									std::string clow = g_motion_chars[ci];
									for (char &c : clow) c = (char)tolower((unsigned char)c);
									if (!ch_needle.empty() && clow.find(ch_needle) == std::string::npos)
										continue;
									if (first_match_idx < 0)
										first_match_idx = (int)ci + 1;
									bool csel = ((int)ci + 1 == g_anim_char_idx);
									if (ImGui::Selectable(g_motion_chars[ci].c_str(), csel))
										PickChar((int)ci + 1);
									if (csel) ImGui::SetItemDefaultFocus();
								}
								if (char_enter && first_match_idx >= 0)
								{
									PickChar(first_match_idx);
									ImGui::CloseCurrentPopup();
								}
								ImGui::EndCombo();
							}
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("Open and type to filter characters (Enter selects first match).");
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 6.0f);
							ImGui::TextUnformatted("Cat:");
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("Poses##mc", g_anim_cat_filter == 0)) { g_anim_cat_filter = 0; g_anim_lib_sel = -1; }
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("Combos##mc", g_anim_cat_filter == 4)) { g_anim_cat_filter = 4; }
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("Face##mc", g_anim_cat_filter == 1)) { g_anim_cat_filter = 1; g_anim_lib_sel = -1; }
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("Moves##mc", g_anim_cat_filter == 2)) { g_anim_cat_filter = 2; g_anim_lib_sel = -1; }
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::RadioButton("All##mc", g_anim_cat_filter == 3)) { g_anim_cat_filter = 3; g_anim_lib_sel = -1; }

							if (g_anim_cat_filter == 4)
							{
								// ---- Photo Mode Curated Combos ----
								if (!g_move_combos_loaded)
								{
									ImGui::TextDisabled("No combos loaded. Run: python tools/motion_tracer.py pm export");
								}
								else if (!can_ovr)
								{
									ImGui::TextDisabled("Combo playback requires on-demand override hooks (obj58/api).");
								}
								else
								{
									ImGui::TextUnformatted("Group:");
									ImGui::SameLine(0.0f, 4.0f);
									ImGui::PushItemWidth(86.0f);
									if (ImGui::BeginCombo("##cgroup", kComboGroups[g_anim_combo_group]))
									{
										for (int gi = 0; gi < kComboGroupCount; gi++)
										{
											bool gsel = (gi == g_anim_combo_group);
											if (ImGui::Selectable(kComboGroups[gi], gsel))
											{
												g_anim_combo_group = gi;
												g_anim_combo_sel = -1;
												g_anim_combo_step_mode = 0;
											}
											if (gsel) ImGui::SetItemDefaultFocus();
										}
										ImGui::EndCombo();
									}
									ImGui::PopItemWidth();
									ImGui::SameLine(0.0f, 6.0f);
									ImGui::TextUnformatted("Find:");
									ImGui::SameLine(0.0f, 4.0f);
									ImGui::PushItemWidth(160.0f);
									if (ImGui::InputText("##cfind", g_anim_search_buf, sizeof(g_anim_search_buf)))
									{
										g_anim_combo_sel = -1;
										g_anim_combo_step_mode = 0;
									}
									ImGui::PopItemWidth();

									if (!g_anim_combo_cache_valid || g_anim_combo_cache_char != g_anim_char_idx ||
										g_anim_combo_cache_group != g_anim_combo_group || g_anim_combo_cache_search != g_anim_search_buf)
									{
										g_anim_combo_cache_valid = true;
										g_anim_combo_cache_char = g_anim_char_idx;
										g_anim_combo_cache_group = g_anim_combo_group;
										g_anim_combo_cache_search = g_anim_search_buf;
										std::string needle = g_anim_search_buf;
										for (char &ch : needle) ch = (char)tolower((unsigned char)ch);
										const std::string *want_char = (g_anim_char_idx > 0 && g_anim_char_idx <= (int)g_motion_chars.size())
											? &g_motion_chars[g_anim_char_idx - 1] : nullptr;
										const char *want_grp = (g_anim_combo_group > 0) ? kComboGroups[g_anim_combo_group] : nullptr;
										g_anim_combo_filtered.clear();
										for (size_t i = 0; i < g_move_combos.size(); i++)
										{
											const MoveCombo &mc = g_move_combos[i];
											if (want_char && mc.char_code != *want_char) continue;
											if (want_grp && mc.cat_name != want_grp) continue;
											if (!needle.empty() && mc.search_low.find(needle) == std::string::npos) continue;
											g_anim_combo_filtered.push_back((int)i);
										}
									}

									const std::vector<int> &cf = g_anim_combo_filtered;
									int cur_pos = -1;
									if (g_anim_combo_sel >= 0)
									{
										for (size_t k = 0; k < cf.size(); k++)
										{
											if (cf[k] == g_anim_combo_sel) { cur_pos = (int)k; break; }
										}
									}
									auto SelectAndPlayCombo = [&](int cidx) {
										g_anim_combo_sel = cidx;
										g_anim_combo_step_mode = 0;
										const MoveCombo &mc = g_move_combos[cidx];
										snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", mc.steps[0].hash);
										QueueComboCmd(cidx, false);
									};

									if (ImGui::ArrowButton("##cbmp", ImGuiDir_Left) && !cf.empty())
									{
										int next_pos = (cur_pos <= 0) ? ((int)cf.size() - 1) : (cur_pos - 1);
										SelectAndPlayCombo(cf[next_pos]);
									}
									ImGui::SameLine(0.0f, 4.0f);
									char cprev[192];
									if (g_anim_combo_sel >= 0 && g_anim_combo_sel < (int)g_move_combos.size())
									{
										const MoveCombo &mc = g_move_combos[g_anim_combo_sel];
										if (g_anim_char_idx == 0)
											snprintf(cprev, sizeof(cprev), "%s [%s] %s (%us, %uf)",
												mc.char_code.c_str(), mc.cat_name.c_str(), mc.cmd.c_str(),
												(unsigned)mc.steps.size(), (unsigned)mc.total_frames);
										else
											snprintf(cprev, sizeof(cprev), "[%s] %s (%us, %uf) %s",
												mc.cat_name.c_str(), mc.cmd.c_str(),
												(unsigned)mc.steps.size(), (unsigned)mc.total_frames, mc.ac_name.c_str());
									}
									else
									{
										snprintf(cprev, sizeof(cprev), "(%u combos)", (unsigned)cf.size());
									}
									ImGui::PushItemWidth(285.0f);
									if (ImGui::BeginCombo("##cbcombo", cprev))
									{
										ImGuiListClipper clipper;
										clipper.Begin((int)cf.size());
										while (clipper.Step())
										{
											for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
											{
												int cidx = cf[row];
												const MoveCombo &mc = g_move_combos[cidx];
												char item[224];
												snprintf(item, sizeof(item), "%s [%s] %s  (%us, %uf)  %s",
													mc.char_code.c_str(), mc.cat_name.c_str(), mc.cmd.c_str(),
													(unsigned)mc.steps.size(), (unsigned)mc.total_frames, mc.ac_name.c_str());
												bool sel = (cidx == g_anim_combo_sel);
												if (ImGui::Selectable(item, sel))
													SelectAndPlayCombo(cidx);
												if (sel) ImGui::SetItemDefaultFocus();
											}
										}
										ImGui::EndCombo();
									}
									ImGui::PopItemWidth();
									ImGui::SameLine(0.0f, 4.0f);
									if (ImGui::ArrowButton("##cbmn", ImGuiDir_Right) && !cf.empty())
									{
										int next_pos = (cur_pos < 0 || cur_pos + 1 >= (int)cf.size()) ? 0 : (cur_pos + 1);
										SelectAndPlayCombo(cf[next_pos]);
									}
									ImGui::SameLine(0.0f, 4.0f);
									if (ImGui::Button("R##cbrst"))
									{
										g_anim_combo_sel = -1;
										g_anim_combo_step_mode = 0;
										if (can_ovr)
											QueueMotionCmdEx(0, 0, false, false, false, false, false, true, false);
									}
									if (ImGui::IsItemHovered())
										ImGui::SetTooltip("Reset combo selection and restore default pose.");

									// Photo Mode playback strip: Step / Restart / Speed / Loop
									if (g_anim_combo_sel >= 0 && g_anim_combo_sel < (int)g_move_combos.size())
									{
										const MoveCombo &mc = g_move_combos[g_anim_combo_sel];
										int nsteps = (int)mc.steps.size();
										auto ApplyStepMode = [&](int sm) {
											g_anim_combo_step_mode = sm;
											bool active_here = (st.combo_active && st.combo_idx == g_anim_combo_sel);
											if (apply_mask & 1) g_anim_slots[0].combo_step_mode = sm;
											if (apply_mask & 2) g_anim_slots[1].combo_step_mode = sm;
											QueueComboCmd(g_anim_combo_sel, active_here);
										};
										ImGui::TextUnformatted("Step:");
										ImGui::SameLine(0.0f, 4.0f);
										if (nsteps <= 6)
										{
											bool is_all = (g_anim_combo_step_mode == 0);
											if (is_all) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.56f, 0.78f, 1.0f));
											if (ImGui::SmallButton("All##cs")) ApplyStepMode(0);
											if (is_all) ImGui::PopStyleColor();
											for (int si = 0; si < nsteps; si++)
											{
												ImGui::SameLine(0.0f, 3.0f);
												bool is_st = (g_anim_combo_step_mode == si + 1);
												char sbuf[16];
												snprintf(sbuf, sizeof(sbuf), "%d##cs%d", si + 1, si + 1);
												if (is_st) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.56f, 0.78f, 1.0f));
												if (ImGui::SmallButton(sbuf)) ApplyStepMode(si + 1);
												if (is_st) ImGui::PopStyleColor();
											}
										}
										else
										{
											char sprev[24];
											if (g_anim_combo_step_mode == 0) snprintf(sprev, sizeof(sprev), "All (%d)", nsteps);
											else snprintf(sprev, sizeof(sprev), "Step %d/%d", g_anim_combo_step_mode, nsteps);
											ImGui::PushItemWidth(86.0f);
											if (ImGui::BeginCombo("##cscombo", sprev))
											{
												if (ImGui::Selectable("All", g_anim_combo_step_mode == 0)) ApplyStepMode(0);
												for (int si = 0; si < nsteps; si++)
												{
													char sbuf[24];
													snprintf(sbuf, sizeof(sbuf), "Step %d (%uf)", si + 1, (unsigned)mc.steps[si].frames);
													if (ImGui::Selectable(sbuf, g_anim_combo_step_mode == si + 1)) ApplyStepMode(si + 1);
												}
												ImGui::EndCombo();
											}
											ImGui::PopItemWidth();
										}

										ImGui::SameLine(0.0f, 8.0f);
										if (ImGui::SmallButton("Restart##cbr"))
										{
											bool active_here = (st.combo_active && st.combo_idx == g_anim_combo_sel);
											QueueComboCmd(g_anim_combo_sel, active_here);
										}
										ImGui::SameLine(0.0f, 8.0f);
										if (ImGui::Checkbox("Loop##cbl", &g_anim_combo_loop))
										{
											for (int si = 0; si < 2; si++)
											{
												if (!(apply_mask & (1 << si))) continue;
												g_anim_slots[si].combo_loop = g_anim_combo_loop;
												if (g_anim_combo_loop) g_anim_slots[si].combo_hold_end = false;
											}
										}

										if (st.combo_active && st.combo_idx == g_anim_combo_sel &&
											st.combo_step >= 0 && st.combo_step < (int)st.combo_steps_names.size())
										{
											uint16_t sf = st.combo_steps_frames[st.combo_step];
											ImGui::TextDisabled("s%d/%d: %s (%.0f/%uf)%s",
												st.combo_step + 1, (int)st.combo_steps_names.size(),
												st.combo_steps_names[st.combo_step].c_str(),
												st.cur_body_time, (unsigned)sf,
												st.combo_wait_load ? " [load]" : (st.combo_hold_end ? " [end]" : ""));
										}
										else
										{
											ImGui::TextDisabled("%u combos | %s", (unsigned)cf.size(), mc.ac_name.c_str());
										}
									}
									else
									{
										ImGui::TextDisabled("%u Photo Mode combos | Select one to play & preload steps.", (unsigned)cf.size());
									}
								}
							}
							else
							{
								// ---- Library Poses / Face / Moves / All ----
								ImGui::TextUnformatted("Find:");
								ImGui::SameLine(0.0f, 4.0f);
								ImGui::PushItemWidth(170.0f);
								if (ImGui::InputText("##mfind", g_anim_search_buf, sizeof(g_anim_search_buf)))
									g_anim_lib_sel = -1;
								ImGui::PopItemWidth();
								ImGui::SameLine(0.0f, 8.0f);
								if (ImGui::Checkbox("Unique##muniq", &g_anim_unique_only))
									g_anim_lib_sel = -1;

								if (!g_anim_lib_cache_valid || g_anim_lib_cache_char != g_anim_char_idx ||
									g_anim_lib_cache_cat != g_anim_cat_filter || g_anim_lib_cache_uniq != g_anim_unique_only ||
									g_anim_lib_cache_search != g_anim_search_buf)
								{
									g_anim_lib_cache_valid = true;
									g_anim_lib_cache_char = g_anim_char_idx;
									g_anim_lib_cache_cat = g_anim_cat_filter;
									g_anim_lib_cache_uniq = g_anim_unique_only;
									g_anim_lib_cache_search = g_anim_search_buf;
									std::string needle = g_anim_search_buf;
									for (char &ch : needle) ch = (char)tolower((unsigned char)ch);
									const std::string *want_char = (g_anim_char_idx > 0 && g_anim_char_idx <= (int)g_motion_chars.size())
										? &g_motion_chars[g_anim_char_idx - 1] : nullptr;
									g_anim_lib_filtered.clear();
									g_anim_lib_total_match = 0;
									for (size_t i = 0; i < g_motion_library.size(); i++)
									{
										const LibraryMotion &lm = g_motion_library[i];
										if (want_char && lm.char_code != *want_char)
											continue;
										if (g_anim_unique_only && lm.is_dup_g1a)
											continue;
										if (g_anim_cat_filter < 3 && lm.cat != g_anim_cat_filter)
											continue;
										if (!needle.empty())
										{
											char id_buf[16];
											snprintf(id_buf, sizeof(id_buf), "%d", lm.action_id);
											if (lm.name_low.find(needle) == std::string::npos &&
												strstr(lm.hash_hex, needle.c_str()) == nullptr &&
												strcmp(id_buf, needle.c_str()) != 0)
												continue;
										}
										g_anim_lib_total_match++;
										g_anim_lib_filtered.push_back((int)i);
									}
								}
								const std::vector<int> &lib_filtered = g_anim_lib_filtered;
								size_t total_match = g_anim_lib_total_match;
								int cur_pos = -1;
								if (g_anim_lib_sel >= 0)
								{
									for (size_t k = 0; k < lib_filtered.size(); k++)
									{
										if (lib_filtered[k] == g_anim_lib_sel) { cur_pos = (int)k; break; }
									}
								}

								auto FormatLibItem = [](char *buf, size_t bsz, const LibraryMotion &lm) {
									const char *tag = lm.is_chrsel1 ? " [Select 1]" : (lm.is_chrsel2 ? " [Select 2]" : "");
									snprintf(buf, bsz, "[%c id=%d] %s%s (0x%08x)",
										lm.kind, lm.action_id, lm.name.c_str(), tag, lm.hash);
								};

								if (ImGui::ArrowButton("##lmp", ImGuiDir_Left) && !lib_filtered.empty())
								{
									int next_pos = (cur_pos <= 0) ? ((int)lib_filtered.size() - 1) : (cur_pos - 1);
									int idx = lib_filtered[next_pos];
									g_anim_lib_sel = idx;
									const LibraryMotion &lm = g_motion_library[idx];
									snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", lm.hash);
									QueueSmartPlay(lm.hash, 0, lm.cat == 1, is_tmp_mode);
								}
								ImGui::SameLine(0.0f, 4.0f);
								char preview[176];
								if (g_anim_lib_sel >= 0 && g_anim_lib_sel < (int)g_motion_library.size())
								{
									FormatLibItem(preview, sizeof(preview), g_motion_library[g_anim_lib_sel]);
								}
								else
								{
									const char *cat_n = (g_anim_cat_filter == 0) ? "poses" : (g_anim_cat_filter == 1 ? "face" : (g_anim_cat_filter == 2 ? "moves" : "motions"));
									snprintf(preview, sizeof(preview), "(%u %s%s)", (unsigned)total_match, g_anim_unique_only ? "unique " : "", cat_n);
								}
								ImGui::PushItemWidth(285.0f);
								if (ImGui::BeginCombo("##lmcombo", preview))
								{
									ImGuiListClipper clipper;
									clipper.Begin((int)lib_filtered.size());
									while (clipper.Step())
									{
										for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
										{
											int idx = lib_filtered[row];
											const LibraryMotion &lm = g_motion_library[idx];
											char item[208];
											FormatLibItem(item, sizeof(item), lm);
											bool sel = (idx == g_anim_lib_sel);
											if (ImGui::Selectable(item, sel))
											{
												g_anim_lib_sel = idx;
												snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", lm.hash);
												QueueSmartPlay(lm.hash, 0, lm.cat == 1, is_tmp_mode);
											}
											if (sel) ImGui::SetItemDefaultFocus();
										}
									}
									ImGui::EndCombo();
								}
								ImGui::PopItemWidth();
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::ArrowButton("##lmn", ImGuiDir_Right) && !lib_filtered.empty())
								{
									int next_pos = (cur_pos < 0 || cur_pos + 1 >= (int)lib_filtered.size()) ? 0 : (cur_pos + 1);
									int idx = lib_filtered[next_pos];
									g_anim_lib_sel = idx;
									const LibraryMotion &lm = g_motion_library[idx];
									snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", lm.hash);
									QueueSmartPlay(lm.hash, 0, lm.cat == 1, is_tmp_mode);
								}
								ImGui::SameLine(0.0f, 4.0f);
								if (ImGui::Button("R##lmrst"))
								{
									g_anim_lib_sel = -1;
									if (can_ovr)
									{
										bool clr_b = (g_anim_cat_filter != 1);
										bool clr_f = (g_anim_cat_filter == 1 || g_anim_cat_filter == 3);
										QueueMotionCmdEx(0, 0, false, false, false, false, false, clr_b, clr_f);
									}
									else
									{
										uint32_t oh = st.has_orig_action ? st.orig_action_id : 0;
										uint32_t os = st.has_orig_action ? st.orig_sub_id : 0;
										QueueMotionCmd(oh, os, false, false, false);
									}
								}
								if (ImGui::IsItemHovered())
									ImGui::SetTooltip("Reset selection and restore default animation for this category.");
								if (g_motion_db_loaded)
									ImGui::TextDisabled("%u matches | %s", (unsigned)total_match,
										g_anim_cat_filter == 0 ? "07000/07001 Select poses pinned first" :
										(g_anim_cat_filter == 1 ? "Independent Face/Gaze layer" : "Body/Face decoupled override"));
								else
									ImGui::TextDisabled("%u matches | Run tools/motion_tracer.py db export for Pose/Face/Move tags.", (unsigned)total_match);
							}
						}
						else
						{
							g_anim_slot_filtered.clear();
							g_anim_slot_filtered.reserve(st.motions.size());
							std::vector<int> &filtered = g_anim_slot_filtered;
							int cur_pos = -1;
							for (size_t i = 0; i < st.motions.size(); i++)
							{
								const MotionEntry &e = st.motions[i];
								if (g_anim_filter_mode == 1 && !e.in_slot_tree && !e.in_obj58) continue;
								if (g_anim_filter_mode == 2 && !e.in_kodb) continue;
								if ((int)i == st.selected_motion_idx)
									cur_pos = (int)filtered.size();
								filtered.push_back((int)i);
							}

							auto EntryIsFace = [](const MotionEntry &e) {
								if (e.kind == 'F') return true;
								return (e.label.find("_FACIAL_") != std::string::npos || e.label.find("_facial_") != std::string::npos);
							};

							if (ImGui::ArrowButton("##mp", ImGuiDir_Left) && !filtered.empty())
							{
								int next_pos = (cur_pos <= 0) ? ((int)filtered.size() - 1) : (cur_pos - 1);
								int idx = filtered[next_pos];
								st.selected_motion_idx = idx;
								const MotionEntry &e = st.motions[idx];
								snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", e.hash);
								QueueSmartPlay(e.hash, e.sub, EntryIsFace(e), is_tmp_mode);
							}
							ImGui::SameLine(0.0f, 4.0f);

							char preview[160];
							if (st.selected_motion_idx >= 0 && st.selected_motion_idx < (int)st.motions.size())
							{
								const MotionEntry &e = st.motions[st.selected_motion_idx];
								snprintf(preview, sizeof(preview), "0x%08x [%s%s%s %c id=%d] %s",
									e.hash, e.in_slot_tree ? "L" : "-", e.in_obj58 ? "O" : "-", e.in_kodb ? "T" : "-",
									e.kind, e.action_id, e.label.c_str());
							}
							else
							{
								snprintf(preview, sizeof(preview), "(%u motions)", (unsigned)filtered.size());
							}

							ImGui::PushItemWidth(285.0f);
							if (ImGui::BeginCombo("##mcombo", preview))
							{
								ImGuiListClipper clipper;
								clipper.Begin((int)filtered.size());
								while (clipper.Step())
								{
									for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
									{
										int idx = filtered[row];
										const MotionEntry &e = st.motions[idx];
										char item[192];
										snprintf(item, sizeof(item), "0x%08x [%s%s%s %c id=%d]%s%s%s",
											e.hash, e.in_slot_tree ? "L" : "-", e.in_obj58 ? "O" : "-", e.in_kodb ? "T" : "-",
											e.kind, e.action_id,
											e.label.empty() ? "" : " ", e.label.c_str(),
											(e.row_key != 0 && e.label.empty()) ? " (menu)" : "");
										bool sel = (idx == st.selected_motion_idx);
										if (ImGui::Selectable(item, sel))
										{
											st.selected_motion_idx = idx;
											snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", e.hash);
											QueueSmartPlay(e.hash, e.sub, EntryIsFace(e), is_tmp_mode);
										}
										if (sel) ImGui::SetItemDefaultFocus();
									}
								}
								ImGui::EndCombo();
							}
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::ArrowButton("##mn", ImGuiDir_Right) && !filtered.empty())
							{
								int next_pos = (cur_pos < 0 || cur_pos + 1 >= (int)filtered.size()) ? 0 : (cur_pos + 1);
								int idx = filtered[next_pos];
								st.selected_motion_idx = idx;
								const MotionEntry &e = st.motions[idx];
								snprintf(g_anim_hash_buf, sizeof(g_anim_hash_buf), "0x%08x", e.hash);
								QueueSmartPlay(e.hash, e.sub, EntryIsFace(e), is_tmp_mode);
							}
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::Button("R##mrst"))
							{
								st.selected_motion_idx = -1;
								if (can_ovr)
									QueueMotionCmdEx(0, 0, false, false, false, false, false, true, true);
								else if (st.temp_id != 0)
									QueueMotionCmd(0, 0, false, true, false);
								else if (st.has_orig_action)
									QueueMotionCmd(st.orig_action_id, st.orig_sub_id, false, false, false);
							}
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("Reset selection and restore default animation.");
							ImGui::TextDisabled("Loaded:%u (obj58:%u)  Menu:%u  Lib:%u  Combos:%u",
								st.loaded_motion_count, st.obj58_count, st.kodb_motion_count,
								(unsigned)g_motion_library.size(), (unsigned)g_move_combos.size());
						}

						// Unified Speed Control (shared & synced across all categories and Source: Slot)
						{
							float cur_spd = st.anim_speed;
							ImGui::TextUnformatted("Speed:");
							const char *spd_lbls[4] = { "0.25x", "0.5x", "1x", "2x" };
							for (int sp = 0; sp < 4; sp++)
							{
								ImGui::SameLine(0.0f, 3.0f);
								bool active_spd = (fabsf(cur_spd - kComboSpeeds[sp]) < 0.001f);
								if (active_spd) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.56f, 0.78f, 1.0f));
								char sb[24];
								snprintf(sb, sizeof(sb), "%s##usp%d", spd_lbls[sp], sp);
								if (ImGui::SmallButton(sb))
									ApplyAnimSpeed(kComboSpeeds[sp]);
								if (active_spd) ImGui::PopStyleColor();
							}
							ImGui::SameLine(0.0f, 6.0f);
							float sl_spd = cur_spd;
							ImGui::PushItemWidth(86.0f);
							if (ImGui::SliderFloat("##uspsl", &sl_spd, 0.0f, 4.0f, "%.2fx"))
								ApplyAnimSpeed(sl_spd);
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 4.0f);
							float in_spd = cur_spd;
							ImGui::PushItemWidth(54.0f);
							if (ImGui::InputFloat("##uspin", &in_spd, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_AutoSelectAll))
								ApplyAnimSpeed(in_spd);
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 4.0f);
							if (ImGui::SmallButton("R##uspr"))
								ApplyAnimSpeed(1.0f);
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("Reset speed to 1.00x (type 0.00 to 10.00).");
						}

						if (!can_ovr)
						{
							ImGui::TextUnformatted("Mode:");
							ImGui::SameLine();
							if (ImGui::RadioButton("Loop##pm", g_anim_play_mode == 0)) g_anim_play_mode = 0;
							ImGui::SameLine();
							if (ImGui::RadioButton("Override##pm", g_anim_play_mode == 1)) g_anim_play_mode = 1;
							ImGui::SameLine();
							ImGui::BeginDisabled(st.temp_id == 0);
							if (ImGui::SmallButton("Clr Ovr"))
								QueueMotionCmd(0, 0, false, true, false);
							ImGui::EndDisabled();
							ImGui::SameLine();
							ImGui::BeginDisabled(!st.has_orig_action);
							if (ImGui::SmallButton("Orig"))
								QueueMotionCmd(st.orig_action_id, st.orig_sub_id, false, false, false);
							ImGui::EndDisabled();
						}

						if (g_anim_motion_status[0])
							ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.98f, 1.0f), "%s", g_anim_motion_status);

						// Fold manual hash / slot scan tools into Advanced
						if (ImGui::TreeNode("Advanced (Manual Hash / Slot Scan)"))
						{
							ImGui::TextUnformatted("Hash:");
							ImGui::SameLine(0.0f, 4.0f);
							ImGui::PushItemWidth(100.0f);
							ImGui::InputText("##mh", g_anim_hash_buf, sizeof(g_anim_hash_buf));
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 6.0f);
							ImGui::TextUnformatted("Sub:");
							ImGui::SameLine(0.0f, 4.0f);
							ImGui::PushItemWidth(76.0f);
							ImGui::InputText("##ms", g_anim_sub_buf, sizeof(g_anim_sub_buf));
							ImGui::PopItemWidth();
							ImGui::SameLine(0.0f, 5.0f);
							if (can_ovr)
							{
								uint32_t mh_preview = (uint32_t)strtoul(g_anim_hash_buf, nullptr, 16);
								char mh_kind = (mh_preview != 0) ? LookupMotionKindLocked(mh_preview) : '?';
								ImGui::BeginDisabled(mh_preview == 0 || mh_kind == 'F');
								if (ImGui::SmallButton("Play Body"))
								{
									uint32_t ms = (uint32_t)strtoul(g_anim_sub_buf, nullptr, 16);
									QueueMotionCmdEx(mh_preview, ms, false, false, false, true, false, false, false);
								}
								ImGui::EndDisabled();
								if (mh_kind == 'F' && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
									ImGui::SetTooltip("Face motion cannot play on Body.");
								ImGui::SameLine(0.0f, 4.0f);
								ImGui::BeginDisabled(mh_preview == 0 || mh_kind == 'B');
								if (ImGui::SmallButton("Play Face"))
								{
									uint32_t ms = (uint32_t)strtoul(g_anim_sub_buf, nullptr, 16);
									QueueMotionCmdEx(mh_preview, ms, false, false, false, false, true, false, false);
								}
								ImGui::EndDisabled();
								if (mh_kind == 'B' && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
									ImGui::SetTooltip("Body motion cannot play on Face (prevents 0x2ddfb13 crash).");
							}
							else if (ImGui::SmallButton("Play"))
							{
								uint32_t mh = (uint32_t)strtoul(g_anim_hash_buf, nullptr, 16);
								uint32_t ms = (uint32_t)strtoul(g_anim_sub_buf, nullptr, 16);
								if (mh != 0)
									QueueMotionCmd(mh, ms, is_tmp_mode, false, false);
							}
							if (ImGui::SmallButton("Scan / Reload DB"))
							{
								g_motion_names_loaded = false;
								QueueMotionCmd(0, 0, false, false, true);
							}
							ImGui::SameLine(0.0f, 6.0f);
							if (ImGui::SmallButton("Dump"))
								DumpMotionsToFileLocked(g_anim_ui_slot);
							ImGui::SameLine(0.0f, 6.0f);
							if (ImGui::SmallButton("Dump Diag"))
								DumpAnimDiagToFileLocked(g_anim_ui_slot);

							ImGui::SeparatorText("Discovery / Step Helper");
							bool dp = g_anim_diag_probe.load();
							if (ImGui::Checkbox("Probe 0x3012670", &dp)) g_anim_diag_probe.store(dp);
							ImGui::SameLine(0.0f, 8.0f);
							bool fbe = g_anim_force_body_eval.load();
							if (ImGui::Checkbox("Force Swap Eval Hash (0x3012670)", &fbe)) g_anim_force_body_eval.store(fbe);
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("Per-slot r9d override at 0x3012670 (uses current slot's Body override OID).");
							ImGui::TextDisabled("Obj58 hits: B=%u(0x%08x) F=%u(0x%08x)",
								g_anim_diag_body_hits.load(), g_anim_diag_body_last_ret.load(),
								g_anim_diag_face_hits.load(), g_anim_diag_face_last_ret.load());
							ImGui::TextDisabled("Eval 0x3012670: calls=%u hash=0x%08x ret=%d t=%.3f",
								g_anim_diag_eval_calls.load(), g_anim_diag_eval_hash.load(),
								g_anim_diag_eval_ret.load(), g_anim_diag_eval_time.load());
							ImGui::TextDisabled("  h78: 0x%08x -> 0x%08x | child_vt=0x%08x type=0x%08x",
								g_anim_diag_eval_prev78.load(), g_anim_diag_eval_post78.load(),
								g_anim_diag_last_child_type.load(), g_anim_diag_last_type_id.load());
							ImGui::TextDisabled("Load: rdy=%d dur=%.2fs fl=0x%08x g1a=0x%08x",
								g_anim_diag_last_seq_ready.load(), g_anim_diag_last_seq_dur.load(),
								g_anim_diag_last_robj_flags.load(), g_anim_diag_last_g1a.load());
							ImGui::TextDisabled("Build: p=%d dbS=%d dbM=%d tbl=%d deps=%d bank=0x%08x",
								g_anim_diag_last_build_path.load(), g_anim_diag_last_db_s_ok.load(),
								g_anim_diag_last_db_m_ok.load(), g_anim_diag_last_tbl_ok.load(),
								g_anim_diag_last_deps_ret.load(), g_anim_diag_last_bank_oid.load());
							ImGui::TextDisabled("id=%d sub=0x%x tmp=0x%08x | Loaded:%u obj58:%u Menu:%u Lib:%u Combos:%u",
								st.action_num, st.sub_id, st.temp_id, st.loaded_motion_count, st.obj58_count,
								st.kodb_motion_count, (unsigned)g_motion_library.size(), (unsigned)g_move_combos.size());
							ImGui::TextDisabled("[L]=res_mgr  [O]=obj_58  [T]=Menu | obj58:%d eval:%d pm:%d api:%d bld:%d",
								g_hook_obj58_ok ? 1 : 0, g_hook_body_eval_ok ? 1 : 0,
								g_hook_pm_set_ok ? 1 : 0, g_res_load_api_ok ? 1 : 0,
								g_res_build_api_ok ? 1 : 0);
							ImGui::TreePop();
						}
					}
				}
				ImGui::TreePop();
			}
		}
	}

	ImGui::Spacing();

	// ------------------------------------------------------------------------
	// 2. Spectator / Photo Mode Camera Extender
	// ------------------------------------------------------------------------
	if (ImGui::CollapsingHeader("Spectator / Photo Mode Camera Extender", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (!g_hook_watch_update_ok)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f),
				"WatchCamera hook not found (check redelbe_log.txt).");
		}
		else
		{
			ULONGLONG snow = GetTickCount64();
			bool spec_act = camera_tool_is_spectator_active();
			ULONGLONG pm_last = g_watch_pm_active_ms.load();
			bool pm_act = (pm_last != 0 && snow >= pm_last && (snow - pm_last <= 600));
			ULONGLONG bf_last = g_battle_floor_last_ms.load();
			bool bf_act = (bf_last != 0 && snow >= bf_last && (snow - bf_last <= 600));
			int wmode = g_watch_last_mode.load();
			bool stage_on = g_watch_stage_free.load();
			const char *mode_lbl = stage_on ? "Stage Free Fly" : ((wmode == 0) ? "Free" : (wmode == 1 ? "Target P1" : (wmode == 2 ? "Target P2" : "Other")));

			if (spec_act)
			{
				ImGui::TextColored(ImVec4(0.40f, 0.92f, 0.56f, 1.0f),
					"SPECTATOR ACTIVE  |  %s | paused=%u | fov=%.1f (d=%.1f) | zoom=%.1f | roll=%.1f%s",
					mode_lbl, (unsigned)g_watch_last_paused.load(),
					g_watch_last_fov_deg.load(), g_watch_last_dfov_deg.load(),
					g_watch_last_zoom_off.load(), g_watch_last_roll_deg.load(),
					g_spec_auto_yield.load() ? "  [Yielded]" : "");
			}
			else if (pm_act)
			{
				ImGui::TextColored(ImVec4(0.42f, 0.80f, 0.98f, 1.0f),
					"PHOTO MODE ACTIVE  |  %s",
					g_spec_extend_photomode.load() ? "Extended" : "Left untouched");
			}
			else
			{
				ImGui::TextDisabled("Inactive (enter THEATER -> SPECTATOR or Photo Mode)");
			}
			if (bf_act)
				ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.0f), "Battle/Replay floor & water clamp bypassed");

			ImGui::SeparatorText("Core Modes");
			if (ImGui::BeginTable("##spec_core", 2, ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool se = g_spec_ext_enabled.load();
				if (ImGui::Checkbox("Enable Extender (Off by default)", &se))
				{
					g_spec_ext_enabled.store(se);
					if (!se)
					{
						g_watch_stage_free.store(false);
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_stage_cam_init = false;
						g_stage_has_orig = false;
						g_watch_roll_lock = false;
						g_watch_cmd_mask = 0;
						g_watch_has_deltas = false;
					}
				}
				ImGui::SameLine();
				ImGui::TextColored(se ? ImVec4(0.40f, 0.92f, 0.56f, 1.0f) : ImVec4(0.65f, 0.68f, 0.75f, 1.0f), se ? "[ON]" : "[OFF]");
				ImGui::TableSetColumnIndex(1);
				bool ay = g_spec_auto_yield.load();
				if (ImGui::Checkbox("Auto-yield FreeCam", &ay)) g_spec_auto_yield.store(ay);

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool epm = g_spec_extend_photomode.load();
				if (ImGui::Checkbox("Also extend Photo Mode", &epm)) g_spec_extend_photomode.store(epm);
				ImGui::TableSetColumnIndex(1);
				bool ovn = g_override_near_clip.load();
				if (ImGui::Checkbox("Override Near Clip", &ovn)) g_override_near_clip.store(ovn);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Overrides KTGL::Camera+0x140 (near_clip) in FreeCam, Spectator, Photo Mode, and Battle.\nPrevents close-up slicing when zoomed very close.");

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool smn = g_spec_mouse_numpad.load();
				if (ImGui::Checkbox("Mouse+Numpad Control", &smn)) g_spec_mouse_numpad.store(smn);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("LMB drag: Orbit Yaw/Pitch | RMB/MMB drag: Pan X/Y | Wheel: Zoom\nNumpad: 8/2 Zoom, 4/6 Pan X, 9/7 Pan Y, 1/3 Roll, / * Yaw, -/+ FOV, 5/0 Reset\nShift=3x speed, Alt=0.25x speed (respects Invert Y).");
				ImGui::TableSetColumnIndex(1);
				ImGui::Checkbox("Invert Y", &g_invert_y);
				ImGui::EndTable();
			}

			if (g_override_near_clip.load())
			{
				bool dummy_r = false;
				RenderSliderRow("near_clip", "Near Clip (+0x140)", &g_near_clip_value, 0.001f, 2.0f, "%.4f", "%.4f", 0.0001f, 100.0f, ImGuiSliderFlags_Logarithmic, 0.05f, &dummy_r);
			}

			ImGui::BeginDisabled(!g_spec_ext_enabled.load());
			ImGui::SeparatorText("Unlocks & Collisions");
			if (ImGui::BeginTable("##spec_unlocks", 2, ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool uz = g_spec_unlock_zoom.load();
				if (ImGui::Checkbox("Unlock Zoom / Distance", &uz)) g_spec_unlock_zoom.store(uz);
				ImGui::TableSetColumnIndex(1);
				bool up = g_spec_unlock_pan.load();
				if (ImGui::Checkbox("Unlock Pan Bounds", &up)) g_spec_unlock_pan.store(up);

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool upi = g_spec_unlock_pitch.load();
				if (ImGui::Checkbox("Unlock Pitch", &upi)) g_spec_unlock_pitch.store(upi);
				ImGui::TableSetColumnIndex(1);
				bool ufo = g_spec_unlock_fov.load();
				if (ImGui::Checkbox("Unlock FOV", &ufo)) g_spec_unlock_fov.store(ufo);

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool uf = g_spec_unlock_floor.load();
				if (ImGui::Checkbox("No Floor Clamp (Spec+Photo)", &uf)) g_spec_unlock_floor.store(uf);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Bypasses WatchCamera floor (0x3A1C460), target floor (0x3A1BB90),\nand Photo Mode floor (0x3A1BD00).");
				ImGui::TableSetColumnIndex(1);
				bool uw = g_spec_unlock_walls.load();
				if (ImGui::Checkbox("No Fighter Body Collision", &uw)) g_spec_unlock_walls.store(uw);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Bypasses fighter-bone sphere push-out (0x3A1CE30 & 0x3A17C70 directly,\nplus 0x3A1B990 / 0x3A1B800). Note: no stage-wall raycast exists in WatchCamera.");

				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				bool ubf = g_spec_unlock_battle_floor.load();
				if (ImGui::Checkbox("No Floor/Water (Battle)", &ubf)) g_spec_unlock_battle_floor.store(ubf);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Bypasses stage floor & water raycast (0x3975EB0) at the 3 BattleCamMgr\nsites (0x3977E5C, 0x39D2FD8, 0x3A5C3A1) outside Spectator mode.");
				ImGui::EndTable();
			}

			// Live Pose Controls (all WatchCamera + near-clip parameters)
			if (ImGui::TreeNodeEx("Live Camera Controls (Sliders)", ImGuiTreeNodeFlags_DefaultOpen))
			{
				bool can_ctrl = spec_act || (pm_act && g_spec_extend_photomode.load());
				ImGui::BeginDisabled(!can_ctrl);

				ImGui::TextUnformatted("Mode:");
				ImGui::SameLine();
				if (ImGui::RadioButton("Free##wm", !stage_on && wmode == 0))
				{
					g_watch_stage_free.store(false);
					g_invert_y = true;
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_stage_cam_init = false;
					g_stage_has_orig = false;
					g_watch_cmd_mode = 0; g_watch_cmd_mask |= WCMD_MODE;
				}
				ImGui::SameLine();
				if (ImGui::RadioButton("P1##wm", !stage_on && wmode == 1))
				{
					g_watch_stage_free.store(false);
					g_invert_y = true;
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_stage_cam_init = false;
					g_stage_has_orig = false;
					g_watch_cmd_mode = 1; g_watch_cmd_mask |= WCMD_MODE;
				}
				ImGui::SameLine();
				if (ImGui::RadioButton("P2##wm", !stage_on && wmode == 2))
				{
					g_watch_stage_free.store(false);
					g_invert_y = true;
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_stage_cam_init = false;
					g_stage_has_orig = false;
					g_watch_cmd_mode = 2; g_watch_cmd_mask |= WCMD_MODE;
				}
				ImGui::SameLine();
				if (ImGui::RadioButton("Stage##wm", stage_on))
				{
					g_watch_stage_free.store(true);
					g_invert_y = false;
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_stage_cam_init = false;
					g_stage_has_orig = false;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Detaches camera from both fighters to explore the entire stage freely.\nUse Mouse+Numpad (LMB look, RMB pan, Wheel/8/2 fly, 4/6 strafe, 9/7 up/down).");
				ImGui::SameLine();
				if (ImGui::SmallButton("Reset Pose"))
				{
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_watch_roll_lock = false;
					g_watch_roll_lock_rad = 0.0f;
					if (stage_on)
					{
						g_stage_reset_req = true;
					}
					else
					{
						g_watch_cmd_pan_x = 0.0f; g_watch_cmd_pan_y = 0.0f;
						g_watch_cmd_yaw_deg = 0.0f; g_watch_cmd_pitch_deg = 0.0f;
						g_watch_cmd_zoom_off = 0.0f; g_watch_cmd_dfov_deg = 0.0f;
						g_watch_cmd_roll_deg = 0.0f;
						g_watch_cmd_mask |= (WCMD_PAN_X | WCMD_PAN_Y | WCMD_YAW | WCMD_PITCH | WCMD_ZOOM | WCMD_DFOV | WCMD_ROLL);
					}
				}

				if (!stage_on)
				{
					uint8_t ta0 = g_watch_last_target_a0.load();
					ImGui::TextUnformatted("Target:");
					ImGui::SameLine();
					if (ImGui::RadioButton("P1##ta0", ta0 == 0))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_watch_cmd_target_a0 = 0; g_watch_cmd_mask |= WCMD_TARGET_A0;
					}
					ImGui::SameLine();
					if (ImGui::RadioButton("P2##ta0", ta0 == 1))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_watch_cmd_target_a0 = 1; g_watch_cmd_mask |= WCMD_TARGET_A0;
					}
					ImGui::SameLine();
					if (ImGui::RadioButton("Both##ta0", ta0 == 0xFF))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_watch_cmd_target_a0 = 0xFF; g_watch_cmd_mask |= WCMD_TARGET_A0;
					}
					ImGui::SameLine(0.0f, 10.0f);
				}
				bool wpaused = (g_watch_last_paused.load() != 0);
				if (ImGui::Checkbox("Freeze Cam (+0xB1)", &wpaused))
				{
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					g_watch_cmd_paused = wpaused ? 1 : 0; g_watch_cmd_mask |= WCMD_PAUSED;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Sets WatchCamera+0xB1 to freeze native controller/camera updates.");

				auto WatchPoseSlider = [&](const char *id, const char *label, float cur_val, float smin, float smax, const char *fmt, float hmin, float hmax, uint32_t bit, float &dst_cmd, float def_val = 0.0f) {
					float v = cur_val;
					if (RenderSliderRow(id, label, &v, smin, smax, fmt, "%.2f", hmin, hmax, 0, def_val) && isfinite(v))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						dst_cmd = v;
						g_watch_cmd_mask |= bit;
					}
				};

				if (stage_on)
				{
					std::lock_guard<std::mutex> lk(g_watch_mutex);
					float dy = g_stage_has_orig ? g_stage_orig_yaw_deg   : 180.0f;
					float dp = g_stage_has_orig ? g_stage_orig_pitch_deg : 0.0f;
					float dr = g_stage_has_orig ? g_stage_orig_roll_deg  : 0.0f;
					float df = g_stage_has_orig ? g_stage_orig_fov_deg   : 40.0f;
					Vec3  de = g_stage_has_orig ? g_stage_orig_eye       : Vec3{ 0.0f, 120.0f, 400.0f };
					RenderSliderRow("st_yaw",   "Stage Yaw",                 &g_stage_yaw_deg,   -180.0f, 180.0f,  "%.1f", "%.2f", -3600.0f,   3600.0f,   0, dy);
					RenderSliderRow("st_pitch", "Stage Pitch",               &g_stage_pitch_deg, -89.5f,  89.5f,   "%.1f", "%.2f", -89.5f,     89.5f,     0, dp);
					RenderSliderRow("st_roll",  "Roll / Tilt (+0x44/+0x6C)", &g_stage_roll_deg,  -180.0f, 180.0f,  "%.1f", "%.2f", -360.0f,    360.0f,    0, dr);
					RenderSliderRow("st_fov",   "Stage FOV (+0x40)",         &g_stage_fov_deg,   2.0f,    120.0f,  "%.1f", "%.2f", 1.0f,       160.0f,    0, df);
					RenderSliderRow("st_x",     "Stage Pos X",               &g_stage_eye.x,     -3000.0f,3000.0f, "%.1f", "%.2f", -100000.0f, 100000.0f, 0, de.x);
					RenderSliderRow("st_y",     "Stage Pos Y",               &g_stage_eye.y,     -500.0f, 1500.0f, "%.1f", "%.2f", -100000.0f, 100000.0f, 0, de.y);
					RenderSliderRow("st_z",     "Stage Pos Z",               &g_stage_eye.z,     -3000.0f,3000.0f, "%.1f", "%.2f", -100000.0f, 100000.0f, 0, de.z);
				}
				else
				{
					float z_smin = g_spec_unlock_zoom.load() ? clampf(g_spec_zoom_off_min, -5000.0f, -10.0f) : -200.0f;
					float z_smax = g_spec_unlock_zoom.load() ? clampf(g_spec_zoom_off_max, 10.0f, 5000.0f) : 300.0f;
					float p_smin = g_spec_unlock_pitch.load() ? clampf(g_spec_pitch_min_deg, -89.9f, -5.0f) : -60.0f;
					float p_smax = g_spec_unlock_pitch.load() ? clampf(g_spec_pitch_max_deg, 5.0f, 89.9f) : 60.0f;
					float f_smin = g_spec_unlock_fov.load() ? clampf(g_spec_fov_delta_min_deg, -170.0f, -5.0f) : -30.0f;
					float f_smax = g_spec_unlock_fov.load() ? clampf(g_spec_fov_delta_max_deg, 5.0f, 170.0f) : 30.0f;
					float pan_s = g_spec_unlock_pan.load() ? clampf(g_spec_pan_bound_limit.load(), 100.0f, 2000.0f) : 100.0f;
					float cur_fov = g_watch_last_fov_deg.load();
					float cur_dfov = g_watch_last_dfov_deg.load();
					float base_fov_est = clampf(cur_fov - cur_dfov, 5.0f, 120.0f);

					WatchPoseSlider("wc_yaw",   "Yaw Offset (+0x5C)",        g_watch_last_yaw_deg.load(),   -180.0f, 180.0f, "%.1f", -3600.0f,   3600.0f,   WCMD_YAW,     g_watch_cmd_yaw_deg);
					WatchPoseSlider("wc_pitch", "Pitch Offset (+0x60)",      g_watch_last_pitch_deg.load(), p_smin,  p_smax, "%.1f", -180.0f,    180.0f,    WCMD_PITCH,   g_watch_cmd_pitch_deg);

					float rv = g_watch_last_roll_deg.load();
					bool r_rst = false;
					if (RenderSliderRow("wc_roll", "Roll / Tilt (+0x44/+0x6C)", &rv, -180.0f, 180.0f, "%.1f", "%.2f", -360.0f, 360.0f, 0, 0.0f, &r_rst) && isfinite(rv))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_watch_roll_lock = !r_rst;
						g_watch_roll_lock_rad = r_rst ? 0.0f : (rv * kDegToRad);
						g_watch_cmd_roll_deg = r_rst ? 0.0f : rv;
						g_watch_cmd_mask |= WCMD_ROLL;
					}

					WatchPoseSlider("wc_zoom",  "Zoom Offset (+0x64)",       g_watch_last_zoom_off.load(),  z_smin,  z_smax, "%.1f", -100000.0f, 100000.0f, WCMD_ZOOM,    g_watch_cmd_zoom_off);
					WatchPoseSlider("wc_px",    "Pan X (+0x54)",             g_watch_last_pan_x.load(),     -pan_s,  pan_s,  "%.1f", -100000.0f, 100000.0f, WCMD_PAN_X,   g_watch_cmd_pan_x);
					WatchPoseSlider("wc_py",    "Pan Y (+0x58)",             g_watch_last_pan_y.load(),     -pan_s,  pan_s,  "%.1f", -100000.0f, 100000.0f, WCMD_PAN_Y,   g_watch_cmd_pan_y);
					WatchPoseSlider("wc_dfov",  "FOV Delta (+0x68)",         cur_dfov,                      f_smin,  f_smax, "%.1f", -179.0f,    179.0f,    WCMD_DFOV,    g_watch_cmd_dfov_deg);
					WatchPoseSlider("wc_afov",  "Live FOV (+0x40)",          cur_fov,                       2.0f,    120.0f, "%.1f", 0.5f,       175.0f,    WCMD_ABS_FOV, g_watch_cmd_abs_fov_deg, base_fov_est);
					WatchPoseSlider("wc_blend", "Stick Blend (+0x70)",       g_watch_last_blend.load(),     0.0f,    1.0f,   "%.3f", 0.0f,       1.0f,      WCMD_BLEND,   g_watch_cmd_blend, 0.0f);

					float lv = (float)g_watch_last_level94.load();
					if (RenderSliderRow("wc_lvl94", "Level / Step (+0x94)", &lv, 0.0f, 10.0f, "%.0f", "%.0f", 0.0f, 10.0f, 0, 10.0f) && isfinite(lv))
					{
						std::lock_guard<std::mutex> lk(g_watch_mutex);
						g_watch_cmd_level94 = (int)(lv + 0.5f);
						g_watch_cmd_mask |= WCMD_LEVEL94;
					}
				}

				bool nc_rst = false;
				if (RenderSliderRow("wc_near", "Near Clip (+0x140)", &g_near_clip_value, 0.001f, 2.0f, "%.4f", "%.4f", 0.0001f, 100.0f, ImGuiSliderFlags_Logarithmic, 0.05f, &nc_rst))
					g_override_near_clip.store(!nc_rst);

				ImGui::TextDisabled("Eye (%.1f, %.1f, %.1f)  |  Target (%.1f, %.1f, %.1f)",
					g_watch_last_eye_x.load(), g_watch_last_eye_y.load(), g_watch_last_eye_z.load(),
					g_watch_last_at_x.load(), g_watch_last_at_y.load(), g_watch_last_at_z.load());

				ImGui::EndDisabled();
				if (g_spec_mouse_numpad.load())
					ImGui::TextDisabled("Mouse+Numpad: LMB orbit | RMB/MMB pan | Wheel zoom | 8/2 zoom 4/6 panX 9/7 panY 1/3 roll /* yaw -/+ FOV 5/0 reset");
				if (!can_ctrl)
					ImGui::TextDisabled("Enter Spectator (or extended Photo Mode) to move live.");
				ImGui::TreePop();
			}

			if (ImGui::TreeNode("Settings, Limits & Native Tuning"))
			{
				std::lock_guard<std::mutex> lk(g_watch_mutex);
				if (!g_watch_has_orig)
				{
					ImGui::TextDisabled("Enter Spectator / Photo Mode once to snapshot native tuning.");
				}
				else
				{
					struct TuningField { const char *group; size_t off; const char *name; };
					static const TuningField kFields[] = {
						{ "Pan",   0x00, "Pan/Move Speed"   },
						{ "Pan",   0x04, "Pan Margin"       },
						{ "Pan",   0x08, "Free Pan Limit"   },
						{ "Floor", 0x0C, "Cam Floor Start"  },
						{ "Floor", 0x10, "Cam Floor End"    },
						{ "Floor", 0x14, "Cam Floor Near"   },
						{ "Floor", 0x18, "Cam Floor Far"    },
						{ "Floor", 0x1C, "Cam Floor Bias"   },
						{ "Floor", 0x20, "Tgt Floor Start"  },
						{ "Floor", 0x24, "Tgt Floor End"    },
						{ "Floor", 0x28, "Tgt Floor Near"   },
						{ "Floor", 0x2C, "Tgt Floor Far"    },
						{ "Zoom",  0x30, "Zoom Speed"       },
						{ "Zoom",  0x34, "Zoom Offset Min"  },
						{ "Zoom",  0x38, "Zoom Offset Max"  },
						{ "Zoom",  0x3C, "Distance Min"     },
						{ "Zoom",  0x40, "Distance Max"     },
						{ "Zoom",  0x44, "Target-Lock Dist" },
						{ "Angle", 0x48, "Orbit Speed"      },
						{ "Angle", 0x4C, "Pitch Min (deg)"  },
						{ "Angle", 0x50, "Pitch Max (deg)"  },
						{ "FOV",   0x54, "FOV Step"         },
						{ "FOV",   0x58, "FOV Delta Min"    },
						{ "FOV",   0x5C, "FOV Delta Max"    },
						{ "FOV",   0x60, "FOV Min (deg)"    },
						{ "Angle", 0x64, "Roll Smoothing"   },
						{ "Col",   0x68, "Body Col Scale"   },
						{ "Col",   0x6C, "Body Col Min Rad" },
						{ "Stick", 0x70, "Stick Deadzone"   },
						{ "Stick", 0x74, "Stick Curve Max"  },
					};
					auto SetByOffset = [&](size_t off, float v, bool is_reset) {
						size_t idx = off / 4;
						float orig = g_watch_orig_tuning[idx];
						switch (off)
						{
							case 0x00: g_spec_move_speed_mult = is_reset ? 1.0f : (fabsf(orig) > 1e-6f ? clampf(v / orig, 0.01f, 50.0f) : 1.0f); break;
							case 0x04: g_spec_pan_margin = v; if (!is_reset) g_spec_unlock_pan.store(true); break;
							case 0x08: g_spec_pan_bound_limit.store(v < 0.0f ? 0.0f : v); if (!is_reset) g_spec_unlock_pan.store(true); break;
							case 0x30: g_spec_zoom_speed_mult = is_reset ? 1.0f : (fabsf(orig) > 1e-6f ? clampf(v / orig, 0.01f, 50.0f) : 1.0f); break;
							case 0x34: g_spec_zoom_off_min = v; if (!is_reset) g_spec_unlock_zoom.store(true); break;
							case 0x38: g_spec_zoom_off_max = v; if (!is_reset) g_spec_unlock_zoom.store(true); break;
							case 0x3C: g_spec_dist_min = (v < 0.001f ? 0.001f : v); if (!is_reset) g_spec_unlock_zoom.store(true); break;
							case 0x40: g_spec_dist_max = (v < 1.0f ? 1.0f : v); if (!is_reset) g_spec_unlock_zoom.store(true); break;
							case 0x44: g_spec_locked_dist_mult = is_reset ? 1.0f : (fabsf(orig) > 1e-6f ? clampf(v / orig, 0.05f, 20.0f) : 1.0f); break;
							case 0x48: g_spec_orbit_speed_mult = is_reset ? 1.0f : (fabsf(orig) > 1e-6f ? clampf(v / orig, 0.01f, 50.0f) : 1.0f); break;
							case 0x4C: g_spec_pitch_min_deg = v; if (!is_reset) g_spec_unlock_pitch.store(true); break;
							case 0x50: g_spec_pitch_max_deg = v; if (!is_reset) g_spec_unlock_pitch.store(true); break;
							case 0x54: g_spec_fov_speed_mult = is_reset ? 1.0f : (fabsf(orig) > 1e-6f ? clampf(v / orig, 0.01f, 50.0f) : 1.0f); break;
							case 0x58: g_spec_fov_delta_min_deg = v; if (!is_reset) g_spec_unlock_fov.store(true); break;
							case 0x5C: g_spec_fov_delta_max_deg = v; if (!is_reset) g_spec_unlock_fov.store(true); break;
							case 0x60: g_spec_fov_min_deg = (v < 0.1f ? 0.1f : v); if (!is_reset) g_spec_unlock_fov.store(true); break;
							case 0x64:
								if (is_reset) { g_spec_override_roll_smooth = false; g_spec_roll_smooth = orig; }
								else { g_spec_override_roll_smooth = true; g_spec_roll_smooth = clampf(v, 0.01f, 1.0f); }
								break;
							default:
								if (is_reset) { g_watch_extra_override[idx] = false; g_watch_extra_val[idx] = orig; }
								else { g_watch_extra_override[idx] = true; g_watch_extra_val[idx] = v; }
								break;
						}
					};

					ImGui::TextDisabled("All 30 native WatchCamera tuning parameters (no duplicates). Values apply live.");
					if (ImGui::BeginTable("##watch_tuning_all", 6, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit))
					{
						ImGui::TableSetupColumn("Group",   ImGuiTableColumnFlags_WidthFixed, 42.0f);
						ImGui::TableSetupColumn("Off",     ImGuiTableColumnFlags_WidthFixed, 36.0f);
						ImGui::TableSetupColumn("Parameter", ImGuiTableColumnFlags_WidthStretch);
						ImGui::TableSetupColumn("Vanilla", ImGuiTableColumnFlags_WidthFixed, 58.0f);
						ImGui::TableSetupColumn("Value",   ImGuiTableColumnFlags_WidthFixed, 86.0f);
						ImGui::TableSetupColumn("##rst",   ImGuiTableColumnFlags_WidthFixed, 24.0f);
						ImGui::TableHeadersRow();

						for (const auto &f : kFields)
						{
							size_t i = f.off / 4;
							float orig = g_watch_orig_tuning[i];
							float cur = g_watch_cur_tuning[i];
							ImGui::TableNextRow();
							ImGui::PushID((int)f.off + 2000);
							ImGui::TableSetColumnIndex(0); ImGui::TextDisabled("%s", f.group);
							ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("+%02X", (unsigned)f.off);
							ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(f.name);
							ImGui::TableSetColumnIndex(3); ImGui::TextDisabled("%.3f", orig);
							ImGui::TableSetColumnIndex(4);
							ImGui::PushItemWidth(-FLT_MIN);
							if (ImGui::InputFloat("##tv", &cur, 0.0f, 0.0f, "%.4f", ImGuiInputTextFlags_AutoSelectAll))
							{
								if (isfinite(cur))
									SetByOffset(f.off, cur, false);
							}
							ImGui::PopItemWidth();
							ImGui::TableSetColumnIndex(5);
							if (ImGui::SmallButton("R"))
								SetByOffset(f.off, orig, true);
							ImGui::PopID();
						}
						ImGui::EndTable();
					}

					ImGui::Spacing();
					if (ImGui::SmallButton("Unlocked Defaults"))
					{
						g_spec_zoom_off_min = -999.0f; g_spec_zoom_off_max = 999.0f;
						g_spec_dist_min = 0.05f; g_spec_dist_max = 999.0f;
						g_spec_pan_bound_limit.store(9999.0f); g_spec_pan_margin = 0.0f;
						g_spec_pitch_min_deg = -89.5f; g_spec_pitch_max_deg = 89.5f;
						g_spec_fov_delta_min_deg = -120.0f; g_spec_fov_delta_max_deg = 120.0f;
						g_spec_fov_min_deg = 2.0f;
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("Vanilla Defaults"))
					{
						g_spec_move_speed_mult = 1.0f; g_spec_zoom_speed_mult = 1.0f;
						g_spec_orbit_speed_mult = 1.0f; g_spec_fov_speed_mult = 1.0f;
						g_spec_locked_dist_mult = 1.0f;
						g_spec_override_roll_smooth = false;
						g_spec_zoom_off_min = -200.0f; g_spec_zoom_off_max = 300.0f;
						g_spec_dist_min = 160.0f; g_spec_dist_max = 900.0f;
						g_spec_pan_bound_limit.store(100.0f); g_spec_pan_margin = 5.0f;
						g_spec_pitch_min_deg = -60.0f; g_spec_pitch_max_deg = 60.0f;
						g_spec_fov_delta_min_deg = -30.0f; g_spec_fov_delta_max_deg = 0.0f;
						g_spec_fov_min_deg = 10.0f;
						memset(g_watch_extra_override, 0, sizeof(g_watch_extra_override));
					}
				}
				ImGui::TreePop();
			}

			ImGui::Spacing();
			if (ImGui::SmallButton("Save Settings"))
			{
				std::lock_guard<std::mutex> lk(g_cam_mutex);
				SaveSettingsLocked();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Reset Spectator Defaults"))
			{
				g_spec_move_speed_mult = 1.0f; g_spec_zoom_speed_mult = 1.0f;
				g_spec_orbit_speed_mult = 1.0f; g_spec_fov_speed_mult = 1.0f;
				g_spec_locked_dist_mult = 1.0f;
				g_spec_override_roll_smooth = false; g_spec_roll_smooth = 0.25f;
				g_spec_zoom_off_min = -999.0f; g_spec_zoom_off_max = 999.0f;
				g_spec_dist_min = 0.05f; g_spec_dist_max = 999.0f;
				g_spec_pan_bound_limit.store(9999.0f); g_spec_pan_margin = 0.0f;
				g_spec_pitch_min_deg = -89.5f; g_spec_pitch_max_deg = 89.5f;
				g_spec_fov_delta_min_deg = -120.0f; g_spec_fov_delta_max_deg = 120.0f;
				g_spec_fov_min_deg = 2.0f;
				g_spec_unlock_zoom.store(true); g_spec_unlock_pan.store(true);
				g_spec_unlock_walls.store(true); g_spec_unlock_floor.store(true);
				g_spec_unlock_battle_floor.store(false);
				g_spec_unlock_pitch.store(true); g_spec_unlock_fov.store(true);
				g_override_near_clip.store(false); g_near_clip_value = 0.05f;
				std::lock_guard<std::mutex> lk(g_watch_mutex);
				memset(g_watch_extra_override, 0, sizeof(g_watch_extra_override));
				RestoreWatchTuningLocked();
			}
			ImGui::EndDisabled();
			ImGui::TextDisabled("Hooks: fl=%d tgt=%d pm=%d wF=%d wL=%d b28=%d b20=%d bnd=%d btl=%d(%d)",
				g_hook_watch_floor_ok ? 1 : 0, g_hook_watch_target_floor_ok ? 1 : 0,
				g_hook_watch_pm_floor_ok ? 1 : 0,
				g_hook_watch_wall_free_ok ? 1 : 0, g_hook_watch_wall_locked_ok ? 1 : 0,
				g_hook_body_sphere_28_ok ? 1 : 0, g_hook_body_sphere_20_ok ? 1 : 0,
				g_hook_watch_bounds_ok ? 1 : 0,
				g_hook_battle_floor_ok ? 1 : 0, g_battle_floor_ret_count);
			ImGui::TextDisabled("Hits: wF=%u wL=%u b28=%u b20=%u fl=%u pm=%u",
				g_hit_wfree.load(std::memory_order_relaxed), g_hit_wlock.load(std::memory_order_relaxed),
				g_hit_bs28.load(std::memory_order_relaxed), g_hit_bs20.load(std::memory_order_relaxed),
				g_hit_wfloor.load(std::memory_order_relaxed), g_hit_pmfloor.load(std::memory_order_relaxed));
		}
	}

	ImGui::Spacing();

	// ------------------------------------------------------------------------
	// 3. Select Screen FreeCam
	// ------------------------------------------------------------------------
	if (!ImGui::CollapsingHeader("Select Screen FreeCam", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	if (!g_hook_update_ok && !g_hook_view_ok)
	{
		ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f),
			"Camera hooks not found (check redelbe_log.txt).");
		return;
	}

	ULONGLONG now_ms = GetTickCount64();
	int active_count = 0;
	int auto_idx = -1;
	CameraRecord cam_snap[kMaxCamRecords];
	{
		std::lock_guard<std::mutex> lk(g_cam_mutex);
		auto_idx = PickBestCameraIndexLocked(now_ms);
		for (int i = 0; i < kMaxCamRecords; i++)
		{
			cam_snap[i] = g_cams[i];
			if (cam_snap[i].ptr && now_ms - cam_snap[i].last_seen_ms <= 2000)
				active_count++;
		}
	}

	bool en = camera_tool_is_enabled();
	if (ImGui::Checkbox("FreeCam [F4]", &en))
		camera_tool_set_enabled(en);
	ImGui::SameLine();
	bool cap = camera_tool_is_capturing_input();
	if (ImGui::Checkbox("Input [F3]", &cap))
		camera_tool_set_capturing_input(cap);
	ImGui::SameLine();
	if (ImGui::SmallButton(ui_is_hud_hidden() ? "Show HUD [F5]" : "Hide HUD [F5]"))
		toggle_battle_hud();
	ImGui::SameLine();
	if (ImGui::SmallButton("Reset [Home]"))
		camera_tool_reset_offsets();

	std::lock_guard<std::mutex> lk(g_cam_mutex);
	float base_d = GetActiveBaseDistLocked();
	float pan_lim = (base_d > 1.0f ? base_d : 2.0f) * 1.5f;
	float zoff_min = -(base_d > 1.0f ? base_d : 2.0f) * 0.9f;
	float zoff_max = (base_d > 1.0f ? base_d : 2.0f) * 3.0f;

	if (auto_idx >= 0)
	{
		const CameraRecord &ar = cam_snap[auto_idx];
		ImGui::TextDisabled("Active: %d | Cam #%d (0x%llx, d=%.1f, fov=%.1f, near=%.3f, %u/s)",
			active_count, auto_idx, (unsigned long long)ar.caller_rva,
			base_d, ar.fov_y * kRadToDeg, ar.near_clip, ar.hits_per_sec);
	}
	else
	{
		ImGui::TextDisabled("Active: %d | Waiting for perspective camera...", active_count);
	}

	if (g_status_msg[0])
		ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.98f, 1.0f), "%s", g_status_msg);
	if (camera_tool_is_yielding_to_spectator())
		ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.30f, 1.0f), "Auto-yielded to Spectator native camera.");

	if (ImGui::BeginTable("##fc_opts", 3, ImGuiTableFlags_SizingStretchSame))
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0); ImGui::Checkbox("Lock Base", &g_lock_base);
		ImGui::TableSetColumnIndex(1); ImGui::Checkbox("Both Main (L+R)", &g_target_all_main);
		ImGui::TableSetColumnIndex(2); ImGui::Checkbox("Invert Y", &g_invert_y);

		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Checkbox("Mouse+Numpad", &g_mouse_numpad_only);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Uses Mouse + Numpad (8/2/4/6/7/9 pan, 1/3 roll, +/- zoom, / * yaw, 5/0 reset).\nDisables WASD/Q/E/Z/C/R to avoid conflicting with in-game FreeCam.");
		ImGui::TableSetColumnIndex(1); ImGui::Checkbox("Gamepad", &g_enable_gamepad);
		ImGui::TableSetColumnIndex(2); ImGui::Checkbox("Sound (F3/F4)", &g_beep_enabled);
		ImGui::EndTable();
	}
	if (ImGui::SmallButton("Re-Capture Base"))
	{
		ClearAllBasesLocked();
		if (auto_idx >= 0 && cam_snap[auto_idx].ptr && IsReadableCamera(cam_snap[auto_idx].ptr))
		{
			CaptureBaseLocked(cam_snap[auto_idx].ptr);
			g_last_overridden_cam = cam_snap[auto_idx].ptr;
		}
		for (int i = 0; i < kMaxCamRecords; i++)
		{
			if (IsRecordTargetedLocked(i, auto_idx, now_ms) && g_cams[i].ptr && IsReadableCamera(g_cams[i].ptr))
				CaptureRecordBaseLocked(g_cams[i], g_cams[i].ptr);
		}
		ApplyForceRefreshToActiveCamLocked();
		snprintf(g_status_msg, sizeof(g_status_msg), "Base pose re-captured");
	}

	ImGui::SeparatorText("Framing");
	bool changed = false;
	if (RenderSliderRow("yaw",   "Orbit Yaw",     &g_off.yaw_deg,     -180.0f,  180.0f,   "%.1f",  "%.2f", -3600.0f,  3600.0f,  0, 0.0f)) changed = true;
	if (RenderSliderRow("pitch", "Orbit Pitch",   &g_off.pitch_deg,   -89.0f,   89.0f,    "%.1f",  "%.2f", -89.0f,    89.0f,    0, 0.0f)) changed = true;
	if (RenderSliderRow("roll",  "Roll / Dutch",  &g_off.roll_deg,    -180.0f,  180.0f,   "%.1f",  "%.2f", -360.0f,   360.0f,   0, 0.0f)) changed = true;
	if (RenderSliderRow("zsc",   "Zoom Scale",    &g_off.zoom_scale,  0.08f,    4.0f,     "%.2fx", "%.3f", 0.05f,     10.0f,    ImGuiSliderFlags_Logarithmic, 1.0f)) changed = true;
	if (RenderSliderRow("zoff",  "Zoom Offset",   &g_off.zoom_offset, zoff_min, zoff_max, "%.1f",  "%.2f", -10000.0f, 10000.0f, 0, 0.0f)) changed = true;
	if (RenderSliderRow("px",    "Pan X (Right)", &g_off.pan_x,       -pan_lim, pan_lim,  "%.1f",  "%.2f", -10000.0f, 10000.0f, 0, 0.0f)) changed = true;
	if (RenderSliderRow("py",    "Pan Y (Up)",    &g_off.pan_y,       -pan_lim, pan_lim,  "%.1f",  "%.2f", -10000.0f, 10000.0f, 0, 0.0f)) changed = true;
	if (RenderSliderRow("pz",    "Pan Z (Fwd)",   &g_off.pan_z,       -pan_lim, pan_lim,  "%.1f",  "%.2f", -10000.0f, 10000.0f, 0, 0.0f)) changed = true;

	if (ImGui::Checkbox("Override FOV", &g_off.override_fov))
	{
		if (g_off.override_fov && g_has_base)
			g_off.fov_deg = g_base_fov_y * kRadToDeg;
		changed = true;
	}
	bool fov_was_reset = false;
	float base_fov_def = g_has_base ? (g_base_fov_y * kRadToDeg) : 38.0f;
	if (RenderSliderRow("fov", "FOV (deg)", &g_off.fov_deg, 5.0f, 110.0f, "%.1f", "%.2f", 5.0f, 130.0f, 0, base_fov_def, &fov_was_reset))
	{
		g_off.override_fov = !fov_was_reset;
		changed = true;
	}

	if (ImGui::TreeNodeEx("Presets & Saved Slots", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (ImGui::BeginTable("##fc_presets", 4, ImGuiTableFlags_SizingStretchSame))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0); if (ImGui::SmallButton("Default"))  { ApplyQuickPresetLocked("Default", 0, 0, 0, 1.0f, 0.0f, false, 20); changed = true; }
			ImGui::TableSetColumnIndex(1); if (ImGui::SmallButton("Face"))     { ApplyQuickPresetLocked("Face Close-Up", 0, -2, 0, 0.45f, 0.04f, true, 16); changed = true; }
			ImGui::TableSetColumnIndex(2); if (ImGui::SmallButton("Bust"))     { ApplyQuickPresetLocked("Bust", 8, -2, 0, 0.72f, 0.0f, true, 20); changed = true; }
			ImGui::TableSetColumnIndex(3); if (ImGui::SmallButton("Full Body")){ ApplyQuickPresetLocked("Full Body", 0, 4, 0, 1.45f, -0.22f, true, 30); changed = true; }

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0); if (ImGui::SmallButton("Low Hero")) { ApplyQuickPresetLocked("Low Hero", -18, -16, 4, 1.05f, -0.06f, true, 28); changed = true; }
			ImGui::TableSetColumnIndex(1); if (ImGui::SmallButton("Side L"))   { ApplyQuickPresetLocked("Side L", -85, 0, 0, 1.0f, 0.0f, false, 20); changed = true; }
			ImGui::TableSetColumnIndex(2); if (ImGui::SmallButton("Side R"))   { ApplyQuickPresetLocked("Side R", 85, 0, 0, 1.0f, 0.0f, false, 20); changed = true; }
			ImGui::TableSetColumnIndex(3); if (ImGui::SmallButton("Back"))     { ApplyQuickPresetLocked("Back", 180, 0, 0, 1.0f, 0.0f, false, 20); changed = true; }
			ImGui::EndTable();
		}
		ImGui::TextDisabled("Slots (freecam.ini):");
		for (int i = 0; i < kNumUserPresets; i++)
		{
			if (i > 0) ImGui::SameLine(0.0f, 8.0f);
			char lbl[16];
			snprintf(lbl, sizeof(lbl), "S%d", i + 1);
			if (ImGui::SmallButton(lbl))
			{
				g_user_presets[i].valid = true;
				g_user_presets[i].off = g_off;
				SaveSettingsLocked();
				snprintf(g_status_msg, sizeof(g_status_msg), "Saved slot %d", i + 1);
			}
			ImGui::SameLine(0.0f, 2.0f);
			snprintf(lbl, sizeof(lbl), "L%d", i + 1);
			ImGui::BeginDisabled(!g_user_presets[i].valid);
			if (ImGui::SmallButton(lbl))
			{
				g_off = g_user_presets[i].off;
				g_quick_zoom_active = false;
				changed = true;
				snprintf(g_status_msg, sizeof(g_status_msg), "Loaded slot %d", i + 1);
			}
			ImGui::EndDisabled();
		}
		ImGui::TreePop();
	}

	if (changed)
		ApplyForceRefreshToActiveCamLocked();

	if (ImGui::TreeNode("Speeds & Camera Diagnostics"))
	{
		RenderSliderRow("fc_orb",  "Orbit Speed",   &g_orbit_speed,    0.05f, 1.50f, "%.2f", "%.2f", 0.01f, 5.0f,   0, 0.30f);
		RenderSliderRow("fc_pan",  "Pan Speed",     &g_pan_speed,      0.10f, 6.00f, "%.2f", "%.2f", 0.05f, 20.0f,  0, 1.25f);
		RenderSliderRow("fc_zm",   "Wheel Step",    &g_zoom_step,      0.02f, 0.30f, "%.2f", "%.2f", 0.01f, 0.40f,  0, 0.10f);
		RenderSliderRow("fc_qfov", "QuickZoom FOV", &g_quick_zoom_fov, 8.0f,  50.0f, "%.1f", "%.1f", 5.0f,  130.0f, 0, 16.0f);
		if (ImGui::SmallButton("Save FreeCam Settings"))
			SaveSettingsLocked();
		ImGui::SameLine();
		if (ImGui::SmallButton("Reload Rules"))
		{
			LoadRulesLocked();
			g_has_base = false;
			snprintf(g_status_msg, sizeof(g_status_msg), "Reloaded %u role rule(s)", (unsigned)g_caller_roles.size());
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Dump Cameras"))
		{
			CreateDirectoryA("REDELBE", nullptr);
			FILE *fp = fopen(kCamDumpPath, "wb");
			if (fp)
			{
				fprintf(fp, "# DOA6LR Camera Dump (UpdateRVA=0x%llx ok=%d | ViewRVA=0x%llx ok=%d)\n",
					(unsigned long long)g_hook_update_rva, g_hook_update_ok ? 1 : 0,
					(unsigned long long)g_hook_view_rva, g_hook_view_ok ? 1 : 0);
				for (int i = 0; i < kMaxCamRecords; i++)
				{
					const CameraRecord &r = g_cams[i];
					if (!r.ptr) continue;
					ULONGLONG age = (now_ms >= r.last_seen_ms) ? (now_ms - r.last_seen_ms) : 0;
					int role = GetCallerRoleLocked(r.caller_rva);
					char role_tag[16] = "";
					if (role != CAM_ROLE_AUTO)
						snprintf(role_tag, sizeof(role_tag), " [%s]", RoleLabel(role));
					fprintf(fp, "\n[Cam %d]%s%s ptr=%p caller=0x%llx %s age=%llums hits=%llu rate=%u/s flags=0x%x\n",
						i, (i == auto_idx) ? " [AUTO-MAIN]" : "",
						role_tag,
						r.ptr, (unsigned long long)r.caller_rva,
						r.from_view_only ? "VIEW_ONLY" : "FULL_UPDATE",
						(unsigned long long)age, (unsigned long long)r.total_hits,
						r.hits_per_sec, r.flags);
					fprintf(fp, "  eye=(%.4f, %.4f, %.4f) at=(%.4f, %.4f, %.4f) up=(%.4f, %.4f, %.4f)\n",
						r.eye.x, r.eye.y, r.eye.z, r.at.x, r.at.y, r.at.z, r.up.x, r.up.y, r.up.z);
					fprintf(fp, "  fovY=%.2f deg aspect=%.4f near=%.4f far=%.4f roll=%.2f deg\n",
						r.fov_y * kRadToDeg, r.aspect, r.near_clip, r.far_clip, r.roll * kRadToDeg);
				}
				fclose(fp);
				snprintf(g_status_msg, sizeof(g_status_msg), "Dumped to %s", kCamDumpPath);
			}
		}

		char cur_lbl[96];
		if (g_selected_cam_slot < 0)
			snprintf(cur_lbl, sizeof(cur_lbl), "Auto (Main Perspective)");
		else
			snprintf(cur_lbl, sizeof(cur_lbl), "Cam #%d (%p)", g_selected_cam_slot, cam_snap[g_selected_cam_slot].ptr);

		if (ImGui::BeginCombo("Target Camera", cur_lbl))
		{
			if (ImGui::Selectable("Auto (Main Perspective)", g_selected_cam_slot == -1))
			{
				g_selected_cam_slot = -1;
				g_has_base = false;
			}
			for (int i = 0; i < kMaxCamRecords; i++)
			{
				const CameraRecord &r = cam_snap[i];
				if (!r.ptr || now_ms - r.last_seen_ms > 3000) continue;
				int role = GetCallerRoleLocked(r.caller_rva);
				char item[192];
				snprintf(item, sizeof(item), "Cam #%d%s %s caller=0x%llx %s fov=%.0f asp=%.2f %u/s",
					i, (i == auto_idx) ? "*" : "",
					RoleLabel(role),
					(unsigned long long)r.caller_rva,
					(r.flags & 1u) ? "ORTHO" : "PERSP",
					r.fov_y * kRadToDeg, r.aspect, r.hits_per_sec);
				if (ImGui::Selectable(item, g_selected_cam_slot == i))
				{
					g_selected_cam_slot = i;
					g_has_base = false;
				}
			}
			ImGui::EndCombo();
		}

		ImGui::TextDisabled("Tip: tools\\camera_tracer.py for live step-probe & cam_rules.ini.");
		ImGui::TreePop();
	}
}
