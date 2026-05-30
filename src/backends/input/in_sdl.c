#include "../bridge_input.h"
#include "../../client/header/client.h"
#include <SDL2/SDL.h>

/* Internal SDL State */
static SDL_Joystick *joystick = NULL;
static input_state_t current_state;
static Uint8 prev_hat_state[2] = {SDL_HAT_CENTERED, SDL_HAT_CENTERED};

static qboolean Bridge_In_IsSpecialKey(unsigned int keysym)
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
		case SDLK_INSERT:
		case SDLK_DELETE:
		case SDLK_PAGEDOWN:
		case SDLK_PAGEUP:
		case SDLK_HOME:
		case SDLK_END:
		case SDLK_KP_ENTER:
			return true;
		default:
			return false;
	}
}

qboolean Bridge_In_Init(void)
{
	if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0) {
		return false;
	}

	/* Open the first available joystick */
	if (SDL_NumJoysticks() > 0) {
		joystick = SDL_JoystickOpen(0);
	}

	memset(&current_state, 0, sizeof(current_state));

	SDL_StartTextInput(); // Enable SDL2 Text Input!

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

static int Bridge_In_TranslateKey(unsigned int keysym)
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
		default:
			if (keysym >= SDLK_SPACE && keysym < SDLK_DELETE)
				return keysym;
			return 0;
	}
}

void Bridge_In_Update(void)
{
	SDL_Event event;
	int key;
	static qboolean ignore_next_textinput = false;
	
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
						key = Bridge_In_TranslateKey(event.key.keysym.sym);
						special = Bridge_In_IsSpecialKey(event.key.keysym.sym);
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
						key = Bridge_In_TranslateKey(event.key.keysym.sym);
						special = Bridge_In_IsSpecialKey(event.key.keysym.sym);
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
					Key_Event(key, true, Sys_Milliseconds());
					Key_Event(key, false, Sys_Milliseconds());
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
				if (key) Key_Event(key, (event.type == SDL_MOUSEBUTTONDOWN), Sys_Milliseconds());
				break;
			case SDL_JOYAXISMOTION:
				if (event.jaxis.axis == 0) current_state.joy_x = event.jaxis.value / 256;
				if (event.jaxis.axis == 1) current_state.joy_y = event.jaxis.value / 256;
				break;
			case SDL_JOYHATMOTION:
				{
					Uint8 hat = event.jhat.hat;
					Uint8 new_state = event.jhat.value;
					Uint8 changed;

					if (hat >= 2) break;

					changed = prev_hat_state[hat] ^ new_state;

					if (changed & SDL_HAT_UP)
						Key_Event(K_DPAD_UP, (new_state & SDL_HAT_UP) != 0, Sys_Milliseconds());
					if (changed & SDL_HAT_DOWN)
						Key_Event(K_DPAD_DOWN, (new_state & SDL_HAT_DOWN) != 0, Sys_Milliseconds());
					if (changed & SDL_HAT_LEFT)
						Key_Event(K_DPAD_LEFT, (new_state & SDL_HAT_LEFT) != 0, Sys_Milliseconds());
					if (changed & SDL_HAT_RIGHT)
						Key_Event(K_DPAD_RIGHT, (new_state & SDL_HAT_RIGHT) != 0, Sys_Milliseconds());

					prev_hat_state[hat] = new_state;
				}
				break;
			case SDL_JOYBUTTONDOWN:
				Key_Event(K_JOY_FIRST_BTN + event.jbutton.button, true, Sys_Milliseconds());
				break;
			case SDL_JOYBUTTONUP:
				Key_Event(K_JOY_FIRST_BTN + event.jbutton.button, false, Sys_Milliseconds());
				break;
			case SDL_QUIT:
				Cbuf_AddText("quit\n");
				break;
		}
	}
}

void Bridge_In_Read(input_state_t *state)
{
	memcpy(state, &current_state, sizeof(input_state_t));
}
