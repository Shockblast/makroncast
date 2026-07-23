/*
 * Makroncast - in_pc.c
 *
 * PC input backend using SDL2 raw joystick API.
 * Implements Bridge_In_* via shared in_sdl_common.c.
 */

#include "../bridge_input.h"
#include "../../client/header/client.h"
#include <SDL2/SDL.h>

static SDL_Joystick *joystick = NULL;

void Bridge_In_HandleJoystickEvent(SDL_Event *event)
{
	Uint8 btn = event->jbutton.button;

	switch (event->type) {
		case SDL_JOYBUTTONDOWN:
			Key_Event(K_JOY_FIRST_BTN + btn, true, Sys_Milliseconds());
			break;

		case SDL_JOYBUTTONUP:
			Key_Event(K_JOY_FIRST_BTN + btn, false, Sys_Milliseconds());
			break;
	}
}

qboolean Bridge_In_Init(void)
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

void Bridge_In_Shutdown(void)
{
	SDL_StopTextInput();
	if (joystick) {
		SDL_JoystickClose(joystick);
		joystick = NULL;
	}
	SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS);
}

void Bridge_In_Update(void)
{
	Bridge_In_UpdateCommon();
}
