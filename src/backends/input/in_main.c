/*
 * Copyright (C) 2010 Yamagi Burmeister
 * Copyright (C) 1997-2005 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * Joystick reading and deadzone handling is based on:
 * http://joshsutphin.com/2013/04/12/doing-thumbstick-dead-zones-right.html
 * ...and implementation is partially based on code from:
 * - http://quakespasm.sourceforge.net
 * - https://github.com/Minimuino/thumbstick-deadzones
 *
 * Flick Stick handling is based on:
 * http://gyrowiki.jibbsmart.com/blog:good-gyro-controls-part-2:the-flick-stick
 *
 * =======================================================================
 *
 * This is the Quake II input system backend, implemented with SDL.
 *
 * =======================================================================
 */

/*
 * Makroncast - in_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../hal_input.h"
#include "../../client/header/client.h"
#include "../../client/input/header/input.h"

/* 
 * Common Input CVars 
 */
static cvar_t *sensitivity;
extern cvar_t *vid_fullscreen;
static cvar_t *in_grab;

static cvar_t *joy_sensitivity;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_left_deadzone;
static cvar_t *joy_left_expo;
static cvar_t *joy_invertpitch;
static cvar_t *joy_menu_deadzone;
static cvar_t *joy_menu_delay;
static cvar_t *joy_menu_repeat;
static cvar_t *joy_console_delay;
static cvar_t *joy_console_repeat;

cvar_t *m_yaw;
cvar_t *m_pitch;

/* Internal State */
static float mouse_dx, mouse_dy;
static int   joy_x, joy_y;

/* Menu analog repeat state: 0=up, 1=down, 2=left, 3=right */
static qboolean menu_held[4];
static int menu_next[4];

/* Console scrollback repeat state: 0=up, 1=down */
static qboolean con_scroll_held[2];
static int con_scroll_next[2];

/*
 ==============================================================================
 ENGINE INTERFACE (IN_*)
 ==============================================================================
 */

void IN_Init(void)
{
	sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);
	in_grab = Cvar_Get("in_grab", "2", CVAR_ARCHIVE);
	m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
	m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
	joy_sensitivity = Cvar_Get("joy_sensitivity", "1.0", CVAR_ARCHIVE);
	joy_yawspeed = Cvar_Get("joy_yawspeed", "140", CVAR_ARCHIVE);
	joy_pitchspeed = Cvar_Get("joy_pitchspeed", "100", CVAR_ARCHIVE);
	joy_left_deadzone = Cvar_Get("joy_left_deadzone", "0.15", CVAR_ARCHIVE);
	joy_left_expo = Cvar_Get("joy_left_expo", "1.5", CVAR_ARCHIVE);
	joy_invertpitch = Cvar_Get("joy_invertpitch", "0", CVAR_ARCHIVE);
	Cvar_Get("joy_haptic_magnitude", "1.0", CVAR_ARCHIVE);
	joy_menu_deadzone = Cvar_Get("joy_menu_deadzone", "0.35", CVAR_ARCHIVE);
	joy_menu_delay = Cvar_Get("joy_menu_delay", "350", CVAR_ARCHIVE);
	joy_menu_repeat = Cvar_Get("joy_menu_repeat", "130", CVAR_ARCHIVE);
	joy_console_delay = Cvar_Get("joy_console_delay", "250", CVAR_ARCHIVE);
	joy_console_repeat = Cvar_Get("joy_console_repeat", "80", CVAR_ARCHIVE);

	if (!HID_Init()) {
		Com_Printf("Input: Bridge initialization failed.\n");
	}
}

void IN_Shutdown(void)
{
	HID_Shutdown();
}

/*
 * Analog stick menu navigation (shared, both platforms).
 * Converts left/right stick deflection into repeated Key_Event taps
 * (K_UPARROW/DOWN/LEFT/RIGHT, down+up pair like the wheel) while a
 * menu is open. Immediate step on deflection, then delay -> repeat.
 */
static void IN_MenuAnalogUpdate(int ax, int ay, int ax2, int ay2)
{
	static const int keys[4] = {K_UPARROW, K_DOWNARROW, K_LEFTARROW, K_RIGHTARROW};
	float deadzone;
	float delay;
	float repeat;
	float thresh;
	int now;
	qboolean pressed[4];
	int i;
	qboolean was;
	if (cls.key_dest != key_menu || UI_KeyWaitActive()) {
		for (i = 0; i < 4; i++) {
			menu_held[i] = false;
			menu_next[i] = 0;
		}
		return;
	}
	deadzone = joy_menu_deadzone ? joy_menu_deadzone->value : 0.35f;
	delay = joy_menu_delay ? joy_menu_delay->value : 350.0f;
	repeat = joy_menu_repeat ? joy_menu_repeat->value : 130.0f;
	if (deadzone < 0.1f) {
		deadzone = 0.1f;
	}
	if (deadzone > 0.9f) {
		deadzone = 0.9f;
	}
	if (delay < 0.0f) {
		delay = 0.0f;
	}
	if (repeat < 30.0f) {
		repeat = 30.0f;
	}
	thresh = deadzone * 128.0f;
	now = Sys_Milliseconds();
	pressed[0] = (ay < -thresh || ay2 < -thresh) ? true : false;
	pressed[1] = (ay > thresh || ay2 > thresh) ? true : false;
	pressed[2] = (ax < -thresh || ax2 < -thresh) ? true : false;
	pressed[3] = (ax > thresh || ax2 > thresh) ? true : false;
	for (i = 0; i < 4; i++) {
		if (!pressed[i]) {
			menu_held[i] = false;
			continue;
		}
		was = menu_held[i];
		if (!was || now >= menu_next[i]) {
			Key_Event(keys[i], true, true);
			Key_Event(keys[i], false, true);
			menu_held[i] = true;
			menu_next[i] = now + (int)(was ? repeat : delay);
		}
	}
}

/*
 * Console scrollback on gamepad (D-pad up/down and either analog stick),
 * only while the console is actually shown (open over the game, or the
 * forced fullscreen console when disconnected/connecting). D-pad state
 * comes from keydown[] (HID emits K_DPAD_UP/DOWN transitions); analog is
 * level-based like text mode. Immediate step, then delay -> repeat.
 */
static void IN_ConsoleScrollUpdate(int ax, int ay, int ax2, int ay2)
{
	float deadzone;
	float delay;
	float repeat;
	float thresh;
	int now;
	qboolean pressed[2];
	int i;
	qboolean was;
	qboolean in_console;

	in_console = (cls.key_dest == key_console) ||
		(cls.key_dest == key_game &&
		 (cls.state == ca_disconnected || cls.state == ca_connecting));
	if (!in_console) {
		for (i = 0; i < 2; i++) {
			con_scroll_held[i] = false;
			con_scroll_next[i] = 0;
		}
		return;
	}

	deadzone = joy_left_deadzone ? joy_left_deadzone->value : 0.15f;
	delay = joy_console_delay ? joy_console_delay->value : 250.0f;
	repeat = joy_console_repeat ? joy_console_repeat->value : 80.0f;
	if (deadzone < 0.1f) {
		deadzone = 0.1f;
	}
	if (deadzone > 0.9f) {
		deadzone = 0.9f;
	}
	if (delay < 0.0f) {
		delay = 0.0f;
	}
	if (repeat < 30.0f) {
		repeat = 30.0f;
	}
	thresh = deadzone * 128.0f;
	now = Sys_Milliseconds();
	pressed[0] = (keydown[K_DPAD_UP] || ay < -thresh || ay2 < -thresh) ? true : false;
	pressed[1] = (keydown[K_DPAD_DOWN] || ay > thresh || ay2 > thresh) ? true : false;
	for (i = 0; i < 2; i++) {
		if (!pressed[i]) {
			con_scroll_held[i] = false;
			continue;
		}
		was = con_scroll_held[i];
		if (!was || now >= con_scroll_next[i]) {
			Con_Scroll(i == 0 ? -2 : 2);
			con_scroll_held[i] = true;
			con_scroll_next[i] = now + (int)(was ? repeat : delay);
		}
	}
}

void IN_Update(void)
{
	input_state_t state;
	qboolean want_grab;
	extern void GLimp_GrabInput(qboolean grab);

	if (in_grab->value == 3) {
		want_grab = windowed_mouse->value ? true : false;
	} else {
		want_grab = (vid_fullscreen->value || in_grab->value == 1 ||
			(in_grab->value == 2 && windowed_mouse->value)) ? true : false;
	}
	GLimp_GrabInput(want_grab);
	
	/* Poll bridge for raw hardware data */
	HID_Update();
	HID_Read(&state);

	/* Accumulate deltas */
	mouse_dx += state.mouse_dx;
	mouse_dy += state.mouse_dy;
	joy_x = state.joy_x;
	joy_y = state.joy_y;

	IN_MenuAnalogUpdate(state.joy_x, state.joy_y, state.joy2_x, state.joy2_y);
	IN_ConsoleScrollUpdate(state.joy_x, state.joy_y, state.joy2_x, state.joy2_y);
}

static float IN_ApplyExpo(float value, float deadzone, float expo) {
	float abs_v;
	float normalized;
	float result;

	if (deadzone < 0.0f) deadzone = 0.0f;
	if (deadzone > 0.95f) deadzone = 0.95f;
	abs_v = fabsf(value);
	if (abs_v < deadzone) return 0;
	normalized = (abs_v - deadzone) / (1.0f - deadzone);
	if (normalized > 1.0f) normalized = 1.0f;
	if (expo == 1.0f)
		result = normalized;
	else
		result = powf(normalized, expo);
	return (value > 0) ? result : -result;
}

void IN_Move(usercmd_t *cmd)
{
	float jx, jy;
	float pitch_sign;
	float joy_sens;

	/* 1. Process Mouse Movement */
	if (mouse_dx || mouse_dy) {
		cl.viewangles[YAW] -= m_yaw->value * mouse_dx * sensitivity->value;
		cl.viewangles[PITCH] += m_pitch->value * mouse_dy * sensitivity->value;
		mouse_dx = mouse_dy = 0;
	}

	/* 2. Process Joystick Movement */
	if (cls.key_dest == key_game) {
		jx = IN_ApplyExpo(joy_x / 128.0f, joy_left_deadzone->value, joy_left_expo->value);
		jy = IN_ApplyExpo(joy_y / 128.0f, joy_left_deadzone->value, joy_left_expo->value);
		joy_sens = joy_sensitivity ? joy_sensitivity->value : 1.0f;
		if (joy_sens < 0.0f) {
			joy_sens = 0.0f;
		}
		pitch_sign = (joy_invertpitch->value != 0) ? -1.0f : 1.0f;
		cl.viewangles[YAW] -= jx * joy_sens * joy_yawspeed->value * cls.rframetime;
		cl.viewangles[PITCH] += pitch_sign * jy * joy_sens * joy_pitchspeed->value * cls.rframetime;
	}

}

void In_FlushQueue(void) { joy_altselector_pressed = false; }
void IN_GetClipboardText(char *out, size_t n) { if (n > 0) out[0] = 0; }
int  IN_SetClipboardText(const char *s) { return 0; }

/* Stubs for controller feedback/rumble on PC and SDL2 builds. The Dreamcast
 * Maple backend implements Controller_Rumble with the Puru-Puru pack; a new
 * platform with a native backend must implement it too. */
#if defined(PLATFORM_PC) || defined(USE_SDL2)
void Controller_Rumble(const char *name, vec3_t source, qboolean from_player, unsigned int duration, unsigned short int volume)
{
}
#endif

void Haptic_Feedback(const char *name, int effect_volume, int effect_duration,
				int effect_delay, int effect_attack, int effect_fade,
				int effect_x, int effect_y, int effect_z, float effect_distance)
{
}
