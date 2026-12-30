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
 * Makroncast - in_pc.c
 *
 * PC input backend using SDL2 raw joystick API.
 * Implements HID_* via shared in_sdl_common.c.
 */

#include "../hal_input.h"
#include "../../client/header/client.h"
#include <SDL2/SDL.h>

static SDL_Joystick *joystick = NULL;

void HID_HandleJoystickEvent(SDL_Event *event)
{
	Uint8 btn = event->jbutton.button;

	switch (event->type) {
		case SDL_JOYBUTTONDOWN:
			Key_Event(K_JOY_FIRST_BTN + btn, true, true);
			break;

		case SDL_JOYBUTTONUP:
			Key_Event(K_JOY_FIRST_BTN + btn, false, true);
			break;
	}
}

qboolean HID_Init(void)
{
	if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0) {
		return false;
	}

	if (SDL_NumJoysticks() > 0) {
		joystick = SDL_JoystickOpen(0);
	}

	SDL_StartTextInput();

	return true;
}

void HID_Shutdown(void)
{
	SDL_StopTextInput();
	if (joystick) {
		SDL_JoystickClose(joystick);
		joystick = NULL;
	}
	SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS);
}

void HID_Update(void)
{
	HID_UpdateCommon();
}
