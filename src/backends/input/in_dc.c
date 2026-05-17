/*
 * Makroncast - in_dc.c
 * 
 * [Unified Input Backend for Dreamcast]
 * 
 * This module consolidates hardware polling (Maple bus) and Quake II 
 * input mapping (deadzones, stick layouts, and haptics).
 */

#include "header/client.h"
#include "input/header/input.h"
#include "maple_hw.h"

#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/keyboard.h>
#include <dc/maple/mouse.h>
#include <dc/maple/purupuru.h>
#include <math.h>

/* --- CVARS & STATIC STATE --- */
static float mouse_x, mouse_y;
static int joystick_left_x, joystick_left_y;
static qboolean mlooking;

cvar_t *freelook;
cvar_t *m_pitch;
cvar_t *m_yaw;
cvar_t *m_forward;
cvar_t *m_side;
static cvar_t *sensitivity;
static cvar_t *joy_sensitivity;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_left_deadzone;
static cvar_t *joy_left_expo;
static cvar_t *joy_haptic_magnitude;

int sys_frame_time = 0;
qboolean joy_altselector_pressed = false;

/* --- INTERNAL HARDWARE POLLING --- */

void DC_HW_Poll(dc_controller_state_t *cont, dc_mouse_state_t *mouse) {
	maple_device_t *dev;
	int p, u;

	if (cont) {
		cont->buttons = 0;
		cont->joyx = cont->joyy = 0;
		cont->ltrig = cont->rtrig = 0;
	}
	if (mouse) {
		mouse->dx = mouse->dy = 0;
		mouse->buttons = 0;
	}

	for (p = 0; p < MAPLE_PORT_COUNT; p++) {
		for (u = 0; u < MAPLE_UNIT_COUNT; u++) {
			dev = maple_enum_dev(p, u);
			if (!dev) continue;

			if (dev->info.functions & MAPLE_FUNC_CONTROLLER) {
				cont_state_t* state = (cont_state_t*)maple_dev_status(dev);
				if (state && p == 0 && cont) {
					cont->buttons = state->buttons;
					cont->joyx = state->joyx;
					cont->joyy = state->joyy;
					cont->ltrig = state->ltrig;
					cont->rtrig = state->rtrig;
				}
			}

			if (dev->info.functions & MAPLE_FUNC_MOUSE && mouse) {
				mouse_state_t *mstate = (mouse_state_t *)maple_dev_status(dev);
				if (mstate) {
					mouse->dx += mstate->dx;
					mouse->dy += mstate->dy;
					mouse->buttons |= mstate->buttons;
				}
			}

			if (dev->info.functions & MAPLE_FUNC_KEYBOARD) {
				kbd_state_t *kbd_state = (kbd_state_t *)maple_dev_status(dev);
				if (kbd_state) {
					int i, q2key;
					for (i = 0; i < KBD_MAX_KEYS; i++) {
						if (kbd_state->key_states[i].is_down != kbd_state->key_states[i].was_down) {
							q2key = DC_HW_TranslateKey(i);
							if (q2key) Key_Event(q2key, kbd_state->key_states[i].is_down, q2key > 255);
						}
					}
				}
			}
		}
	}
}

/* --- MATH & DEADZONES --- */

static float IN_StickMagnitude(float x, float y) {
	return sqrtf((x * x) + (y * y));
}

static float IN_ApplyExpo(float v, float deadzone, float expo) {
	float abs_v = fabsf(v);
	if (abs_v < deadzone) return 0;
	
	float normalized = (abs_v - deadzone) / (1.0f - deadzone);
	return powf(normalized, expo) * ((v < 0) ? -1.0f : 1.0f);
}

/* --- QUAKE II INTERFACE --- */

void IN_Init(void) {
	freelook = Cvar_Get("freelook", "1", CVAR_ARCHIVE);
	m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
	m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
	m_forward = Cvar_Get("m_forward", "1", CVAR_ARCHIVE);
	m_side = Cvar_Get("m_side", "0.8", CVAR_ARCHIVE);
	sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);
	
	joy_sensitivity = Cvar_Get("joy_sensitivity", "1", CVAR_ARCHIVE);
	joy_yawspeed = Cvar_Get("joy_yawspeed", "240", CVAR_ARCHIVE);
	joy_pitchspeed = Cvar_Get("joy_pitchspeed", "180", CVAR_ARCHIVE);
	joy_left_deadzone = Cvar_Get("joy_left_deadzone", "0.15", CVAR_ARCHIVE);
	joy_left_expo = Cvar_Get("joy_left_expo", "2.0", CVAR_ARCHIVE);
	joy_haptic_magnitude = Cvar_Get("joy_haptic_magnitude", "1.0", CVAR_ARCHIVE);
}

void IN_Shutdown(void) {}

void IN_Update(void) {
	sys_frame_time = Sys_Milliseconds();

	dc_controller_state_t cont;
	dc_mouse_state_t mouse;
	static qboolean left_trigger = false, right_trigger = false;

	DC_HW_Poll(&cont, &mouse);

	/* Process Controller Buttons */
	if (cont.buttons) {
		static uint32_t old_buttons = 0;
		uint32_t changed = cont.buttons ^ old_buttons;
		if (changed) {
			qboolean is_game = (cls.key_dest == key_game);
			if (changed & CONT_A) Key_Event(K_BTN_SOUTH, (cont.buttons & CONT_A) != 0, !is_game);
			if (changed & CONT_B) Key_Event(K_BTN_EAST, (cont.buttons & CONT_B) != 0, !is_game);
			if (changed & CONT_X) Key_Event(K_BTN_WEST, (cont.buttons & CONT_X) != 0, !is_game);
			if (changed & CONT_Y) Key_Event(K_BTN_NORTH, (cont.buttons & CONT_Y) != 0, !is_game);
			if (changed & CONT_START) Key_Event(K_ESCAPE, (cont.buttons & CONT_START) != 0, true);
		}
		old_buttons = cont.buttons;
		
		/* Virtual Trigger Buttons */
		if ((cont.ltrig > 128) != left_trigger) {
			left_trigger = !left_trigger;
			Key_Event(K_TRIG_LEFT, left_trigger, false);
		}
		if ((cont.rtrig > 128) != right_trigger) {
			right_trigger = !right_trigger;
			Key_Event(K_TRIG_RIGHT, right_trigger, false);
		}
	}

	/* Store Analog State for IN_Move */
	joystick_left_x = cont.joyx;
	joystick_left_y = cont.joyy;
	mouse_x += mouse.dx;
	mouse_y += mouse.dy;
}

void IN_Move(usercmd_t *cmd) {
	float jx, jy;

	/* Process Mouse */
	if (mouse_x || mouse_y) {
		cl.viewangles[YAW] -= m_yaw->value * mouse_x * sensitivity->value;
		cl.viewangles[PITCH] += m_pitch->value * mouse_y * sensitivity->value;
		mouse_x = mouse_y = 0;
	}

	/* Process Joystick */
	jx = IN_ApplyExpo(joystick_left_x / 128.0f, joy_left_deadzone->value, joy_left_expo->value);
	jy = IN_ApplyExpo(joystick_left_y / 128.0f, joy_left_deadzone->value, joy_left_expo->value);

	if (cls.key_dest == key_game) {
		cl.viewangles[YAW] -= jx * joy_yawspeed->value * cls.rframetime;
		cl.viewangles[PITCH] += jy * joy_pitchspeed->value * cls.rframetime;
	}
}

/* --- RUMBLE SYSTEM (Haptics) --- */

void Controller_Rumble(const char *name, vec3_t source, qboolean from_player, unsigned int duration, unsigned short int volume) {
	maple_device_t *puru = maple_enum_type(0, MAPLE_FUNC_PURUPURU);
	if (!puru || joy_haptic_magnitude->value <= 0) return;

	purupuru_effect_t effect;
	effect.raw = 0;
	effect.motor = 1;
	effect.fpow = (uint8_t)Q_min((volume >> 13) * joy_haptic_magnitude->value, 7);
	effect.freq = 30;
	effect.inc = (uint8_t)Q_min((duration * 60) / 1000, 255);
	purupuru_rumble(puru, &effect);
}

void Haptic_Feedback(const char *name, int effect_volume, int effect_duration,
                     int begin, int attack, int fade,
                     int dir_x, int dir_y, int dir_z, float distance_direction) {
	/* Translate standard Quake II PC gamepad haptics directly to Dreamcast PuruPuru (Jump Pack) rumble */
	vec3_t source = { (float)dir_x, (float)dir_y, (float)dir_z };
	Controller_Rumble(name, source, true, (unsigned int)effect_duration, (unsigned short int)effect_volume);
}

/* --- KEYBOARD TRANSLATION --- */

int DC_HW_TranslateKey(int keysym) {
	if (keysym >= KBD_KEY_A && keysym <= KBD_KEY_Z) return 'a' + (keysym - KBD_KEY_A);
	if (keysym >= KBD_KEY_1 && keysym <= KBD_KEY_9) return '1' + (keysym - KBD_KEY_1);
	if (keysym == KBD_KEY_0) return '0';
	switch (keysym) {
		case KBD_KEY_ENTER: return K_ENTER;
		case KBD_KEY_ESCAPE: return K_ESCAPE;
		case KBD_KEY_BACKSPACE: return K_BACKSPACE;
		case KBD_KEY_TAB: return K_TAB;
		case KBD_KEY_SPACE: return ' ';
		case KBD_KEY_LEFT: return K_LEFTARROW;
		case KBD_KEY_RIGHT: return K_RIGHTARROW;
		case KBD_KEY_UP: return K_UPARROW;
		case KBD_KEY_DOWN: return K_DOWNARROW;
		default: return 0;
	}
}
