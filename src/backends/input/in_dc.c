/*
 * Makroncast - in_dc.c
 *
 * Dreamcast input backend using SDL2_DC raw joystick API.
 * Implements HID_* via shared in_sdl_common.c.
 */

#include "../hal_input.h"
#include "../../client/header/client.h"
#include <SDL2/SDL.h>

/* SDL2_DC driver maps Dreamcast buttons in this order:
 *   [0]=CONT_C, [1]=CONT_B, [2]=CONT_A, [3]=CONT_START,
 *   [4]=CONT_Z, [5]=CONT_Y, [6]=CONT_X, [7]=CONT_D
 *
 * Physical Dreamcast layout: B=bottom, A=right, Y=left, X=top */
static const int dc_btn_map[8] = {
	0,            /* 0: CONT_C (not on standard DC pad) */
	K_BTN_SOUTH,  /* 1: CONT_B (bottom)       */
	K_BTN_EAST,   /* 2: CONT_A (right)        */
	K_ESCAPE,     /* 3: CONT_START            */
	0,            /* 4: CONT_Z (uncommon)     */
	K_BTN_WEST,   /* 5: CONT_Y (left)         */
	K_BTN_NORTH,  /* 6: CONT_X (top)          */
	0             /* 7: CONT_D (uncommon)     */
};

static SDL_Joystick *joystick = NULL;

void HID_HandleJoystickEvent(SDL_Event *event)
{
	Uint8 btn = event->jbutton.button;
	int q2_key;

	switch (event->type) {
		case SDL_JOYBUTTONDOWN:
			if (btn < 8 && (q2_key = dc_btn_map[btn]) != 0)
				Key_Event(q2_key, true, Sys_Milliseconds());
			break;

		case SDL_JOYBUTTONUP:
			if (btn < 8 && (q2_key = dc_btn_map[btn]) != 0)
				Key_Event(q2_key, false, Sys_Milliseconds());
			break;
	}
}

qboolean HID_Init(void)
{
	if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS) < 0) {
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
	SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS);
}

void HID_Update(void)
{
	HID_UpdateCommon();
}
