/*
 * Copyright (C) 2026 Daniel Espinosa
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

#include "input.h"
#include "keyboard.h"
#include "client.h"
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/keyboard.h>
#include <dc/maple/mouse.h>
#include <dc/maple/purupuru.h>

// ----

// Maximal mouse move per frame
#define MOUSE_MAX 3000

// Minimal mouse move per frame
#define MOUSE_MIN 40

// ----

typedef enum
{
	LAYOUT_NONE = -1,
	LAYOUT_DEFAULT,
	LAYOUT_SOUTHPAW,
	LAYOUT_LEGACY,
	LAYOUT_LEGACY_SOUTHPAW,
} sticklayout_t;

typedef struct
{
	float x;
	float y;
} thumbstick_t;

typedef struct
{
	thumbstick_t left;
	thumbstick_t right;
	float *forwardmove;
	float *sidemove;
	float *yaw;
	float *pitch;
	float extra_scale;
	qboolean extra_active;
} joystate_t;

typedef enum
{
	REASON_NONE,
	REASON_CONTROLLERINIT
} updates_countdown_reasons;

// ----

// These are used to communicate the events collected by
// IN_Update() called at the beginning of a frame to the
// actual movement functions called at a later time.
static float mouse_x, mouse_y;
static int joystick_left_x, joystick_left_y, joystick_right_x, joystick_right_y;
static qboolean mlooking;

// The last time input events were processed.
// Used throughout the client.
int sys_frame_time;

// the joystick altselector that turns K_BTN_X into K_BTN_X_ALT
// is pressed
qboolean joy_altselector_pressed = false;

// Gamepad labels' style (Xbox, Playstation, etc.) in use, normally set after detection
gamepad_labels_t joy_current_lbls = LBL_SDL;

// Using japanese style for confirm & cancel buttons on gamepad
qboolean japanese_confirm = false;

// Console Variables
cvar_t *freelook;
cvar_t *lookstrafe;
cvar_t *m_forward;
cvar_t *m_pitch;
cvar_t *m_side;
cvar_t *m_up;
cvar_t *m_yaw;
static cvar_t *sensitivity;

static cvar_t *exponential_speedup;
static cvar_t *in_grab;
static cvar_t *m_filter;
static cvar_t *windowed_pauseonfocuslost;
static cvar_t *windowed_mouse;

// ----

qboolean show_gamepad = false, show_haptic = false;

static maple_device_t *controller = NULL;

// Gamepad labels' style (Xbox, Playstation, etc.) requested by user
static cvar_t *joy_labels;

// Gamepad style for confirm and cancel buttons (traditional or japanese)
static cvar_t *joy_confirm;

// Joystick sensitivity
static cvar_t *joy_sensitivity;
static cvar_t *joy_advanced;
static cvar_t *joy_yawspeed;
static cvar_t *joy_pitchspeed;
static cvar_t *joy_extra_yawspeed;
static cvar_t *joy_extra_pitchspeed;
static cvar_t *joy_ramp_time;
static cvar_t *joy_outer_threshold;
static cvar_t *joy_forwardsensitivity;
static cvar_t *joy_sidesensitivity;
void IN_ApplyJoyPreset(void);

// Joystick's analog sticks configuration
static sticklayout_t joy_active_layout;
cvar_t *joy_layout;
static cvar_t *joy_left_expo;
static cvar_t *joy_left_snapaxis;
static cvar_t *joy_left_deadzone;
static cvar_t *joy_right_expo;
static cvar_t *joy_right_snapaxis;
static cvar_t *joy_right_deadzone;

// Joystick's trigger threshold
static cvar_t *joy_trigger;

// Joystick haptic
static cvar_t *joy_haptic_magnitude;
static cvar_t *joy_haptic_distance;

// To ignore SDL_JOYDEVICEADDED at game init. Allows for hot plugging of game controller afterwards.
static qboolean first_init = true;

// Countdown of calls to IN_Update(), needed for controller init and gyro calibration
static unsigned short int updates_countdown = 30;

// Reason for the countdown
static updates_countdown_reasons countdown_reason = REASON_CONTROLLERINIT;

// Threshold at which a trigger press is registered, in SDL units
static int trig_thresh;

/* ------------------------------------------------------------------ */

/*
 * This creepy function translates SDL keycodes into
 * the id Tech 2 engine's internal representation.
 */
static int IN_TranslateMapleToQ2Key(int keysym)
{
	if (keysym >= KBD_KEY_A && keysym <= KBD_KEY_Z)
		return 'a' + (keysym - KBD_KEY_A);
	if (keysym >= KBD_KEY_1 && keysym <= KBD_KEY_9)
		return '1' + (keysym - KBD_KEY_1);
	if (keysym == KBD_KEY_0)
		return '0';

	switch (keysym)
	{
		case KBD_KEY_ENTER: return K_ENTER;
		case KBD_KEY_ESCAPE: return K_ESCAPE;
		case KBD_KEY_BACKSPACE: return K_BACKSPACE;
		case KBD_KEY_TAB: return K_TAB;
		case KBD_KEY_SPACE: return ' ';
		case KBD_KEY_MINUS: return '-';
		case KBD_KEY_PLUS: return '=';
		case KBD_KEY_LBRACKET: return '[';
		case KBD_KEY_RBRACKET: return ']';
		case KBD_KEY_BACKSLASH: return '\\';
		case KBD_KEY_SEMICOLON: return ';';
		case KBD_KEY_QUOTE: return '\'';
		case KBD_KEY_TILDE: return '`';
		case KBD_KEY_COMMA: return ',';
		case KBD_KEY_PERIOD: return '.';
		case KBD_KEY_SLASH: return '/';
		case KBD_KEY_CAPSLOCK: return K_CAPSLOCK;
		case KBD_KEY_F1: return K_F1;
		case KBD_KEY_F2: return K_F2;
		case KBD_KEY_F3: return K_F3;
		case KBD_KEY_F4: return K_F4;
		case KBD_KEY_F5: return K_F5;
		case KBD_KEY_F6: return K_F6;
		case KBD_KEY_F7: return K_F7;
		case KBD_KEY_F8: return K_F8;
		case KBD_KEY_F9: return K_F9;
		case KBD_KEY_F10: return K_F10;
		case KBD_KEY_F11: return K_F11;
		case KBD_KEY_F12: return K_F12;
		case KBD_KEY_PRINT: return K_PRINT;
		case KBD_KEY_SCRLOCK: return K_SCROLLOCK;
		case KBD_KEY_PAUSE: return K_PAUSE;
		case KBD_KEY_INSERT: return K_INS;
		case KBD_KEY_HOME: return K_HOME;
		case KBD_KEY_PGUP: return K_PGUP;
		case KBD_KEY_DEL: return K_DEL;
		case KBD_KEY_END: return K_END;
		case KBD_KEY_PGDOWN: return K_PGDN;
		case KBD_KEY_RIGHT: return K_RIGHTARROW;
		case KBD_KEY_LEFT: return K_LEFTARROW;
		case KBD_KEY_DOWN: return K_DOWNARROW;
		case KBD_KEY_UP: return K_UPARROW;
		case KBD_KEY_PAD_NUMLOCK: return K_KP_NUMLOCK;
		case KBD_KEY_PAD_DIVIDE: return K_KP_SLASH;
		case KBD_KEY_PAD_MULTIPLY: return K_KP_STAR;
		case KBD_KEY_PAD_MINUS: return K_KP_MINUS;
		case KBD_KEY_PAD_PLUS: return K_KP_PLUS;
		case KBD_KEY_PAD_ENTER: return K_KP_ENTER;
		case KBD_KEY_PAD_1: return K_KP_END;
		case KBD_KEY_PAD_2: return K_KP_DOWNARROW;
		case KBD_KEY_PAD_3: return K_KP_PGDN;
		case KBD_KEY_PAD_4: return K_KP_LEFTARROW;
		case KBD_KEY_PAD_5: return K_KP_5;
		case KBD_KEY_PAD_6: return K_KP_RIGHTARROW;
		case KBD_KEY_PAD_7: return K_KP_HOME;
		case KBD_KEY_PAD_8: return K_KP_UPARROW;
		case KBD_KEY_PAD_9: return K_KP_PGUP;
		case KBD_KEY_PAD_0: return K_KP_INS;
		case KBD_KEY_PAD_PERIOD: return K_KP_DEL;
		default: return 0;
	}
}

static void IN_Controller_Init(qboolean notify_user);
static void IN_Controller_Shutdown(qboolean notify_user);

/*
 * Sets the gamepad buttons' style of labels (SDL, Xbox, PS, Switch).
 * They are only visible in the gamepad binding options.
 * Traditional binding uses SDL style, no matter the gamepad.
 */
static void
IN_GamepadLabels_Changed(void)
{
	const int requested = (int)joy_labels->value;
	joy_labels->modified = false;
	joy_current_lbls = LBL_SDL;

	// For Dreamcast, we can just use one style.
	if (requested >= LBL_SDL && requested < LBL_MAX_COUNT)
	{
		joy_current_lbls = (gamepad_labels_t)requested;
	}
}

/*
 * Sets which gamepad button works as "confirm", and which
 * works as "cancel", in menus.
 */
static void
IN_GamepadConfirm_Changed(void)
{
	const int requested = (int)joy_confirm->value;
	joy_confirm->modified = false;
	japanese_confirm = false;

	// No real auto-detection for Dreamcast controllers, but we can respect the cvar.
	if (requested == 1)
	{
		japanese_confirm = true;
	}
}

/*
 * Sets the threshold at which a trigger press is registered as a button
 */
static void
IN_GamepadTrigger_Changed(void)
{
	float thresh = joy_trigger->value;
	joy_trigger->modified = false;
	thresh = Q_clamp(thresh, 0.001f, 1.0f);
	trig_thresh = 32766.0f * thresh;	// max value = 32767
}

static void
IN_VirtualKeyEvent(int keynum, qboolean *state_store, qboolean new_state)
{
	static int repeat_key = 0;
	static int repeat_time = 0;
	const int REPEAT_DELAY = 300;  // ms before repeat starts
	const int REPEAT_INTERVAL = 80; // ms between repeats

	if (new_state != *state_store)
	{
		*state_store = new_state;
		Key_Event(keynum, *state_store, true);
		
		// Start repeat timer for direction keys in menu mode
		if (new_state && cls.key_dest == key_menu) {
			repeat_key = keynum;
			repeat_time = Sys_Milliseconds() + REPEAT_DELAY;
		} else {
			repeat_key = 0;
		}
	}
	else if (new_state && repeat_key == keynum && cls.key_dest == key_menu)
	{
		// Key held - check for repeat
		int now = Sys_Milliseconds();
		if (now >= repeat_time) {
			Key_Event(keynum, true, true);
			repeat_time = now + REPEAT_INTERVAL;
		}
	}
}

qboolean IN_NumpadIsOn()
{
	maple_device_t *kbd = maple_enum_type(0, MAPLE_FUNC_KEYBOARD);
	if (kbd) {
		kbd_state_t *state = (kbd_state_t*)maple_dev_status(kbd);
		if (state)
			return state->cond.leds.num_lock;
	}
	return false;
}

/* ------------------------------------------------------------------ */

/*
 * Updates the input queue state. Called every
 * frame by the client and does nearly all the
 * input magic.
 */
void
IN_Update(void)
{
	static qboolean left_trigger = false;
	static qboolean right_trigger = false;
	static qboolean left_stick[4] = {false, false, false, false};   // left, right, up, down virtual keys
	maple_device_t *dev;
	int p, u;

	// Reset joystick input to prevent stuck inputs if controller invalid/mode change
	joystick_left_x = 0;
	joystick_left_y = 0;
	joystick_right_x = 0;
	joystick_right_y = 0;

	// Loop through all ports and units to get input
	for (p = 0; p < MAPLE_PORT_COUNT; p++) {
		for (u = 0; u < MAPLE_UNIT_COUNT; u++) {
			dev = maple_enum_dev(p, u);
			if (!dev) continue;

			if (dev->info.functions & MAPLE_FUNC_CONTROLLER) {
				cont_state_t* state = (cont_state_t*)maple_dev_status(dev);
				if (state && p == 0) { // Only process first controller for now
					static uint32_t old_buttons = 0;
					uint32_t changed = state->buttons ^ old_buttons;
					if (changed) {
						/* Only mark as 'special' if not in gameplay, to avoid console history navigation
						   interference, except for START which always needs to be special to open the menu. */
						qboolean is_game = (cls.key_dest == key_game);

						if (changed & CONT_A) Key_Event(K_BTN_SOUTH, (state->buttons & CONT_A) != 0, !is_game);
						if (changed & CONT_B) Key_Event(K_BTN_EAST, (state->buttons & CONT_B) != 0, !is_game);
						if (changed & CONT_X) Key_Event(K_BTN_WEST, (state->buttons & CONT_X) != 0, !is_game);
						if (changed & CONT_Y) Key_Event(K_BTN_NORTH, (state->buttons & CONT_Y) != 0, !is_game);
						if (changed & CONT_START) Key_Event(K_ESCAPE, (state->buttons & CONT_START) != 0, true);
						if (changed & CONT_DPAD_UP) Key_Event(K_UPARROW, (state->buttons & CONT_DPAD_UP) != 0, !is_game);
						if (changed & CONT_DPAD_DOWN) Key_Event(K_DOWNARROW, (state->buttons & CONT_DPAD_DOWN) != 0, !is_game);
						if (changed & CONT_DPAD_LEFT) Key_Event(K_LEFTARROW, (state->buttons & CONT_DPAD_LEFT) != 0, !is_game);
						if (changed & CONT_DPAD_RIGHT) Key_Event(K_RIGHTARROW, (state->buttons & CONT_DPAD_RIGHT) != 0, !is_game);
					}

					old_buttons = state->buttons;

					IN_VirtualKeyEvent(K_TRIG_LEFT, &left_trigger, state->ltrig > 128);
					IN_VirtualKeyEvent(K_TRIG_RIGHT, &right_trigger, state->rtrig > 128);

					if (!cl_paused->value && cls.key_dest == key_game) {
						joystick_left_x = state->joyx * 258;
						joystick_left_y = state->joyy * 258;
						joystick_right_x = 0;
						joystick_right_y = 0;
					} else if (cls.key_dest == key_menu) {
						IN_VirtualKeyEvent(K_LEFTARROW, &left_stick[0], state->joyx < -64);
						IN_VirtualKeyEvent(K_RIGHTARROW, &left_stick[1], state->joyx > 64);
						IN_VirtualKeyEvent(K_UPARROW, &left_stick[2], state->joyy < -64);
						IN_VirtualKeyEvent(K_DOWNARROW, &left_stick[3], state->joyy > 64);
					}
				}
			}

			if (dev->info.functions & MAPLE_FUNC_KEYBOARD) {
				kbd_state_t *kbd_state = (kbd_state_t *)maple_dev_status(dev);
				if (kbd_state) {
					int i, q2key;
					for (i = 0; i < KBD_MAX_KEYS; i++) {
						if (kbd_state->key_states[i].is_down != kbd_state->key_states[i].was_down) {
							q2key = IN_TranslateMapleToQ2Key(i);
							if (q2key) {
								Key_Event(q2key, kbd_state->key_states[i].is_down, q2key > 255);
							}
						}
					}
					int key;
					while((key = kbd_queue_pop(dev, true)) != KBD_QUEUE_END) {
						Char_Event(key);
					}
				}
			}

			if (dev->info.functions & MAPLE_FUNC_MOUSE) {
				mouse_state_t *mouse_state = (mouse_state_t *)maple_dev_status(dev);
				if (mouse_state) {
					if (cls.key_dest == key_game && (int) cl_paused->value == 0) {
						mouse_x += mouse_state->dx;
						mouse_y += mouse_state->dy;
					}
					static uint32_t old_mouse_buttons = 0;
					uint32_t mbuttons = mouse_state->buttons;
					uint32_t mchanged = mbuttons ^ old_mouse_buttons;
					if (mchanged) {
						if (mchanged & MOUSE_LEFTBUTTON) Key_Event(K_MOUSE1, (mbuttons & MOUSE_LEFTBUTTON) != 0, true);
						if (mchanged & MOUSE_RIGHTBUTTON) Key_Event(K_MOUSE2, (mbuttons & MOUSE_RIGHTBUTTON) != 0, true);
						if (mchanged & MOUSE_SIDEBUTTON) Key_Event(K_MOUSE3, (mbuttons & MOUSE_SIDEBUTTON) != 0, true);
					}
					old_mouse_buttons = mbuttons;
				}
			}
		}
	}

	// We need to save the frame time so other subsystems
	// know the exact time of the last input events.
	sys_frame_time = Sys_Milliseconds();

	// Hot plugging delay handling, to not be "overwhelmed" because some controllers
	// present themselves as two different devices, triggering SDL_JOYDEVICEADDED
	// too many times. They could trigger it even at game initialization.
	// Also used to keep time of the 'controller gyro calibration' pause.
	if (updates_countdown)
	{
		updates_countdown--;
		if (!updates_countdown)		// Countdown finished, apply needed action by reason
		{
			switch (countdown_reason)
			{
				case REASON_CONTROLLERINIT:
					if (!first_init)
					{
						IN_Controller_Shutdown(false);
						IN_Controller_Init(true);
					}
					else
					{
						first_init = false;
					}
					break;

				default:
					break;	// avoiding compiler warning
			}
			countdown_reason = REASON_NONE;
		}
	}

	if (joy_sensitivity->modified)
	{
		IN_ApplyJoyPreset();
	}
	if (joy_labels->modified)
	{
		IN_GamepadLabels_Changed();
	}
	if (joy_confirm->modified)
	{
		IN_GamepadConfirm_Changed();
	}
	if (joy_trigger->modified)
	{
		IN_GamepadTrigger_Changed();
	}
}

/*
 * Joystick vector magnitude
 */
static float
IN_StickMagnitude(thumbstick_t stick)
{
	return sqrtf((stick.x * stick.x) + (stick.y * stick.y));
}

/*
 * Scales "v" from [deadzone, 1] range to [0, 1] range, then inherits sign
 */
static float
IN_MapRange(float v, float deadzone, float sign)
{
	return ((v - deadzone) / (1 - deadzone)) * sign;
}

/*
 * Radial deadzone based on github.com/jeremiah-sypult/Quakespasm-Rift
 */
static thumbstick_t
IN_RadialDeadzone(thumbstick_t stick, float deadzone, float threshold)
{
	thumbstick_t result = {0};
	float magnitude = Q_min(IN_StickMagnitude(stick), 1.0f);

	if (magnitude >= threshold)
	{
		result.x = stick.x / magnitude;
		result.y = stick.y / magnitude;
	}
	else if (magnitude > deadzone)
	{
		const float scale =
			((magnitude - deadzone) / (threshold - deadzone)) / magnitude;
		result.x = stick.x * scale;
		result.y = stick.y * scale;
	}

	return result;
}

/*
 * Sloped axial deadzone based on github.com/Minimuino/thumbstick-deadzones
 * Provides a "snap-to-axis" feeling, without losing precision near the center of the stick
 */
static thumbstick_t
IN_SlopedAxialDeadzone(thumbstick_t stick, float deadzone)
{
	thumbstick_t result = {0};
	float abs_x = fabsf(stick.x);
	float abs_y = fabsf(stick.y);
	float sign_x = copysignf(1.0f, stick.x);
	float sign_y = copysignf(1.0f, stick.y);
	float deadzone_x = deadzone * abs_y;	// deadzone of one axis depends...
	float deadzone_y = deadzone * abs_x;	// ...on the value of the other axis

	if (abs_x > deadzone_x)
	{
		result.x = IN_MapRange(abs_x, deadzone_x, sign_x);
	}
	if (abs_y > deadzone_y)
	{
		result.y = IN_MapRange(abs_y, deadzone_y, sign_y);
	}

	return result;
}

/*
 * Exponent applied on stick magnitude
 */
static thumbstick_t
IN_ApplyExpo(thumbstick_t stick, float exponent)
{
	thumbstick_t result = {0};
	float magnitude = IN_StickMagnitude(stick);
	if (magnitude == 0)
	{
		return result;
	}

	const float eased = powf(magnitude, exponent) / magnitude;
	result.x = stick.x * eased;
	result.y = stick.y * eased;
	return result;
}

static void
IN_UpdateStickLayout(joystate_t *joy)
{
	switch (joy_active_layout)
	{
		case LAYOUT_SOUTHPAW:
			joy->forwardmove = &joy->right.y;
			joy->sidemove = &joy->right.x;
			joy->yaw = &joy->left.x;
			joy->pitch = &joy->left.y;
			break;

		case LAYOUT_LEGACY:
			joy->forwardmove = &joy->left.y;
			joy->sidemove = &joy->right.x;
			joy->yaw = &joy->left.x;
			joy->pitch = &joy->right.y;
			break;

		case LAYOUT_LEGACY_SOUTHPAW:
			joy->forwardmove = &joy->right.y;
			joy->sidemove = &joy->left.x;
			joy->yaw = &joy->right.x;
			joy->pitch = &joy->left.y;
			break;

		default: // LAYOUT_DEFAULT or LAYOUT_NONE
			joy->forwardmove = &joy->right.y; // Movement assigned to right stick (non-existent)
			joy->sidemove = &joy->right.x;   // Movement assigned to right stick (non-existent)
			joy->yaw = &joy->left.x;         // View (Yaw) assigned to left stick
			joy->pitch = &joy->left.y;       // View (Pitch) assigned to left stick
			break;
	}
}

static qboolean
IN_CrossedThreshold(joystate_t *joy, float outer_threshold)
{
	const float magnitude = Q_magnitude(*joy->yaw, *joy->pitch);
	return (magnitude >= outer_threshold);
}

static void
IN_UpdateExtraSpeed(float delta_time, float outer_threshold, joystate_t *joy)
{
	if ((joy_extra_yawspeed->value > 0.0f || joy_extra_pitchspeed->value > 0.0f)		
		&& IN_CrossedThreshold(joy, outer_threshold))
	{
		const float ramp_time = Q_clamp(joy_ramp_time->value, 0.0f, 1.0f);

		if (ramp_time > 1.0e-6f)
		{
			static float elapsed_time;

			if (joy->extra_active)
			{
				if (elapsed_time < ramp_time)
				{
					// Continue ramp
					elapsed_time += delta_time;
					joy->extra_scale = elapsed_time / ramp_time;
					joy->extra_scale = Q_min(joy->extra_scale, 1.0f);
				}
			}
			else
			{
				// Start ramp
				elapsed_time = 0.0f;
				joy->extra_scale = 0.0f;
				joy->extra_active = true;
			}
		}
		else
		{
			// Instant ramp
			joy->extra_scale = 1.0f;
			joy->extra_active = true;
		}
	}
	else
	{
		// Reset ramp
		joy->extra_scale = 0.0f;
		joy->extra_active = false;
	}
}

static void
IN_GamepadMove(usercmd_t *cmd)
{
	static joystate_t joy;

	// Factor used to transform from SDL joystick input ([-32768, 32767]) to
	// [-1, 1] range
	static const float normalize_sdl_axis = 1.0f / 32768.0f;

	// Left thumbstick settings
	const float left_expo = Q_clamp(joy_left_expo->value, 1.0f, 5.0f);
	const float left_snapaxis = Q_clamp(joy_left_snapaxis->value, 0.0f, 0.5f);
	const float left_deadzone = Q_clamp(joy_left_deadzone->value, 0.0f, 0.5f);

	// Right thumbstick settings
	const float right_expo = Q_clamp(joy_right_expo->value, 1.0f, 5.0f);
	const float right_snapaxis = Q_clamp(joy_right_snapaxis->value, 0.0f, 0.5f);
	const float right_deadzone = Q_clamp(joy_right_deadzone->value, 0.0f, 0.5f);

	// Shared settings
	const float outer_threshold =
		1.0f - Q_clamp(joy_outer_threshold->value, 0.0f, 0.3f);

	// Update stick layout
	const int layout = lroundf(Q_clamp(joy_layout->value, LAYOUT_DEFAULT,
									   LAYOUT_LEGACY_SOUTHPAW));
	if (joy_active_layout != layout)
	{
		joy_active_layout = layout;
		Mem_Set(&joy, 0, sizeof(joy));
		IN_UpdateStickLayout(&joy);
	}

	// Joystick reading and processing
	joy.left.x = joystick_left_x * normalize_sdl_axis;
	joy.left.y = joystick_left_y * normalize_sdl_axis;
	joy.right.x = joystick_right_x * normalize_sdl_axis;
	joy.right.y = joystick_right_y * normalize_sdl_axis;

	IN_UpdateExtraSpeed(cls.rframetime, outer_threshold, &joy);

	if (joy.left.x || joy.left.y)
	{
		joy.left = IN_RadialDeadzone(joy.left, left_deadzone, outer_threshold);
		joy.left = IN_SlopedAxialDeadzone(joy.left, left_snapaxis);
		joy.left = IN_ApplyExpo(joy.left, left_expo);
	}

	if (joy.right.x || joy.right.y)
	{
		joy.right =
			IN_RadialDeadzone(joy.right, right_deadzone, outer_threshold);
		joy.right = IN_SlopedAxialDeadzone(joy.right, right_snapaxis);
		joy.right = IN_ApplyExpo(joy.right, right_expo);
	}

	if (*joy.yaw)
	{
		const float speed =
			joy_yawspeed->value + joy.extra_scale * joy_extra_yawspeed->value;
		cl.viewangles[YAW] -= (*joy.yaw) * speed * cls.rframetime;
	}

	if (*joy.pitch)
	{
		const float speed = joy_pitchspeed->value
							+ joy.extra_scale * joy_extra_pitchspeed->value
								  * Q_signf(joy_pitchspeed->value);
		cl.viewangles[PITCH] += (*joy.pitch) * speed * cls.rframetime;
	}

	if (*joy.forwardmove)
	{
		// We need to be twice as fast because with joystick we run...
		cmd->forwardmove -= m_forward->value * joy_forwardsensitivity->value
							* cl_forwardspeed->value * 2.0f
							* (*joy.forwardmove);
	}

	if (*joy.sidemove)
	{
		// We need to be twice as fast because with joystick we run...
		cmd->sidemove += m_side->value * joy_sidesensitivity->value
						 * cl_sidespeed->value * 2.0f * (*joy.sidemove);
	}
}

/*
 * Move handling
 */
void
IN_Move(usercmd_t *cmd)
{
	static float old_mouse_x;
	static float old_mouse_y;

	if (m_filter->value)
	{
		if ((mouse_x > 1) || (mouse_x < -1))
		{
			mouse_x = (mouse_x + old_mouse_x) * 0.5;
		}

		if ((mouse_y > 1) || (mouse_y < -1))
		{
			mouse_y = (mouse_y + old_mouse_y) * 0.5;
		}
	}

	old_mouse_x = mouse_x;
	old_mouse_y = mouse_y;

	if (mouse_x || mouse_y)
	{
		if (!exponential_speedup->value)
		{
			mouse_x *= sensitivity->value;
			mouse_y *= sensitivity->value;
		}
		else
		{
			if ((mouse_x > MOUSE_MIN) || (mouse_y > MOUSE_MIN) ||
				(mouse_x < -MOUSE_MIN) || (mouse_y < -MOUSE_MIN))
			{
				mouse_x = (mouse_x * mouse_x * mouse_x) / 4;
				mouse_y = (mouse_y * mouse_y * mouse_y) / 4;

				if (mouse_x > MOUSE_MAX)
				{
					mouse_x = MOUSE_MAX;
				}
				else if (mouse_x < -MOUSE_MAX)
				{
					mouse_x = -MOUSE_MAX;
				}

				if (mouse_y > MOUSE_MAX)
				{
					mouse_y = MOUSE_MAX;
				}
				else if (mouse_y < -MOUSE_MAX)
				{
					mouse_y = -MOUSE_MAX;
				}
			}
		}

		// add mouse X/Y movement to cmd
		if ((in_strafe.state & 1) || (lookstrafe->value && mlooking))
		{
			cmd->sidemove += m_side->value * mouse_x;
		}
		else
		{
			cl.viewangles[YAW] -= m_yaw->value * mouse_x;
		}

		if ((mlooking || freelook->value) && !(in_strafe.state & 1))
		{
			cl.viewangles[PITCH] += m_pitch->value * mouse_y;
		}
		else
		{
			cmd->forwardmove -= m_forward->value * mouse_y;
		}

		mouse_x = mouse_y = 0;
	}

	if (controller)
	{
		IN_GamepadMove(cmd);
	}
}

/* ------------------------------------------------------------------ */

/*
 * Look down
 */
static void
IN_MLookDown(void)
{
	mlooking = true;
}

/*
 * Look up
 */
static void
IN_MLookUp(void)
{
	mlooking = false;
	IN_CenterView();
}

static void
IN_JoyAltSelectorDown(void)
{
	joy_altselector_pressed = true;
}

static void
IN_JoyAltSelectorUp(void)
{
	joy_altselector_pressed = false;
}

/*
 * Removes all pending events from SDLs queue.
 */
void
In_FlushQueue(void)
{
	Key_MarkAllUp();
	IN_JoyAltSelectorUp();
}

/*
 * Controller_Rumble:
 *	name = sound file name
 *	effect_volume = 0..USHRT_MAX
 *	effect_duration is in ms
 *	source = origin of audio
 *	from_player = if source is the client (player)
 */
void
Controller_Rumble(const char *name, vec3_t source, qboolean from_player,
		unsigned int duration, unsigned short int volume)
{
	// The low_freq and hi_freq variables are first used as float multipliers,
	// then overwritten with the final integer rumble values.
	vec_t intens = 0.0f, low_freq = 1.0f, hi_freq = 1.0f, dist_prop;
	unsigned short int max_distance = 4;
	unsigned int effect_volume;

	if (!show_haptic || !controller || joy_haptic_magnitude->value <= 0
		|| volume == 0 || duration == 0)
	{
		return;
	}

	if (strstr(name, "weapons/"))
	{
		intens = 1.75f;

		if (strstr(name, "/blastf") || strstr(name, "/hyprbf") || strstr(name, "/nail"))
		{
			intens = 0.125f;	// dampen blasters and nailgun's fire
			low_freq = 0.7f;
			hi_freq = 1.2f;
		}
		else if (strstr(name, "/shotgf") || strstr(name, "/rocklf"))
		{
			low_freq = 1.1f;	// shotgun & RL shouldn't feel so weak
			duration *= 0.7;
		}
		else if (strstr(name, "/sshotf"))
		{
			duration *= 0.6;	// the opposite for super shotgun
		}
		else if (strstr(name, "/machgf") || strstr(name, "/disint"))
		{
			intens = 1.125f;	// machine gun & disruptor fire
		}
		else if (strstr(name, "/grenlb") || strstr(name, "/hgrenb")	// bouncing grenades
			|| strstr(name, "open") || strstr(name, "warn"))	// rogue's items
		{
			return;	// ... don't have feedback
		}
		else if (strstr(name, "/plasshot"))	// phalanx cannon
		{
			intens = 1.0f;
			hi_freq = 0.3f;
			duration *= 0.5;
		}
		else if (strstr(name, "x"))		// explosions...
		{
			low_freq = 1.1f;
			hi_freq = 0.9f;
			max_distance = 550;		// can be felt far away
		}
		else if (strstr(name, "r"))		// reloads & ion ripper fire
		{
			low_freq = 0.1f;
			hi_freq = 0.6f;
		}
	}
	else if (strstr(name, "player/land"))
	{
		intens = 2.2f;	// fall without injury
		low_freq = 1.1f;
	}
	else if (strstr(name, "player/") || strstr(name, "players/"))
	{
		low_freq = 1.2f;	// exaggerate player damage
		if (strstr(name, "/burn") || strstr(name, "/pain100") || strstr(name, "/pain75"))
		{
			intens = 2.4f;
		}
		else if (strstr(name, "/fall") || strstr(name, "/pain50") || strstr(name, "/pain25"))
		{
			intens = 2.7f;
		}
		else if (strstr(name, "/death"))
		{
			intens = 2.9f;
		}
	}
	else if (strstr(name, "doors/"))
	{
		intens = 0.125f;
		low_freq = 0.4f;
		max_distance = 280;
	}
	else if (strstr(name, "plats/"))
	{
		intens = 1.0f;			// platforms rumble...
		max_distance = 200;		// when player near them
	}
	else if (strstr(name, "world/"))
	{
		max_distance = 3500;	// ambient events
		if (strstr(name, "/dish") || strstr(name, "/drill2a") || strstr(name, "/dr_")
			|| strstr(name, "/explod1") || strstr(name, "/rocks")
			|| strstr(name, "/rumble"))
		{
			intens = 0.28f;
			low_freq = 0.7f;
		}
		else if (strstr(name, "/quake"))
		{
			intens = 0.67f;		// (earth)quakes are more evident
			low_freq = 1.2f;
		}
		else if (strstr(name, "/train2"))
		{
			intens = 0.28f;
			max_distance = 290;	// just machinery
		}
	}

	if (intens == 0.0f)
	{
		return;
	}

	if (from_player)
	{
		dist_prop = 1.0f;
	}
	else
	{
		dist_prop = VectorLength(source);
		if (dist_prop > max_distance)
		{
			return;
		}
		dist_prop = (max_distance - dist_prop) / max_distance;
	}

	vec_t low_freq_mult = low_freq;
	vec_t hi_freq_mult = hi_freq;

	effect_volume = joy_haptic_magnitude->value * intens * dist_prop * volume;
	low_freq = Q_min(effect_volume * low_freq, USHRT_MAX);
	hi_freq = Q_min(effect_volume * hi_freq, USHRT_MAX);

	maple_device_t *puru = maple_enum_type(0, MAPLE_FUNC_PURUPURU);
	if (puru) {
		purupuru_effect_t effect;
		uint32_t total_volume;
		uint8_t intensity;

		// Use the new purupuru_effect_t structure
		effect.raw = 0; // Clear all fields

		// Set motor
		effect.motor = 1;

		// Combine low and high frequency volumes for a single intensity value.
		total_volume = (unsigned short)low_freq + (unsigned short)hi_freq;
		intensity = Q_min(total_volume >> 14, 7); // Scale to 0-7 for fpow

		// Set power. We'll just use forward power for simplicity.
		effect.fpow = intensity;

		// Set frequency based on the original multipliers.
		if (hi_freq_mult > low_freq_mult) {
			effect.freq = 45; // Higher frequency
		} else if (low_freq_mult > hi_freq_mult) {
			effect.freq = 15; // Lower frequency
		} else {
			effect.freq = 30; // Medium frequency
		}
		// Set duration. The new field is 'inc'.
		uint32_t vmu_duration = (duration * 60) / 1000;
		effect.inc = Q_min(vmu_duration, 255);
		purupuru_rumble(puru, &effect);
	}
}

/*
 * Game Controller
 */
static void
IN_Controller_Init(qboolean notify_user)
{
	cvar_t *cvar;

	cvar = Cvar_Get("in_initjoy", "1", CVAR_NOSET);
	if (!cvar->value)
	{
		return;
	}

	if (notify_user)
	{
		Com_Printf("- Maple input init -\n");
	}

	controller = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
	if (controller) {
		show_gamepad = true;
		Com_Printf("Found Dreamcast Controller on port %c\n", 'A' + controller->port);
		if (maple_enum_type(0, MAPLE_FUNC_PURUPURU)) {
			show_haptic = true;
			Com_Printf("Found Puru-Puru Pack\n");
		}
	}

	if (maple_enum_type(0, MAPLE_FUNC_KEYBOARD)) {
		Com_Printf("Found Dreamcast Keyboard\n");
	}
	if (maple_enum_type(0, MAPLE_FUNC_MOUSE)) {
		Com_Printf("Found Dreamcast Mouse\n");
	}

	IN_GamepadLabels_Changed();
	IN_GamepadConfirm_Changed();
	IN_GamepadTrigger_Changed();
}

typedef struct
{
	float yawspeed;
	float pitchspeed;
	float extra_yawspeed;
	float extra_pitchspeed;
	float ramp_time;
} joy_preset_t;

static const joy_preset_t joy_presets[] = {
	[0] = {   0.0f,   0.0f,   0.0f,   0.0f, 0.00f },
	[1] = {  50.0f,  50.0f,  60.0f,   0.0f, 0.50f },
	[2] = {  80.0f,  50.0f, 150.0f, 120.0f, 0.30f },
	[3] = { 160.0f, 120.0f, 220.0f,   0.0f, 0.35f }, // Default
	[4] = { 240.0f, 200.0f, 220.0f,   0.0f, 0.30f },
	[5] = { 380.0f, 240.0f,   0.0f,   0.0f, 0.00f },
	[6] = { 450.0f, 300.0f,   0.0f,   0.0f, 0.00f },
	[7] = { 500.0f, 500.0f,   0.0f,   0.0f, 0.00f },
	[8] = { 720.0f, 720.0f,   0.0f,   0.0f, 0.00f },
};

void
IN_ApplyJoyPreset(void)
{
	const int final_preset = ARRLEN(joy_presets) - 1;
	const int i = lroundf(Q_clamp(joy_sensitivity->value, 0, final_preset));

	Cvar_SetValue("joy_yawspeed", joy_presets[i].yawspeed);
	Cvar_SetValue("joy_pitchspeed",
				  joy_presets[i].pitchspeed * Q_signf(joy_pitchspeed->value));
	Cvar_SetValue("joy_extra_yawspeed", joy_presets[i].extra_yawspeed);
	Cvar_SetValue("joy_extra_pitchspeed", joy_presets[i].extra_pitchspeed);
	Cvar_SetValue("joy_ramp_time", joy_presets[i].ramp_time);

	joy_sensitivity->modified = false;
}

#define EQF(a, b) (fabsf((a) - (b)) < 1.0e-6f)
qboolean
IN_MatchJoyPreset(void)
{
	const int num_presets = ARRLEN(joy_presets);

	for (int i = 0; i < num_presets; i++)
	{
		if (EQF(joy_presets[i].yawspeed, joy_yawspeed->value)
			&& EQF(joy_presets[i].pitchspeed, fabsf(joy_pitchspeed->value))
			&& EQF(joy_presets[i].extra_yawspeed, joy_extra_yawspeed->value)
			&& EQF(joy_presets[i].extra_pitchspeed, joy_extra_pitchspeed->value)
			&& EQF(joy_presets[i].ramp_time, joy_ramp_time->value))
		{
			Cvar_SetValue("joy_sensitivity", i);
			joy_sensitivity->modified = false;
			return true;
		}
	}

	return false;
}
#undef EQF

/*
 * Initializes the backend
 */
void
IN_Init(void)
{
	Com_Printf("------- input initialization -------\n");

	mouse_x = mouse_y = 0;
	joystick_left_x = joystick_left_y = joystick_right_x = joystick_right_y = 0;
	joy_active_layout = LAYOUT_NONE;

	exponential_speedup = Cvar_Get("exponential_speedup", "0", CVAR_ARCHIVE);
	freelook = Cvar_Get("freelook", "1", CVAR_ARCHIVE);
	in_grab = Cvar_Get("in_grab", "2", CVAR_ARCHIVE);
	lookstrafe = Cvar_Get("lookstrafe", "0", CVAR_ARCHIVE);
	m_filter = Cvar_Get("m_filter", "1", CVAR_ARCHIVE);
	m_up = Cvar_Get("m_up", "1", CVAR_ARCHIVE);
	m_forward = Cvar_Get("m_forward", "1", CVAR_ARCHIVE);
	m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
	m_side = Cvar_Get("m_side", "0.8", CVAR_ARCHIVE);
	m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
	sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);

	joy_haptic_magnitude = Cvar_Get("joy_haptic_magnitude", "0.0", CVAR_ARCHIVE);
	joy_haptic_distance = Cvar_Get("joy_haptic_distance", "100.0", CVAR_ARCHIVE);
	joy_sensitivity = Cvar_Get("joy_sensitivity", "3", CVAR_ARCHIVE);
	joy_advanced = Cvar_Get("joy_advanced", "0", CVAR_ARCHIVE);
	joy_yawspeed = Cvar_Get("joy_yawspeed", "160", CVAR_ARCHIVE);
	joy_pitchspeed = Cvar_Get("joy_pitchspeed", "120", CVAR_ARCHIVE);
	joy_extra_yawspeed = Cvar_Get("joy_extra_yawspeed", "220", CVAR_ARCHIVE);
	joy_extra_pitchspeed = Cvar_Get("joy_extra_pitchspeed", "0", CVAR_ARCHIVE);
	joy_ramp_time = Cvar_Get("joy_ramp_time", "0.35", CVAR_ARCHIVE);
	joy_outer_threshold = Cvar_Get("joy_outer_threshold", "0.02", CVAR_ARCHIVE);
	joy_forwardsensitivity = Cvar_Get("joy_forwardsensitivity", "1.0", CVAR_ARCHIVE);
	joy_sidesensitivity = Cvar_Get("joy_sidesensitivity", "1.0", CVAR_ARCHIVE);

	joy_labels = Cvar_Get("joy_labels", "-1", CVAR_ARCHIVE);
	joy_confirm = Cvar_Get("joy_confirm", "-1", CVAR_ARCHIVE);
	joy_layout = Cvar_Get("joy_layout", "0", CVAR_ARCHIVE);
	joy_left_expo = Cvar_Get("joy_left_expo", "2.0", CVAR_ARCHIVE);
	joy_left_snapaxis = Cvar_Get("joy_left_snapaxis", "0.15", CVAR_ARCHIVE);
	joy_left_deadzone = Cvar_Get("joy_left_deadzone", "0.16", CVAR_ARCHIVE);
	joy_right_expo = Cvar_Get("joy_right_expo", "2.0", CVAR_ARCHIVE);
	joy_right_snapaxis = Cvar_Get("joy_right_snapaxis", "0.15", CVAR_ARCHIVE);
	joy_right_deadzone = Cvar_Get("joy_right_deadzone", "0.16", CVAR_ARCHIVE);
	joy_trigger = Cvar_Get("joy_trigger", "0.2", CVAR_ARCHIVE);

	windowed_pauseonfocuslost = Cvar_Get("vid_pauseonfocuslost", "0", CVAR_USERINFO | CVAR_ARCHIVE);
	windowed_mouse = Cvar_Get("windowed_mouse", "1", CVAR_USERINFO | CVAR_ARCHIVE);

	//Cmd_AddCommand("+mlook", IN_MLookDown);
	//Cmd_AddCommand("-mlook", IN_MLookUp);

	//Cmd_AddCommand("+joyaltselector", IN_JoyAltSelectorDown);
	//Cmd_AddCommand("-joyaltselector", IN_JoyAltSelectorUp);

	IN_Controller_Init(false);

	Com_Printf("------------------------------------\n\n");
}

void
IN_Controller_Shutdown(qboolean notify_user)
{
	if (notify_user)
		Com_Printf("- Maple devices disconnected -\n");

	if (controller)
		controller = NULL;

	show_gamepad = show_haptic = false;
	joystick_left_x = joystick_left_y = joystick_right_x = joystick_right_y = 0;
	joy_active_layout = LAYOUT_NONE;
}

/*
 * Shuts the backend down
 */
void
IN_Shutdown(void)
{
	//Cmd_RemoveCommand("force_centerview");
	//Cmd_RemoveCommand("+mlook");
	//Cmd_RemoveCommand("-mlook");

	//Cmd_RemoveCommand("+joyaltselector");
	//Cmd_RemoveCommand("-joyaltselector");

	Com_Printf("Shutting down input.\n");

	IN_Controller_Shutdown(false);

	// Maple shutdown is handled by KOS
}

/* ------------------------------------------------------------------ */

void
IN_GetClipboardText(char *out, size_t n)
{
	*out = '\0'; // No clipboard on Dreamcast
}

/* Copy string s to the clipboard.
   Returns 0 on success, 1 otherwise.
*/
int
IN_SetClipboardText(const char *s)
{
	return 1; // No clipboard on Dreamcast
}

/* Stub for Haptic Feedback on Dreamcast */
void Haptic_Feedback(const char *name, int effect_volume, int effect_duration,
				int effect_delay, int effect_attack, int effect_fade,
				int effect_x, int effect_y, int effect_z, float effect_distance)
{
    /* TODO: Implement Vibration via PuruPuru Pack */
}
