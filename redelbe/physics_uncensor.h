#pragma once

#include <cstdint>

struct PhysicsLiveStats
{
	bool uncensor_ok;
	bool intensity_ok;
	bool damp_ok;
	bool update_hook_ok;
	bool motion_hook_ok;
	bool branch_a_hook_ok;
	uint32_t active_regions;
	uint64_t branch_a_hits;   // bit 13 -> 0x35b9ae0
	uint64_t branch_b_hits;   // !(flags & 0x18000) -> 0x35af340 + 0x35b30a0
	uint64_t branch_c_hits;   // (flags & 0x18000) -> 0x35afbf0
	uint64_t detour_hits;     // 0x35b22e0 executed (Loop 1 contact squish)
	uint64_t detour_lt2_hits; // region_id < 2
	uint64_t detour_ge2_hits; // region_id >= 2
	uint64_t loop2_a_hits;    // 0x35b2dd3 executed (Loop 2 secondary vector)
	uint64_t loop2_b_hits;    // 0x35b2e07 executed (Loop 2 primary 3D deform)
	uint64_t bra_squish_hits; // 0x35b83c5 executed (Branch A/B Butt/Thigh squish+bias)
	uint64_t bra_motion_hits; // 0x35b9da1 executed (Branch A Butt/Thigh spring scale)
	float damp_raw;
	float damp_orig;
};

struct PhysicsRegionInfo
{
	int      slot;
	uint64_t ptr;
	uint32_t region_id;
	int32_t  region_idx;
	uint32_t flags;
	uint32_t num_nodes_24;
	uint32_t num_nodes_2c;
	uint32_t branch;
	uint32_t hits_per_sec;
	uint32_t role;           // 0=auto, 1=breast, 2=butt, 3=other, 4=ignore
	float    applied_scale_pct;
	bool     has_override;
	float    override_pct;
	float    applied_motion_pct;
	bool     has_motion_override;
	float    motion_override_pct;
	float    applied_bias;
	bool     has_bias_override;
	float    bias_override;
	float    loop2_disp_mag;
	float    vel_mag;
	float    disp_mag;
};

struct SoftParamDef
{
	uint16_t offset;
	uint16_t param_off;
	uint8_t  group;          // 0=Core/Limits, 1=2D Osc/Pose/LimLo, 2=LimHi/Sway/Blend, 3=Lattice, 4=Ext/Softness/Globals
	uint8_t  used_in_solver; // 1 = verified float read in SoftBody solver, 0 = unused or [INT]/[FLAG]/[ENUM]
	uint8_t  is_main;        // 1 = verified effective Breast param promoted to group's Main submenu
	float    ui_min;
	float    ui_max;
	const char *name;
	const char *hint;
};

void physics_uncensor_init();

bool physics_uncensor_get_uncensor_blow();
void physics_uncensor_set_uncensor_blow(bool enable);

int   physics_uncensor_get_breast_intensity();
float physics_uncensor_get_breast_intensity_f();
void  physics_uncensor_set_breast_intensity(int pct);
void  physics_uncensor_set_breast_intensity_f(float pct); // unlocked (negative allowed)

float physics_uncensor_get_motion_intensity_f();
void  physics_uncensor_set_motion_intensity_f(float pct); // Loop 2 3D motion scale (unlocked)

float physics_uncensor_get_normal_bias_f();
void  physics_uncensor_set_normal_bias_f(float bias);     // Loop 1 surface inflate/deflate bias (unlocked)

int   physics_uncensor_get_breast_damp();
float physics_uncensor_get_breast_damp_f();
void  physics_uncensor_set_breast_damp(int pct);
void  physics_uncensor_set_breast_damp_f(float pct);      // unlocked

float physics_uncensor_get_damp_raw();
void  physics_uncensor_set_damp_raw(float raw);           // unlocked
void  physics_uncensor_reset_damp_raw();

bool physics_uncensor_get_breasts_only();
void physics_uncensor_set_breasts_only(bool enable);

bool physics_uncensor_get_auto_save();
void physics_uncensor_set_auto_save(bool enable);
bool physics_uncensor_is_dirty();
void physics_uncensor_save_settings();
void physics_uncensor_reset_saved_defaults(); // safe with 0 characters loaded (Title Screen recovery)

void physics_uncensor_get_status(bool *uncensor_ok, bool *intensity_ok, bool *damp_ok);
void physics_uncensor_get_live_stats(PhysicsLiveStats *out_stats);

// Per-region inspection, scaling, bias, and role tagging
int  physics_uncensor_get_regions(PhysicsRegionInfo *out, int max_out);
void physics_uncensor_set_slot_scale(int slot, float pct);
void physics_uncensor_reset_slot_scale(int slot);
void physics_uncensor_set_slot_motion_scale(int slot, float pct);
void physics_uncensor_reset_slot_motion_scale(int slot);
void physics_uncensor_set_slot_bias(int slot, float bias);
void physics_uncensor_reset_slot_bias(int slot);
void physics_uncensor_clear_all_slot_scales();
void physics_uncensor_set_region_role(int region_id, uint32_t role);

// Live oscillator impulse and read-only frame acceleration telemetry (+0x4a4 / +0x4b0..+0x4b8)
bool physics_uncensor_impulse_slot(int slot, float vx, float vy, float vz);
bool physics_uncensor_read_slot_osc(int slot, float out_pos[3], float out_vel[3], float out_loop2[3], float *out_accel_mag, float out_accel_dir[3]);

// All 86 official KTGL::SoftBody::GetParams fields
const SoftParamDef *physics_uncensor_get_param_defs(int *out_count);
bool physics_uncensor_read_slot_param(int slot, uint32_t off, float *out_val, float *out_orig, bool *out_modified);
bool physics_uncensor_set_slot_param(int slot, uint32_t off, float val);
bool physics_uncensor_reset_slot_param(int slot, uint32_t off);
void physics_uncensor_reset_all_slot_params(int slot); // -1 = all active slots
