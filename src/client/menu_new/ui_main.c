#include "header/ui_local.h"
#include "../header/screen.h"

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
		cvar_t *maxclients = ri.Cvar_Get("maxclients", "1", 0);
		qboolean is_multiplayer = (maxclients && maxclients->value > 1);
		if (!is_multiplayer && !cl.attractloop) {
			ri.Cvar_Set("paused", "1");
		}
	}

	menu_stack[menu_depth++] = menu;
	// Call menu->push trigger if needed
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
		cvar_t *maxclients = ri.Cvar_Get("maxclients", "1", 0);
		if (maxclients && maxclients->value == 1) {
			ri.Cvar_Set("paused", "0");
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

void UI_DrawBackground(void) {
	if (menu_depth <= 0) return;
	menuFrameWork_t *menu = menu_stack[menu_depth - 1];

	// 1. Background Selection from script
	char *bg = menu->bgName ? menu->bgName : uis.fallbackBgName;
	
	// Determine state
	cvar_t *maxclients = ri.Cvar_Get("maxclients", "1", 0);
	qboolean is_multiplayer = (maxclients && maxclients->value > 1);
	qboolean is_cinematic = (cl.cinematictime > 0);

	// Check for image override (e.g. "pics/menu_bg.pcx")
	qboolean is_image = bg && (strchr(bg, '/') || strstr(bg, ".pcx"));

	// PRIORITY LOGIC
	if (!is_multiplayer) {
		// Frozen States (SP / Cinematic)
		if (!is_image && re.DrawCapturedBackground) {
			re.DrawCapturedBackground(0.5f, true);
			return; // Done (If DrawCapturedBackground failed internally, it will return here and we proceed to fallback)
		}
	} else {
		// Live Multiplayer State
		if (re.DrawLiveDitherOverlay) {
			re.DrawLiveDitherOverlay();
		}
	}

	// FALLBACK / EXPLICIT DRAWING
	if (bg) {
		if (is_image) {
			re.DrawStretchPic(0, 0, viddef.width, viddef.height, bg);
		} else if (!strcmp(bg, "black")) {
			re.DrawFill(0, 0, viddef.width, viddef.height, 0);
		} else if (!is_cinematic && !is_multiplayer) {
			// Only draw tile if we have no capture and it's not a special state
			re.DrawTileClear(0, 0, viddef.width, viddef.height, bg);
		}
	}
}

static void Menu_Draw(menuFrameWork_t *menu) {

	float scale = SCR_GetMenuScale();
	int cw = menu->spacing.char_w ? menu->spacing.char_w : uis.spacing.char_w;
	
	// 2. Banner
	int y = 20 * scale; 
	if (menu->bannerName) {
		int w=0, h=0;
		re.DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) {
		   re.DrawPicScaled((viddef.width - w*scale)/2, y, menu->bannerName, scale);
		   y += (h * scale) + (8 * scale);
		}
	} else if (menu->title) {
		 Draw_String((viddef.width - strlen(menu->title)*cw*scale)/2, y, menu->title, cw);
		 y += (16 * scale);
	}
	
	// 3. Plaque (Background Image for MainMenu)
	if (menu->plaqueName) {
		int w=0, h=0;
		re.DrawGetPicSize(&w, &h, menu->plaqueName);
		if (w > 0) {
			re.DrawPicScaled((viddef.width - w*scale)/2, (viddef.height - h*scale)/2, menu->plaqueName, scale);
		}
	}
	
	// Initial Y offset for items
	if (menu->bannerName) {
		if (viddef.height <= 240) y = 80 * scale; 
		else y = 100 * scale;
	} else if (y < 60*scale) {
		y = 60 * scale;
	}

	// Draw Items
	for (int i = 0; i < menu->nitems; i++) {
		menuCommon_t *item = (menuCommon_t *)menu->items[i];
		
		int draw_y = y;
		int item_h = 0;
		int pic_w = 0, pic_h = 0;
		int center_x = viddef.width / 2;
		
		int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
		int isy = menu->spacing.item_spacing_y ? menu->spacing.item_spacing_y : uis.spacing.item_spacing_y;
		int isx = menu->spacing.val_spacing_x ? menu->spacing.val_spacing_x : uis.spacing.val_spacing_x;

		if (item->type == MTYPE_BITMAP) {
			 menuBitmap_t *b = (menuBitmap_t *)item;
			 if (b->picName) {
				 re.DrawGetPicSize(&pic_w, &pic_h, b->picName);
				 if (pic_h > 0) item_h = (pic_h * scale);
				 else item_h = (ih + 6) * scale; 
			 }
		} else {
			 item_h = ih * scale;
		}
		
		// Safety Check: Don't draw offscreen
		if (draw_y + item_h > viddef.height) break;

		// Draw Cursor
		if (i == menu->cursor) {
			int cursor_w=0, ch=0;
			// Classic Q2 animated cursor
			int frame = (int)(uis.realtime / 100) % 15; // 15 frames usually
			char cursorName[64];
			sprintf(cursorName, "m_cursor%d", frame);
			
			re.DrawGetPicSize(&cursor_w, &ch, cursorName);
			
			// Fallback attempts if specific frame fails
			if (cursor_w <= 0 && frame > 0) {
				 re.DrawGetPicSize(&cursor_w, &ch, "m_cursor0");
				 if (cursor_w > 0) strcpy(cursorName, "m_cursor0");
			}

			int cursor_x;
			if (item->type == MTYPE_BITMAP) {
				cursor_x = center_x - (pic_w * scale) / 2 - (cursor_w * scale) - (8 * scale);
			} else {
				int text_len = strlen(item->name);
				cursor_x = center_x - (text_len * cw * scale) / 2 - (cursor_w * scale) - (8 * scale);
			}

			// Ensure cursor is not off-screen
			if (cursor_x < 0) cursor_x = 4 * scale;
			
			if (cursor_w > 0) {
				re.DrawPicScaled(cursor_x, draw_y + (item_h/2) - (ch*scale)/2, cursorName, scale);
			} else {
				Draw_String(cursor_x, draw_y, uis.cursorText, cw); 
			}
		}

		if (item->type != MTYPE_BITMAP) {
			int len = strlen(item->name);
			Draw_String(center_x - (len * cw * scale) / 2, draw_y, item->name, cw); 
		}

		// Draw Value / Bitmap
		char val[64];
		val[0] = 0;

		// Value X position: Right side of center
		int val_x = center_x + (isx * scale);

		switch (item->type) {
			case MTYPE_SLIDER: {
				menuSlider_t *s = (menuSlider_t *)item;
				if (s->cvar) s->curvalue = s->cvar->value;
				sprintf(val, "%.1f", s->curvalue);
				Draw_String(val_x, draw_y + (item_h - 8*scale)/2, val, cw);
				break;
			}
			case MTYPE_SPINCONTROL:
			case MTYPE_TOGGLE: 
			case MTYPE_BITFIELD: {
				menuSpinControl_t *s = (menuSpinControl_t *)item;
				int v = s->cvar ? (int)s->cvar->value : 0;
				if (item->type == MTYPE_BITFIELD) v = (v & s->mask) ? 1 : 0;
				
				if (s->itemnames && v >= 0 && v < s->numItems) {
					Draw_String(val_x, draw_y + (item_h - 8*scale)/2, s->itemnames[v], cw);
				} else {
					sprintf(val, "%d", v);
					Draw_String(val_x, draw_y + (item_h - 8*scale)/2, val, cw);
				}
				break;
			}
			case MTYPE_FIELD: {
				menuField_t *f = (menuField_t *)item;
				if (f->cvar) {
					Draw_String(val_x, draw_y + (item_h - 8*scale)/2, f->cvar->string, cw);
				}
				break;
			}
			case MTYPE_BITMAP: {
				menuBitmap_t *b = (menuBitmap_t *)item;
				if (b->picName) {
					if (pic_w > 0) {
						int bx = (viddef.width - pic_w*scale) / 2;
						re.DrawPicScaled(bx, draw_y, b->picName, scale);
					} else {
						 Draw_String(center_x, draw_y, b->picName, cw);
					}
				}
				break;
			}
			case MTYPE_KEYBIND: {
				menuKeybind_t *k = (menuKeybind_t *)item;
				char keyName[128];
				int keynum;

				if (menu->keywait && i == menu->cursor) {
					// Waiting for key press
					strcpy(keyName, "???");
				} else {
					// Look up key binding
					keynum = Key_EnumBindings(0, k->cmd);
					if (keynum == -1) {
						strcpy(keyName, "???");
					} else {
						const char *n = Key_KeynumToString(keynum);
						strcpy(keyName, n ? n : "???");
						
						// Check for alt binding
						int keynum2 = Key_EnumBindings(keynum + 1, k->cmd);
						if (keynum2 != -1) {
							const char *n2 = Key_KeynumToString(keynum2);
							if (n2) {
								strcat(keyName, " or ");
								strcat(keyName, n2);
							}
						}
					}
				}
				Draw_String(val_x, draw_y + (item_h - 8*scale)/2, keyName, cw);
				break;
			}
			case MTYPE_SEPARATOR:
				// Just vertical space
				break;
			default:
				break;
		}
		
		if (item->type == MTYPE_SEPARATOR)
			y += (menu->compact ? (isy/2) : isy) * scale;
		else
			y += item_h + (menu->compact ? 0 : isy * scale); // Added some spacing
	}


}

// ========================================================================
// COMMANDS
// ========================================================================

void UI_Menu_Main_f(void) {
	// If the menu is already open, close it (toggle behavior)
	if (menu_depth > 0) {
		// If we are deep in submenus, maybe we just want to close everything?
		// Standard behavior: 'togglemenu' closes the whole menu system.
		UI_ForceMenuOff();
		return;
	}

	menuFrameWork_t *m = UI_FindMenu("main");
	if (m) {
		UI_PushMenu(m);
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
		Com_Printf("Menu not found: %s\n", name);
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
	cvar_t *maxclients = ri.Cvar_Get("maxclients", "1", 0);
	if (maxclients && maxclients->value == 1) {
		ri.Cvar_Set("paused", "0");
	}
}

void UI_Init(void) {
	Com_Printf("Initializing Menu System...\n");
	
	uis.color.background.u32 = 0x00000080;
	uis.color.normal.u32 = 0xFFFFFFFF;
	
	// Default Spacing
	uis.spacing.item_h = 16;
	uis.spacing.item_spacing_y = 4;
	uis.spacing.val_spacing_x = 80;
	uis.spacing.item_h = 12;

	Q_strlcpy(uis.cursorText, "->", sizeof(uis.cursorText));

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
	if (menu_depth <= 0) return;
	
	uis.realtime = cls.realtime;
	
	menuFrameWork_t *active = menu_stack[menu_depth - 1];
	
	// Ensure draw pointer is set (hack fix for now, should set in parser)
	if (!active->draw) active->draw = Menu_Draw;
	
	active->draw(active);
}

void UI_Key_Event(int key) {
	if (menu_depth <= 0) return;
	menuFrameWork_t *active = menu_stack[menu_depth - 1];
	
	// Back / Escape (K_ESCAPE, Controller B=EAST, Back)
	if (key == K_ESCAPE || key == K_BTN_EAST || key == K_BTN_BACK) {
		UI_PopMenu();
		return;
	}
	
	// Up (Arrow, D-Pad Up)
	if (key == K_UPARROW || key == K_DPAD_UP) {
		do {
			active->cursor--;
			if (active->cursor < 0) active->cursor = active->nitems - 1;
		} while (active->cursor >= 0 && !UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor]));
		return;
	}
	
	// Down (Arrow, D-Pad Down)
	if (key == K_DOWNARROW || key == K_DPAD_DOWN) {
		do {
			active->cursor++;
			if (active->cursor >= active->nitems) active->cursor = 0;
		} while (active->cursor < active->nitems && !UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor]));
		return;
	}
	
	// Select / Action (Enter, Controller A=SOUTH, X=WEST, Start)
	// DEBUG: Print Key
	Com_Printf("UI_Key_Event: Key %d (Cursor %d)\n", key, active->cursor);
	
	// Handle Key Assignment if waiting
	if (active->keywait) {
		if (active->cursor >= 0 && active->cursor < active->nitems) {
			menuCommon_t *item = (menuCommon_t *)active->items[active->cursor];
			if (item->type == MTYPE_KEYBIND) {
				menuKeybind_t *k = (menuKeybind_t *)item;
				
				// Cancel on Escape (if needed, but usually we bind Escape too or it exits menu?)
				// Q2Pro usually allows binding Escape if not double pressed?
				// For simplicity/safety: Escape cancels wait.
				if (key == K_ESCAPE) {
					active->keywait = false;
					return;
				}
				
				// Set Binding (Clear old ones for this command first)
				// We traverse all keys to find which ones are bound to k->cmd and unbind them?
				// Key_SetBinding overwrites whatever was on 'key'.
				// But we might want to remove 'cmd' from other keys to avoid duplicates?
				// For now: Just Set.
				
				// Special case: Backspace/Del clears
				/*
				if (key == K_BACKSPACE || key == K_DEL) {
					// We need a way to clear binding for this command.
					// Implementation of Key_UnbindCommand(k->cmd) is complex without helper.
					// So acts as valid key.
				}
				*/
				
				Key_SetBinding(key, k->cmd);
				active->keywait = false;
				return;
			}
		}
		active->keywait = false; // Safety fallback
		return;
	}

	if (key == K_ENTER || key == K_KP_ENTER || 
		key == K_LEFTARROW || key == K_RIGHTARROW || 
		key == K_BTN_SOUTH || key == K_BTN_WEST || key == K_BTN_START ||
		key == K_DPAD_LEFT || key == K_DPAD_RIGHT ||
		key == K_BACKSPACE || key == K_DEL) {
		
		if (active->cursor >= 0 && active->cursor < active->nitems) {
			menuCommon_t *item = (menuCommon_t *)active->items[active->cursor];
			
			// Helper for "Confirm" keys
			qboolean is_confirm = (key == K_ENTER || key == K_KP_ENTER || key == K_BTN_SOUTH || key == K_BTN_WEST || key == K_BTN_START);
			
			if (is_confirm) {
				 Com_Printf("DEBUG: Try Activate Item '%s' Type %d\n", item->name, item->type);
			}
			
			if (item->type == MTYPE_ACTION && is_confirm) {
				menuAction_t *a = (menuAction_t *)item;
				if (a->cmd) {
					 Com_Printf("DEBUG: Exec Action Cmd '%s'\n", a->cmd);
					 Cbuf_AddText(a->cmd);
					 Cbuf_AddText("\n");
				}
			}
			else if (item->type == MTYPE_KEYBIND) {
				menuKeybind_t *k = (menuKeybind_t *)item;
				if (key == K_BACKSPACE || key == K_DEL) {
					// Clear binding
					// We need to find all keys bound to k->cmd and unbind them
					int k_key;
					while ((k_key = Key_EnumBindings(0, k->cmd)) != -1) {
						Key_SetBinding(k_key, NULL);
					}
				}
				else if (is_confirm) {
					// Start Waiting
					active->keywait = true;
				}
			}
			else if (item->type == MTYPE_BITMAP && is_confirm) {
				menuBitmap_t *b = (menuBitmap_t *)item;
				if (b->cmd) {
					 Com_Printf("DEBUG: Exec Bitmap Cmd '%s'\n", b->cmd);
					 Cbuf_AddText(b->cmd);
					 Cbuf_AddText("\n");
				}
			}
			else if (item->type == MTYPE_SLIDER && (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_DPAD_LEFT || key == K_DPAD_RIGHT)) {
				menuSlider_t *s = (menuSlider_t *)item;
				if (s->cvar) s->curvalue = s->cvar->value;
				if (key == K_LEFTARROW || key == K_DPAD_LEFT) s->curvalue -= s->step;
				else s->curvalue += s->step;
				
				if (s->curvalue < s->minvalue) s->curvalue = s->minvalue;
				if (s->curvalue > s->maxvalue) s->curvalue = s->maxvalue;
				
				if (s->cvar) ri.Cvar_SetValue(s->cvar->name, s->curvalue);
			}
			else if ((item->type == MTYPE_TOGGLE || item->type == MTYPE_BITFIELD || item->type == MTYPE_SPINCONTROL) && 
					(is_confirm || key == K_LEFTARROW || key == K_RIGHTARROW || key == K_DPAD_LEFT || key == K_DPAD_RIGHT)) {
				menuSpinControl_t *s = (menuSpinControl_t *)item;
				if (s->cvar) {
					int val = (int)s->cvar->value;
					if (item->type == MTYPE_BITFIELD) {
						 // Toggle bit
						 if (val & s->mask) val &= ~s->mask;
						 else val |= s->mask;
						 ri.Cvar_SetValue(s->cvar->name, val);
					} else {
						// Num items toggle
						if (s->numItems > 0) {
							 val++;
							 if (val >= s->numItems) val = 0;
							 ri.Cvar_SetValue(s->cvar->name, val);
						} else {
							// Simple 0/1 toggle
							ri.Cvar_SetValue(s->cvar->name, !val);
						}
					}
				}
			}
		}
		return;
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
	// No specific VIDEO initialization needed for new menu
}

void menu_startdemoloop(void) {
	// Stub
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
