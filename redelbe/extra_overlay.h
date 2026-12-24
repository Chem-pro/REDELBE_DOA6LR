#ifndef __EXTRA_OVERLAY_H__
#define __EXTRA_OVERLAY_H__

#include <stdint.h>

#define EXTRA_MENU_KEY      0xD2 // Insert (REFramework style) for dinput8
#define EXTRA_MENU_ALT_KEY  0x57 // F11 secondary toggle for dinput8

void extra_overlay_init(bool enable_menu);
bool extra_overlay_is_open();
void extra_overlay_set_open(bool open);
void extra_overlay_toggle();

bool extra_overlay_wants_keyboard();
bool extra_overlay_wants_mouse();

#endif
