/*
 * Makroncast - input/sdl2.c
 * 
 * [Native Makroncast Module]
 * 
 * SDL2 input backend for PC testing.
 */

#include "input.h"
#include "keyboard.h"
#include "client.h"
#include <SDL2/SDL.h>

static int
SDLToQ2Key(SDL_Keycode key)
{
	if (key >= 'a' && key <= 'z')
		return key;
	if (key >= '0' && key <= '9')
		return key;
	
	switch (key)
	{
		case SDLK_TAB:       return K_TAB;
		case SDLK_RETURN:    return K_ENTER;
		case SDLK_ESCAPE:    return K_ESCAPE;
		case SDLK_SPACE:     return K_SPACE;
		case SDLK_BACKSPACE: return K_BACKSPACE;
		case SDLK_UP:        return K_UPARROW;
		case SDLK_DOWN:      return K_DOWNARROW;
		case SDLK_LEFT:      return K_LEFTARROW;
		case SDLK_RIGHT:     return K_RIGHTARROW;
		case SDLK_LCTRL:     return K_CTRL;
		case SDLK_RCTRL:     return K_CTRL;
		case SDLK_LALT:      return K_ALT;
		case SDLK_RALT:      return K_ALT;
		case SDLK_LSHIFT:    return K_SHIFT;
		case SDLK_RSHIFT:    return K_SHIFT;
		case SDLK_F1:        return K_F1;
		case SDLK_F2:        return K_F2;
		case SDLK_F3:        return K_F3;
		case SDLK_F4:        return K_F4;
		case SDLK_F5:        return K_F5;
		case SDLK_F6:        return K_F6;
		case SDLK_F7:        return K_F7;
		case SDLK_F8:        return K_F8;
		case SDLK_F9:        return K_F9;
		case SDLK_F10:       return K_F10;
		case SDLK_F11:       return K_F11;
		case SDLK_F12:       return K_F12;
		case SDLK_BACKQUOTE: return K_CONSOLE;
		default:             return 0;
	}
}

void
IN_Update(void)
{
	SDL_Event event;

	while (SDL_PollEvent(&event))
	{
		switch (event.type)
		{
			case SDL_KEYDOWN:
			case SDL_KEYUP:
			{
				int qk = SDLToQ2Key(event.key.keysym.sym);
				if (qk > 0)
					Key_Event(qk, event.type == SDL_KEYDOWN, true);
				break;
			}
			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:
			{
				int qk = 0;
				if (event.button.button == SDL_BUTTON_LEFT) qk = K_MOUSE1;
				else if (event.button.button == SDL_BUTTON_RIGHT) qk = K_MOUSE1 + 1; // K_MOUSE2
				else if (event.button.button == SDL_BUTTON_MIDDLE) qk = K_MOUSE1 + 2; // K_MOUSE3
				
				if (qk > 0)
					Key_Event(qk, event.type == SDL_MOUSEBUTTONDOWN, true);
				break;
			}
			case SDL_WINDOWEVENT:
				if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
				{
					SDL_Window* win = SDL_GetWindowFromID(event.window.windowID);
					if (win)
					{
						int w, h;
						SDL_GL_GetDrawableSize(win, &w, &h);
						extern viddef_t vid;
						vid.width = w;
						vid.height = h;
						Com_Printf("Input: Window resized to %dx%d\n", w, h);
					}
				}
				break;
			case SDL_QUIT:
				Cbuf_AddText("quit\n");
				break;
		}
	}
}

void IN_Init(void) {
	Com_Printf("Input: SDL2 system ready.\n");
}

void IN_Shutdown(void) {}
void IN_Move(usercmd_t *cmd) {}
void In_FlushQueue(void) {}
int IN_SetClipboardText(const char *text) {
	return SDL_SetClipboardText(text);
}

void IN_GetClipboardText(char *out, size_t n) {
	char *text = SDL_GetClipboardText();
	if (text) {
		Q_strlcpy(out, text, n);
		SDL_free(text);
	} else {
		out[0] = 0;
	}
}
