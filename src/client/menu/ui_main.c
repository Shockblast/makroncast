#include "header/local.h"
#include "../header/screen.h"
#include "../../common/header/metrics.h"


uiStatic_t uis;
menuFrameWork_t *ui_menus = NULL; // Linked list head

#define MAX_MENU_STACK 8
static menuFrameWork_t *menu_stack[MAX_MENU_STACK];
static int menu_depth = 0;

// ========================================================================
// STACK MANAGEMENT
// ========================================================================

void UI_PushMenu(menuFrameWork_t *menu) {
	if (!menu) return;

	if (menu_depth >= MAX_MENU_STACK) return;
	
	// If opening first menu, switch key dest
	if (menu_depth == 0) {
		uis.needs_capture = true;
		cls.key_dest = key_menu;

		// Pause if single player
		cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
		qboolean is_multiplayer = (maxclients && maxclients->value > 1);
		if (!is_multiplayer && !cl.attractloop) {
			Cvar_Set("paused", "1");
		}
	}

	// Initialize cursor to first selectable item
	menu->cursor = 0;
	for (int i = 0; i < menu->nitems; i++) {
		if (UI_IsItemSelectable((menuCommon_t *)menu->items[i])) {
			menu->cursor = i;
			break;
		}
	}

	// Initialize slider curvalues from their cvars (Q2Pro: Slider_Push pattern)
	for (int i = 0; i < menu->nitems; i++) {
		menuCommon_t *item = (menuCommon_t *)menu->items[i];
		if (item->type == MTYPE_SLIDER) {
			menuSlider_t *s = (menuSlider_t *)item;
			if (s->cvarname) {
				s->curvalue = Cvar_VariableValue(s->cvarname);
				// Clamp to valid range
				if (s->curvalue < s->minvalue) s->curvalue = s->minvalue;
				if (s->curvalue > s->maxvalue) s->curvalue = s->maxvalue;
			}
		}
	}

	menu_stack[menu_depth++] = menu;
}

void UI_PopMenu(void) {
	if (menu_depth > 0) {
		menu_depth--;
	}
	
	if (menu_depth == 0) {
		cls.key_dest = key_game;
		
		// Request cleanup from the renderer flow
		uis.needs_cleanup = true;

		// Unpause
		cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
		if (maxclients && maxclients->value == 1) {
			Cvar_Set("paused", "0");
		}
		// Restore mouse?
	}
}

int UI_MenuDepth(void) {
	return menu_depth;
}

// UI_ForceMenuOff moved to commands section

// ========================================================================
// DRAWING
// ========================================================================



static void Draw_String(int x, int y, const char *s, int char_w) {
	if (!s) return;
	float scale = SCR_GetMenuScale();
	int i;
	for (i = 0; s[i]; i++) {
		re.DrawCharScaled(x + (i * char_w * scale), y, s[i], scale);
	}
}

// ========================================================================
// WIDGET DRAWING
// ========================================================================

void Separator_Draw(menuCommon_t *item) {
    if (!item->name) return;
    float scale = SCR_GetMenuScale();
    int cw = item->parent->spacing.char_w ? item->parent->spacing.char_w : uis.spacing.char_w;
    int center_x = viddef.width / 2;
    int len = strlen(item->name);
    Draw_String(center_x - (len * cw * scale) / 2, item->y, item->name, cw);
}

void Action_Draw(menuCommon_t *item) {
	menuAction_t *a = (menuAction_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = a->generic.parent->spacing.char_w ? a->generic.parent->spacing.char_w : uis.spacing.char_w;
	int center_x = viddef.width / 2;
	int len = strlen(a->generic.name);
	Draw_String(center_x - (len * cw * scale) / 2, a->generic.y, a->generic.name, cw);
}

void Slider_Draw(menuCommon_t *item) {
	menuSlider_t *s = (menuSlider_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = s->generic.parent->spacing.val_spacing_x ? s->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = viddef.width / 2;
	int len = strlen(s->generic.name);

	Draw_String(center_x - (len * cw * scale) / 2, s->generic.y, s->generic.name, cw);

	if (s->cvarname) s->curvalue = Cvar_VariableValue(s->cvarname);
	char val_buf[64];
	Com_sprintf(val_buf, sizeof(val_buf), "%.4f", s->curvalue);
	Draw_String(center_x + (isx * scale), s->generic.y, val_buf, cw);
}

void SpinControl_Draw(menuCommon_t *item) {
	menuSpinControl_t *s = (menuSpinControl_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = s->generic.parent->spacing.val_spacing_x ? s->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = viddef.width / 2;
	int len = strlen(s->generic.name);

	Draw_String(center_x - (len * cw * scale) / 2, s->generic.y, s->generic.name, cw);

	float v = s->cvarname ? Cvar_VariableValue(s->cvarname) : 0;
	int cur_idx = -1;

	// For Pairs, find the index that matches the current value
	if (s->itemvalues) {
		for (int i = 0; i < s->numItems; i++) {
			if (fabs(atof(s->itemvalues[i]) - v) < 0.001f) {
				cur_idx = i;
				break;
			}
		}
	} else {
		cur_idx = (int)v;
	}

	if (s->generic.type == MTYPE_BITFIELD) cur_idx = ((int)v & s->mask) ? 1 : 0;

	// Safety check for itemnames index
	if (s->itemnames && cur_idx >= 0 && cur_idx < s->numItems) {
		Draw_String(center_x + (isx * scale), s->generic.y, s->itemnames[cur_idx], cw);
	} else if (s->itemnames && s->numItems > 0) {
		Draw_String(center_x + (isx * scale), s->generic.y, "???", cw);
	} else {
		char val_buf[128];
		Com_sprintf(val_buf, sizeof(val_buf), "%.1f", v);
		Draw_String(center_x + (isx * scale), s->generic.y, val_buf, cw);
	}
}

void Field_Draw(menuCommon_t *item) {
	menuField_t *f = (menuField_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = f->generic.parent->spacing.char_w ? f->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = f->generic.parent->spacing.val_spacing_x ? f->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = viddef.width / 2;
	int len = strlen(f->generic.name);

	Draw_String(center_x - (len * cw * scale) / 2, f->generic.y, f->generic.name, cw);

	if (f->cvarname) {
		Draw_String(center_x + (isx * scale), f->generic.y, Cvar_VariableString(f->cvarname), cw);
	}
}

void Bitmap_Draw(menuCommon_t *item) {
	menuBitmap_t *b = (menuBitmap_t *)item;
	float scale = SCR_GetMenuScale();
	int pic_w = 0, pic_h = 0;
	int center_x = viddef.width / 2;

	if (b->picName) {
		re.DrawGetPicSize(&pic_w, &pic_h, b->picName);
		if (pic_w > 0) {
			int bx = (viddef.width - pic_w * scale) / 2;
			re.DrawPicScaled(bx, b->generic.y, b->picName, scale);
		} else {
			int cw = b->generic.parent->spacing.char_w ? b->generic.parent->spacing.char_w : uis.spacing.char_w;
			Draw_String(center_x, b->generic.y, b->picName, cw);
		}
	}
}

void Keybind_Draw(menuCommon_t *item) {
	menuKeybind_t *k = (menuKeybind_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = k->generic.parent->spacing.char_w ? k->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = k->generic.parent->spacing.val_spacing_x ? k->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = viddef.width / 2;
	int len = strlen(k->generic.name);
	char keyName[128];

	Draw_String(center_x - (len * cw * scale) / 2, k->generic.y, k->generic.name, cw);

	if (k->generic.parent->keywait && k->generic.parent->items[k->generic.parent->cursor] == k) {
		Q_strlcpy(keyName, "???", sizeof(keyName));
	} else {
		int keynum = Key_EnumBindings(0, k->cmd);
		if (keynum == -1) {
			Q_strlcpy(keyName, "???", sizeof(keyName));
		} else {
			const char *n = Key_KeynumToString(keynum);
			Q_strlcpy(keyName, n ? n : "???", sizeof(keyName));

			int keynum2 = Key_EnumBindings(keynum + 1, k->cmd);
			if (keynum2 != -1) {
				const char *n2 = Key_KeynumToString(keynum2);
				if (n2) {
					Q_strlcat(keyName, " or ", sizeof(keyName));
					Q_strlcat(keyName, n2, sizeof(keyName));
				}
			}
		}
	}
	Draw_String(center_x + (isx * scale), k->generic.y, keyName, cw);
}

// ========================================================================
// WIDGET KEYDOWN HANDLERS
// ========================================================================

static qboolean IsConfirmKey(int key) {
	return (key == K_ENTER || key == K_KP_ENTER || key == K_BTN_SOUTH || key == K_BTN_WEST || key == K_BTN_START);
}

static qboolean IsLRKey(int key) {
	return (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_DPAD_LEFT || key == K_DPAD_RIGHT);
}

menuSound_t Action_Keydown(menuCommon_t *item, int key) {
	menuAction_t *a = (menuAction_t *)item;
	if (IsConfirmKey(key)) {
		if (a->cmd) {
			Cbuf_AddText(a->cmd);
			Cbuf_AddText("\n");
		}
		return QMS_IN;
	}
	return QMS_NOTHANDLED;
}

menuSound_t Slider_Keydown(menuCommon_t *item, int key) {
	menuSlider_t *s = (menuSlider_t *)item;
	if (IsLRKey(key)) {
		qboolean go_left = (key == K_LEFTARROW || key == K_DPAD_LEFT);
		if (go_left) s->curvalue -= s->step;
		else s->curvalue += s->step;

		if (s->curvalue < s->minvalue) s->curvalue = s->minvalue;
		if (s->curvalue > s->maxvalue) s->curvalue = s->maxvalue;

		if (s->cvarname) {
			char buf[32];
			Com_sprintf(buf, sizeof(buf), "%.4f", s->curvalue);
			Cvar_Set(s->cvarname, buf);
		}
		return QMS_BEEP;
	}
	return QMS_NOTHANDLED;
}

menuSound_t SpinControl_Keydown(menuCommon_t *item, int key) {
	menuSpinControl_t *s = (menuSpinControl_t *)item;
	if (IsConfirmKey(key) || IsLRKey(key)) {
		if (s->cvarname) {
			float v = Cvar_VariableValue(s->cvarname);
			if (item->type == MTYPE_BITFIELD) {
				if ((int)v & s->mask) Cvar_SetValue(s->cvarname, (float)((int)v & ~s->mask));
				else Cvar_SetValue(s->cvarname, (float)((int)v | s->mask));
			} else {
				qboolean go_left = (key == K_LEFTARROW || key == K_DPAD_LEFT);
				if (s->numItems > 0) {
					int cur_idx = -1;
					// v is already Cvar_VariableValue
					
					// Find current index
					if (s->itemvalues) {
						for (int i = 0; i < s->numItems; i++) {
							if (fabs(atof(s->itemvalues[i]) - v) < 0.001f) {
								cur_idx = i;
								break;
							}
						}
					} else {
						cur_idx = (int)v;
					}

					if (go_left) {
						cur_idx--;
						if (cur_idx < 0) {
							if (item->flags & QMF_CLAMP) cur_idx = 0;
							else cur_idx = s->numItems - 1;
						}
					} else {
						cur_idx++;
						if (cur_idx >= s->numItems) {
							if (item->flags & QMF_CLAMP) cur_idx = s->numItems - 1;
							else cur_idx = 0;
						}
					}
					
					// Update cvar
					if (s->itemvalues && cur_idx >= 0 && cur_idx < s->numItems) {
						Cvar_SetValue(s->cvarname, (float)atof(s->itemvalues[cur_idx]));
					} else {
						Cvar_SetValue(s->cvarname, (float)cur_idx);
					}
				} else {
					Cvar_SetValue(s->cvarname, v ? 0.0f : 1.0f);
				}
			}
			return QMS_BEEP;
		}
	}
	return QMS_NOTHANDLED;
}

menuSound_t Field_Keydown(menuCommon_t *item, int key) {
	// Not fully implemented, usually needs charevent
	return QMS_NOTHANDLED;
}

menuSound_t Bitmap_Keydown(menuCommon_t *item, int key) {
	menuBitmap_t *b = (menuBitmap_t *)item;
	if (IsConfirmKey(key)) {
		if (b->cmd) {
			Cbuf_AddText(b->cmd);
			Cbuf_AddText("\n");
		}
		return QMS_BEEP;
	}
	return QMS_NOTHANDLED;
}

menuSound_t Keybind_Keydown(menuCommon_t *item, int key) {
	menuKeybind_t *k = (menuKeybind_t *)item;
	if (key == K_BACKSPACE || key == K_DEL) {
		int k_key;
		while ((k_key = Key_EnumBindings(0, k->cmd)) != -1) {
			Key_SetBinding(k_key, NULL);
		}
		return QMS_BEEP;
	} else if (IsConfirmKey(key)) {
		item->parent->keywait = true;
		return QMS_BEEP;
	}
	return QMS_NOTHANDLED;
}

void UI_DrawBackground(void) {
	if (menu_depth <= 0) return;
	
	// Makroncast: If console is open OR we are in a connecting/loading state (full screen console),
	// don't draw menu background to avoid covering the console background/output.
	extern float SCR_GetConsoleHeight(void);
	if (cls.key_dest == key_console || SCR_GetConsoleHeight() > 0 || cls.state == ca_connecting) return;

	menuFrameWork_t *menu = menu_stack[menu_depth - 1];

	// 1. Background Selection from script
	char *bg = menu->bgName ? menu->bgName : uis.fallbackBgName;

	// PRIORITY 1: Explicit "black" background (Solid Black)
	if (bg && !strcmp(bg, "black")) {
		re.DrawFill(0, 0, viddef.width, viddef.height, 0);
		return;
	}

	// PRIORITY 2: Explicit "checkerboard" background (Capture/Dither)
	qboolean is_checkerboard = bg && !strcmp(bg, "checkerboard");

	// Check for image override (e.g. "pics/menu_bg.pcx")
	qboolean is_image = bg && (strchr(bg, '/') || strstr(bg, ".pcx"));

	// Determine state
	cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
	qboolean is_multiplayer = (maxclients && maxclients->value > 1);
	qboolean is_cinematic = (cl.cinematictime > 0);

	// PRIORITY LOGIC
	if (!is_multiplayer) {
		if (cls.state != ca_active) {
			// No map loaded: no valid capture exists — draw solid black.
			// This fixes residual frames in soft renderer and console ghost in GL.
			re.DrawFill(0, 0, viddef.width, viddef.height, 0);
		}
		// Map loaded (SP/freeze): SCR_UpdateScreen already drew the captured
		// frame + dither before the HUD. Just return so the menu draws on top.
		return;
	} else {
		// Live Multiplayer State: apply dither overlay on top of live frame + HUD.
		// R_ApplyGLBuffer() in SCR_UpdateScreen already flushed buffered HUD text.
		if (re.DrawLiveDitherOverlay) {
			re.DrawLiveDitherOverlay();
		}
		return;
	}

	// FALLBACK / EXPLICIT DRAWING
	if (bg) {
		if (is_image) {
			re.DrawStretchPic(0, 0, viddef.width, viddef.height, bg);
		} else if (!is_cinematic && !is_multiplayer && !is_checkerboard) {
			// Only draw tile if we have no capture and it's not a special state
			re.DrawTileClear(0, 0, viddef.width, viddef.height, bg);
		}
	} else {
		// No background specified, draw black as default
		re.DrawFill(0, 0, viddef.width, viddef.height, 0);
	}
}

void Menu_Size(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
	int isy = menu->spacing.item_spacing_y ? menu->spacing.item_spacing_y : uis.spacing.item_spacing_y;

	int y = 20 * scale;
	if (menu->bannerName) {
		int w = 0, h = 0;
		re.DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) {
			y += (h * scale) + (8 * scale);
		}
	} else if (menu->title) {
		y += (16 * scale);
	}

	if (menu->bannerName) {
		if (viddef.height <= 240) y = 80 * scale;
		else y = 100 * scale;
	} else if (y < 60 * scale) {
		y = 60 * scale;
	}

	for (int i = 0; i < menu->nitems; i++) {
		menuCommon_t *item = (menuCommon_t *)menu->items[i];
		item->y = y;

		int item_h = 0;
		if (item->type == MTYPE_BITMAP) {
			menuBitmap_t *b = (menuBitmap_t *)item;
			int pic_w = 0, pic_h = 0;
			if (b->picName) {
				re.DrawGetPicSize(&pic_w, &pic_h, b->picName);
				if (pic_h > 0) item_h = (pic_h * scale);
				else item_h = (ih + 6) * scale;
			}
		} else {
			item_h = ih * scale;
		}
		item->height = item_h;

		if (item->type == MTYPE_SEPARATOR)
			y += (menu->compact ? (isy / 2) : isy) * scale;
		else
			y += item_h + (menu->compact ? 0 : isy * scale);
	}
}

static void Menu_Draw(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	int cw = menu->spacing.char_w ? menu->spacing.char_w : uis.spacing.char_w;

	// Recalculate layout
	Menu_Size(menu);

	// 1. Banner
	int y = 20 * scale;
	if (menu->bannerName) {
		int w = 0, h = 0;
		re.DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) {
			re.DrawPicScaled((viddef.width - w * scale) / 2, y, menu->bannerName, scale);
		}
	} else if (menu->title) {
		Draw_String((viddef.width - strlen(menu->title) * cw * scale) / 2, y, menu->title, cw);
	}

	// 2. Plaque
	if (menu->plaqueName) {
		int w = 0, h = 0;
		re.DrawGetPicSize(&w, &h, menu->plaqueName);
		if (w > 0) {
			re.DrawPicScaled((viddef.width - w * scale) / 2, (viddef.height - h * scale) / 2, menu->plaqueName, scale);
		}
	}

	// 3. Draw Items
	for (int i = 0; i < menu->nitems; i++) {
		menuCommon_t *item = (menuCommon_t *)menu->items[i];

		if (item->y + item->height > viddef.height) break;

		// Draw Cursor
		if (i == menu->cursor) {
			int cursor_w = 0, ch = 0;
			int frame = (int)(uis.realtime / 100) % 15;
			char cursorName[64];
			sprintf(cursorName, "m_cursor%d", frame);

			re.DrawGetPicSize(&cursor_w, &ch, cursorName);
			if (cursor_w <= 0 && frame > 0) {
				re.DrawGetPicSize(&cursor_w, &ch, "m_cursor0");
				if (cursor_w > 0) Q_strlcpy(cursorName, "m_cursor0", sizeof(cursorName));
			}

			int cursor_x;
			if (item->type == MTYPE_BITMAP) {
				int pic_w = 0, pic_h = 0;
				re.DrawGetPicSize(&pic_w, &pic_h, ((menuBitmap_t *)item)->picName);
				cursor_x = (viddef.width / 2) - (pic_w * scale) / 2 - (cursor_w * scale) - (8 * scale);
			} else {
				int text_len = strlen(item->name);
				cursor_x = (viddef.width / 2) - (text_len * cw * scale) / 2 - (cursor_w * scale) - (8 * scale);
			}

			if (cursor_x < 0) cursor_x = 4 * scale;

			if (cursor_w > 0) {
				re.DrawPicScaled(cursor_x, item->y + (item->height / 2) - (ch * scale) / 2, cursorName, scale);
			} else {
				Draw_String(cursor_x, item->y, uis.cursorText, cw);
			}
		}

		// Draw Widget
		if (item->draw) {
			item->draw(item);
		} else {
			// Fallback (for items not yet initialized with a draw pointer)
			switch (item->type) {
			case MTYPE_ACTION: Action_Draw(item); break;
			case MTYPE_SLIDER: Slider_Draw(item); break;
			case MTYPE_SPINCONTROL:
			case MTYPE_TOGGLE:
			case MTYPE_BITFIELD: SpinControl_Draw(item); break;
			case MTYPE_FIELD: Field_Draw(item); break;
			case MTYPE_BITMAP: Bitmap_Draw(item); break;
			case MTYPE_KEYBIND: Keybind_Draw(item); break;
			default: break;
			}
		}
	}
}

// ========================================================================
// COMMANDS
// ========================================================================

void UI_Menu_Main_f(void) {
	// If the menu is already open, close it (toggle behavior)
	if (menu_depth > 0) {
		UI_ForceMenuOff();
		S_StartLocalSound("misc/menu3.wav");
		return;
	}

	menuFrameWork_t *m = UI_FindMenu("main");
	if (m) {
		UI_PushMenu(m);
		S_StartLocalSound("misc/menu1.wav");
	} else {
		Com_Printf("main menu not found\n");
	}
}

// ========================================================================
// CORE
// ========================================================================

// Command: pushmenu <menuname>
void UI_Menu_Push_f(void) {
	if (Cmd_Argc() < 2) {
		Com_Printf("Usage: pushmenu <menuname>\n");
		return;
	}
	char *name = Cmd_Argv(1);
	menuFrameWork_t *m = UI_FindMenu(name);
	if (m) {
		UI_PushMenu(m);
	} else {
		Com_Printf("UI_Menu_Push_f: Menu NOT FOUND: %s\n", name);
	}
}

// Command: popmenu
void UI_Menu_Pop_f(void) {
	UI_PopMenu();
}

// Command: forcemenuoff
void UI_ForceMenuOff(void) {

	while (menu_depth > 0) {
		menu_depth--;
	}
	cls.key_dest = key_game;
	Key_MarkAllUp(); 
	
	// Unpause
	cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
	if (maxclients && maxclients->value == 1) {
		Cvar_Set("paused", "0");
	}
}

static void UI_Precache(void) {
	int w, h;
	for (int i = 0; i < 15; i++) {
		char name[32];
		sprintf(name, "m_cursor%i", i);
		re.DrawGetPicSize(&w, &h, name);
	}
}

void UI_Init(void) {
	static qboolean ui_initialized = false;
	if (!ui_initialized) {
		Com_Printf("Initializing Menu System...\n");
		ui_initialized = true;
	}

	uis.color.background.u32 = 0x00000080;
	uis.color.normal.u32 = 0xFFFFFFFF;

	// Default Spacing
	uis.spacing.item_h = 12;
	uis.spacing.item_spacing_y = 4;
	uis.spacing.val_spacing_x = 80;
	uis.spacing.char_w = 8;

	Q_strlcpy(uis.cursorText, "->", sizeof(uis.cursorText));

	// Precache cursor
	UI_Precache();

	// Load the script
	UI_LoadScript();
	
	Cmd_AddCommand("togglemenu", UI_Menu_Main_f);
	Cmd_AddCommand("menu_main", UI_Menu_Main_f);
	Cmd_AddCommand("pushmenu", UI_Menu_Push_f);
	Cmd_AddCommand("popmenu", UI_Menu_Pop_f);
	Cmd_AddCommand("forcemenuoff", UI_ForceMenuOff);
}

void UI_Shutdown(void) {
	menu_depth = 0;
}

void UI_Draw(void) {
	Metrics_Begin("M_Draw");
	if (menu_depth <= 0) {
		Metrics_End();
		return;
	}
	
	uis.realtime = cls.realtime;
	
	// Draw background FIRST (black, dither, or captured depending on context)
	UI_DrawBackground();
	
	menuFrameWork_t *active = menu_stack[menu_depth - 1];
	
	// Ensure draw pointer is set (hack fix for now, should set in parser)
	if (!active->draw) active->draw = Menu_Draw;
	
	active->draw(active);
	Metrics_End();
}


void UI_Key_Event(int key) {
	if (menu_depth <= 0) return;
	menuFrameWork_t *active = menu_stack[menu_depth - 1];

	// Back / Escape (K_ESCAPE, Controller B=EAST, Back)
	if (key == K_ESCAPE || key == K_BTN_EAST || key == K_BTN_BACK) {
		UI_PopMenu();
		S_StartLocalSound("misc/menu3.wav");
		return;
	}

	// Up (Arrow, D-Pad Up)
	if (key == K_UPARROW || key == K_DPAD_UP) {
		do {
			active->cursor--;
			if (active->cursor < 0) active->cursor = active->nitems - 1;
		} while (active->cursor >= 0 && !UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor]));
		S_StartLocalSound("misc/menu2.wav");
		return;
	}

	// Down (Arrow, D-Pad Down)
	if (key == K_DOWNARROW || key == K_DPAD_DOWN) {
		do {
			active->cursor++;
			if (active->cursor >= active->nitems) active->cursor = 0;
		} while (active->cursor < active->nitems && !UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor]));
		S_StartLocalSound("misc/menu2.wav");
		return;
	}

	if (active->cursor < 0 || active->cursor >= active->nitems) return;
	menuCommon_t *item = (menuCommon_t *)active->items[active->cursor];

	// Handle Key Assignment if waiting
	if (active->keywait) {
		if (item->type == MTYPE_KEYBIND) {
			if (key != K_ESCAPE) {
				Key_SetBinding(key, ((menuKeybind_t *)item)->cmd);
			}
		}
		active->keywait = false;
		return;
	}

	menuSound_t s = QMS_NOTHANDLED;
	if (item->keydown) {
		s = item->keydown(item, key);
	} else {
		// Fallback
		switch (item->type) {
		case MTYPE_ACTION: s = Action_Keydown(item, key); break;
		case MTYPE_SLIDER: s = Slider_Keydown(item, key); break;
		case MTYPE_SPINCONTROL:
		case MTYPE_TOGGLE:
		case MTYPE_BITFIELD: s = SpinControl_Keydown(item, key); break;
		case MTYPE_BITMAP: s = Bitmap_Keydown(item, key); break;
		case MTYPE_KEYBIND: s = Keybind_Keydown(item, key); break;
		default: break;
		}
	}

	if (s == QMS_BEEP || s == QMS_MOVE) {
		S_StartLocalSound("misc/menu2.wav");
	} else if (s == QMS_IN) {
		S_StartLocalSound("misc/menu1.wav");
	} else if (s == QMS_OUT) {
		S_StartLocalSound("misc/menu3.wav");
	}
}

// ========================================================================
// LEGACY STUBS (To satisfy linker after removing src/client/menu/*.o)
// ========================================================================

void M_ForceMenuOff(void) {
	UI_ForceMenuOff();
}

void M_Menu_Main_f(void) {
	UI_Menu_Main_f();
}

void VID_MenuInit(void) {
	// DC Fix: Always re-initialize UI on video restart.
	// While the root cause (Cmd_RemoveCommand) has been fixed in sw_main.c,
	// keeping this call ensures robustness against any future command list 
	// corruption or unexpected clearing during mode switches. 
	// Ideally redundant now, but harmless and safe.
	// UI_Init();

	if (menu_depth > 0) {
		uis.needs_capture = true;
	}

	// If the menu is currently active (e.g. we are in the Video menu),
	// ensure the key destination is set to menu so input works immediately.
	if (menu_depth > 0 && menu_stack[menu_depth - 1]) {
		cls.key_dest = key_menu;
	}

	// Reset key wait states to prevent deadlocks
	// (e.g. if the user pressed ENTER to select the resolution and the key-up was lost)
	int i;
	for (i=0; i<=menu_depth; i++) {
		if (menu_stack[i]) {
			menu_stack[i]->keywait = 0;
		}
	}
}

qboolean menu_startdemoloop(void) {
	return false;
}

void CleanCachedMapsList(void) {
	// Stub
}

void Mods_NamesFinish(void) {
	// Stub
}

void M_Init(void) {
	UI_Init();
}

void M_Draw(void) {
	UI_Draw();
}

void M_Keydown(int key) {
	UI_Key_Event(key);
}

void M_AddToServerList(netadr_t adr, char *info) {
	// Stub found in original q2
}
