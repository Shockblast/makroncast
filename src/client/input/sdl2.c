/*
 * Makroncast - input/sdl2.c
 * 
 * [Native Makroncast Module - PC Backend]
 * 
 * Restored SDL2 input implementation for PC testing, 
 * based on Yamagi Quake II logic.
 */

#include "input.h"
#include "keyboard.h"
#include "client.h"
#include <SDL2/SDL.h>

static float mouse_x, mouse_y;
static qboolean was_grabbed = false;

// CVars defined here (matching externs in client.h)
cvar_t *freelook;
cvar_t *lookstrafe;
cvar_t *m_forward;
cvar_t *m_pitch;
cvar_t *m_side;
cvar_t *m_yaw;

// Local CVars
static cvar_t *sensitivity;
static cvar_t *m_filter;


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
		case SDLK_INSERT:    return K_INS;
		case SDLK_DELETE:    return K_DEL;
		case SDLK_PAGEUP:    return K_PGUP;
		case SDLK_PAGEDOWN:  return K_PGDN;
		case SDLK_HOME:      return K_HOME;
		case SDLK_END:       return K_END;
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
		case SDLK_KP_ENTER:  return K_KP_ENTER;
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
				else if (event.button.button == SDL_BUTTON_RIGHT) qk = K_MOUSE1 + 1; 
				else if (event.button.button == SDL_BUTTON_MIDDLE) qk = K_MOUSE1 + 2; 
				
				if (qk > 0)
					Key_Event(qk, event.type == SDL_MOUSEBUTTONDOWN, true);
				break;
			}
			case SDL_MOUSEWHEEL:
			{
				if (event.wheel.y > 0) {
					Key_Event(K_MWHEELUP, true, true);
					Key_Event(K_MWHEELUP, false, true);
				} else if (event.wheel.y < 0) {
					Key_Event(K_MWHEELDOWN, true, true);
					Key_Event(K_MWHEELDOWN, false, true);
				}
				break;
			}
			case SDL_MOUSEMOTION:
			{
				if (cls.key_dest == key_game && (int)cl_paused->value == 0) {
					mouse_x += event.motion.xrel;
					mouse_y += event.motion.yrel;
				}
				break;
			}
			case SDL_WINDOWEVENT:
				if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
				{
					extern SDL_Window* window;
					if (window)
					{
						int w, h;
						SDL_GL_GetDrawableSize(window, &w, &h);
						extern viddef_t viddef;
						extern viddef_t vid;
						viddef.width = vid.width = w;
						viddef.height = vid.height = h;
					}
				}
				break;
			case SDL_QUIT:
				Cbuf_AddText("quit\n");
				break;
		}
	}

	// Mouse Capture Logic
	qboolean want_grab = (cls.key_dest == key_game && cls.state == ca_active && !cl_paused->value);
	if (want_grab != was_grabbed) {
		SDL_SetRelativeMouseMode(want_grab ? SDL_TRUE : SDL_FALSE);
		was_grabbed = want_grab;
	}
}

void
IN_Move(usercmd_t *cmd)
{
	static float old_mouse_x, old_mouse_y;

	if (m_filter && m_filter->value) {
		mouse_x = (mouse_x + old_mouse_x) * 0.5f;
		mouse_y = (mouse_y + old_mouse_y) * 0.5f;
	}
	old_mouse_x = mouse_x;
	old_mouse_y = mouse_y;

	if (mouse_x || mouse_y) {
		float mx = mouse_x * sensitivity->value;
		float my = mouse_y * sensitivity->value;

		if (in_strafe.state & 1) {
			cmd->sidemove += m_side->value * mx;
		} else {
			cl.viewangles[YAW] -= m_yaw->value * mx;
		}

		if (freelook->value) {
			cl.viewangles[PITCH] += m_pitch->value * my;
		} else {
			cmd->forwardmove -= m_forward->value * my;
		}
		
		static int debug_count = 0;
		if (++debug_count % 10 == 0) {
			Com_Printf("DEBUG: Input -> YAW: %f, PITCH: %f (mx: %f)\n", cl.viewangles[YAW], cl.viewangles[PITCH], mx);
		}

		mouse_x = mouse_y = 0;
	}
}

void IN_Init(void) {
	sensitivity = Cvar_Get("sensitivity", "3", CVAR_ARCHIVE);
	m_yaw = Cvar_Get("m_yaw", "0.022", CVAR_ARCHIVE);
	m_pitch = Cvar_Get("m_pitch", "0.022", CVAR_ARCHIVE);
	m_forward = Cvar_Get("m_forward", "1", CVAR_ARCHIVE);
	m_side = Cvar_Get("m_side", "0.8", CVAR_ARCHIVE);
	freelook = Cvar_Get("freelook", "1", CVAR_ARCHIVE);
	lookstrafe = Cvar_Get("lookstrafe", "0", CVAR_ARCHIVE);
	m_filter = Cvar_Get("m_filter", "1", CVAR_ARCHIVE);
	
	Com_Printf("Input: SDL2 PC system initialized.\n");
}

void IN_Shutdown(void) {
	SDL_SetRelativeMouseMode(SDL_FALSE);
}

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
