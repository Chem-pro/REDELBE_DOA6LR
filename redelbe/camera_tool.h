#ifndef __CAMERA_TOOL_H__
#define __CAMERA_TOOL_H__

#include <windows.h>
#include <stdint.h>

#define FREECAM_TOGGLE_KEY   0x3E // F4 for dinput8
#define FREECAM_CAPTURE_KEY  0x3D // F3 for dinput8
#define FREECAM_RESET_KEY    0xC7 // Home for dinput8
#define ANIM_PAUSE_KEY       0xC5 // Pause/Break for dinput8

void camera_tool_init();
void camera_tool_tick(HWND hwnd);
void camera_tool_render_imgui();

bool camera_tool_is_enabled();
void camera_tool_set_enabled(bool enabled);
void camera_tool_toggle_enabled();

bool camera_tool_is_capturing_input();
void camera_tool_set_capturing_input(bool capture);
void camera_tool_toggle_capture();

bool camera_tool_is_anim_paused();
void camera_tool_set_anim_paused(bool paused);
void camera_tool_toggle_anim_paused();

bool camera_tool_is_spectator_active();
bool camera_tool_is_yielding_to_spectator();

void camera_tool_reset_offsets();
bool camera_tool_wants_mouse();
bool camera_tool_wants_keyboard();
void camera_tool_on_mouse_wheel(int wheel_delta);

bool camera_tool_dump_cameras(char *out_path, size_t out_sz, int *out_count);
void camera_tool_reload_rules();

#endif
