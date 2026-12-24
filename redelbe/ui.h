#ifndef __UI__
#define __UI__

#include <stdint.h>
#include <vector>

enum UiHideMode
{
	UI_HIDE_CURATED = 0,  // Battle + verified CSS/SSS/Wardrobe HUD (safe, never black)
	UI_HIDE_BATTLE  = 1,  // Original Battle HUD layouts only
	UI_HIDE_ALL_SAFE = 2, // All active layouts except protected/black/Z<min_z
};

struct UiLayoutEntry
{
	uint32_t hash;
	uint32_t z_order;
	uint32_t instances;
	bool active;      // b38 / b48 != 0
	bool visible;     // b39 / b49 != 0
	bool paused;      // b3a / b4a != 0
	bool system_flag; // b3b / b4b != 0
	bool from_map;
	bool from_tree;
	bool pinned_visible;
	bool manual_hidden;
	bool hidden_by_us;
};

void toggle_battle_hud();
void toggle_battle_hud_reset();
void ui_set_hud_hidden(bool hidden, bool play_beep = false);
bool ui_is_hud_hidden();

void ui_set_hide_mode(int mode);
int ui_get_hide_mode();

void ui_set_hide_beep(bool enabled);
bool ui_get_hide_beep();

void ui_set_hide_nameplate(bool hide);
bool ui_get_hide_nameplate();

void ui_set_hide_sys_banner(bool hide);
bool ui_get_hide_sys_banner();

void ui_set_hide_css_backdrop(bool hide);
bool ui_get_hide_css_backdrop();

void ui_set_hide_bg_black(bool hide);
bool ui_get_hide_bg_black();

void ui_set_hide_stat_bars(bool hide);
bool ui_get_hide_stat_bars();

void ui_set_skip_system_layouts(bool skip);
bool ui_get_skip_system_layouts();

void ui_set_min_z_to_hide(int min_z);
int ui_get_min_z_to_hide();

void ui_set_layout_pinned(uint32_t hash, bool pinned);
void ui_set_layout_manual_hidden(uint32_t hash, bool hidden);
void ui_restore_all_layouts();
void ui_reload_hud_lists();
void ui_clear_pins();
void ui_snapshot_layouts(std::vector<UiLayoutEntry> &out, uint32_t *out_active = nullptr, uint32_t *out_visible = nullptr);
bool ui_dump_active_to_file(char *out_path, size_t out_sz, uint32_t *out_active_count = nullptr);
bool ui_has_layout_object();
struct UiHudState
{
	bool hud_hidden;
	int  hide_mode;
	bool hide_beep;
	bool hide_nameplate;
	bool hide_sys_banner;
	bool hide_css_backdrop;
	bool hide_bg_black;
	bool hide_stat_bars;
	bool skip_system_layouts;
	int  min_z_to_hide;
	bool has_layout_object;
};

void ui_get_hud_state(UiHudState *out);
void ui_save_settings();

#endif
