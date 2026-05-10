#include "maple_hw.h"
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/keyboard.h>
#include <dc/maple/mouse.h>

void DC_HW_Init(void) {
	// Basic initialization if needed, KOS usually handles this
}

void DC_HW_Poll(dc_controller_state_t *cont, dc_mouse_state_t *mouse) {
	maple_device_t *dev;
	int p, u;

	// Reset states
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
				if (state && p == 0 && cont) { // Process first controller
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
		}
	}
}

int DC_HW_TranslateKey(int keysym) {
	if (keysym >= KBD_KEY_A && keysym <= KBD_KEY_Z)
		return 'a' + (keysym - KBD_KEY_A);
	if (keysym >= KBD_KEY_1 && keysym <= KBD_KEY_9)
		return '1' + (keysym - KBD_KEY_1);
	if (keysym == KBD_KEY_0)
		return '0';

	switch (keysym) {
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
