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
 * Makroncast - in_sdl_common.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../hal_input.h"
#include "../../client/header/client.h"
#include <SDL2/SDL.h>

/* Shared SDL input state (non-static so platform files can set joystick axes) */
input_state_t current_state;
static Uint8 prev_hat_state[2] = {SDL_HAT_CENTERED, SDL_HAT_CENTERED};
static qboolean ignore_next_textinput = false;

/* Focus-loss handling (ported from upstream s_muteonfocusloss /
 * vid_pauseonfocuslost). Lazily registered on first focus event;
 * on Dreamcast these events never fire, so this is PC-only behavior. */
static cvar_t *s_muteonfocusloss;
static cvar_t *windowed_pauseonfocuslost;

/* Trigger state tracking (Dreamcast: axis 2=rtrig, axis 3=ltrig).
 * The DC driver maps released→+32767, fully pressed→-32513.
 * We treat < -1000 as pressed and > 1000 as released (hysteresis). */
#define TRIGGER_PRESSED  (-1000)
#define TRIGGER_RELEASED (1000)
static qboolean trig_left_pressed = false;
static qboolean trig_right_pressed = false;

/* Platform hook for joystick/controller events.
 * Each platform (in_pc.c / in_sdl_dc.c) must implement this. */
extern void HID_HandleJoystickEvent(SDL_Event *event);

static void HID_ResetMotionState(void)
{
	current_state.joy_x = 0;
	current_state.joy_y = 0;
	current_state.joy2_x = 0;
	current_state.joy2_y = 0;
	trig_left_pressed = false;
	trig_right_pressed = false;
}

qboolean HID_IsSpecialKey(unsigned int keysym)
{
	switch (keysym) {
		case SDLK_TAB:
		case SDLK_RETURN:
		case SDLK_ESCAPE:
		case SDLK_BACKSPACE:
		case SDLK_UP:
		case SDLK_DOWN:
		case SDLK_LEFT:
		case SDLK_RIGHT:
		case SDLK_LALT:
		case SDLK_RALT:
		case SDLK_LCTRL:
		case SDLK_RCTRL:
		case SDLK_LSHIFT:
		case SDLK_RSHIFT:
		case SDLK_F1:
		case SDLK_F2:
		case SDLK_F3:
		case SDLK_F4:
		case SDLK_F5:
		case SDLK_F6:
		case SDLK_F7:
		case SDLK_F8:
		case SDLK_F9:
		case SDLK_F10:
		case SDLK_F11:
		case SDLK_F12:
		case SDLK_F13:
		case SDLK_F14:
		case SDLK_F15:
		case SDLK_INSERT:
		case SDLK_DELETE:
		case SDLK_PAGEDOWN:
		case SDLK_PAGEUP:
		case SDLK_HOME:
		case SDLK_END:
		case SDLK_KP_ENTER:
		case SDLK_PAUSE:
		case SDLK_CAPSLOCK:
		case SDLK_SCROLLLOCK:
		case SDLK_PRINTSCREEN:
		case SDLK_MENU:
		case SDLK_APPLICATION:
		case SDLK_MODE:
		case SDLK_HELP:
		case SDLK_NUMLOCKCLEAR:
		case SDLK_KP_DIVIDE:
		case SDLK_KP_MULTIPLY:
		case SDLK_KP_MINUS:
		case SDLK_KP_PLUS:
		case SDLK_KP_PERIOD:
		case SDLK_KP_EQUALS:
		case SDLK_KP_0:
		case SDLK_KP_1:
		case SDLK_KP_2:
		case SDLK_KP_3:
		case SDLK_KP_4:
		case SDLK_KP_5:
		case SDLK_KP_6:
		case SDLK_KP_7:
		case SDLK_KP_8:
		case SDLK_KP_9:
			return true;
		default:
			return false;
	}
}

int HID_TranslateKey(unsigned int keysym)
{
	switch (keysym) {
		case SDLK_TAB: return K_TAB;
		case SDLK_RETURN: return K_ENTER;
		case SDLK_ESCAPE: return K_ESCAPE;
		case SDLK_BACKSPACE: return K_BACKSPACE;
		case SDLK_UP: return K_UPARROW;
		case SDLK_DOWN: return K_DOWNARROW;
		case SDLK_LEFT: return K_LEFTARROW;
		case SDLK_RIGHT: return K_RIGHTARROW;
		case SDLK_LALT:
		case SDLK_RALT: return K_ALT;
		case SDLK_LCTRL:
		case SDLK_RCTRL: return K_CTRL;
		case SDLK_LSHIFT:
		case SDLK_RSHIFT: return K_SHIFT;
		case SDLK_F1: return K_F1;
		case SDLK_F2: return K_F2;
		case SDLK_F3: return K_F3;
		case SDLK_F4: return K_F4;
		case SDLK_F5: return K_F5;
		case SDLK_F6: return K_F6;
		case SDLK_F7: return K_F7;
		case SDLK_F8: return K_F8;
		case SDLK_F9: return K_F9;
		case SDLK_F10: return K_F10;
		case SDLK_F11: return K_F11;
		case SDLK_F12: return K_F12;
		case SDLK_INSERT: return K_INS;
		case SDLK_DELETE: return K_DEL;
		case SDLK_PAGEDOWN: return K_PGDN;
		case SDLK_PAGEUP: return K_PGUP;
		case SDLK_HOME: return K_HOME;
		case SDLK_END: return K_END;
		case SDLK_KP_ENTER: return K_KP_ENTER;
		case SDLK_PAUSE: return K_PAUSE;
		case SDLK_CAPSLOCK: return K_CAPSLOCK;
		case SDLK_SCROLLLOCK: return K_SCROLLOCK;
		case SDLK_PRINTSCREEN: return K_PRINT;
		case SDLK_MENU: return K_MENU;
		case SDLK_APPLICATION: return K_COMPOSE;
		case SDLK_MODE: return K_MODE;
		case SDLK_HELP: return K_HELP;
		case SDLK_NUMLOCKCLEAR: return K_KP_NUMLOCK;
		case SDLK_KP_DIVIDE: return K_KP_SLASH;
		case SDLK_KP_MULTIPLY: return K_KP_STAR;
		case SDLK_KP_MINUS: return K_KP_MINUS;
		case SDLK_KP_PLUS: return K_KP_PLUS;
		case SDLK_KP_PERIOD: return K_KP_DEL;
		case SDLK_KP_EQUALS: return K_KP_EQUALS;
		case SDLK_F13: return K_F13;
		case SDLK_F14: return K_F14;
		case SDLK_F15: return K_F15;
		case SDLK_KP_7: return K_KP_HOME;
		case SDLK_KP_8: return K_KP_UPARROW;
		case SDLK_KP_9: return K_KP_PGUP;
		case SDLK_KP_4: return K_KP_LEFTARROW;
		case SDLK_KP_5: return K_KP_5;
		case SDLK_KP_6: return K_KP_RIGHTARROW;
		case SDLK_KP_1: return K_KP_END;
		case SDLK_KP_2: return K_KP_DOWNARROW;
		case SDLK_KP_3: return K_KP_PGDN;
		case SDLK_KP_0: return K_KP_INS;
		default:
			if (keysym >= SDLK_SPACE && keysym < SDLK_DELETE)
				return keysym;
			return 0;
	}
}

void HID_Read(input_state_t *state)
{
	CPU_Memcpy32(state, &current_state, sizeof(input_state_t));
}

void HID_UpdateCommon(void)
{
	SDL_Event event;
	int key;

	extern int sys_frame_time;
	sys_frame_time = Sys_Milliseconds();

	/* Reset relative movement each frame */
	current_state.mouse_dx = 0;
	current_state.mouse_dy = 0;

	while (SDL_PollEvent(&event)) {
		switch (event.type) {
			case SDL_TEXTINPUT:
				{
					int c = (unsigned char)event.text.text[0];
					if (ignore_next_textinput) {
						ignore_next_textinput = false;
					} else if (c >= ' ' && c <= '~') {
						Char_Event(c);
					}
				}
				break;

			case SDL_KEYDOWN:
				if (!event.key.repeat) {
					qboolean special = true;
					if (event.key.keysym.scancode == SDL_SCANCODE_GRAVE) {
						key = '`';
						ignore_next_textinput = true;
					} else {
						key = HID_TranslateKey(event.key.keysym.sym);
						special = HID_IsSpecialKey(event.key.keysym.sym);
					}
					if (key) Key_Event(key, true, special);
				}
				break;

			case SDL_KEYUP:
				{
					qboolean special = true;
					if (event.key.keysym.scancode == SDL_SCANCODE_GRAVE) {
						key = '`';
					} else {
						key = HID_TranslateKey(event.key.keysym.sym);
						special = HID_IsSpecialKey(event.key.keysym.sym);
					}
					if (key) Key_Event(key, false, special);
				}
				break;

			case SDL_MOUSEMOTION:
				current_state.mouse_dx += event.motion.xrel;
				current_state.mouse_dy += event.motion.yrel;
				break;

			case SDL_MOUSEWHEEL:
				if (event.wheel.y != 0) {
					key = (event.wheel.y > 0) ? K_MWHEELUP : K_MWHEELDOWN;
					Key_Event(key, true, true);
					Key_Event(key, false, true);
				}
				break;

			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:
				switch (event.button.button) {
					case SDL_BUTTON_LEFT: key = K_MOUSE1; break;
					case SDL_BUTTON_MIDDLE: key = K_MOUSE3; break;
					case SDL_BUTTON_RIGHT: key = K_MOUSE2; break;
					case SDL_BUTTON_X1: key = K_MOUSE4; break;
					case SDL_BUTTON_X2: key = K_MOUSE5; break;
					default: key = 0; break;
				}
				if (key) Key_Event(key, (event.type == SDL_MOUSEBUTTONDOWN), true);
				break;

case SDL_JOYHATMOTION:
				{
					Uint8 hat = event.jhat.hat;
					Uint8 new_state = event.jhat.value;
					Uint8 changed;

					if (hat >= 2) break;

					changed = prev_hat_state[hat] ^ new_state;

					if (changed & SDL_HAT_UP)
						Key_Event(K_DPAD_UP, (new_state & SDL_HAT_UP) != 0, true);
					if (changed & SDL_HAT_DOWN)
						Key_Event(K_DPAD_DOWN, (new_state & SDL_HAT_DOWN) != 0, true);
					if (changed & SDL_HAT_LEFT)
						Key_Event(K_DPAD_LEFT, (new_state & SDL_HAT_LEFT) != 0, true);
					if (changed & SDL_HAT_RIGHT)
						Key_Event(K_DPAD_RIGHT, (new_state & SDL_HAT_RIGHT) != 0, true);

					prev_hat_state[hat] = new_state;
				}
				break;

case SDL_JOYAXISMOTION:
				{
					Sint16 v = event.jaxis.value;
					switch (event.jaxis.axis) {
						case 0: current_state.joy_x = v / 256; break;
						case 1: current_state.joy_y = v / 256; break;
						case 2: /* Right trigger → K_TRIG_RIGHT */
							if (v < TRIGGER_PRESSED && !trig_right_pressed) {
								trig_right_pressed = true;
								Key_Event(K_TRIG_RIGHT, true, true);
							} else if (v > TRIGGER_RELEASED && trig_right_pressed) {
								trig_right_pressed = false;
								Key_Event(K_TRIG_RIGHT, false, true);
							}
							break;
						case 3: /* Left trigger → K_TRIG_LEFT */
							if (v < TRIGGER_PRESSED && !trig_left_pressed) {
								trig_left_pressed = true;
								Key_Event(K_TRIG_LEFT, true, true);
							} else if (v > TRIGGER_RELEASED && trig_left_pressed) {
								trig_left_pressed = false;
								Key_Event(K_TRIG_LEFT, false, true);
							}
							break;
						case 4: current_state.joy2_x = v / 256; break;
						case 5: current_state.joy2_y = v / 256; break;
					}
				}
				break;

case SDL_JOYBUTTONDOWN:
			case SDL_JOYBUTTONUP:
				HID_HandleJoystickEvent(&event);
				break;

			case SDL_JOYDEVICEREMOVED:
				Key_MarkAllUp();
				HID_ResetMotionState();
				break;

			case SDL_WINDOWEVENT:
				switch (event.window.event)
				{
					case SDL_WINDOWEVENT_FOCUS_LOST:
					{
						if (!s_muteonfocusloss)
						{
							s_muteonfocusloss = Cvar_Get("s_muteonfocusloss",
								"1", CVAR_ARCHIVE);
						}

						if (!windowed_pauseonfocuslost)
						{
							windowed_pauseonfocuslost = Cvar_Get("vid_pauseonfocuslost",
								"0", CVAR_USERINFO | CVAR_ARCHIVE);
						}

						Key_MarkAllUp();
						HID_ResetMotionState();

						if (windowed_pauseonfocuslost->value != 1)
						{
							Cvar_SetValue("paused", 1);
						}

						if (Cvar_VariableValue("s_music_pausewithgame") == 1 &&
							Music_Status() == PLAY && cl.attractloop == false)
						{
							Cbuf_AddText("music toggle\n");
						}

						if (s_muteonfocusloss->value == 1)
						{
							S_Activate(false);
						}
						break;
					}

					case SDL_WINDOWEVENT_FOCUS_GAINED:
					{
						if (!s_muteonfocusloss)
						{
							s_muteonfocusloss = Cvar_Get("s_muteonfocusloss",
								"1", CVAR_ARCHIVE);
						}

						if (!windowed_pauseonfocuslost)
						{
							windowed_pauseonfocuslost = Cvar_Get("vid_pauseonfocuslost",
								"0", CVAR_USERINFO | CVAR_ARCHIVE);
						}

						if (windowed_pauseonfocuslost->value == 2)
						{
							Cvar_SetValue("paused", 0);
						}

						if (Cvar_VariableValue("s_music_pausewithgame") == 1 &&
							Music_Status() == PAUSE && cl.attractloop == false &&
							cl_paused->value == 0)
						{
							Cbuf_AddText("music toggle\n");
						}

						if (s_muteonfocusloss->value == 1)
						{
							S_Activate(true);
						}
						break;
					}
				}
				break;

			case SDL_QUIT:
				Cbuf_AddText("quit\n");
				break;
		}
	}
}
