#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "PatchUtils.h"
#include "extra_overlay.h"
#include "physics_uncensor.h"
#include "debug.h"

namespace
{

static constexpr int kMaxPhysSlots = 64;
static constexpr int kNumRegionScales = 32;
static constexpr int kMaxTrackedFloats = 28;
static constexpr int kMaxSavedPokes = 4096;

// Tracked offsets on KTGL::SoftBody for live discovery in physics_tracer.py
static const uint16_t kTrackedOffsets[kMaxTrackedFloats] = {
	0x104, 0x318, 0x31C, 0x320, 0x324, 0x328, 0x32C, 0x330,
	0x334, 0x338, 0x33C, 0x35C, 0x360, 0x374, 0x378, 0x384,
	0x388, 0x3C8, 0x3DC, 0x434, 0x454, 0x46C, 0x540, 0x544,
	0x548, 0x54C, 0x550, 0x554
};

// All 98 official KTGL::SoftBody::GetParams (0x35B3AE0) dword fields (+ 5 flag bytes @ p+0x198..0x19C)
// { offset, param_off, group, used_in_solver, is_main, ui_min, ui_max, name, hint }
// Audited against ALL SoftBody functions in 0x35ab..0x35c1 (0 param_off mismatches vs GetParams).
// used_in_solver=1 means verified float read in SoftBody solver; 0 = unused (9) or [INT]/[FLAG]/[ENUM] (4).
// is_main=1 marks the 27 user-verified effective Breast parameters promoted to each group's Main submenu.
static const SoftParamDef kSoftParamDefs[] = {
	// Group 0: Core Solver & Limits (13) — Main: 3 (0x31C, 0x33C, 0x3D0)
	{ 0x318, 0x004, 0, 1, 0,   0.001f,    0.050f, "substep_dt",      "Simulation substep dt (0.01667=60Hz, *60 fps ratio; 0x35b1dec/0x35bd316)" },
	{ 0x31C, 0x000, 0, 1, 1,  -5.000f,    5.000f, "mirror_lr_sign",  "Side symmetry sign (<0 -> -1, >=0 -> +1; 0x35b1c2a/0x35bdbd9/0x35be442/0x35bec7d)" },
	{ 0x320, 0x00C, 0, 1, 0,   0.000f,    2.000f, "node_restore_k",  "Stage2 BrC (rest-pos)*k*[node+0x15c]*blend -> vel (0x35b7ec7)" },
	{ 0x324, 0x008, 0, 1, 0,   0.000f,    2.000f, "soft_ret_gain",   "Stage2 BrC arg to softness curve 0x35b3a50(soft, v) (0x35b7e19)" },
	{ 0x328, 0x014, 0, 1, 0,   0.000f,    2.000f, "node_wt_floor",   "Weight floor max([node+0xf8], v) unless flag bit5 (0x35c064e)" },
	{ 0x32C, 0x01C, 0, 1, 0,   0.000f,   10.000f, "max_squish_cm",   "Max inward squish depth limit in cm (0x35b2290/0x35b229a)" },
	{ 0x330, 0x020, 0, 1, 0,   0.000f,    2.000f, "max_step_cm",     "Max displacement delta per frame in cm (0x35b22be/0x35b839f)" },
	{ 0x334, 0x024, 0, 1, 0,   0.000f,    2.000f, "node_mass_k0",    "v*[node+0x160] (*0.9 if flag); also mode table [+0x308] (0x35ac770/0x35ad259)" },
	{ 0x338, 0x028, 0, 1, 0,   0.000f, 2000.000f, "node_mass_k1",    "v*[node+0x164]*dt; also mode table [+0x308] (0x35ac77a/0x35ad2bf; Tina=1000)" },
	{ 0x33C, 0x02C, 0, 1, 1,   0.000f,    2.000f, "soft_resp_k2",    "v*[+0x468] softness blend -> 0x35acb10 (0x35ac755/0x35ad3e7)" },
	{ 0x434, 0x10C, 0, 1, 0,  -2.000f,    4.000f, "squish_amp",      "Loop 1 squish dot-product multiplier (0x35b227b)" },
	{ 0x3D0, 0x120, 0, 1, 1,  -2.000f,    2.000f, "lattice_gain",    "Multiplies [rbx+0x100] into Loop 2 clamp [0..1] (0x35b23d2)" },
	{ 0x454, 0x164, 0, 1, 0,   0.000f,    1.000f, "osc_blend_max",   "Clamped min(v, 1.0) in Loop 2 oscillator setup (0x35b1e1a)" },

	// Group 1: Secondary Osc, Pose & Limits Lo (+0x340..+0x388) (19) — Main: 6 (0x340, 0x344, 0x348, 0x360, 0x36C, 0x37C)
	{ 0x340, 0x0B0, 1, 1, 1,  -2.000f,    2.000f, "pose_vec_gain",   "Multiplies [r9+0x10c] into row-2 pose transform (0x35ad5a8)" },
	{ 0x344, 0x0B4, 1, 1, 1,  -2.000f,    2.000f, "pose_amp_gain",   "|[r9+0x10c]|*v + [r9+0x108] clamped pose blend (0x35ad525)" },
	{ 0x348, 0x0B8, 1, 1, 1,  -2.000f,    2.000f, "pose_vel_gain",   "Multiplies [r9+0xa4] velocity coupling (0x35acffe)" },
	{ 0x34C, 0x128, 1, 1, 0,   0.000f,    5.000f, "pose_rad_thresh", "Squared threshold v*v in 0x35ac2e0 helper (0x35ac3e3)" },
	{ 0x350, 0x038, 1, 0, 0,  -2.000f,    2.000f, "unused_350",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x038]" },
	{ 0x354, 0x03C, 1, 0, 0,  -2.000f,    2.000f, "unused_354",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x03c]" },
	{ 0x358, 0x040, 1, 0, 0,  -2.000f,    2.000f, "unused_358",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x040]" },
	{ 0x35C, 0x044, 1, 1, 0,   0.000f,   10.000f, "osc_damping_k",   "2D osc velocity drag term, *dt_ratio (0x35bd357/0x35bedb6)" },
	{ 0x360, 0x048, 1, 1, 1,   0.000f,    1.000f, "osc_retention",   "2D osc retention -> softness curve 0x35b3a50 (0x35bd34c/0x35bee4d)" },
	{ 0x364, 0x04C, 1, 1, 0,  -5.000f,    5.000f, "osc_drive_x",     "2D osc X acceleration/torque scale (0x35bd4c6/0x35be74d)" },
	{ 0x368, 0x050, 1, 1, 0,  -5.000f,    5.000f, "osc_drive_y",     "2D osc Y acceleration/torque scale (0x35bd511/0x35be745)" },
	{ 0x36C, 0x054, 1, 1, 1, -45.000f,   45.000f, "rot_deg_pos",     "Positive-side tilt angle in deg (*-pi/180; 0x35ac046)" },
	{ 0x370, 0x058, 1, 1, 0, -45.000f,   45.000f, "rot_deg_neg",     "Negative-side tilt angle in deg (*-pi/180; 0x35ac050)" },
	{ 0x374, 0x05C, 1, 1, 0,   0.000f,    2.000f, "lim_lo_x",        "Dynamic osc limit X base (scaled 1+2*w; 0x35bdbe6/0x35bdd33)" },
	{ 0x378, 0x060, 1, 1, 0,   0.000f,    2.000f, "lim_lo_y",        "Dynamic osc limit Y base (scaled 1+0.1*w; 0x35bdbef/0x35bdd47)" },
	{ 0x37C, 0x064, 1, 1, 1,  -5.000f,    5.000f, "shift_y_pos",     "Positive-side Y offset added to [rdi+0x4] (0x35ac1fe)" },
	{ 0x380, 0x068, 1, 1, 0,  -5.000f,    5.000f, "shift_y_neg",     "Negative-side Y offset added to [rdi+0x4] (0x35ac208)" },
	{ 0x384, 0x06C, 1, 1, 0,   0.000f,    2.000f, "lim_lo_z",        "Dynamic osc limit Z base (scaled 1+0.5*w; 0x35bdbfb/0x35bdd13)" },
	{ 0x388, 0x070, 1, 1, 0,   0.000f,    2.000f, "lim_lo_w",        "Dynamic osc limit W base (scaled 1+0.5*w; 0x35bdc07/0x35bdcfd)" },

	// Group 2: Limits Hi, Sway Boost & Blend (+0x38C..+0x3E0) (21) — Main: 5 (0x3A8, 0x3AC, 0x3B0, 0x3B4, 0x3D8)
	{ 0x38C, 0x074, 2, 0, 0,  -2.000f,    2.000f, "unused_38c",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x074]" },
	{ 0x390, 0x078, 2, 0, 0,  -2.000f,    2.000f, "unused_390",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x078]" },
	{ 0x394, 0x07C, 2, 1, 0,   0.000f,    2.000f, "lim_hi_x",        "Dynamic osc limit X max(v, lim_lo_x) (0x35bdc38)" },
	{ 0x398, 0x080, 2, 1, 0,   0.000f,    2.000f, "lim_hi_y",        "Dynamic osc limit Y max(v, lim_lo_y) (0x35bdce0)" },
	{ 0x39C, 0x084, 2, 1, 0,   0.000f,    2.000f, "lim_hi_z",        "Dynamic osc limit Z max(v, lim_lo_z) (0x35bdc9b)" },
	{ 0x3A0, 0x088, 2, 1, 0,   0.000f,    2.000f, "lim_hi_w",        "Dynamic osc limit W max(v, lim_lo_w) (0x35bdcf5)" },
	{ 0x3A4, 0x08C, 2, 1, 0,   0.000f,    5.000f, "osc_mag_gain",    "Squared gain v*v in 2D osc energy check (0x35be8ee)" },
	{ 0x3A8, 0x090, 2, 1, 1,  -1.000f,    1.000f, "osc_z_bias",      "Added directly to clamped [-1..1] blend (0x35be023)" },
	{ 0x3AC, 0x094, 2, 1, 1,   0.000f,    5.000f, "pose_scale",      "Master multiplier for pose_x_mul & pose_y_mul (0x35ac005)" },
	{ 0x3B0, 0x098, 2, 1, 1,  -5.000f,    5.000f, "pose_x_mul",      "pose_scale * v in 0x35abfe0 (0x35ac015)" },
	{ 0x3B4, 0x09C, 2, 1, 1,  -5.000f,    5.000f, "pose_y_mul",      "pose_scale * v in 0x35abfe0 (0x35ac021)" },
	{ 0x3B8, 0x0A0, 2, 1, 0,   0.000f,    5.000f, "sway_v_thresh",   "Speed threshold |vy| < v gating sway boost (0x35be821)" },
	{ 0x3BC, 0x0A4, 2, 1, 0,   0.000f,    2.000f, "sway_deadzone",   "Deadzone |osc_y| - (0.5*v+1)*dz (0x35be859)" },
	{ 0x3C0, 0x0A8, 2, 1, 0,   0.000f,    5.000f, "sway_boost_k",    "Adds (|vx|+|vy|)*(1-v)^2*k to X vel (0x35be899)" },
	{ 0x3C4, 0x0AC, 2, 1, 0,   0.000f,    5.000f, "vel_scale_max",   "lerp(1, max(1,v), sqrt(clamp(0.8-|z|))) scaling 3D impulse (0x35be8bb)" },
	{ 0x3C8, 0x118, 2, 1, 0,   0.000f,    1.000f, "slerp_base",      "Base transform slerp weight clamped [0..1] (0x35be45a)" },
	{ 0x3CC, 0x11C, 2, 1, 0,  -2.000f,    2.000f, "y_vel_couple",    "Cross-axis (|x|+1)*y*k*0.5 velocity coupling (0x35bf05a)" },
	{ 0x3D4, 0x124, 2, 1, 0,   0.000f,   20.000f, "coll_radius",     "Sphere collision radius (dist^2 < r^2; 0x35bebbd)" },
	{ 0x3D8, 0x12C, 2, 1, 1,   0.000f,    1.000f, "slerp_dyn_3d8",   "t=(1-v)+v*min(1.5*sqrt(1-[+0x128]),1) slerp blend (0x35b916f)" },
	{ 0x3DC, 0x130, 2, 1, 0,   0.000f,    5.000f, "blend_dyn_gain",  "Dynamic slerp gain & +0.133*v*s^2 damp; set at 0x2d81723 (0x35be472/0x35bee9b)" },
	{ 0x3E0, 0x134, 2, 1, 0,   0.000f,   20.000f, "coll_fade",       "Sphere falloff 1 - clamp(r-dist,0,v)/v (0x35bebf9)" },

	// Group 3: 3D Lattice Matrix & Deform (+0x3E4..+0x43C) (22) — Main: 8 (0x3E8, 0x3EC, 0x3F0, 0x400, 0x404, 0x418, 0x41C, 0x424)
	{ 0x3E4, 0x0BC, 3, 1, 0,   0.000f,    3.000f, "lat_wt_x",        "Lattice weight X -> [rbp+0x08] (0x35b2415)" },
	{ 0x3E8, 0x0C0, 3, 1, 1,   0.000f,    3.000f, "lat_wt_y",        "Lattice weight Y -> [rbp+0x00] (0x35b2422)" },
	{ 0x3EC, 0x0C4, 3, 1, 1,   0.000f,    3.000f, "lat_wt_z",        "Lattice weight Z -> [rbp+0x20] (0x35b2443)" },
	{ 0x3F0, 0x0C8, 3, 1, 1,   0.000f,   10.000f, "lat_disp_mul",    "Loop 2 displacement multiplier (0x35b2b23/0x35b2b92/0x35b2bce)" },
	{ 0x3F4, 0x0CC, 3, 1, 0,  -2.000f,    2.000f, "lat_bias_flip",   "Flipped (1-v) if [rbx+0x1e]&1 (0x35b2668)" },
	{ 0x3F8, 0x0D0, 3, 1, 0,  -2.000f,    2.000f, "lat_ref_a",       "Lattice ref A -> [rbp+0x160] (0x35b2686)" },
	{ 0x3FC, 0x0D4, 3, 1, 0,  -2.000f,    2.000f, "lat_ref_b",       "Lattice ref B -> [rbp+0x164] (0x35b2696)" },
	{ 0x400, 0x0D8, 3, 1, 1,  -2.000f,    2.000f, "deform_m00",      "3x3 deform matrix [0,0] (0x35b24cf)" },
	{ 0x404, 0x0DC, 3, 1, 1,  -2.000f,    2.000f, "deform_m01",      "3x3 deform matrix [0,1] (0x35b24ed)" },
	{ 0x408, 0x0E0, 3, 1, 0,  -2.000f,    2.000f, "deform_m02",      "3x3 deform matrix [0,2] (0x35b255a)" },
	{ 0x40C, 0x0E4, 3, 1, 0,  -2.000f,    2.000f, "deform_m10",      "3x3 deform matrix [1,0] (0x35b24d6)" },
	{ 0x410, 0x0E8, 3, 1, 0,  -2.000f,    2.000f, "deform_m11",      "3x3 deform matrix [1,1] (0x35b2504)" },
	{ 0x414, 0x0EC, 3, 1, 0,  -2.000f,    2.000f, "deform_m12",      "3x3 deform matrix [1,2] (0x35b2522)" },
	{ 0x418, 0x0F0, 3, 1, 1,  -2.000f,    2.000f, "deform_m20",      "3x3 deform matrix [2,0] (0x35b24e2)" },
	{ 0x41C, 0x0F4, 3, 1, 1,  -2.000f,    2.000f, "deform_m21",      "3x3 deform matrix [2,1] (0x35b250c)" },
	{ 0x420, 0x0F8, 3, 1, 0,  -2.000f,    2.000f, "deform_m22",      "3x3 deform matrix [2,2] (0x35b2573)" },
	{ 0x424, 0x0FC, 3, 1, 1,   0.000f,    2.000f, "lat_wt_thresh",   "Node weight threshold -> [rbp+0x168] (0x35b23f6)" },
	{ 0x428, 0x100, 3, 1, 0,   0.000f,    3.000f, "post_scale_x",    "Post-solve scale X, clamped <=1 (0x35b0f44)" },
	{ 0x42C, 0x104, 3, 1, 0,   0.000f,    3.000f, "post_scale_y",    "Post-solve scale Y (0x35b0f54)" },
	{ 0x430, 0x108, 3, 1, 0,   0.000f,    3.000f, "post_scale_z",    "Post-solve scale Z (0x35b0f88)" },
	{ 0x438, 0x110, 3, 1, 0,   0.000f,    2.000f, "falloff_lo",      "Smoothstep divisor lower (0x35b27e0)" },
	{ 0x43C, 0x114, 3, 1, 0,   0.000f,    2.000f, "falloff_hi",      "Smoothstep divisor upper (0x35b278f)" },

	// Group 4: Extended Solver, Softness, Collision, Globals & Int/Flag Fields (23) — Main: 5 (0x468, 0x470, 0x478, 0x47C, 0x480)
	{ 0x440, 0x158, 4, 1, 0,   0.000f,   10.000f, "col_radius_440",  "Collision radius/gain 0.0999*ext; auto-syncs +0x444=r^2 (0x35bb4e8)" },
	{ 0x448, 0x15C, 4, 1, 0,   0.000f,  250.000f, "vel_clamp_mag",   "Max node velocity mag; auto-syncs +0x44c=mag^2 (0x35bb504)" },
	{ 0x450, 0x160, 4, 0, 0,   0.000f,   10.000f, "iter_count[INT]", "[INT] Loop iteration count — do NOT edit as float (0x35ba81e)" },
	{ 0x458, 0x168, 4, 0, 0,  -2.000f,    2.000f, "unused_458",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x168]" },
	{ 0x45C, 0x16C, 4, 0, 0,  -2.000f,    2.000f, "unused_45c",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x16c]" },
	{ 0x460, 0x170, 4, 1, 0,   0.000f,    5.000f, "lin_vel_scale",   "Scales min(2*|v|, 10.0) vector in 0x35ab820 (0x35abca4)" },
	{ 0x464, 0x174, 4, 0, 0,  -2.000f,    2.000f, "unused_464",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x174]" },
	{ 0x468, 0x178, 4, 1, 1,   0.000f,    2.000f, "softness_blend",  "Master softness curve (0x35b3a50, BrA 0x35b9cdc, Stage2 0x35b7e07)" },
	{ 0x03C, 0x17C, 4, 0, 0,   0.000f,    4.000f, "mode_0to4[INT]",  "[INT] Clamped 0..4 in SetParams — do NOT edit as float (0x35bb56a)" },
	{ 0x46C, 0x138, 4, 0, 0,   0.000f,    1.000f, "flag_b20[FLAG]",  "[FLAG] !=0 sets SoftBody+0x1c bit20 — do NOT edit as float (0x35bb6b3)" },
	{ 0x470, 0x13C, 4, 1, 1,  -2.000f,    2.000f, "tilt_gate_470",   "Compared vs 0 in Update node position pass (0x35b8f17/0x35b957a)" },
	{ 0x474, 0x140, 4, 0, 0,   0.000f,    2.000f, "bra_mode[ENUM]",  "[ENUM] Branch A mode 0/1/2 (caller 0x28343c5 sets 2) — do NOT edit as float" },
	{ 0x478, 0x144, 4, 1, 1,   0.000f,    5.000f, "imp_gain_478",    "Scales sqrt impulse into [+0x558] (0x35b983e)" },
	{ 0x47C, 0x148, 4, 1, 1,  -2.000f,    2.000f, "imp_bias_47c",    "Offset added to signed dist before sqrt impulse (0x35b978d)" },
	{ 0x480, 0x14C, 4, 1, 1,   0.000f,    2.000f, "osc_enable_gate", "Enable gate (>0 enables oscillator path; 0x35b1cf4/0x35b2922/0x35b9f66)" },
	{ 0x484, 0x150, 4, 1, 0,   0.000f,    1.000f, "clamp_max1_484",  "Clamped <=1.0 in Loop 2 setup (0x35b26a6)" },
	{ 0x488, 0x154, 4, 0, 0,  -2.000f,    2.000f, "unused_488",      "0 reads in all SoftBody funcs; Get/SetParams only [p+0x154]" },
	{ 0x48C, 0x180, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_0",    "Copied to global 0x5cffe00 when +0x1c bit0 set (0x35aeef7)" },
	{ 0x490, 0x184, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_1",    "Copied to global 0x5cffe18 when +0x1c bit0 set (0x35aef0a)" },
	{ 0x494, 0x188, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_2",    "Copied to global 0x5cffe34 when +0x1c bit0 set (0x35aef1a)" },
	{ 0x498, 0x18C, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_3",    "Copied to global 0x5cffe4c when +0x1c bit0 set (0x35aef2a)" },
	{ 0x49C, 0x190, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_4",    "Copied to global 0x5cffe68 when +0x1c bit0 set (0x35aef3a)" },
	{ 0x4A0, 0x194, 4, 1, 0,  -5.000f,    5.000f, "stage_glob_5",    "Copied to global 0x5cffe80 when +0x1c bit0 set (0x35aef4a)" },
};

static constexpr int kSoftParamCount = (int)(sizeof(kSoftParamDefs) / sizeof(kSoftParamDefs[0]));

enum PhysRole : uint32_t
{
	PHYS_ROLE_AUTO = 0,
	PHYS_ROLE_BREAST = 1,
	PHYS_ROLE_BUTT = 2,
	PHYS_ROLE_OTHER = 3,
	PHYS_ROLE_IGNORE = 4,
};

enum PhysCmd : uint32_t
{
	CMD_NONE = 0,
	CMD_SET_INTENSITY_PCT = 1,
	CMD_SET_DAMP_PCT = 2,
	CMD_SET_DAMP_RAW = 3,
	CMD_SET_BREASTS_ONLY = 4,
	CMD_SET_UNCENSOR = 5,
	CMD_SET_REGION_ROLE = 6,
	CMD_SET_REGION_SCALE = 7,
	CMD_CLEAR_SCALES = 8,
	CMD_POKE_FLOAT = 9,
	CMD_RESTORE_POKES = 10,
	CMD_SAVE_INI = 11,
	CMD_RELOAD_RULES = 12,
	CMD_RESET_STATS = 13,
	CMD_POKE_U32 = 14,
};

#pragma pack(push, 1)
struct PhysIpcSlot
{
	uint64_t ptr;
	uint64_t total_hits;
	uint64_t last_seen_ms;
	uint32_t region_id;
	int32_t  region_idx;
	uint32_t flags;
	uint32_t num_nodes_24;
	uint32_t num_nodes_2c;
	uint32_t branch;
	uint32_t hits_per_sec;
	uint32_t role;
	uint32_t active_flag;
	float    applied_scale;
	float    vel_mag;
	float    disp_mag;
	float    tracked[kMaxTrackedFloats];
};

struct PhysIpcBlock
{
	char     magic[8]; // "DPHSTRC1"
	uint32_t version;
	uint32_t slot_count;
	uint32_t seq;
	uint32_t uncensor_ok;
	uint32_t intensity_ok;
	uint32_t damp_ok;
	uint32_t update_hook_ok;
	uint32_t pad0;
	uint64_t exe_base;
	uint64_t uncensor_rva;
	uint64_t damp_rva;
	uint64_t intensity_rva;
	uint64_t update_rva;
	uint64_t branch_a_hits;
	uint64_t branch_b_hits;
	uint64_t branch_c_hits;
	uint64_t detour_total_hits;
	uint64_t detour_lt2_hits;
	uint64_t detour_ge2_hits;
	float    cur_intensity_pct;
	float    cur_damp_pct;
	float    cur_damp_raw;
	float    orig_damp_raw;
	uint32_t cur_breasts_only;
	uint32_t cur_uncensor;
	uint32_t active_pokes;
	uint32_t pad1;
	uint32_t cmd_seq;
	uint32_t cmd_ack;
	uint32_t cmd_type;
	int32_t  cmd_arg_i;
	int32_t  cmd_arg_i2;
	uint32_t cmd_arg_u;
	float    cmd_arg_f;
	uint32_t pad2;
	PhysIpcSlot slots[kMaxPhysSlots];
};
#pragma pack(pop)

struct SavedPoke
{
	void *ptr;
	uint32_t offset;
	float orig_val;
};

struct PendingPoke
{
	uint64_t expected_ptr;
	uint32_t offset;
	float val;
	bool is_reset;
};

struct SlotMeta
{
	uint64_t window_start_ms = 0;
	uint32_t window_hits = 0;
	bool has_scale_override = false;
	float scale_override = 1.0f;
	bool has_motion_override = false;
	float motion_override = 1.0f;
	bool has_bias_override = false;
	float bias_override = 0.0f;
	float prev_pos[3] = {};
	bool has_prev_pos = false;

	// Game-thread-populated cache (eliminates cross-thread RPM/WPM & freed-pointer crashes!)
	bool has_cached_params = false;
	ULONGLONG last_param_cache_ms = 0;
	float cached_params[kSoftParamCount] = {};
	float cached_osc_pos[3] = {};
	float cached_osc_vel[3] = {};
	float cached_accel_mag = 0.0f;
	float cached_accel_dir[3] = {};

	// Queued writes applied strictly inside SoftBodyUpdate_Patched while obj is guaranteed alive
	bool has_pending_impulse = false;
	uint64_t pending_impulse_ptr = 0;
	float pending_impulse[3] = {};
	bool pending_reset_all = false;
	uint64_t pending_reset_all_ptr = 0;
	std::vector<PendingPoke> pending_pokes;
};

static std::mutex g_mutex;
static bool g_inited = false;
static char g_game_dir[MAX_PATH] = {};
static char g_ini_path[MAX_PATH] = {};
static char g_rules_path[MAX_PATH] = {};
static char g_ipc_txt_path[MAX_PATH] = {};

static bool  g_uncensor_blow = false;
static float g_breast_intensity_pct = 100.0f; // Loop 1 contact squish (unlocked)
static float g_motion_intensity_pct = 100.0f; // Loop 2 3D motion scale (unlocked)
static float g_normal_bias = 0.0f;            // Loop 1 surface inflate/deflate bias (unlocked)
static float g_breast_damp_pct = 100.0f;      // unlocked
static float g_damp_raw_val = 0.89f;          // unlocked
static bool  g_damp_raw_custom = false;
static bool  g_breasts_only = true;
static bool  g_auto_save = false;             // unchecked by default
static bool  g_dirty = false;
static bool  g_rules_dirty = false;

struct PersistentRegionOverride
{
	bool  has_scale  = false;
	float scale_pct  = 100.0f;
	bool  has_motion = false;
	float motion_pct = 100.0f;
	bool  has_bias   = false;
	float bias       = 0.0f;
};

static uint32_t g_region_roles[kNumRegionScales] = {};
static PersistentRegionOverride g_region_overrides[kNumRegionScales];
static std::unordered_map<uint32_t, float> g_param_overrides[kNumRegionScales]; // region_id -> (offset -> val)
static std::atomic<bool> g_has_any_param_override(false);
static std::atomic<bool> g_has_pending_slot_ops(false);

static inline void RecomputeParamOverrideFlagLocked()
{
	for (int i = 0; i < kNumRegionScales; i++)
	{
		if (!g_param_overrides[i].empty())
		{
			g_has_any_param_override.store(true, std::memory_order_release);
			return;
		}
	}
	g_has_any_param_override.store(false, std::memory_order_release);
}

static bool g_uncensor_ok = false;
static uint8_t *g_uncensor_fn = nullptr;
static uint8_t g_uncensor_orig[3] = {};

static bool g_damp_ok = false;
static float *g_damp_ptr = nullptr;
static float g_damp_orig = 0.89f;

static bool g_intensity_ok = false;
static uint8_t *g_intensity_stub = nullptr;
static float *g_region_scales = nullptr;
static float *g_other_scale_ptr = nullptr;
static float *g_region_bias = nullptr;
static float *g_other_bias_ptr = nullptr;
static uint64_t *g_detour_total_ptr = nullptr;
static uint64_t *g_detour_lt2_ptr = nullptr;
static uint64_t *g_detour_ge2_ptr = nullptr;

static bool g_motion_hook_ok = false;
static uint8_t *g_motion_stub = nullptr;
static uint64_t *g_loop2_a_total_ptr = nullptr;
static uint64_t *g_loop2_b_total_ptr = nullptr;
static float *g_motion_scales = nullptr;
static float *g_motion_other_ptr = nullptr;
static float *g_last_disp_b = nullptr; // [32][4]

static bool g_branch_a_hook_ok = false;
static uint8_t *g_branch_a_stub = nullptr;
static uint64_t *g_bra_squish_total_ptr = nullptr;
static uint64_t *g_bra_motion_total_ptr = nullptr;

using PFN_SoftBodyUpdate = void (*)(void *self, void *arg2, void *arg3, void *arg4, int region_idx);
static bool g_update_hook_ok = false;
static uint8_t *g_update_fn = nullptr;
static PFN_SoftBodyUpdate g_orig_softbody_update = nullptr;

static std::atomic<uint64_t> g_branch_a_hits(0);
static std::atomic<uint64_t> g_branch_b_hits(0);
static std::atomic<uint64_t> g_branch_c_hits(0);

static PhysIpcBlock g_ipc;
static SlotMeta g_slot_meta[kMaxPhysSlots];
static std::vector<SavedPoke> g_saved_pokes;
static ULONGLONG g_last_ipc_publish_ms = 0;

static bool SafeReadFloat(const uint8_t *base, uint32_t off, float &out)
{
	memcpy(&out, base + off, sizeof(float));
	return true;
}

static int FindParamDefIndex(uint32_t off)
{
	for (int i = 0; i < kSoftParamCount; i++)
	{
		if (kSoftParamDefs[i].offset == off)
			return i;
	}
	return -1;
}

static bool IsSlotLiveLocked(int slot, ULONGLONG now_ms)
{
	if (slot < 0 || slot >= kMaxPhysSlots)
		return false;
	const PhysIpcSlot &s = g_ipc.slots[slot];
	return s.active_flag && s.ptr && (now_ms - s.last_seen_ms) <= 1500;
}

static void PruneDeadPokesLocked(ULONGLONG now_ms)
{
	g_saved_pokes.erase(
		std::remove_if(g_saved_pokes.begin(), g_saved_pokes.end(),
			[now_ms](const SavedPoke &sp) {
				uint64_t p64 = (uint64_t)(uintptr_t)sp.ptr;
				for (int s = 0; s < kMaxPhysSlots; s++)
				{
					if (g_ipc.slots[s].active_flag && g_ipc.slots[s].ptr == p64 &&
						(now_ms - g_ipc.slots[s].last_seen_ms) <= 5000)
						return false;
				}
				return true;
			}),
		g_saved_pokes.end());
}

static bool ParsePattern(const char *sig, std::vector<uint8_t> &bytes, std::vector<uint8_t> &mask)
{
	bytes.clear();
	mask.clear();
	const char *p = sig;
	while (*p)
	{
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		if (p[0] == '?' && p[1] == '?')
		{
			bytes.push_back(0);
			mask.push_back(0);
			p += 2;
		}
		else
		{
			char *end = nullptr;
			unsigned long v = strtoul(p, &end, 16);
			if (end == p)
				return false;
			bytes.push_back((uint8_t)(v & 0xFF));
			mask.push_back(1);
			p = end;
		}
	}
	return !bytes.empty();
}

static uint8_t *ScanTextSection(const char *sig, size_t *out_matches = nullptr)
{
	std::vector<uint8_t> pat, msk;
	if (!ParsePattern(sig, pat, msk))
		return nullptr;

	uint8_t *base = (uint8_t *)GetModuleHandleA(nullptr);
	if (!base)
		return nullptr;
	auto *dos = (const IMAGE_DOS_HEADER *)base;
	if (dos->e_magic != IMAGE_DOS_SIGNATURE)
		return nullptr;
	auto *nt = (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return nullptr;

	const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
	uint8_t *first_hit = nullptr;
	size_t hits = 0;

	for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++)
	{
		if (memcmp(sec[i].Name, ".text", 5) != 0)
			continue;
		const uint8_t *start = base + sec[i].VirtualAddress;
		size_t len = sec[i].Misc.VirtualSize;
		if (len < pat.size())
			break;
		size_t limit = len - pat.size();
		uint8_t b0 = pat[0];
		uint8_t m0 = msk[0];
		for (size_t off = 0; off <= limit; off++)
		{
			if (m0 && start[off] != b0)
				continue;
			bool ok = true;
			for (size_t j = 1; j < pat.size(); j++)
			{
				if (msk[j] && start[off + j] != pat[j])
				{
					ok = false;
					break;
				}
			}
			if (ok)
			{
				if (!first_hit)
					first_hit = (uint8_t *)(start + off);
				hits++;
				if (hits >= 2)
					break;
			}
		}
		break;
	}

	if (out_matches)
		*out_matches = hits;
	return (hits == 1) ? first_hit : nullptr;
}

static bool WriteProtected(void *dst, const void *src, size_t size)
{
	DWORD old_prot = 0;
	if (!VirtualProtect(dst, size, PAGE_EXECUTE_READWRITE, &old_prot))
		return false;
	memcpy(dst, src, size);
	DWORD dummy = 0;
	VirtualProtect(dst, size, old_prot, &dummy);
	FlushInstructionCache(GetCurrentProcess(), dst, size);
	return true;
}

static void ResolvePaths()
{
	if (g_ini_path[0])
		return;
	char exe_path[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
	char *slash = strrchr(exe_path, '\\');
	if (slash)
		*(slash + 1) = '\0';
	snprintf(g_game_dir, sizeof(g_game_dir), "%s", exe_path);
	snprintf(g_ini_path, sizeof(g_ini_path), "%sREDELBE\\REDELBE.ini", exe_path);
	snprintf(g_rules_path, sizeof(g_rules_path), "%sREDELBE\\physics_rules.ini", exe_path);
	snprintf(g_ipc_txt_path, sizeof(g_ipc_txt_path), "%sREDELBE\\phys_ipc.txt", exe_path);
}

static bool ReadIniBool(const char *key, bool def_val)
{
	char buf[32] = {};
	GetPrivateProfileStringA("Uncensorship", key, def_val ? "true" : "false", buf, sizeof(buf), g_ini_path);
	if (_stricmp(buf, "true") == 0 || strcmp(buf, "1") == 0 || _stricmp(buf, "yes") == 0)
		return true;
	if (_stricmp(buf, "false") == 0 || strcmp(buf, "0") == 0 || _stricmp(buf, "no") == 0)
		return false;
	return def_val;
}

static void WriteIniBool(const char *key, bool val)
{
	WritePrivateProfileStringA("Uncensorship", key, val ? "true" : "false", g_ini_path);
}

static void WriteIniFloat(const char *key, float val)
{
	char buf[48] = {};
	if (fabsf(val - roundf(val)) < 1e-4f && fabsf(val) < 1e7f)
		snprintf(buf, sizeof(buf), "%.0f", val);
	else
		snprintf(buf, sizeof(buf), "%.4f", val);
	WritePrivateProfileStringA("Uncensorship", key, buf, g_ini_path);
}

static const char *RoleToStr(uint32_t role)
{
	switch (role)
	{
	case PHYS_ROLE_BREAST: return "breast";
	case PHYS_ROLE_BUTT:   return "butt";
	case PHYS_ROLE_OTHER:  return "other";
	case PHYS_ROLE_IGNORE: return "ignore";
	default:               return "auto";
	}
}

static uint32_t StrToRole(const char *s)
{
	if (!s || !*s) return PHYS_ROLE_AUTO;
	if (_stricmp(s, "breast") == 0) return PHYS_ROLE_BREAST;
	if (_stricmp(s, "butt") == 0)   return PHYS_ROLE_BUTT;
	if (_stricmp(s, "other") == 0)  return PHYS_ROLE_OTHER;
	if (_stricmp(s, "ignore") == 0 || _stricmp(s, "ign") == 0) return PHYS_ROLE_IGNORE;
	return PHYS_ROLE_AUTO;
}

static void LoadRulesLocked()
{
	memset(g_region_roles, 0, sizeof(g_region_roles));
	for (int i = 0; i < kNumRegionScales; i++)
	{
		g_region_overrides[i] = PersistentRegionOverride();
		g_param_overrides[i].clear();
	}

	char buf[32] = {};
	for (int i = 0; i < kNumRegionScales; i++)
	{
		char key[16];
		snprintf(key, sizeof(key), "id_%d", i);
		GetPrivateProfileStringA("Regions", key, "", buf, sizeof(buf), g_rules_path);
		if (buf[0])
			g_region_roles[i] = StrToRole(buf);
	}

	// Load [RegionOverrides]: id_<N>_scale / id_<N>_motion / id_<N>_bias
	std::vector<char> sec(32768, 0);
	DWORD n = GetPrivateProfileSectionA("RegionOverrides", sec.data(), (DWORD)sec.size(), g_rules_path);
	for (const char *p = sec.data(); p < sec.data() + n && *p; p += strlen(p) + 1)
	{
		int rid = -1;
		char kind[16] = {};
		float val = 0.0f;
		if (sscanf(p, "id_%d_%15[^=]=%f", &rid, kind, &val) == 3 &&
			rid >= 0 && rid < kNumRegionScales && isfinite(val))
		{
			if (_stricmp(kind, "scale") == 0)
			{
				g_region_overrides[rid].has_scale = true;
				g_region_overrides[rid].scale_pct = val;
			}
			else if (_stricmp(kind, "motion") == 0)
			{
				g_region_overrides[rid].has_motion = true;
				g_region_overrides[rid].motion_pct = val;
			}
			else if (_stricmp(kind, "bias") == 0)
			{
				g_region_overrides[rid].has_bias = true;
				g_region_overrides[rid].bias = val;
			}
		}
	}

	// Load [ParamOverrides]: id_<N>_0x<OFF>=<float>
	sec.assign(65536, 0);
	n = GetPrivateProfileSectionA("ParamOverrides", sec.data(), (DWORD)sec.size(), g_rules_path);
	for (const char *p = sec.data(); p < sec.data() + n && *p; p += strlen(p) + 1)
	{
		int rid = -1;
		unsigned off = 0;
		float val = 0.0f;
		if (sscanf(p, "id_%d_0x%x=%f", &rid, &off, &val) == 3 &&
			rid >= 0 && rid < kNumRegionScales && off <= 0x5BC && (off % 4 == 0) && isfinite(val))
		{
			g_param_overrides[rid][off] = val;
		}
	}
	RecomputeParamOverrideFlagLocked();
}

static void SaveRuleLocked(int region_id, uint32_t role)
{
	if (region_id < 0 || region_id >= kNumRegionScales)
		return;
	g_region_roles[region_id] = role;
	char key[16];
	snprintf(key, sizeof(key), "id_%d", region_id);
	WritePrivateProfileStringA("Regions", key, (role == PHYS_ROLE_AUTO) ? nullptr : RoleToStr(role), g_rules_path);
}

static float ComputeDampFloatFromPct(float pct)
{
	if (pct == 100.0f)
		return g_damp_orig;
	if (pct < 100.0f)
		return g_damp_orig * (pct / 100.0f);
	float t = (pct - 100.0f) / 15.0f;
	return g_damp_orig + t * (0.985f - g_damp_orig);
}

static bool IsRegionBreast(uint32_t region_id)
{
	if (region_id < (uint32_t)kNumRegionScales)
	{
		uint32_t role = g_region_roles[region_id];
		if (role == PHYS_ROLE_BREAST) return true;
		if (role == PHYS_ROLE_BUTT || role == PHYS_ROLE_OTHER || role == PHYS_ROLE_IGNORE) return false;
	}
	return region_id < 2;
}

static void ApplyUncensorLocked()
{
	if (!g_uncensor_ok || !g_uncensor_fn)
		return;
	static const uint8_t kAllowAll[3] = { 0xB0, 0x01, 0xC3 };
	WriteProtected(g_uncensor_fn, g_uncensor_blow ? kAllowAll : g_uncensor_orig, 3);
}

static void ApplyDampRawLocked(float raw)
{
	if (!isfinite(raw))
		return;
	g_damp_raw_val = raw;
	if (!g_damp_ok || !g_damp_ptr)
		return;
	WriteProtected(g_damp_ptr, &raw, sizeof(raw));
}

static void ApplyIntensityLocked()
{
	float base_scale  = g_breast_intensity_pct / 100.0f;
	float base_motion = g_motion_intensity_pct / 100.0f;
	float base_bias   = g_normal_bias;

	if (g_intensity_ok && g_region_scales && g_other_scale_ptr && g_region_bias && g_other_bias_ptr)
	{
		for (int i = 0; i < kNumRegionScales; i++)
		{
			uint32_t role = g_region_roles[i];
			if (role == PHYS_ROLE_IGNORE)
			{
				g_region_scales[i] = 1.0f;
				g_region_bias[i] = 0.0f;
			}
			else if (g_breasts_only)
			{
				bool b = IsRegionBreast((uint32_t)i);
				g_region_scales[i] = b ? base_scale : 1.0f;
				g_region_bias[i] = b ? base_bias : 0.0f;
			}
			else
			{
				g_region_scales[i] = base_scale;
				g_region_bias[i] = base_bias;
			}
		}
		*g_other_scale_ptr = g_breasts_only ? 1.0f : base_scale;
		*g_other_bias_ptr  = g_breasts_only ? 0.0f : base_bias;

		// Persistent per-region overrides (survive slot renumbering, battle start & restart)
		for (int i = 0; i < kNumRegionScales; i++)
		{
			if (g_region_overrides[i].has_scale)
				g_region_scales[i] = g_region_overrides[i].scale_pct / 100.0f;
			if (g_region_overrides[i].has_bias)
				g_region_bias[i] = g_region_overrides[i].bias;
		}

		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			if (!g_ipc.slots[s].active_flag)
				continue;
			uint32_t rid = g_ipc.slots[s].region_id;
			if (rid < (uint32_t)kNumRegionScales)
			{
				if (g_slot_meta[s].has_scale_override)
					g_region_scales[rid] = g_slot_meta[s].scale_override;
				if (g_slot_meta[s].has_bias_override)
					g_region_bias[rid] = g_slot_meta[s].bias_override;
			}
		}
	}

	if (g_motion_hook_ok && g_motion_scales && g_motion_other_ptr)
	{
		for (int i = 0; i < kNumRegionScales; i++)
		{
			uint32_t role = g_region_roles[i];
			if (role == PHYS_ROLE_IGNORE)
				g_motion_scales[i] = 1.0f;
			else if (g_breasts_only)
				g_motion_scales[i] = IsRegionBreast((uint32_t)i) ? base_motion : 1.0f;
			else
				g_motion_scales[i] = base_motion;
		}
		*g_motion_other_ptr = g_breasts_only ? 1.0f : base_motion;

		for (int i = 0; i < kNumRegionScales; i++)
		{
			if (g_region_overrides[i].has_motion)
				g_motion_scales[i] = g_region_overrides[i].motion_pct / 100.0f;
		}

		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			if (g_ipc.slots[s].active_flag && g_slot_meta[s].has_motion_override)
			{
				uint32_t rid = g_ipc.slots[s].region_id;
				if (rid < (uint32_t)kNumRegionScales)
					g_motion_scales[rid] = g_slot_meta[s].motion_override;
			}
		}
	}
}

static void WriteIpcTxt()
{
	FILE *f = fopen(g_ipc_txt_path, "w");
	if (!f)
		return;
	fprintf(f, "pid=%lu\n", (unsigned long)GetCurrentProcessId());
	fprintf(f, "addr=0x%llx\n", (unsigned long long)(uintptr_t)&g_ipc);
	fprintf(f, "size=%zu\n", sizeof(g_ipc));
	fprintf(f, "slot_count=%d\n", kMaxPhysSlots);
	fprintf(f, "slot_size=%zu\n", sizeof(PhysIpcSlot));
	fprintf(f, "slots_off=%zu\n", offsetof(PhysIpcBlock, slots));
	fprintf(f, "cmd_seq_off=%zu\n", offsetof(PhysIpcBlock, cmd_seq));
	fprintf(f, "tracked_count=%d\n", kMaxTrackedFloats);
	fprintf(f, "tracked_offsets=");
	for (int i = 0; i < kMaxTrackedFloats; i++)
		fprintf(f, "%s0x%x", (i == 0) ? "" : ",", (unsigned)kTrackedOffsets[i]);
	fprintf(f, "\n");
	fclose(f);
}

static SavedPoke *FindSavedPokeLocked(void *ptr, uint32_t offset)
{
	for (size_t i = 0; i < g_saved_pokes.size(); i++)
	{
		if (g_saved_pokes[i].ptr == ptr && g_saved_pokes[i].offset == offset)
			return &g_saved_pokes[i];
	}
	return nullptr;
}

static void QueueSlotPokeLocked(int slot, uint32_t offset, float val, bool is_reset)
{
	if (slot < 0 || slot >= kMaxPhysSlots || offset > 0x5BC || (offset % 4 != 0))
		return;
	uint64_t ptr64 = g_ipc.slots[slot].ptr;
	if (!ptr64)
		return;
	SlotMeta &m = g_slot_meta[slot];
	for (size_t i = 0; i < m.pending_pokes.size(); i++)
	{
		if (m.pending_pokes[i].expected_ptr == ptr64 && m.pending_pokes[i].offset == offset)
		{
			m.pending_pokes[i].val = val;
			m.pending_pokes[i].is_reset = is_reset;
			goto update_cache;
		}
	}
	m.pending_pokes.push_back({ ptr64, offset, val, is_reset });
	g_has_pending_slot_ops.store(true, std::memory_order_release);
update_cache:
	int pi = FindParamDefIndex(offset);
	if (pi >= 0 && m.has_cached_params)
	{
		if (is_reset)
		{
			SavedPoke *sp = FindSavedPokeLocked((void *)(uintptr_t)ptr64, offset);
			if (sp)
				m.cached_params[pi] = sp->orig_val;
		}
		else
		{
			m.cached_params[pi] = val;
		}
	}
}

// Mirror SetParams (0x35bb4e8..0x35bb508): keep squared shadows +0x444/+0x44C in sync.
static inline void SyncDerivedSquare(uint8_t *obj, uint32_t off, float v)
{
	if (off == 0x440 || off == 0x448)
	{
		float sq = v * v;
		memcpy(obj + (off + 4), &sq, sizeof(float));
	}
}

// Called strictly from SoftBodyUpdate_Patched while obj is guaranteed live!
static void ApplyQueuedSlotOpsLocked(uint8_t *obj, int slot)
{
	uint64_t ptr64 = (uint64_t)(uintptr_t)obj;
	SlotMeta &m = g_slot_meta[slot];

	if (m.pending_reset_all)
	{
		if (m.pending_reset_all_ptr == ptr64)
		{
			g_saved_pokes.erase(
				std::remove_if(g_saved_pokes.begin(), g_saved_pokes.end(),
					[obj](const SavedPoke &sp) {
						if (sp.ptr != obj)
							return false;
						memcpy(obj + sp.offset, &sp.orig_val, sizeof(float));
						SyncDerivedSquare(obj, sp.offset, sp.orig_val);
						return true;
					}),
				g_saved_pokes.end());
			m.last_param_cache_ms = 0;
		}
		m.pending_reset_all = false;
		m.pending_reset_all_ptr = 0;
	}

	if (!m.pending_pokes.empty())
	{
		for (size_t i = 0; i < m.pending_pokes.size(); i++)
		{
			const PendingPoke &pp = m.pending_pokes[i];
			if (pp.expected_ptr != ptr64 || pp.offset > 0x5BC || (pp.offset % 4 != 0))
				continue;
			if (pp.is_reset)
			{
				g_saved_pokes.erase(
					std::remove_if(g_saved_pokes.begin(), g_saved_pokes.end(),
						[obj, &pp](const SavedPoke &sp) {
							if (sp.ptr != obj || sp.offset != pp.offset)
								return false;
							memcpy(obj + sp.offset, &sp.orig_val, sizeof(float));
							SyncDerivedSquare(obj, sp.offset, sp.orig_val);
							return true;
						}),
					g_saved_pokes.end());
			}
			else
			{
				if (!FindSavedPokeLocked(obj, pp.offset) && g_saved_pokes.size() < kMaxSavedPokes)
				{
					float orig = 0.0f;
					memcpy(&orig, obj + pp.offset, sizeof(float));
					g_saved_pokes.push_back({ obj, pp.offset, orig });
				}
				memcpy(obj + pp.offset, &pp.val, sizeof(float));
				SyncDerivedSquare(obj, pp.offset, pp.val);
			}
		}
		m.pending_pokes.clear();
		m.last_param_cache_ms = 0;
	}

	if (m.has_pending_impulse)
	{
		if (m.pending_impulse_ptr == ptr64)
		{
			float v[3] = {};
			memcpy(v, obj + 0x54C, sizeof(v));
			v[0] += m.pending_impulse[0];
			v[1] += m.pending_impulse[1];
			v[2] += m.pending_impulse[2];
			memcpy(obj + 0x54C, v, sizeof(v));
		}
		m.has_pending_impulse = false;
		m.pending_impulse_ptr = 0;
		m.pending_impulse[0] = m.pending_impulse[1] = m.pending_impulse[2] = 0.0f;
	}
}

static void RestorePokesLocked()
{
	// Queue safe reset-all on active slots (never dereference freed pointers!)
	for (int s = 0; s < kMaxPhysSlots; s++)
	{
		if (g_ipc.slots[s].active_flag && g_ipc.slots[s].ptr)
		{
			g_slot_meta[s].pending_pokes.clear();
			g_slot_meta[s].pending_reset_all = true;
			g_slot_meta[s].pending_reset_all_ptr = g_ipc.slots[s].ptr;
			g_has_pending_slot_ops.store(true, std::memory_order_release);
		}
	}
}

// Auto-apply persisted per-region [ParamOverrides] onto obj on game thread (survives battle start / SetParams resets).
static void ApplySavedParamOverridesLocked(uint8_t *obj, uint32_t region_id, int slot)
{
	if (region_id >= (uint32_t)kNumRegionScales)
		return;
	const auto &ov_map = g_param_overrides[region_id];
	if (ov_map.empty())
		return;
	bool changed_any = false;
	for (const auto &kv : ov_map)
	{
		uint32_t off = kv.first;
		float val = kv.second;
		if (off > 0x5BC || (off % 4 != 0) || !isfinite(val))
			continue;
		float cur = 0.0f;
		memcpy(&cur, obj + off, sizeof(float));
		if (memcmp(&cur, &val, sizeof(float)) == 0)
			continue;
		if (!FindSavedPokeLocked(obj, off) && g_saved_pokes.size() < kMaxSavedPokes)
			g_saved_pokes.push_back({ obj, off, cur });
		memcpy(obj + off, &val, sizeof(float));
		SyncDerivedSquare(obj, off, val);
		changed_any = true;
	}
	if (changed_any && slot >= 0 && slot < kMaxPhysSlots)
		g_slot_meta[slot].last_param_cache_ms = 0;
}

static void WriteRulesSectionsSnapshot(
	const uint32_t roles[kNumRegionScales],
	const PersistentRegionOverride reg_ov[kNumRegionScales],
	const std::vector<std::pair<std::string, float>> &param_ov_list)
{
	for (int i = 0; i < kNumRegionScales; i++)
	{
		char key[16];
		snprintf(key, sizeof(key), "id_%d", i);
		WritePrivateProfileStringA("Regions", key, (roles[i] == PHYS_ROLE_AUTO) ? nullptr : RoleToStr(roles[i]), g_rules_path);
	}

	std::string sec_ro;
	char line[96];
	for (int i = 0; i < kNumRegionScales; i++)
	{
		if (reg_ov[i].has_scale)
		{
			snprintf(line, sizeof(line), "id_%d_scale=%.6g", i, (double)reg_ov[i].scale_pct);
			sec_ro.append(line); sec_ro.push_back('\0');
		}
		if (reg_ov[i].has_motion)
		{
			snprintf(line, sizeof(line), "id_%d_motion=%.6g", i, (double)reg_ov[i].motion_pct);
			sec_ro.append(line); sec_ro.push_back('\0');
		}
		if (reg_ov[i].has_bias)
		{
			snprintf(line, sizeof(line), "id_%d_bias=%.6g", i, (double)reg_ov[i].bias);
			sec_ro.append(line); sec_ro.push_back('\0');
		}
	}
	sec_ro.push_back('\0');
	WritePrivateProfileSectionA("RegionOverrides", sec_ro.data(), g_rules_path);

	std::string sec_po;
	for (const auto &kv : param_ov_list)
	{
		snprintf(line, sizeof(line), "%s=%.6g", kv.first.c_str(), (double)kv.second);
		sec_po.append(line); sec_po.push_back('\0');
	}
	sec_po.push_back('\0');
	WritePrivateProfileSectionA("ParamOverrides", sec_po.data(), g_rules_path);
}

static void BuildParamOverrideSnapshotLocked(std::vector<std::pair<std::string, float>> &out)
{
	out.clear();
	char key[32];
	for (int r = 0; r < kNumRegionScales; r++)
	{
		for (const auto &kv : g_param_overrides[r])
		{
			snprintf(key, sizeof(key), "id_%d_0x%03X", r, (unsigned)kv.first);
			out.push_back({ key, kv.second });
		}
	}
}

static void WriteIniSettingsSnapshot(
	bool unc_blow, float intensity_pct, float motion_pct, float normal_bias,
	float damp_pct, bool damp_raw_custom, float damp_raw, bool breasts_only,
	bool auto_save, bool write_rules, const uint32_t roles[kNumRegionScales],
	const PersistentRegionOverride reg_ov[kNumRegionScales],
	const std::vector<std::pair<std::string, float>> &param_ov_list)
{
	WriteIniBool("uncensor_loli_blow", unc_blow);
	WriteIniFloat("breast_intensity", intensity_pct);
	WriteIniFloat("motion_intensity", motion_pct);
	WriteIniFloat("softbody_normal_bias", normal_bias);
	WriteIniFloat("breast_damp", damp_pct);
	if (damp_raw_custom)
		WriteIniFloat("softbody_damp_raw", damp_raw);
	else
		WritePrivateProfileStringA("Uncensorship", "softbody_damp_raw", nullptr, g_ini_path);
	WriteIniBool("softbody_breasts_only", breasts_only);
	WriteIniBool("physics_auto_save", auto_save);
	if (write_rules)
		WriteRulesSectionsSnapshot(roles, reg_ov, param_ov_list);
}

static void SaveIniLocked()
{
	ResolvePaths();
	std::vector<std::pair<std::string, float>> param_ov_list;
	BuildParamOverrideSnapshotLocked(param_ov_list);
	WriteIniSettingsSnapshot(
		g_uncensor_blow, g_breast_intensity_pct, g_motion_intensity_pct, g_normal_bias,
		g_breast_damp_pct, g_damp_raw_custom, g_damp_raw_val, g_breasts_only,
		g_auto_save, true, g_region_roles, g_region_overrides, param_ov_list);
	g_dirty = false;
	g_rules_dirty = false;
}

static void ProcessPendingCommandLocked()
{
	uint32_t seq = g_ipc.cmd_seq;
	if (seq == g_ipc.cmd_ack)
		return;

	uint32_t cmd = g_ipc.cmd_type;
	int32_t arg_i = g_ipc.cmd_arg_i;
	int32_t arg_i2 = g_ipc.cmd_arg_i2;
	uint32_t arg_u = g_ipc.cmd_arg_u;
	float arg_f = g_ipc.cmd_arg_f;
	ULONGLONG now_ms = GetTickCount64();

	switch (cmd)
	{
	case CMD_SET_INTENSITY_PCT:
		if (isfinite(arg_f))
		{
			g_breast_intensity_pct = arg_f;
			ApplyIntensityLocked();
		}
		break;
	case CMD_SET_DAMP_PCT:
		if (isfinite(arg_f))
		{
			g_breast_damp_pct = arg_f;
			ApplyDampRawLocked(ComputeDampFloatFromPct(arg_f));
		}
		break;
	case CMD_SET_DAMP_RAW:
		ApplyDampRawLocked(arg_f);
		break;
	case CMD_SET_BREASTS_ONLY:
		g_breasts_only = (arg_i != 0);
		ApplyIntensityLocked();
		break;
	case CMD_SET_UNCENSOR:
		g_uncensor_blow = (arg_i != 0);
		ApplyUncensorLocked();
		break;
	case CMD_SET_REGION_ROLE:
		SaveRuleLocked(arg_i, (uint32_t)arg_i2);
		ApplyIntensityLocked();
		break;
	case CMD_SET_REGION_SCALE:
		if (arg_i < 0)
		{
			for (int s = 0; s < kMaxPhysSlots; s++)
				g_slot_meta[s].has_scale_override = false;
		}
		else if (arg_i < kMaxPhysSlots && isfinite(arg_f))
		{
			g_slot_meta[arg_i].has_scale_override = true;
			g_slot_meta[arg_i].scale_override = arg_f / 100.0f;
		}
		ApplyIntensityLocked();
		break;
	case CMD_CLEAR_SCALES:
		for (int s = 0; s < kMaxPhysSlots; s++)
			g_slot_meta[s].has_scale_override = false;
		ApplyIntensityLocked();
		break;
	case CMD_POKE_FLOAT:
		if (arg_u <= 0x5BC && (arg_u % 4 == 0) && isfinite(arg_f))
		{
			if (arg_i < 0)
			{
				for (int s = 0; s < kMaxPhysSlots; s++)
				{
					if (IsSlotLiveLocked(s, now_ms))
						QueueSlotPokeLocked(s, arg_u, arg_f, false);
				}
			}
			else if (IsSlotLiveLocked(arg_i, now_ms))
			{
				QueueSlotPokeLocked(arg_i, arg_u, arg_f, false);
			}
		}
		break;
	case CMD_POKE_U32:
		if (arg_u <= 0x5BC && (arg_u % 4 == 0))
		{
			float fval = 0.0f;
			uint32_t uval = (uint32_t)arg_i2;
			memcpy(&fval, &uval, sizeof(float));
			if (arg_i < 0)
			{
				for (int s = 0; s < kMaxPhysSlots; s++)
				{
					if (IsSlotLiveLocked(s, now_ms))
						QueueSlotPokeLocked(s, arg_u, fval, false);
				}
			}
			else if (IsSlotLiveLocked(arg_i, now_ms))
			{
				QueueSlotPokeLocked(arg_i, arg_u, fval, false);
			}
		}
		break;
	case CMD_RESTORE_POKES:
		RestorePokesLocked();
		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			g_slot_meta[s].has_scale_override = false;
			g_slot_meta[s].has_motion_override = false;
			g_slot_meta[s].has_bias_override = false;
		}
		ApplyIntensityLocked();
		break;
	case CMD_SAVE_INI:
		SaveIniLocked();
		break;
	case CMD_RELOAD_RULES:
		LoadRulesLocked();
		ApplyIntensityLocked();
		break;
	case CMD_RESET_STATS:
		g_branch_a_hits.store(0);
		g_branch_b_hits.store(0);
		g_branch_c_hits.store(0);
		if (g_detour_total_ptr) *g_detour_total_ptr = 0;
		if (g_detour_lt2_ptr)   *g_detour_lt2_ptr = 0;
		if (g_detour_ge2_ptr)   *g_detour_ge2_ptr = 0;
		g_saved_pokes.clear();
		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			memset(&g_ipc.slots[s], 0, sizeof(PhysIpcSlot));
			g_slot_meta[s] = SlotMeta();
		}
		break;
	default:
		break;
	}

	g_ipc.cmd_ack = seq;
}

static void PublishIpcHeaderLocked(ULONGLONG now_ms)
{
	g_ipc.uncensor_ok = g_uncensor_ok ? 1u : 0u;
	g_ipc.intensity_ok = g_intensity_ok ? 1u : 0u;
	g_ipc.damp_ok = g_damp_ok ? 1u : 0u;
	g_ipc.update_hook_ok = g_update_hook_ok ? 1u : 0u;
	g_ipc.branch_a_hits = g_branch_a_hits.load();
	g_ipc.branch_b_hits = g_branch_b_hits.load();
	g_ipc.branch_c_hits = g_branch_c_hits.load();
	g_ipc.detour_total_hits = g_detour_total_ptr ? *g_detour_total_ptr : 0;
	g_ipc.detour_lt2_hits = g_detour_lt2_ptr ? *g_detour_lt2_ptr : 0;
	g_ipc.detour_ge2_hits = g_detour_ge2_ptr ? *g_detour_ge2_ptr : 0;
	g_ipc.cur_intensity_pct = g_breast_intensity_pct;
	g_ipc.cur_damp_pct = g_breast_damp_pct;
	g_ipc.cur_damp_raw = g_damp_raw_val;
	g_ipc.orig_damp_raw = g_damp_orig;
	g_ipc.cur_breasts_only = g_breasts_only ? 1u : 0u;
	g_ipc.cur_uncensor = g_uncensor_blow ? 1u : 0u;

	bool pruned = false;
	for (int s = 0; s < kMaxPhysSlots; s++)
	{
		if (g_ipc.slots[s].active_flag && (now_ms - g_ipc.slots[s].last_seen_ms) > 5000)
		{
			g_ipc.slots[s].active_flag = 0;
			g_ipc.slots[s].hits_per_sec = 0;
			g_slot_meta[s].has_scale_override = false;
			g_slot_meta[s].has_motion_override = false;
			g_slot_meta[s].has_bias_override = false;
			pruned = true;
		}
		else if (g_ipc.slots[s].active_flag)
		{
			uint32_t rid = g_ipc.slots[s].region_id;
			g_ipc.slots[s].role = (rid < (uint32_t)kNumRegionScales) ? g_region_roles[rid] : PHYS_ROLE_AUTO;
			if (g_region_scales)
				g_ipc.slots[s].applied_scale = (rid < (uint32_t)kNumRegionScales) ? g_region_scales[rid] : *g_other_scale_ptr;
		}
	}
	if (pruned)
	{
		PruneDeadPokesLocked(now_ms);
		ApplyIntensityLocked();
	}
	g_ipc.active_pokes = (uint32_t)g_saved_pokes.size();

	g_ipc.seq++;
	g_last_ipc_publish_ms = now_ms;
}

static void SoftBodyUpdate_Patched(void *self, void *arg2, void *arg3, void *arg4, int region_idx)
{
	uint8_t *obj = (uint8_t *)self;
	uint32_t region_id = 0;
	uint32_t flags = 0;
	uint32_t n24 = 0, n2c = 0;
	uint32_t branch = 2;

	if (obj)
	{
		memcpy(&region_id, obj + 0x18, 4);
		memcpy(&flags, obj + 0x1C, 4);
		memcpy(&n24, obj + 0x24, 4);
		memcpy(&n2c, obj + 0x2C, 4);

		uint64_t ptr64_pre = (uint64_t)(uintptr_t)obj;
		if (g_has_pending_slot_ops.load(std::memory_order_acquire) || g_has_any_param_override.load(std::memory_order_acquire))
		{
			std::lock_guard<std::mutex> lk(g_mutex);
			int matched = -1;
			bool any_pending = false;
			for (int i = 0; i < kMaxPhysSlots; i++)
			{
				if (g_ipc.slots[i].active_flag && g_ipc.slots[i].ptr == ptr64_pre)
				{
					matched = i;
					ApplyQueuedSlotOpsLocked(obj, i);
				}
				const SlotMeta &sm = g_slot_meta[i];
				if (sm.pending_reset_all || !sm.pending_pokes.empty() || sm.has_pending_impulse)
					any_pending = true;
			}
			if (!any_pending)
				g_has_pending_slot_ops.store(false, std::memory_order_relaxed);
			// Re-apply saved per-region [ParamOverrides] even on brand-new SoftBody* (battle start / reload)
			ApplySavedParamOverridesLocked(obj, region_id, matched);
		}
		if ((flags >> 13) & 1)
		{
			branch = 0;
			g_branch_a_hits.fetch_add(1, std::memory_order_relaxed);
		}
		else if ((flags & 0x18000u) == 0)
		{
			branch = 1;
			g_branch_b_hits.fetch_add(1, std::memory_order_relaxed);
		}
		else
		{
			branch = 2;
			g_branch_c_hits.fetch_add(1, std::memory_order_relaxed);
		}
	}

	g_orig_softbody_update(self, arg2, arg3, arg4, region_idx);

	if (!obj)
		return;

	ULONGLONG now_ms = GetTickCount64();
	std::lock_guard<std::mutex> lk(g_mutex);
	ProcessPendingCommandLocked();

	uint64_t ptr64 = (uint64_t)(uintptr_t)obj;
	int slot = -1;
	int free_slot = -1;
	int oldest_slot = 0;
	ULONGLONG oldest_ms = (ULONGLONG)-1;

	for (int i = 0; i < kMaxPhysSlots; i++)
	{
		if (g_ipc.slots[i].active_flag && g_ipc.slots[i].ptr == ptr64)
		{
			slot = i;
			break;
		}
		if (!g_ipc.slots[i].active_flag && free_slot < 0)
			free_slot = i;
		if (g_ipc.slots[i].last_seen_ms < oldest_ms)
		{
			oldest_ms = g_ipc.slots[i].last_seen_ms;
			oldest_slot = i;
		}
	}
	if (slot < 0)
	{
		slot = (free_slot >= 0) ? free_slot : oldest_slot;
		memset(&g_ipc.slots[slot], 0, sizeof(PhysIpcSlot));
		g_slot_meta[slot] = SlotMeta();
		g_slot_meta[slot].window_start_ms = now_ms;
		g_ipc.slots[slot].ptr = ptr64;
		g_ipc.slots[slot].active_flag = 1;
	}

	PhysIpcSlot &s = g_ipc.slots[slot];
	SlotMeta &m = g_slot_meta[slot];
	s.region_id = region_id;
	s.region_idx = region_idx;
	s.flags = flags;
	s.num_nodes_24 = n24;
	s.num_nodes_2c = n2c;
	s.branch = branch;
	s.total_hits++;
	s.last_seen_ms = now_ms;
	m.window_hits++;
	if (now_ms - m.window_start_ms >= 500)
	{
		double dt = (double)(now_ms - m.window_start_ms) / 1000.0;
		s.hits_per_sec = (uint32_t)(dt > 0.0 ? (m.window_hits / dt) : 0.0);
		m.window_start_ms = now_ms;
		m.window_hits = 0;
	}

	for (int i = 0; i < kMaxTrackedFloats; i++)
		SafeReadFloat(obj, kTrackedOffsets[i], s.tracked[i]);

	// Cache oscillator & per-frame accel directly on game thread (no cross-thread RPM!)
	memcpy(m.cached_osc_pos, obj + 0x540, sizeof(m.cached_osc_pos));
	memcpy(m.cached_osc_vel, obj + 0x54C, sizeof(m.cached_osc_vel));
	memcpy(&m.cached_accel_mag, obj + 0x4A4, sizeof(float));
	memcpy(m.cached_accel_dir, obj + 0x4B0, sizeof(m.cached_accel_dir));
	if (extra_overlay_is_open() && (!m.has_cached_params || (now_ms - m.last_param_cache_ms) >= 33))
	{
		for (int i = 0; i < kSoftParamCount; i++)
			memcpy(&m.cached_params[i], obj + kSoftParamDefs[i].offset, sizeof(float));
		m.has_cached_params = true;
		m.last_param_cache_ms = now_ms;
	}

	float px = m.cached_osc_pos[0], py = m.cached_osc_pos[1], pz = m.cached_osc_pos[2];
	float vx = m.cached_osc_vel[0], vy = m.cached_osc_vel[1], vz = m.cached_osc_vel[2];
	s.vel_mag = sqrtf(vx * vx + vy * vy + vz * vz);
	if (m.has_prev_pos)
	{
		float dx = px - m.prev_pos[0], dy = py - m.prev_pos[1], dz = pz - m.prev_pos[2];
		s.disp_mag = sqrtf(dx * dx + dy * dy + dz * dz);
	}
	else
	{
		s.disp_mag = 0.0f;
		m.has_prev_pos = true;
	}
	m.prev_pos[0] = px; m.prev_pos[1] = py; m.prev_pos[2] = pz;

	if (now_ms - g_last_ipc_publish_ms >= 50)
		PublishIpcHeaderLocked(now_ms);
}

static void InstallUncensorLocked()
{
	const char *sig_caller =
		"48 83 83 A8 35 00 00 04 E8 ?? ?? ?? ?? "
		"48 05 ?? ?? ?? ?? 80 38 00 74 1B "
		"0F B6 8B 60 35 00 00 80 F1 01 E8 ?? ?? ?? ?? "
		"48 8B C8 E8 ?? ?? ?? ?? 84 C0 74 4B";

	size_t hits = 0;
	uint8_t *caller = ScanTextSection(sig_caller, &hits);
	if (!caller)
	{
		DPRINTF("physics_uncensor: uncensor_loli_blow sig not unique (hits=%llu).\n", (unsigned long long)hits);
		return;
	}

	int32_t rel = 0;
	memcpy(&rel, caller + 43, sizeof(rel));
	uint8_t *target = caller + 47 + rel;

	static const uint8_t kExpectPrologue[7] = { 0x89, 0x54, 0x24, 0x10, 0x57, 0x48, 0x83 };
	if (memcmp(target, kExpectPrologue, sizeof(kExpectPrologue)) != 0)
	{
		DPRINTF("physics_uncensor: uncensor target prologue mismatch @ %p.\n", target);
		return;
	}

	memcpy(g_uncensor_orig, target, 3);
	g_uncensor_fn = target;
	g_uncensor_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	g_ipc.uncensor_rva = (uint64_t)((uintptr_t)target - base);
	DPRINTF("physics_uncensor: uncensor_loli_blow target @ RVA 0x%llx OK.\n",
		(unsigned long long)g_ipc.uncensor_rva);
}

static void InstallDampLocked()
{
	const char *sig_damp =
		"F3 0F 10 0D ?? ?? ?? ?? F3 0F 59 E4 F3 0F 59 E9 F3 0F 59 D9 F3 0F 59 E0";

	size_t hits = 0;
	uint8_t *hit = ScanTextSection(sig_damp, &hits);
	if (!hit)
	{
		DPRINTF("physics_uncensor: breast_damp sig not unique (hits=%llu).\n", (unsigned long long)hits);
		return;
	}

	int32_t rel = 0;
	memcpy(&rel, hit + 4, sizeof(rel));
	float *fptr = (float *)(hit + 8 + rel);
	float cur = *fptr;
	if (!(fabsf(cur - 0.89f) < 0.01f))
	{
		DPRINTF("physics_uncensor: breast_damp float mismatch (got %.5f).\n", cur);
		return;
	}

	g_damp_ptr = fptr;
	g_damp_orig = cur;
	g_damp_raw_val = cur;
	g_damp_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	g_ipc.damp_rva = (uint64_t)((uintptr_t)fptr - base);
	DPRINTF("physics_uncensor: breast_damp @ RVA 0x%llx (orig=%.4f) OK.\n",
		(unsigned long long)g_ipc.damp_rva, cur);
}

struct StubBuilder
{
	uint8_t *buf;
	size_t pos;
	void b(uint8_t v) { buf[pos++] = v; }
	void bs(const uint8_t *p, size_t n) { memcpy(buf + pos, p, n); pos += n; }
	void u32(uint32_t v) { memcpy(buf + pos, &v, 4); pos += 4; }
	void u64(uint64_t v) { memcpy(buf + pos, &v, 8); pos += 8; }
	size_t emit_rip_disp32(size_t target_off)
	{
		size_t fix = pos;
		int32_t rel = (int32_t)(target_off - (pos + 4));
		memcpy(buf + pos, &rel, 4);
		pos += 4;
		return fix;
	}
};

static void InstallIntensityLocked()
{
	const char *sig_int =
		"F3 0F 11 9C 0A 00 01 00 00 "
		"0F 28 E3 F3 0F 59 E5 0F 28 EB F3 0F 59 6C 0A 74 "
		"0F 28 C4 F3 0F 59 DE";

	size_t hits = 0;
	uint8_t *hit = ScanTextSection(sig_int, &hits);
	if (!hit)
	{
		DPRINTF("physics_uncensor: breast_intensity sig not unique (hits=%llu).\n", (unsigned long long)hits);
		return;
	}

	uint8_t *patch_addr = hit + 9;
	static const uint8_t kOrig16[16] = {
		0x0F, 0x28, 0xE3,
		0xF3, 0x0F, 0x59, 0xE5,
		0x0F, 0x28, 0xEB,
		0xF3, 0x0F, 0x59, 0x6C, 0x0A, 0x74
	};
	if (memcmp(patch_addr, kOrig16, sizeof(kOrig16)) != 0)
	{
		DPRINTF("physics_uncensor: breast_intensity original bytes mismatch.\n");
		return;
	}

	uint8_t *stub = (uint8_t *)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if (!stub)
	{
		DPRINTF("physics_uncensor: VirtualAlloc failed for intensity stub.\n");
		return;
	}
	memset(stub, 0xCC, 4096);

	constexpr size_t kOffTotal     = 0x100;
	constexpr size_t kOffLt2       = 0x108;
	constexpr size_t kOffGe2       = 0x110;
	constexpr size_t kOffTable     = 0x120;
	constexpr size_t kOffOther     = 0x1A0;
	constexpr size_t kOffBiasTable = 0x1C0;
	constexpr size_t kOffBiasOther = 0x240;

	StubBuilder sb = { stub, 0 };
	sb.b(0x9C); sb.b(0x50); sb.b(0x41); sb.b(0x50);
	sb.b(0xF0); sb.b(0x48); sb.b(0xFF); sb.b(0x05); sb.emit_rip_disp32(kOffTotal);
	sb.b(0x8B); sb.b(0x43); sb.b(0x18);
	sb.b(0x83); sb.b(0xF8); sb.b(0x02);
	sb.b(0x73); size_t jae_ge2 = sb.pos; sb.b(0x00);
	sb.b(0xF0); sb.b(0x48); sb.b(0xFF); sb.b(0x05); sb.emit_rip_disp32(kOffLt2);
	sb.b(0xEB); size_t jmp_scale = sb.pos; sb.b(0x00);
	stub[jae_ge2] = (uint8_t)(sb.pos - (jae_ge2 + 1));
	sb.b(0xF0); sb.b(0x48); sb.b(0xFF); sb.b(0x05); sb.emit_rip_disp32(kOffGe2);
	stub[jmp_scale] = (uint8_t)(sb.pos - (jmp_scale + 1));
	sb.b(0x83); sb.b(0xF8); sb.b(0x20);
	sb.b(0x73); size_t jae_other = sb.pos; sb.b(0x00);
	// xmm3 = xmm3 * g_region_scales[eax] + g_region_bias[eax]
	sb.b(0x4C); sb.b(0x8D); sb.b(0x05); sb.emit_rip_disp32(kOffTable);
	sb.b(0xF3); sb.b(0x41); sb.b(0x0F); sb.b(0x59); sb.b(0x1C); sb.b(0x80);
	sb.b(0x4C); sb.b(0x8D); sb.b(0x05); sb.emit_rip_disp32(kOffBiasTable);
	sb.b(0xF3); sb.b(0x41); sb.b(0x0F); sb.b(0x58); sb.b(0x1C); sb.b(0x80);
	sb.b(0xEB); size_t jmp_orig = sb.pos; sb.b(0x00);
	stub[jae_other] = (uint8_t)(sb.pos - (jae_other + 1));
	// xmm3 = xmm3 * g_other_scale + g_other_bias
	sb.b(0xF3); sb.b(0x0F); sb.b(0x59); sb.b(0x1D); sb.emit_rip_disp32(kOffOther);
	sb.b(0xF3); sb.b(0x0F); sb.b(0x58); sb.b(0x1D); sb.emit_rip_disp32(kOffBiasOther);
	stub[jmp_orig] = (uint8_t)(sb.pos - (jmp_orig + 1));
	sb.b(0x41); sb.b(0x58); sb.b(0x58); sb.b(0x9D);
	sb.bs(kOrig16, sizeof(kOrig16));
	sb.b(0xFF); sb.b(0x25); sb.u32(0);
	sb.u64((uint64_t)(uintptr_t)(patch_addr + 16));

	g_detour_total_ptr = (uint64_t *)(stub + kOffTotal);
	g_detour_lt2_ptr   = (uint64_t *)(stub + kOffLt2);
	g_detour_ge2_ptr   = (uint64_t *)(stub + kOffGe2);
	g_region_scales    = (float *)(stub + kOffTable);
	g_other_scale_ptr  = (float *)(stub + kOffOther);
	g_region_bias      = (float *)(stub + kOffBiasTable);
	g_other_bias_ptr   = (float *)(stub + kOffBiasOther);
	*g_detour_total_ptr = 0;
	*g_detour_lt2_ptr = 0;
	*g_detour_ge2_ptr = 0;
	for (int i = 0; i < kNumRegionScales; i++)
	{
		g_region_scales[i] = 1.0f;
		g_region_bias[i] = 0.0f;
	}
	*g_other_scale_ptr = 1.0f;
	*g_other_bias_ptr = 0.0f;
	FlushInstructionCache(GetCurrentProcess(), stub, 0x300);

	uint8_t jmp16[16] = {
		0xFF, 0x25, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x90, 0x90
	};
	uint64_t stub_addr = (uint64_t)(uintptr_t)stub;
	memcpy(jmp16 + 6, &stub_addr, sizeof(stub_addr));
	if (!WriteProtected(patch_addr, jmp16, sizeof(jmp16)))
	{
		VirtualFree(stub, 0, MEM_RELEASE);
		g_detour_total_ptr = g_detour_lt2_ptr = g_detour_ge2_ptr = nullptr;
		g_region_scales = g_other_scale_ptr = nullptr;
		g_region_bias = g_other_bias_ptr = nullptr;
		DPRINTF("physics_uncensor: failed to patch breast_intensity @ %p.\n", patch_addr);
		return;
	}

	g_intensity_stub = stub;
	g_intensity_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	g_ipc.intensity_rva = (uint64_t)((uintptr_t)patch_addr - base);
	DPRINTF("physics_uncensor: breast_intensity detour @ RVA 0x%llx OK (stub=%p, code=%lluB).\n",
		(unsigned long long)g_ipc.intensity_rva, stub, (unsigned long long)sb.pos);
}

static void InstallMotionHookLocked()
{
	// Loop 2 secondary displacement add (r10b != 0 path): 0x35b2dd3 (19 bytes)
	static const char *kSigA = "0F 28 C6 0F 28 CD F3 0F 58 42 30 F3 0F 11 42 30 0F 28 C4";
	// Loop 2 primary 3D deformation add (all 205 nodes): 0x35b2e07 (19 bytes)
	static const char *kSigB = "F3 0F 58 5A 30 F3 44 0F 10 BD A4 01 00 00 F3 0F 11 5A 30";

	static const uint8_t kOrigA[19] = {
		0x0F, 0x28, 0xC6, 0x0F, 0x28, 0xCD,
		0xF3, 0x0F, 0x58, 0x42, 0x30,
		0xF3, 0x0F, 0x11, 0x42, 0x30,
		0x0F, 0x28, 0xC4
	};
	static const uint8_t kOrigB[19] = {
		0xF3, 0x0F, 0x58, 0x5A, 0x30,
		0xF3, 0x44, 0x0F, 0x10, 0xBD, 0xA4, 0x01, 0x00, 0x00,
		0xF3, 0x0F, 0x11, 0x5A, 0x30
	};

	size_t hits_a = 0, hits_b = 0;
	uint8_t *patch_a = ScanTextSection(kSigA, &hits_a);
	uint8_t *patch_b = ScanTextSection(kSigB, &hits_b);
	if (!patch_a || !patch_b)
	{
		DPRINTF("physics_uncensor: Loop2 sig not unique (A=%llu, B=%llu).\n",
			(unsigned long long)hits_a, (unsigned long long)hits_b);
		return;
	}
	if (memcmp(patch_a, kOrigA, sizeof(kOrigA)) != 0 || memcmp(patch_b, kOrigB, sizeof(kOrigB)) != 0)
	{
		DPRINTF("physics_uncensor: Loop2 original bytes mismatch.\n");
		return;
	}

	uint8_t *stub = (uint8_t *)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if (!stub)
	{
		DPRINTF("physics_uncensor: VirtualAlloc failed for motion stub.\n");
		return;
	}
	memset(stub, 0xCC, 4096);

	constexpr size_t kOffStubA     = 0x000;
	constexpr size_t kOffStubB     = 0x200;
	constexpr size_t kOffMotTotalA = 0x400;
	constexpr size_t kOffMotTotalB = 0x408;
	constexpr size_t kOffMotTable  = 0x410; // 32 floats -> 0x490
	constexpr size_t kOffMotOther  = 0x490; // 1 float
	constexpr size_t kOffLastDispB = 0x4A0; // 32 * 4 floats -> 0x6A0

	// Build StubA (scales xmm6, xmm5, xmm4 by g_motion_scales[rid])
	StubBuilder sba = { stub, kOffStubA };
	sba.b(0x9C); sba.b(0x50); sba.b(0x41); sba.b(0x50);
	sba.b(0xF0); sba.b(0x48); sba.b(0xFF); sba.b(0x05); sba.emit_rip_disp32(kOffMotTotalA);
	sba.b(0x8B); sba.b(0x43); sba.b(0x18);
	sba.b(0x83); sba.b(0xF8); sba.b(0x20);
	sba.b(0x73); size_t ja_other = sba.pos; sba.b(0x00);
	sba.b(0x4C); sba.b(0x8D); sba.b(0x05); sba.emit_rip_disp32(kOffMotTable);
	sba.b(0xF3); sba.b(0x41); sba.b(0x0F); sba.b(0x59); sba.b(0x34); sba.b(0x80); // mulss xmm6, [r8+rax*4]
	sba.b(0xF3); sba.b(0x41); sba.b(0x0F); sba.b(0x59); sba.b(0x2C); sba.b(0x80); // mulss xmm5, [r8+rax*4]
	sba.b(0xF3); sba.b(0x41); sba.b(0x0F); sba.b(0x59); sba.b(0x24); sba.b(0x80); // mulss xmm4, [r8+rax*4]
	sba.b(0xEB); size_t ja_orig = sba.pos; sba.b(0x00);
	stub[ja_other] = (uint8_t)(sba.pos - (ja_other + 1));
	sba.b(0xF3); sba.b(0x0F); sba.b(0x59); sba.b(0x35); sba.emit_rip_disp32(kOffMotOther);
	sba.b(0xF3); sba.b(0x0F); sba.b(0x59); sba.b(0x2D); sba.emit_rip_disp32(kOffMotOther);
	sba.b(0xF3); sba.b(0x0F); sba.b(0x59); sba.b(0x25); sba.emit_rip_disp32(kOffMotOther);
	stub[ja_orig] = (uint8_t)(sba.pos - (ja_orig + 1));
	sba.b(0x41); sba.b(0x58); sba.b(0x58); sba.b(0x9D);
	sba.bs(kOrigA, sizeof(kOrigA));
	sba.b(0xFF); sba.b(0x25); sba.u32(0);
	sba.u64((uint64_t)(uintptr_t)(patch_a + sizeof(kOrigA)));

	// Build StubB (records raw xmm3/xmm13/xmm14, then scales by g_motion_scales[rid])
	StubBuilder sbb = { stub, kOffStubB };
	sbb.b(0x9C); sbb.b(0x50); sbb.b(0x41); sbb.b(0x50); sbb.b(0x41); sbb.b(0x51);
	sbb.b(0xF0); sbb.b(0x48); sbb.b(0xFF); sbb.b(0x05); sbb.emit_rip_disp32(kOffMotTotalB);
	sbb.b(0x8B); sbb.b(0x43); sbb.b(0x18);
	sbb.b(0x83); sbb.b(0xF8); sbb.b(0x20);
	sbb.b(0x73); size_t jb_other = sbb.pos; sbb.b(0x00);
	sbb.b(0x4C); sbb.b(0x8D); sbb.b(0x0D); sbb.emit_rip_disp32(kOffLastDispB);
	sbb.b(0x49); sbb.b(0x89); sbb.b(0xC0);                                        // mov r8, rax
	sbb.b(0x49); sbb.b(0xC1); sbb.b(0xE0); sbb.b(0x04);                            // shl r8, 4
	sbb.b(0x4D); sbb.b(0x01); sbb.b(0xC1);                                        // add r9, r8
	sbb.b(0xF3); sbb.b(0x41); sbb.b(0x0F); sbb.b(0x11); sbb.b(0x19);               // movss [r9], xmm3
	sbb.b(0xF3); sbb.b(0x45); sbb.b(0x0F); sbb.b(0x11); sbb.b(0x69); sbb.b(0x04);  // movss [r9+4], xmm13
	sbb.b(0xF3); sbb.b(0x45); sbb.b(0x0F); sbb.b(0x11); sbb.b(0x71); sbb.b(0x08);  // movss [r9+8], xmm14
	sbb.b(0x4C); sbb.b(0x8D); sbb.b(0x05); sbb.emit_rip_disp32(kOffMotTable);
	sbb.b(0xF3); sbb.b(0x41); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x1C); sbb.b(0x80);  // mulss xmm3, [r8+rax*4]
	sbb.b(0xF3); sbb.b(0x45); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x2C); sbb.b(0x80);  // mulss xmm13, [r8+rax*4]
	sbb.b(0xF3); sbb.b(0x45); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x34); sbb.b(0x80);  // mulss xmm14, [r8+rax*4]
	sbb.b(0xEB); size_t jb_orig = sbb.pos; sbb.b(0x00);
	stub[jb_other] = (uint8_t)(sbb.pos - (jb_other + 1));
	sbb.b(0xF3); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x1D); sbb.emit_rip_disp32(kOffMotOther);
	sbb.b(0xF3); sbb.b(0x44); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x2D); sbb.emit_rip_disp32(kOffMotOther);
	sbb.b(0xF3); sbb.b(0x44); sbb.b(0x0F); sbb.b(0x59); sbb.b(0x35); sbb.emit_rip_disp32(kOffMotOther);
	stub[jb_orig] = (uint8_t)(sbb.pos - (jb_orig + 1));
	sbb.b(0x41); sbb.b(0x59); sbb.b(0x41); sbb.b(0x58); sbb.b(0x58); sbb.b(0x9D);
	sbb.bs(kOrigB, sizeof(kOrigB));
	sbb.b(0xFF); sbb.b(0x25); sbb.u32(0);
	sbb.u64((uint64_t)(uintptr_t)(patch_b + sizeof(kOrigB)));

	g_loop2_a_total_ptr = (uint64_t *)(stub + kOffMotTotalA);
	g_loop2_b_total_ptr = (uint64_t *)(stub + kOffMotTotalB);
	g_motion_scales     = (float *)(stub + kOffMotTable);
	g_motion_other_ptr  = (float *)(stub + kOffMotOther);
	g_last_disp_b       = (float *)(stub + kOffLastDispB);
	*g_loop2_a_total_ptr = 0;
	*g_loop2_b_total_ptr = 0;
	for (int i = 0; i < kNumRegionScales; i++)
		g_motion_scales[i] = 1.0f;
	*g_motion_other_ptr = 1.0f;
	memset(g_last_disp_b, 0, sizeof(float) * 32 * 4);
	FlushInstructionCache(GetCurrentProcess(), stub, 0x700);

	uint8_t jmp19_a[19] = { 0xFF,0x25,0,0,0,0, 0,0,0,0,0,0,0,0, 0x90,0x90,0x90,0x90,0x90 };
	uint8_t jmp19_b[19] = { 0xFF,0x25,0,0,0,0, 0,0,0,0,0,0,0,0, 0x90,0x90,0x90,0x90,0x90 };
	uint64_t addr_a = (uint64_t)(uintptr_t)(stub + kOffStubA);
	uint64_t addr_b = (uint64_t)(uintptr_t)(stub + kOffStubB);
	memcpy(jmp19_a + 6, &addr_a, sizeof(addr_a));
	memcpy(jmp19_b + 6, &addr_b, sizeof(addr_b));

	bool ok_a = WriteProtected(patch_a, jmp19_a, sizeof(jmp19_a));
	bool ok_b = ok_a && WriteProtected(patch_b, jmp19_b, sizeof(jmp19_b));
	if (!ok_b)
	{
		if (ok_a)
			WriteProtected(patch_a, kOrigA, sizeof(kOrigA));
		VirtualFree(stub, 0, MEM_RELEASE);
		g_loop2_a_total_ptr = g_loop2_b_total_ptr = nullptr;
		g_motion_scales = g_motion_other_ptr = g_last_disp_b = nullptr;
		DPRINTF("physics_uncensor: failed to patch Loop2 hooks.\n");
		return;
	}

	g_motion_stub = stub;
	g_motion_hook_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	DPRINTF("physics_uncensor: Loop2 motion detours @ RVA 0x%llx / 0x%llx OK.\n",
		(unsigned long long)((uintptr_t)patch_a - base),
		(unsigned long long)((uintptr_t)patch_b - base));
}

static void InstallBranchAHookLocked()
{
	if (!g_intensity_ok || !g_motion_hook_ok ||
		!g_region_scales || !g_region_bias || !g_other_scale_ptr || !g_other_bias_ptr ||
		!g_motion_scales || !g_motion_other_ptr)
	{
		DPRINTF("physics_uncensor: skipping Branch A/B hooks (shared tables not ready).\n");
		return;
	}

	// Branch A/B shared normal push/squish (regions 2/3 Butt_Up, 4/5 Butt_Lo/Thigh, 6+ Ext): 0x35b83c5 (18 bytes)
	static const char *kSigAB = "0F 28 DA F3 41 0F 59 58 70 0F 28 E2 F3 41 0F 59 60 74";
	// Branch A spring velocity integration: 0x35b9da1 (19 bytes)
	static const char *kSigA  = "F3 41 0F 59 EC F3 0F 59 DD F3 0F 58 5A 50 F3 0F 11 5A 50";

	static const uint8_t kOrigAB[18] = {
		0x0F, 0x28, 0xDA,
		0xF3, 0x41, 0x0F, 0x59, 0x58, 0x70,
		0x0F, 0x28, 0xE2,
		0xF3, 0x41, 0x0F, 0x59, 0x60, 0x74
	};
	static const uint8_t kOrigA[19] = {
		0xF3, 0x41, 0x0F, 0x59, 0xEC,
		0xF3, 0x0F, 0x59, 0xDD,
		0xF3, 0x0F, 0x58, 0x5A, 0x50,
		0xF3, 0x0F, 0x11, 0x5A, 0x50
	};

	size_t hits_ab = 0, hits_a = 0;
	uint8_t *patch_ab = ScanTextSection(kSigAB, &hits_ab);
	uint8_t *patch_a  = ScanTextSection(kSigA, &hits_a);
	if (!patch_ab || !patch_a)
	{
		DPRINTF("physics_uncensor: Branch A/B sig not unique (AB=%llu, A=%llu).\n",
			(unsigned long long)hits_ab, (unsigned long long)hits_a);
		return;
	}
	if (memcmp(patch_ab, kOrigAB, sizeof(kOrigAB)) != 0 || memcmp(patch_a, kOrigA, sizeof(kOrigA)) != 0)
	{
		DPRINTF("physics_uncensor: Branch A/B original bytes mismatch.\n");
		return;
	}

	uint8_t *stub = (uint8_t *)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if (!stub)
		return;
	memset(stub, 0xCC, 4096);

	constexpr size_t kOffStubAB    = 0x000;
	constexpr size_t kOffStubA     = 0x200;
	constexpr size_t kOffBrABTotal = 0x400;
	constexpr size_t kOffBrATotal  = 0x408;

	// StubBrAB: scales & biases xmm2 using shared g_region_scales / g_region_bias (r9 = SoftBody*, r8 = SoftNode*)
	StubBuilder sab = { stub, kOffStubAB };
	sab.b(0x9C); sab.b(0x50); sab.b(0x41); sab.b(0x50);
	sab.b(0xF0); sab.b(0x48); sab.b(0xFF); sab.b(0x05); sab.emit_rip_disp32(kOffBrABTotal);
	sab.b(0x41); sab.b(0x8B); sab.b(0x41); sab.b(0x18);                               // mov eax, [r9+0x18]
	sab.b(0x83); sab.b(0xF8); sab.b(0x20);                                            // cmp eax, 0x20
	sab.b(0x73); size_t jab_other = sab.pos; sab.b(0x00);
	sab.b(0x49); sab.b(0xB8); sab.u64((uint64_t)(uintptr_t)g_region_scales);          // mov r8, g_region_scales
	sab.b(0xF3); sab.b(0x41); sab.b(0x0F); sab.b(0x59); sab.b(0x14); sab.b(0x80);     // mulss xmm2, [r8+rax*4]
	sab.b(0x49); sab.b(0xB8); sab.u64((uint64_t)(uintptr_t)g_region_bias);            // mov r8, g_region_bias
	sab.b(0xF3); sab.b(0x41); sab.b(0x0F); sab.b(0x58); sab.b(0x14); sab.b(0x80);     // addss xmm2, [r8+rax*4]
	sab.b(0xEB); size_t jab_orig = sab.pos; sab.b(0x00);
	stub[jab_other] = (uint8_t)(sab.pos - (jab_other + 1));
	sab.b(0x49); sab.b(0xB8); sab.u64((uint64_t)(uintptr_t)g_other_scale_ptr);        // mov r8, g_other_scale_ptr
	sab.b(0xF3); sab.b(0x41); sab.b(0x0F); sab.b(0x59); sab.b(0x10);                  // mulss xmm2, [r8]
	sab.b(0x49); sab.b(0xB8); sab.u64((uint64_t)(uintptr_t)g_other_bias_ptr);         // mov r8, g_other_bias_ptr
	sab.b(0xF3); sab.b(0x41); sab.b(0x0F); sab.b(0x58); sab.b(0x10);                  // addss xmm2, [r8]
	stub[jab_orig] = (uint8_t)(sab.pos - (jab_orig + 1));
	sab.b(0x41); sab.b(0x58); sab.b(0x58); sab.b(0x9D);
	sab.bs(kOrigAB, sizeof(kOrigAB));
	sab.b(0xFF); sab.b(0x25); sab.u32(0);
	sab.u64((uint64_t)(uintptr_t)(patch_ab + sizeof(kOrigAB)));

	// StubBrA: scales xmm5 (spring stiffness factor) using shared g_motion_scales (rdi = SoftBody*)
	StubBuilder sa = { stub, kOffStubA };
	sa.b(0x9C); sa.b(0x50); sa.b(0x41); sa.b(0x50);
	sa.b(0xF0); sa.b(0x48); sa.b(0xFF); sa.b(0x05); sa.emit_rip_disp32(kOffBrATotal);
	sa.b(0x8B); sa.b(0x47); sa.b(0x18);                                               // mov eax, [rdi+0x18]
	sa.b(0x83); sa.b(0xF8); sa.b(0x20);                                               // cmp eax, 0x20
	sa.b(0x73); size_t ja_other = sa.pos; sa.b(0x00);
	sa.b(0x49); sa.b(0xB8); sa.u64((uint64_t)(uintptr_t)g_motion_scales);             // mov r8, g_motion_scales
	sa.b(0xF3); sa.b(0x41); sa.b(0x0F); sa.b(0x59); sa.b(0x2C); sa.b(0x80);           // mulss xmm5, [r8+rax*4]
	sa.b(0xEB); size_t ja_orig = sa.pos; sa.b(0x00);
	stub[ja_other] = (uint8_t)(sa.pos - (ja_other + 1));
	sa.b(0x49); sa.b(0xB8); sa.u64((uint64_t)(uintptr_t)g_motion_other_ptr);          // mov r8, g_motion_other_ptr
	sa.b(0xF3); sa.b(0x41); sa.b(0x0F); sa.b(0x59); sa.b(0x28);                       // mulss xmm5, [r8]
	stub[ja_orig] = (uint8_t)(sa.pos - (ja_orig + 1));
	sa.b(0x41); sa.b(0x58); sa.b(0x58); sa.b(0x9D);
	sa.bs(kOrigA, sizeof(kOrigA));
	sa.b(0xFF); sa.b(0x25); sa.u32(0);
	sa.u64((uint64_t)(uintptr_t)(patch_a + sizeof(kOrigA)));

	g_bra_squish_total_ptr = (uint64_t *)(stub + kOffBrABTotal);
	g_bra_motion_total_ptr = (uint64_t *)(stub + kOffBrATotal);
	*g_bra_squish_total_ptr = 0;
	*g_bra_motion_total_ptr = 0;
	FlushInstructionCache(GetCurrentProcess(), stub, 0x500);

	uint8_t jmp18_ab[18] = { 0xFF,0x25,0,0,0,0, 0,0,0,0,0,0,0,0, 0x90,0x90,0x90,0x90 };
	uint8_t jmp19_a[19]  = { 0xFF,0x25,0,0,0,0, 0,0,0,0,0,0,0,0, 0x90,0x90,0x90,0x90,0x90 };
	uint64_t addr_ab = (uint64_t)(uintptr_t)(stub + kOffStubAB);
	uint64_t addr_a  = (uint64_t)(uintptr_t)(stub + kOffStubA);
	memcpy(jmp18_ab + 6, &addr_ab, sizeof(addr_ab));
	memcpy(jmp19_a + 6,  &addr_a,  sizeof(addr_a));

	bool ok_ab = WriteProtected(patch_ab, jmp18_ab, sizeof(jmp18_ab));
	bool ok_a  = ok_ab && WriteProtected(patch_a, jmp19_a, sizeof(jmp19_a));
	if (!ok_a)
	{
		if (ok_ab)
			WriteProtected(patch_ab, kOrigAB, sizeof(kOrigAB));
		VirtualFree(stub, 0, MEM_RELEASE);
		g_bra_squish_total_ptr = g_bra_motion_total_ptr = nullptr;
		DPRINTF("physics_uncensor: failed to patch Branch A/B hooks.\n");
		return;
	}

	g_branch_a_stub = stub;
	g_branch_a_hook_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	DPRINTF("physics_uncensor: Branch A/B detours @ RVA 0x%llx / 0x%llx OK.\n",
		(unsigned long long)((uintptr_t)patch_ab - base),
		(unsigned long long)((uintptr_t)patch_a - base));
}

static void InstallUpdateHookLocked()
{
	const char *sig_upd =
		"40 55 53 56 41 54 41 57 48 8D AC 24 60 FE FF FF 48 81 EC A0";
	size_t hits = 0;
	uint8_t *fn = ScanTextSection(sig_upd, &hits);
	if (!fn)
	{
		DPRINTF("physics_uncensor: SoftBody::Update sig not unique (hits=%llu).\n", (unsigned long long)hits);
		return;
	}
	if (!PatchUtils::Hook(fn, (void **)&g_orig_softbody_update, (void *)SoftBodyUpdate_Patched))
	{
		DPRINTF("physics_uncensor: SoftBody::Update hook failed @ %p.\n", fn);
		return;
	}
	g_update_fn = fn;
	g_update_hook_ok = true;
	uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
	g_ipc.update_rva = (uint64_t)((uintptr_t)fn - base);
	DPRINTF("physics_uncensor: SoftBody::Update @ RVA 0x%llx OK.\n",
		(unsigned long long)g_ipc.update_rva);
}

} // namespace

void physics_uncensor_init()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	if (g_inited)
		return;
	g_inited = true;

	memset(&g_ipc, 0, sizeof(g_ipc));
	memcpy(g_ipc.magic, "DPHSTRC1", 8);
	g_ipc.version = 2;
	g_ipc.slot_count = kMaxPhysSlots;
	g_ipc.exe_base = (uint64_t)(uintptr_t)GetModuleHandleA(nullptr);

	ResolvePaths();
	g_uncensor_blow = ReadIniBool("uncensor_loli_blow", false);
	char buf[48] = {};
	GetPrivateProfileStringA("Uncensorship", "breast_intensity", "100", buf, sizeof(buf), g_ini_path);
	float fi = (float)atof(buf);
	g_breast_intensity_pct = isfinite(fi) ? fi : 100.0f;
	GetPrivateProfileStringA("Uncensorship", "motion_intensity", "100", buf, sizeof(buf), g_ini_path);
	float fm = (float)atof(buf);
	g_motion_intensity_pct = isfinite(fm) ? fm : 100.0f;
	GetPrivateProfileStringA("Uncensorship", "softbody_normal_bias", "0", buf, sizeof(buf), g_ini_path);
	float fb = (float)atof(buf);
	g_normal_bias = isfinite(fb) ? fb : 0.0f;
	GetPrivateProfileStringA("Uncensorship", "breast_damp", "100", buf, sizeof(buf), g_ini_path);
	float fd = (float)atof(buf);
	g_breast_damp_pct = isfinite(fd) ? fd : 100.0f;
	GetPrivateProfileStringA("Uncensorship", "softbody_damp_raw", "", buf, sizeof(buf), g_ini_path);
	bool has_raw_override = false;
	float raw_override = 0.89f;
	if (buf[0])
	{
		float fr = (float)atof(buf);
		if (isfinite(fr))
		{
			has_raw_override = true;
			raw_override = fr;
		}
	}
	g_damp_raw_custom = has_raw_override;
	g_breasts_only = ReadIniBool("softbody_breasts_only", true);
	g_auto_save = ReadIniBool("physics_auto_save", false);
	g_dirty = false;
	g_rules_dirty = false;
	LoadRulesLocked();

	InstallUncensorLocked();
	InstallDampLocked();
	InstallIntensityLocked();
	InstallMotionHookLocked();
	InstallBranchAHookLocked();
	InstallUpdateHookLocked();

	ApplyUncensorLocked();
	ApplyDampRawLocked(has_raw_override ? raw_override : ComputeDampFloatFromPct(g_breast_damp_pct));
	ApplyIntensityLocked();

	PublishIpcHeaderLocked(GetTickCount64());
	WriteIpcTxt();
}

bool physics_uncensor_get_uncensor_blow()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_uncensor_blow;
}

void physics_uncensor_set_uncensor_blow(bool enable)
{
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_uncensor_blow = enable;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyUncensorLocked();
		ResolvePaths();
	}
	if (do_save)
		WriteIniBool("uncensor_loli_blow", enable);
}

int physics_uncensor_get_breast_intensity()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return (int)lroundf(g_breast_intensity_pct);
}

float physics_uncensor_get_breast_intensity_f()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_breast_intensity_pct;
}

void physics_uncensor_set_breast_intensity(int pct)
{
	physics_uncensor_set_breast_intensity_f((float)pct);
}

void physics_uncensor_set_breast_intensity_f(float pct)
{
	if (!isfinite(pct))
		return;
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_breast_intensity_pct = pct;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyIntensityLocked();
		ResolvePaths();
	}
	if (do_save)
		WriteIniFloat("breast_intensity", pct);
}

float physics_uncensor_get_motion_intensity_f()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_motion_intensity_pct;
}

void physics_uncensor_set_motion_intensity_f(float pct)
{
	if (!isfinite(pct))
		return;
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_motion_intensity_pct = pct;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyIntensityLocked();
		ResolvePaths();
	}
	if (do_save)
		WriteIniFloat("motion_intensity", pct);
}

float physics_uncensor_get_normal_bias_f()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_normal_bias;
}

void physics_uncensor_set_normal_bias_f(float bias)
{
	if (!isfinite(bias))
		return;
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_normal_bias = bias;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyIntensityLocked();
		ResolvePaths();
	}
	if (do_save)
		WriteIniFloat("softbody_normal_bias", bias);
}

int physics_uncensor_get_breast_damp()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return (int)lroundf(g_breast_damp_pct);
}

float physics_uncensor_get_breast_damp_f()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_breast_damp_pct;
}

void physics_uncensor_set_breast_damp(int pct)
{
	physics_uncensor_set_breast_damp_f((float)pct);
}

void physics_uncensor_set_breast_damp_f(float pct)
{
	if (!isfinite(pct))
		return;
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_breast_damp_pct = pct;
		g_damp_raw_custom = false;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyDampRawLocked(ComputeDampFloatFromPct(g_breast_damp_pct));
		ResolvePaths();
	}
	if (do_save)
	{
		WriteIniFloat("breast_damp", pct);
		WritePrivateProfileStringA("Uncensorship", "softbody_damp_raw", nullptr, g_ini_path);
	}
}

float physics_uncensor_get_damp_raw()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_damp_raw_val;
}

void physics_uncensor_set_damp_raw(float raw)
{
	if (!isfinite(raw))
		return;
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_damp_raw_custom = true;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyDampRawLocked(raw);
		ResolvePaths();
	}
	if (do_save)
		WriteIniFloat("softbody_damp_raw", raw);
}

void physics_uncensor_reset_damp_raw()
{
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_breast_damp_pct = 100.0f;
		g_damp_raw_custom = false;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyDampRawLocked(g_damp_orig);
		ResolvePaths();
	}
	if (do_save)
	{
		WriteIniFloat("breast_damp", 100.0f);
		WritePrivateProfileStringA("Uncensorship", "softbody_damp_raw", nullptr, g_ini_path);
	}
}

bool physics_uncensor_get_breasts_only()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_breasts_only;
}

void physics_uncensor_set_breasts_only(bool enable)
{
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_breasts_only = enable;
		do_save = g_auto_save;
		if (!do_save) g_dirty = true;
		ApplyIntensityLocked();
		ResolvePaths();
	}
	if (do_save)
		WriteIniBool("softbody_breasts_only", enable);
}

bool physics_uncensor_get_auto_save()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_auto_save;
}

void physics_uncensor_set_auto_save(bool enable)
{
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_auto_save = enable;
		ResolvePaths();
	}
	WriteIniBool("physics_auto_save", enable);
}

bool physics_uncensor_is_dirty()
{
	std::lock_guard<std::mutex> lk(g_mutex);
	return g_dirty;
}

void physics_uncensor_save_settings()
{
	bool unc_blow, damp_raw_custom, breasts_only, auto_save;
	float intensity_pct, motion_pct, normal_bias, damp_pct, damp_raw;
	uint32_t roles[kNumRegionScales];
	PersistentRegionOverride reg_ov[kNumRegionScales];
	std::vector<std::pair<std::string, float>> param_ov_list;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		ResolvePaths();
		unc_blow = g_uncensor_blow;
		intensity_pct = g_breast_intensity_pct;
		motion_pct = g_motion_intensity_pct;
		normal_bias = g_normal_bias;
		damp_pct = g_breast_damp_pct;
		damp_raw_custom = g_damp_raw_custom;
		damp_raw = g_damp_raw_val;
		breasts_only = g_breasts_only;
		auto_save = g_auto_save;
		memcpy(roles, g_region_roles, sizeof(roles));
		memcpy(reg_ov, g_region_overrides, sizeof(reg_ov));
		BuildParamOverrideSnapshotLocked(param_ov_list);
		g_dirty = false;
		g_rules_dirty = false;
	}
	WriteIniSettingsSnapshot(
		unc_blow, intensity_pct, motion_pct, normal_bias,
		damp_pct, damp_raw_custom, damp_raw, breasts_only,
		auto_save, true, roles, reg_ov, param_ov_list);
}

void physics_uncensor_reset_saved_defaults()
{
	uint32_t empty_roles[kNumRegionScales] = {};
	PersistentRegionOverride empty_ov[kNumRegionScales];
	std::vector<std::pair<std::string, float>> empty_params;
	float damp_orig = 0.89f;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		ResolvePaths();
		g_uncensor_blow = false;
		g_breast_intensity_pct = 100.0f;
		g_motion_intensity_pct = 100.0f;
		g_normal_bias = 0.0f;
		g_breast_damp_pct = 100.0f;
		g_damp_raw_custom = false;
		g_breasts_only = true;
		g_auto_save = false;
		g_dirty = false;
		g_rules_dirty = false;
		damp_orig = g_damp_orig;
		memset(g_region_roles, 0, sizeof(g_region_roles));
		for (int i = 0; i < kNumRegionScales; i++)
		{
			g_region_overrides[i] = PersistentRegionOverride();
			g_param_overrides[i].clear();
		}
		g_has_any_param_override.store(false, std::memory_order_release);
		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			g_slot_meta[s].has_scale_override = false;
			g_slot_meta[s].has_motion_override = false;
			g_slot_meta[s].has_bias_override = false;
			g_slot_meta[s].pending_pokes.clear();
			g_slot_meta[s].has_pending_impulse = false;
			if (g_ipc.slots[s].active_flag && g_ipc.slots[s].ptr)
			{
				g_slot_meta[s].pending_reset_all = true;
				g_slot_meta[s].pending_reset_all_ptr = g_ipc.slots[s].ptr;
				g_has_pending_slot_ops.store(true, std::memory_order_release);
			}
		}
		ApplyUncensorLocked();
		ApplyDampRawLocked(g_damp_orig);
		ApplyIntensityLocked();
	}
	WriteIniSettingsSnapshot(
		false, 100.0f, 100.0f, 0.0f,
		100.0f, false, damp_orig, true,
		false, true, empty_roles, empty_ov, empty_params);
}

void physics_uncensor_get_status(bool *uncensor_ok, bool *intensity_ok, bool *damp_ok)
{
	std::lock_guard<std::mutex> lk(g_mutex);
	if (uncensor_ok)  *uncensor_ok = g_uncensor_ok;
	if (intensity_ok) *intensity_ok = g_intensity_ok;
	if (damp_ok)      *damp_ok = g_damp_ok;
}

void physics_uncensor_get_live_stats(PhysicsLiveStats *out_stats)
{
	if (!out_stats)
		return;
	std::lock_guard<std::mutex> lk(g_mutex);
	uint32_t act = 0;
	ULONGLONG now_ms = GetTickCount64();
	for (int s = 0; s < kMaxPhysSlots; s++)
	{
		if (g_ipc.slots[s].active_flag && (now_ms - g_ipc.slots[s].last_seen_ms) <= 5000)
			act++;
	}
	out_stats->uncensor_ok = g_uncensor_ok;
	out_stats->intensity_ok = g_intensity_ok;
	out_stats->damp_ok = g_damp_ok;
	out_stats->update_hook_ok = g_update_hook_ok;
	out_stats->motion_hook_ok = g_motion_hook_ok;
	out_stats->branch_a_hook_ok = g_branch_a_hook_ok;
	out_stats->active_regions = act;
	out_stats->branch_a_hits = g_branch_a_hits.load();
	out_stats->branch_b_hits = g_branch_b_hits.load();
	out_stats->branch_c_hits = g_branch_c_hits.load();
	out_stats->detour_hits = g_detour_total_ptr ? *g_detour_total_ptr : 0;
	out_stats->detour_lt2_hits = g_detour_lt2_ptr ? *g_detour_lt2_ptr : 0;
	out_stats->detour_ge2_hits = g_detour_ge2_ptr ? *g_detour_ge2_ptr : 0;
	out_stats->loop2_a_hits = g_loop2_a_total_ptr ? *g_loop2_a_total_ptr : 0;
	out_stats->loop2_b_hits = g_loop2_b_total_ptr ? *g_loop2_b_total_ptr : 0;
	out_stats->bra_squish_hits = g_bra_squish_total_ptr ? *g_bra_squish_total_ptr : 0;
	out_stats->bra_motion_hits = g_bra_motion_total_ptr ? *g_bra_motion_total_ptr : 0;
	out_stats->damp_raw = g_damp_raw_val;
	out_stats->damp_orig = g_damp_orig;
}

int physics_uncensor_get_regions(PhysicsRegionInfo *out, int max_out)
{
	if (!out || max_out <= 0)
		return 0;
	std::lock_guard<std::mutex> lk(g_mutex);
	ULONGLONG now_ms = GetTickCount64();
	PhysicsRegionInfo tmp[kMaxPhysSlots];
	int tmp_count = 0;
	for (int s = 0; s < kMaxPhysSlots; s++)
	{
		const PhysIpcSlot &sl = g_ipc.slots[s];
		if (!sl.active_flag || !sl.ptr || (now_ms - sl.last_seen_ms) > 5000)
			continue;
		PhysicsRegionInfo ri = {};
		ri.slot = s;
		ri.ptr = sl.ptr;
		ri.region_id = sl.region_id;
		ri.region_idx = sl.region_idx;
		ri.flags = sl.flags;
		ri.num_nodes_24 = sl.num_nodes_24;
		ri.num_nodes_2c = sl.num_nodes_2c;
		ri.branch = sl.branch;
		ri.hits_per_sec = sl.hits_per_sec;
		ri.role = (sl.region_id < (uint32_t)kNumRegionScales) ? g_region_roles[sl.region_id] : PHYS_ROLE_AUTO;
		ri.applied_scale_pct = sl.applied_scale * 100.0f;
		bool p_sc = (sl.region_id < (uint32_t)kNumRegionScales) && g_region_overrides[sl.region_id].has_scale;
		bool p_mo = (sl.region_id < (uint32_t)kNumRegionScales) && g_region_overrides[sl.region_id].has_motion;
		bool p_bi = (sl.region_id < (uint32_t)kNumRegionScales) && g_region_overrides[sl.region_id].has_bias;
		ri.has_override = g_slot_meta[s].has_scale_override || p_sc;
		ri.override_pct = g_slot_meta[s].has_scale_override
			? (g_slot_meta[s].scale_override * 100.0f)
			: (p_sc ? g_region_overrides[sl.region_id].scale_pct : 100.0f);
		if (g_motion_scales && g_motion_other_ptr)
			ri.applied_motion_pct = ((sl.region_id < (uint32_t)kNumRegionScales) ? g_motion_scales[sl.region_id] : *g_motion_other_ptr) * 100.0f;
		else
			ri.applied_motion_pct = g_motion_intensity_pct;
		ri.has_motion_override = g_slot_meta[s].has_motion_override || p_mo;
		ri.motion_override_pct = g_slot_meta[s].has_motion_override
			? (g_slot_meta[s].motion_override * 100.0f)
			: (p_mo ? g_region_overrides[sl.region_id].motion_pct : 100.0f);
		if (g_region_bias && g_other_bias_ptr)
			ri.applied_bias = (sl.region_id < (uint32_t)kNumRegionScales) ? g_region_bias[sl.region_id] : *g_other_bias_ptr;
		else
			ri.applied_bias = g_normal_bias;
		ri.has_bias_override = g_slot_meta[s].has_bias_override || p_bi;
		ri.bias_override = g_slot_meta[s].has_bias_override
			? g_slot_meta[s].bias_override
			: (p_bi ? g_region_overrides[sl.region_id].bias : 0.0f);
		if (g_last_disp_b && sl.region_id < (uint32_t)kNumRegionScales)
		{
			const float *v = g_last_disp_b + (sl.region_id * 4);
			ri.loop2_disp_mag = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		}
		ri.vel_mag = sl.vel_mag;
		ri.disp_mag = sl.disp_mag;
		tmp[tmp_count++] = ri;
	}
	std::sort(tmp, tmp + tmp_count, [](const PhysicsRegionInfo &a, const PhysicsRegionInfo &b) {
		if (a.region_id != b.region_id) return a.region_id < b.region_id;
		return a.slot < b.slot;
	});
	int n = std::min(tmp_count, max_out);
	for (int i = 0; i < n; i++)
		out[i] = tmp[i];
	return n;
}

static void AutoSaveSingleRuleKey(const char *section, const char *key, bool clear, float val)
{
	if (clear)
	{
		WritePrivateProfileStringA(section, key, nullptr, g_rules_path);
	}
	else
	{
		char buf[32];
		snprintf(buf, sizeof(buf), "%.6g", (double)val);
		WritePrivateProfileStringA(section, key, buf, g_rules_path);
	}
}

void physics_uncensor_set_slot_scale(int slot, float pct)
{
	if (!isfinite(pct) || slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_scale_override = true;
		g_slot_meta[slot].scale_override = pct / 100.0f;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_scale = true;
			g_region_overrides[rid].scale_pct = pct;
			snprintf(key, sizeof(key), "id_%u_scale", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, false, pct);
}

void physics_uncensor_reset_slot_scale(int slot)
{
	if (slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_scale_override = false;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_scale = false;
			snprintf(key, sizeof(key), "id_%u_scale", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, true, 0.0f);
}

void physics_uncensor_set_slot_motion_scale(int slot, float pct)
{
	if (!isfinite(pct) || slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_motion_override = true;
		g_slot_meta[slot].motion_override = pct / 100.0f;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_motion = true;
			g_region_overrides[rid].motion_pct = pct;
			snprintf(key, sizeof(key), "id_%u_motion", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, false, pct);
}

void physics_uncensor_reset_slot_motion_scale(int slot)
{
	if (slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_motion_override = false;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_motion = false;
			snprintf(key, sizeof(key), "id_%u_motion", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, true, 0.0f);
}

void physics_uncensor_set_slot_bias(int slot, float bias)
{
	if (!isfinite(bias) || slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_bias_override = true;
		g_slot_meta[slot].bias_override = bias;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_bias = true;
			g_region_overrides[rid].bias = bias;
			snprintf(key, sizeof(key), "id_%u_bias", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, false, bias);
}

void physics_uncensor_reset_slot_bias(int slot)
{
	if (slot < 0 || slot >= kMaxPhysSlots)
		return;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		g_slot_meta[slot].has_bias_override = false;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (g_ipc.slots[slot].active_flag && rid < (uint32_t)kNumRegionScales)
		{
			g_region_overrides[rid].has_bias = false;
			snprintf(key, sizeof(key), "id_%u_bias", rid);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		ApplyIntensityLocked();
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("RegionOverrides", key, true, 0.0f);
}

void physics_uncensor_clear_all_slot_scales()
{
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		for (int i = 0; i < kNumRegionScales; i++)
			g_region_overrides[i] = PersistentRegionOverride();
		for (int s = 0; s < kMaxPhysSlots; s++)
		{
			g_slot_meta[s].has_scale_override = false;
			g_slot_meta[s].has_motion_override = false;
			g_slot_meta[s].has_bias_override = false;
		}
		do_save = g_auto_save;
		if (!do_save) { g_dirty = true; g_rules_dirty = true; }
		ResolvePaths();
		ApplyIntensityLocked();
	}
	if (do_save)
		WritePrivateProfileSectionA("RegionOverrides", "\0\0", g_rules_path);
}

bool physics_uncensor_impulse_slot(int slot, float vx, float vy, float vz)
{
	if (!isfinite(vx) || !isfinite(vy) || !isfinite(vz))
		return false;
	std::lock_guard<std::mutex> lk(g_mutex);
	ULONGLONG now_ms = GetTickCount64();
	if (!IsSlotLiveLocked(slot, now_ms))
		return false;
	SlotMeta &m = g_slot_meta[slot];
	uint64_t ptr64 = g_ipc.slots[slot].ptr;
	if (!m.has_pending_impulse || m.pending_impulse_ptr != ptr64)
	{
		m.pending_impulse[0] = m.pending_impulse[1] = m.pending_impulse[2] = 0.0f;
		m.pending_impulse_ptr = ptr64;
		m.has_pending_impulse = true;
	}
	m.pending_impulse[0] += vx;
	m.pending_impulse[1] += vy;
	m.pending_impulse[2] += vz;
	g_has_pending_slot_ops.store(true, std::memory_order_release);
	return true;
}

bool physics_uncensor_read_slot_osc(int slot, float out_pos[3], float out_vel[3], float out_loop2[3], float *out_accel_mag, float out_accel_dir[3])
{
	std::lock_guard<std::mutex> lk(g_mutex);
	ULONGLONG now_ms = GetTickCount64();
	if (!IsSlotLiveLocked(slot, now_ms))
		return false;
	const PhysIpcSlot &sl = g_ipc.slots[slot];
	const SlotMeta &m = g_slot_meta[slot];
	if (out_pos)
	{
		out_pos[0] = m.cached_osc_pos[0];
		out_pos[1] = m.cached_osc_pos[1];
		out_pos[2] = m.cached_osc_pos[2];
	}
	if (out_vel)
	{
		out_vel[0] = m.cached_osc_vel[0];
		out_vel[1] = m.cached_osc_vel[1];
		out_vel[2] = m.cached_osc_vel[2];
	}
	if (out_loop2)
	{
		if (g_last_disp_b && sl.region_id < (uint32_t)kNumRegionScales)
		{
			const float *v = g_last_disp_b + (sl.region_id * 4);
			out_loop2[0] = v[0]; out_loop2[1] = v[1]; out_loop2[2] = v[2];
		}
		else
		{
			out_loop2[0] = out_loop2[1] = out_loop2[2] = 0.0f;
		}
	}
	if (out_accel_mag)
		*out_accel_mag = m.cached_accel_mag;
	if (out_accel_dir)
	{
		out_accel_dir[0] = m.cached_accel_dir[0];
		out_accel_dir[1] = m.cached_accel_dir[1];
		out_accel_dir[2] = m.cached_accel_dir[2];
	}
	return true;
}

void physics_uncensor_set_region_role(int region_id, uint32_t role)
{
	bool do_save = false;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		if (region_id >= 0 && region_id < kNumRegionScales)
		{
			g_region_roles[region_id] = role;
			do_save = g_auto_save;
			if (!do_save)
			{
				g_dirty = true;
				g_rules_dirty = true;
			}
			ApplyIntensityLocked();
			ResolvePaths();
		}
	}
	if (do_save && region_id >= 0 && region_id < kNumRegionScales)
	{
		char key[16];
		snprintf(key, sizeof(key), "id_%d", region_id);
		WritePrivateProfileStringA("Regions", key, (role == PHYS_ROLE_AUTO) ? nullptr : RoleToStr(role), g_rules_path);
	}
}

const SoftParamDef *physics_uncensor_get_param_defs(int *out_count)
{
	if (out_count)
		*out_count = kSoftParamCount;
	return kSoftParamDefs;
}

bool physics_uncensor_read_slot_param(int slot, uint32_t off, float *out_val, float *out_orig, bool *out_modified)
{
	int pi = FindParamDefIndex(off);
	if (pi < 0)
		return false;
	std::lock_guard<std::mutex> lk(g_mutex);
	ULONGLONG now_ms = GetTickCount64();
	if (!IsSlotLiveLocked(slot, now_ms))
		return false;
	const SlotMeta &m = g_slot_meta[slot];
	if (!m.has_cached_params)
		return false;
	void *ptr = (void *)(uintptr_t)g_ipc.slots[slot].ptr;
	uint32_t rid = g_ipc.slots[slot].region_id;
	float cur = m.cached_params[pi];
	SavedPoke *sp = FindSavedPokeLocked(ptr, off);
	bool has_pers = (rid < (uint32_t)kNumRegionScales) && (g_param_overrides[rid].count(off) != 0);
	if (out_val)      *out_val = cur;
	if (out_orig)     *out_orig = sp ? sp->orig_val : cur;
	if (out_modified) *out_modified = (sp != nullptr) || has_pers;
	return true;
}

bool physics_uncensor_set_slot_param(int slot, uint32_t off, float val)
{
	if (!isfinite(val) || off > 0x5BC || (off % 4 != 0))
		return false;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		ULONGLONG now_ms = GetTickCount64();
		if (!IsSlotLiveLocked(slot, now_ms))
			return false;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (rid < (uint32_t)kNumRegionScales)
		{
			g_param_overrides[rid][off] = val;
			g_has_any_param_override.store(true, std::memory_order_release);
			snprintf(key, sizeof(key), "id_%u_0x%03X", rid, (unsigned)off);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		QueueSlotPokeLocked(slot, off, val, false);
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("ParamOverrides", key, false, val);
	return true;
}

bool physics_uncensor_reset_slot_param(int slot, uint32_t off)
{
	if (off > 0x5BC || (off % 4 != 0))
		return false;
	bool do_save = false;
	char key[32] = {};
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		ULONGLONG now_ms = GetTickCount64();
		if (!IsSlotLiveLocked(slot, now_ms))
			return false;
		uint32_t rid = g_ipc.slots[slot].region_id;
		if (rid < (uint32_t)kNumRegionScales)
		{
			g_param_overrides[rid].erase(off);
			RecomputeParamOverrideFlagLocked();
			snprintf(key, sizeof(key), "id_%u_0x%03X", rid, (unsigned)off);
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		QueueSlotPokeLocked(slot, off, 0.0f, true);
	}
	if (do_save && key[0])
		AutoSaveSingleRuleKey("ParamOverrides", key, true, 0.0f);
	return true;
}

void physics_uncensor_reset_all_slot_params(int slot)
{
	bool do_save = false;
	std::vector<std::pair<std::string, float>> param_ov_list;
	{
		std::lock_guard<std::mutex> lk(g_mutex);
		if (slot < 0)
		{
			for (int r = 0; r < kNumRegionScales; r++)
				g_param_overrides[r].clear();
			g_has_any_param_override.store(false, std::memory_order_release);
			RestorePokesLocked();
			do_save = g_auto_save;
			if (!do_save) { g_dirty = true; g_rules_dirty = true; }
			ResolvePaths();
		}
		else
		{
			ULONGLONG now_ms = GetTickCount64();
			if (IsSlotLiveLocked(slot, now_ms))
			{
				uint32_t rid = g_ipc.slots[slot].region_id;
				if (rid < (uint32_t)kNumRegionScales)
				{
					g_param_overrides[rid].clear();
					RecomputeParamOverrideFlagLocked();
				}
				g_slot_meta[slot].pending_pokes.clear();
				g_slot_meta[slot].pending_reset_all = true;
				g_slot_meta[slot].pending_reset_all_ptr = g_ipc.slots[slot].ptr;
				g_has_pending_slot_ops.store(true, std::memory_order_release);
				do_save = g_auto_save;
				if (!do_save) { g_dirty = true; g_rules_dirty = true; }
				ResolvePaths();
			}
		}
		if (do_save)
			BuildParamOverrideSnapshotLocked(param_ov_list);
	}
	if (do_save)
	{
		std::string sec_po;
		char line[96];
		for (const auto &kv : param_ov_list)
		{
			snprintf(line, sizeof(line), "%s=%.6g", kv.first.c_str(), (double)kv.second);
			sec_po.append(line); sec_po.push_back('\0');
		}
		sec_po.push_back('\0');
		WritePrivateProfileSectionA("ParamOverrides", sec_po.data(), g_rules_path);
	}
}
