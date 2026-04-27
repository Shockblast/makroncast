#include "raylib.h"
#include "../../common/header/common.h"
#include "ref.h"
#include <stdio.h>

/*
 * Makroncast - raylib.c
 * 
 * Raylib-based input for PC.
 */

// Quake 2 Key Constants
#define K_TAB         9
#define K_ENTER       13
#define K_ESCAPE      27
#define K_SPACE       32
#define K_BACKSPACE   127
#define K_UPARROW     132
#define K_DOWNARROW   133
#define K_LEFTARROW   134
#define K_RIGHTARROW  135
#define K_ALT         136
#define K_CTRL        137
#define K_SHIFT       138
#define K_F1          142
#define K_F2          143
#define K_F3          144
#define K_F4          145
#define K_F5          146
#define K_F6          147
#define K_F7          148
#define K_F8          149
#define K_F9          150
#define K_F10         151
#define K_F11         152
#define K_F12         153
#define K_CONSOLE     126 
#define K_MOUSE1      119

extern void Key_Event(int key, qboolean down, qboolean special);
extern void Char_Event(int key);

static bool key_states[512] = {0};

static int MapRaylibKey(int key, qboolean *is_special) {
	*is_special = false;
	if (key >= 'A' && key <= 'Z') return key + ('a' - 'A');
	if (key >= '0' && key <= '9') return key;
	
	*is_special = true;
	switch (key) {
		case KEY_TAB:       return K_TAB;
		case KEY_ENTER:     return K_ENTER;
		case KEY_ESCAPE:    return K_ESCAPE;
		case KEY_SPACE:     *is_special = false; return K_SPACE;
		case KEY_BACKSPACE: return K_BACKSPACE;
		case KEY_UP:        return K_UPARROW;
		case KEY_DOWN:      return K_DOWNARROW;
		case KEY_LEFT:      return K_LEFTARROW;
		case KEY_RIGHT:     return K_RIGHTARROW;
		case KEY_LEFT_CONTROL: return K_CTRL;
		case KEY_LEFT_SHIFT:   return K_SHIFT;
		case KEY_LEFT_ALT:     return K_ALT;
		case KEY_F1:        return K_CONSOLE; 
		case KEY_F10:       return K_CONSOLE;
		case KEY_GRAVE:     return K_CONSOLE;
		case KEY_APOSTROPHE: return K_CONSOLE;
		case KEY_F2: return K_F2;
		case KEY_F3: return K_F3;
		case KEY_F4: return K_F4;
		case KEY_F5: return K_F5;
		case KEY_F6: return K_F6;
		case KEY_F7: return K_F7;
		case KEY_F8: return K_F8;
		case KEY_F9: return K_F9;
		case KEY_F11: return K_F11;
		case KEY_F12: return K_F12;
	}
	return 0;
}

void Sys_PollInput(void) {
	PollInputEvents();
}

void IN_Init(void) { 
	Com_Printf("Input: Raylib system ready. (ESC to skip intro, F1/F10 for Console)\n"); 
}

void IN_Shutdown(void) {}
void IN_Move(void *cmd) {}

void IN_Update(void) {
	Sys_PollInput();

	/* Process character input */
	int ch;
	while ((ch = GetCharPressed()) != 0) {
		Char_Event(ch);
	}

	/* Process keyboard transitions */
	for (int i = 0; i < 512; i++) {
		bool current_down = IsKeyDown(i);
		
		if (current_down && !key_states[i]) {
			qboolean is_special;
			int qk = MapRaylibKey(i, &is_special);
			if (qk > 0) {
				printf("Input: Raylib Key %d mapped to Quake %d\n", i, qk);
				fflush(stdout);
				Key_Event(qk, true, is_special);
			}
			key_states[i] = true;
		} 
		else if (!current_down && key_states[i]) {
			qboolean is_special;
			int qk = MapRaylibKey(i, &is_special);
			if (qk > 0) Key_Event(qk, false, is_special);
			key_states[i] = false;
		}
	}

	/* Mouse */
	static bool mouse1_state = false;
	bool mouse1_down = IsMouseButtonDown(MOUSE_LEFT_BUTTON);
	if (mouse1_down && !mouse1_state) {
		Key_Event(K_MOUSE1, true, true);
		mouse1_state = true;
	} else if (!mouse1_down && mouse1_state) {
		Key_Event(K_MOUSE1, false, true);
		mouse1_state = false;
	}
}

void In_FlushQueue(void) {}
void IN_SetClipboardText(const char *text) {}
const char* IN_GetClipboardText(void) { return ""; }
