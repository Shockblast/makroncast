/*
 * Makroncast - in_maple_dc.c
 *
 * Dreamcast input backend using native Maple/KOS APIs (no SDL).
 * F1: controller (pad). F2: keyboard. F3: mouse.
 * Implements HID_* directly against <dc/maple/controller.h>,
 * <dc/maple/keyboard.h> and <dc/maple/mouse.h>.
 */

#include "../hal_input.h"
#include "../../client/header/client.h"

#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/maple/keyboard.h>
#include <dc/maple/mouse.h>
#include <dc/maple/purupuru.h>
#include <kos/irq.h>

/* Accumulated state, mirroring in_sdl_common.c semantics:
 * HID_Update() polls hardware, HID_Read() copies out. */
static input_state_t maple_current_state;
static uint32_t maple_prev_buttons = 0;

/* Analog triggers report 0 (released) .. 255 (fully pressed).
 * SDL branch treated axis pull past ~52% as pressed with a small
 * hysteresis band (in_sdl_common.c TRIGGER_PRESSED/TRIGGER_RELEASED);
 * these 0-255 equivalents preserve that feel. */
#define MAPLE_TRIG_PRESS   (132)
#define MAPLE_TRIG_RELEASE (128)
static qboolean maple_trig_left_pressed = false;
static qboolean maple_trig_right_pressed = false;

/* Lossless key-transition capture. The KOS keyboard driver refreshes
 * key_states[] on every Maple poll (~VBL, ~60Hz), faster than game
 * frames on DC, so polling CHANGED_* from HID_Update can miss a
 * press/release pair entirely (stuck key, "sin parar"). The driver's
 * event handler instead fires in IRQ context on EVERY transition, so
 * it only records flags here; HID_UpdateKeyboard() drains them on the
 * game thread. No malloc/printf/maple calls in IRQ context: plain
 * byte stores only. */
static volatile uint8_t maple_kb_down[256];
static volatile uint8_t maple_kb_up[256];
static uint32_t maple_prev_mouse_buttons = 0;

/* OR-combined modifiers of all keyboards, for K_CTRL/K_SHIFT/K_ALT
 * press/release detection (modifiers have no KBD_KEY_* codes).
 * Level-based (cond.modifiers), so no transition can be missed. */
static uint8_t maple_prev_mods = 0;

static void Maple_KbdHandler(maple_device_t *dev, kbd_key_t key,
	key_state_t state, kbd_mods_t mods, kbd_leds_t leds, void *ud);

static void HID_UpdateKeyboard(void);
static void HID_UpdateMouse(void);
qboolean HID_Init(void)
{
	int i;

	memset(&maple_current_state, 0, sizeof(maple_current_state));
	maple_prev_buttons = 0;
	maple_trig_left_pressed = false;
	maple_trig_right_pressed = false;
	maple_prev_mods = 0;
	maple_prev_mouse_buttons = 0;
	for (i = 0; i < 256; i++) {
		maple_kb_down[i] = 0;
		maple_kb_up[i] = 0;
	}

	/* Controller driver is up via KOS_INIT_FLAGS(INIT_CONTROLLER);
	 * wait for the initial bus scan so the first pad is visible. */
	maple_wait_scan();

	/* Keyboard transitions via IRQ handler (lossless); queue/Char and
	 * modifier polling stay in HID_UpdateKeyboard(). */
	kbd_set_event_handler(Maple_KbdHandler, NULL);

	return true;
}

void HID_Shutdown(void)
{
	/* Maple drivers are owned by KOS; nothing to release. */
	kbd_set_event_handler(NULL, NULL);
}

static void HID_EmitButtonDiff(uint32_t buttons)
{
	uint32_t pressed = buttons & ~maple_prev_buttons;
	uint32_t released = ~buttons & maple_prev_buttons;

	/* Direct CONT_* bit -> Quake 2 key map. Same assignment as the
	 * SDL branch (in_sdl_dc.c dc_btn_map) plus the DPad, which SDL
	 * delivered via JOYHATMOTION. C/Z/D have no mapping (as in SDL). */
	if (pressed & CONT_B)
		Key_Event(K_BTN_EAST, true, true);
	if (released & CONT_B)
		Key_Event(K_BTN_EAST, false, true);

	if (pressed & CONT_A)
		Key_Event(K_BTN_SOUTH, true, true);
	if (released & CONT_A)
		Key_Event(K_BTN_SOUTH, false, true);

	if (pressed & CONT_START)
		Key_Event(K_ESCAPE, true, true);
	if (released & CONT_START)
		Key_Event(K_ESCAPE, false, true);

	if (pressed & CONT_Y)
		Key_Event(K_BTN_NORTH, true, true);
	if (released & CONT_Y)
		Key_Event(K_BTN_NORTH, false, true);

	if (pressed & CONT_X)
		Key_Event(K_BTN_WEST, true, true);
	if (released & CONT_X)
		Key_Event(K_BTN_WEST, false, true);

	if (pressed & CONT_DPAD_UP)
		Key_Event(K_DPAD_UP, true, true);
	if (released & CONT_DPAD_UP)
		Key_Event(K_DPAD_UP, false, true);

	if (pressed & CONT_DPAD_DOWN)
		Key_Event(K_DPAD_DOWN, true, true);
	if (released & CONT_DPAD_DOWN)
		Key_Event(K_DPAD_DOWN, false, true);

	if (pressed & CONT_DPAD_LEFT)
		Key_Event(K_DPAD_LEFT, true, true);
	if (released & CONT_DPAD_LEFT)
		Key_Event(K_DPAD_LEFT, false, true);

	if (pressed & CONT_DPAD_RIGHT)
		Key_Event(K_DPAD_RIGHT, true, true);
	if (released & CONT_DPAD_RIGHT)
		Key_Event(K_DPAD_RIGHT, false, true);

	maple_prev_buttons = buttons;
}

static void HID_EmitTriggers(int ltrig, int rtrig)
{
	if (rtrig >= MAPLE_TRIG_PRESS && !maple_trig_right_pressed) {
		maple_trig_right_pressed = true;
		Key_Event(K_TRIG_RIGHT, true, true);
	} else if (rtrig <= MAPLE_TRIG_RELEASE && maple_trig_right_pressed) {
		maple_trig_right_pressed = false;
		Key_Event(K_TRIG_RIGHT, false, true);
	}

	if (ltrig >= MAPLE_TRIG_PRESS && !maple_trig_left_pressed) {
		maple_trig_left_pressed = true;
		Key_Event(K_TRIG_LEFT, true, true);
	} else if (ltrig <= MAPLE_TRIG_RELEASE && maple_trig_left_pressed) {
		maple_trig_left_pressed = false;
		Key_Event(K_TRIG_LEFT, false, true);
	}
}

static void HID_UpdatePad(void)
{
	maple_device_t *dev;
	cont_state_t *st = NULL;

	/* First controller only, same as the SDL branch (JoystickOpen(0)). */
	dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
	if (dev) {
		st = (cont_state_t *)maple_dev_status(dev);
	}

	if (!st) {
		/* Controller missing or unplugged: release held buttons and
		 * triggers and center the sticks so the view doesn't drift. */
		HID_EmitButtonDiff(0);
		HID_EmitTriggers(0, 0);
		maple_current_state.joy_x = 0;
		maple_current_state.joy_y = 0;
		maple_current_state.joy2_x = 0;
		maple_current_state.joy2_y = 0;
		return;
	}

	HID_EmitButtonDiff(st->buttons);
	HID_EmitTriggers(st->ltrig, st->rtrig);

	/* Sticks report -128..127 centered on 0; IN_Move() divides by
	 * 128.0f, matching the SDL branch's v/256 of +-32767. */
	maple_current_state.joy_x = st->joyx;
	maple_current_state.joy_y = st->joyy;
	maple_current_state.joy2_x = st->joy2x;
	maple_current_state.joy2_y = st->joy2y;
}

void HID_Update(void)
{
	extern int sys_frame_time;
	sys_frame_time = Sys_Milliseconds();

	/* Relative motion accumulates here; IN_Move() consumes it. */
	maple_current_state.mouse_dx = 0;
	maple_current_state.mouse_dy = 0;

	HID_UpdatePad();
	HID_UpdateMouse();
	HID_UpdateKeyboard();
}

void HID_Read(input_state_t *state)
{
	CPU_Memcpy32(state, &maple_current_state, sizeof(input_state_t));
}

/* ------------------------------------------------------------------ */
/* Mouse (F3)                                                          */
/* ------------------------------------------------------------------ */

/* Motion gain. SDL2-DC scaled raw deltas x2 (640/320, 480/240 in
 * SDL_dreamcastevents.c mouse_update); raw x1 feels half-speed and
 * steppy next to it. Sensitivity cvar still applies on top. */
#define MAPLE_MOUSE_GAIN (2.0f)

static void HID_UpdateMouse(void)
{
	uint32_t buttons = 0;
	maple_device_t *dev;
	int i = 0;

	/* All attached mice contribute motion; any mouse can click. */
	while ((dev = maple_enum_type(i++, MAPLE_FUNC_MOUSE)) != NULL) {
		mouse_state_t *m = (mouse_state_t *)maple_dev_status(dev);
		int n, w;

		if (!m)
			continue;

		maple_current_state.mouse_dx += m->dx * MAPLE_MOUSE_GAIN;
		maple_current_state.mouse_dy += m->dy * MAPLE_MOUSE_GAIN;
		buttons |= m->buttons;

		/* Wheel: one press+release pair per notch, same as the
		 * SDL branch's SDL_MOUSEWHEEL handling. SDL2-DC sent
		 * dz < 0 as wheel-up, dz > 0 as wheel-down. */
		n = m->dz;
		if (n > 8)
			n = 8;
		if (n < -8)
			n = -8;
		for (w = 0; w < (n > 0 ? n : -n); w++) {
			int key = (n < 0) ? K_MWHEELUP : K_MWHEELDOWN;
			Key_Event(key, true, true);
			Key_Event(key, false, true);
		}
	}

	/* Cooked state: 1 bit = pressed. Same K_* assignment as SDL
	 * (LEFT1/RIGHT2/MIDDLE3; DC SIDE button -> K_MOUSE4, no 5th). */
	if ((buttons & MOUSE_LEFTBUTTON) && !(maple_prev_mouse_buttons & MOUSE_LEFTBUTTON))
		Key_Event(K_MOUSE1, true, true);
	if (!(buttons & MOUSE_LEFTBUTTON) && (maple_prev_mouse_buttons & MOUSE_LEFTBUTTON))
		Key_Event(K_MOUSE1, false, true);

	if ((buttons & MOUSE_RIGHTBUTTON) && !(maple_prev_mouse_buttons & MOUSE_RIGHTBUTTON))
		Key_Event(K_MOUSE2, true, true);
	if (!(buttons & MOUSE_RIGHTBUTTON) && (maple_prev_mouse_buttons & MOUSE_RIGHTBUTTON))
		Key_Event(K_MOUSE2, false, true);

	if ((buttons & MOUSE_MIDDLEBUTTON) && !(maple_prev_mouse_buttons & MOUSE_MIDDLEBUTTON))
		Key_Event(K_MOUSE3, true, true);
	if (!(buttons & MOUSE_MIDDLEBUTTON) && (maple_prev_mouse_buttons & MOUSE_MIDDLEBUTTON))
		Key_Event(K_MOUSE3, false, true);

	if ((buttons & MOUSE_SIDEBUTTON) && !(maple_prev_mouse_buttons & MOUSE_SIDEBUTTON))
		Key_Event(K_MOUSE4, true, true);
	if (!(buttons & MOUSE_SIDEBUTTON) && (maple_prev_mouse_buttons & MOUSE_SIDEBUTTON))
		Key_Event(K_MOUSE4, false, true);

	maple_prev_mouse_buttons = buttons;
}

/* ------------------------------------------------------------------ */
/* Keyboard (F2)                                                       */
/* ------------------------------------------------------------------ */

/* Raw KBD_KEY_* -> Quake 2 key. Transcription of HID_TranslateKey()
 * (in_sdl_common.c) to raw Maple codes; 0 = no mapping. */
static int Maple_TranslateKey(kbd_key_t key)
{
	switch (key) {
		case KBD_KEY_TAB: return K_TAB;
		case KBD_KEY_ENTER: return K_ENTER;
		case KBD_KEY_ESCAPE: return K_ESCAPE;
		case KBD_KEY_BACKSPACE: return K_BACKSPACE;
		case KBD_KEY_UP: return K_UPARROW;
		case KBD_KEY_DOWN: return K_DOWNARROW;
		case KBD_KEY_LEFT: return K_LEFTARROW;
		case KBD_KEY_RIGHT: return K_RIGHTARROW;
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
		case KBD_KEY_INSERT: return K_INS;
		case KBD_KEY_DEL: return K_DEL;
		case KBD_KEY_PGUP: return K_PGUP;
		case KBD_KEY_PGDOWN: return K_PGDN;
		case KBD_KEY_HOME: return K_HOME;
		case KBD_KEY_END: return K_END;
		case KBD_KEY_PAD_ENTER: return K_KP_ENTER;
		case KBD_KEY_PAUSE: return K_PAUSE;
		case KBD_KEY_CAPSLOCK: return K_CAPSLOCK;
		case KBD_KEY_PRINT: return K_PRINT;
		case KBD_KEY_SCRLOCK: return K_SCROLLOCK;
		case KBD_KEY_PAD_NUMLOCK: return K_KP_NUMLOCK;
		case KBD_KEY_PAD_DIVIDE: return K_KP_SLASH;
		case KBD_KEY_PAD_MULTIPLY: return K_KP_STAR;
		case KBD_KEY_PAD_MINUS: return K_KP_MINUS;
		case KBD_KEY_PAD_PLUS: return K_KP_PLUS;
		case KBD_KEY_PAD_PERIOD: return K_KP_DEL;
		case KBD_KEY_PAD_7: return K_KP_HOME;
		case KBD_KEY_PAD_8: return K_KP_UPARROW;
		case KBD_KEY_PAD_9: return K_KP_PGUP;
		case KBD_KEY_PAD_4: return K_KP_LEFTARROW;
		case KBD_KEY_PAD_5: return K_KP_5;
		case KBD_KEY_PAD_6: return K_KP_RIGHTARROW;
		case KBD_KEY_PAD_1: return K_KP_END;
		case KBD_KEY_PAD_2: return K_KP_DOWNARROW;
		case KBD_KEY_PAD_3: return K_KP_PGDN;
		case KBD_KEY_PAD_0: return K_KP_INS;
		case KBD_KEY_TILDE: return '`';
		case KBD_KEY_SPACE: return ' ';
		case KBD_KEY_MINUS: return '-';
		case KBD_KEY_PLUS: return '=';
		case KBD_KEY_LBRACKET: return '[';
		case KBD_KEY_RBRACKET: return ']';
		case KBD_KEY_BACKSLASH: return '\\';
		case KBD_KEY_SEMICOLON: return ';';
		case KBD_KEY_QUOTE: return '\'';
		case KBD_KEY_COMMA: return ',';
		case KBD_KEY_PERIOD: return '.';
		case KBD_KEY_SLASH: return '/';
		default:
			if (key >= KBD_KEY_A && key <= KBD_KEY_Z)
				return 'a' + (key - KBD_KEY_A);
			if (key >= KBD_KEY_1 && key <= KBD_KEY_9)
				return '1' + (key - KBD_KEY_1);
			if (key == KBD_KEY_0)
				return '0';
			return 0;
	}
}

/* Mirrors HID_IsSpecialKey(): printable ASCII -> false, rest -> true. */
static qboolean Maple_IsSpecialKey(kbd_key_t key)
{
	int q = Maple_TranslateKey(key);
	if (q >= ' ' && q <= '~' && q != '`')
		return false;
	return true;
}

/* IRQ-context transition recorder. Byte stores only: no malloc,
 * printf, or Maple calls here (see maple.h driver contract). The
 * callback loop covers KBD_KEY_A..255, which includes every mapped
 * key below (unmapped NONE/ERROR codes return 0 in the drain). */
static void Maple_KbdHandler(maple_device_t *dev, kbd_key_t key,
	key_state_t state, kbd_mods_t mods, kbd_leds_t leds, void *ud)
{
	(void)dev;
	(void)mods;
	(void)leds;
	(void)ud;

	if (key >= KBD_MAX_KEYS)
		return;

	if (state.value == KEY_STATE_CHANGED_DOWN)
		maple_kb_down[key] = 1;
	else if (state.value == KEY_STATE_CHANGED_UP)
		maple_kb_up[key] = 1;
}

static void HID_UpdateKeyboard(void)
{
	uint8_t all_mods = 0;
	maple_device_t *dev;
	irq_mask_t irq_state;
	int i = 0;

	while ((dev = maple_enum_type(i++, MAPLE_FUNC_KEYBOARD)) != NULL) {
		kbd_state_t *kbd = kbd_get_state(dev);
		int q;

		if (!kbd)
			continue;

		all_mods |= kbd->cond.modifiers.raw;

		/* Press queue (with auto-repeat) -> Char_Event. Popped raw
		 * so the tilde press can be skipped: its Key_Event('`')
		 * already toggles the console (same as SDL's
		 * ignore_next_textinput for the grave scancode). */
		while ((q = kbd_queue_pop(dev, 0)) != KBD_QUEUE_END) {
			kbd_key_t rk = (kbd_key_t)(q & 0xFF);
			kbd_mods_t mods;
			kbd_leds_t leds;
			char c;

			if (rk == KBD_KEY_NONE || rk == KBD_KEY_TILDE)
				continue;

			mods.raw = (uint8_t)((q >> 8) & 0xFF);
			leds.raw = (uint8_t)((q >> 16) & 0xFF);
			c = kbd_key_to_ascii(rk, kbd->region, mods, leds);
			if (c >= ' ' && c <= '~')
				Char_Event(c);
		}
	}

	/* Drain IRQ-recorded transitions. Down before up per key, so a
	 * full tap inside one frame still emits both (no stuck keys).
	 * A flag set by IRQ between read and clear re-fires next frame
	 * (harmless duplicate); a transition can never be lost. */
	{
		int k;

		for (k = 0; k < KBD_MAX_KEYS; k++) {
			qboolean down = maple_kb_down[k] != 0;
			qboolean up = maple_kb_up[k] != 0;
			int qkey;
			qboolean special;

			if (!down && !up)
				continue;

			/* Snapshot+clear atomically so an IRQ transition landing
			 * between read and clear cannot be lost. */
			irq_state = irq_disable();
			down = maple_kb_down[k] != 0;
			up = maple_kb_up[k] != 0;
			maple_kb_down[k] = 0;
			maple_kb_up[k] = 0;
			irq_restore(irq_state);

			qkey = Maple_TranslateKey((kbd_key_t)k);
			if (!qkey)
				continue;

			special = Maple_IsSpecialKey((kbd_key_t)k);
			if (down)
				Key_Event(qkey, true, special);
			if (up)
				Key_Event(qkey, false, special);
		}
	}

	/* Modifier press/release (no key codes of their own). */
	if ((all_mods ^ maple_prev_mods) & KBD_MOD_CTRL)
		Key_Event(K_CTRL, (all_mods & KBD_MOD_CTRL) != 0, true);
	if ((all_mods ^ maple_prev_mods) & KBD_MOD_SHIFT)
		Key_Event(K_SHIFT, (all_mods & KBD_MOD_SHIFT) != 0, true);
	if ((all_mods ^ maple_prev_mods) & KBD_MOD_ALT)
		Key_Event(K_ALT, (all_mods & KBD_MOD_ALT) != 0, true);
	maple_prev_mods = all_mods;
}

/* ------------------------------------------------------------------ */
/* Haptics (Puru-Puru / Jump Pack on Maple port 0)                     */
/* ------------------------------------------------------------------ */

/* Sound-driven rumble. joy_haptic_magnitude scales the intensity (0
 * disables it). volume is the cached effect RMS volume (0..32768) set
 * by the sound loader; duration is milliseconds.
 *
 * Note: ADPCM caches intentionally carry volume 0 (sound.c skips PCM
 * analysis for compressed 4-bit data), so ADPCM effects do not drive
 * Puru-Puru rumble. Revisit together with cook-side ADPCM metadata. */
void Controller_Rumble(const char *name, vec3_t source, qboolean from_player,
		unsigned int duration, unsigned short int volume)
{
	maple_device_t *puru;
	purupuru_effect_t effect;
	float mag;
	float dist = 0.0f;
	float dist_prop = 1.0f;
	unsigned int inc;
	float strength;
	int fpow;

	static cvar_t *joy_haptic = NULL;

	(void)name;
	if (volume == 0 || duration == 0) {
		return;
	}
	if (!joy_haptic) {
		joy_haptic = Cvar_Get("joy_haptic_magnitude", "1.0", CVAR_ARCHIVE);
	}
	mag = joy_haptic ? joy_haptic->value : 0.0f;
	if (mag <= 0.0f) {
		return;
	}

	if (!from_player) {
		dist = VectorLength(source);

		if (dist >= 512.0f) {
			return;
		}
		dist_prop = (512.0f - dist) / 512.0f;
	}

	puru = maple_enum_type(0, MAPLE_FUNC_PURUPURU);
	if (!puru) {
		return;
	}

	strength = mag * dist_prop * (float)volume / 4096.0f;
	fpow = (int)strength;
	if (fpow < 1) {
		return;
	}
	if (fpow > 7) {
		fpow = 7;
	}

	inc = duration * 60u / 1000u;
	if (inc > 255u) {
		inc = 255u;
	}

	effect.raw = 0;
	effect.motor = 1;
	effect.fpow = (uint8_t)fpow;
	effect.freq = 30;
	effect.inc = (uint8_t)inc;
	purupuru_rumble(puru, &effect);
}
