/*
 * Copyright (C) 2008 Andrey Nazarov
 * Ported to Makroncast by Shockblast 2026
 */

#include "header/ui_local.h"

// HELPER: Cvar_WeakGet wrapper
// Q2Pro uses Cvar_WeakGet to find a cvar without creating it if it doesn't exist, 
// or creating a dummy. Yamagi's Cvar_Get creates it if not found.
static cvar_t *Cvar_WeakGet(const char *name) {
	return Cvar_Get(name, "0", 0); 
}

// HELPER: UI_ArgsFrom (replaces Cmd_ArgsFrom)
// Concatenates arguments from index 'start' to the end.
static char *UI_ArgsFrom(int start) {
	if (start >= Cmd_Argc()) return "";
	
	// We construct the string from Cmd_Argv.
	// Cmd_Args() is not suitable because it includes everything.
	// Note: This is a hacky reconstruction, but works for "action cmd arg arg"
	static char buf[1024];
	buf[0] = 0;
	
	for (int i = start; i < Cmd_Argc(); i++) {
		strcat(buf, Cmd_Argv(i));
		if (i < Cmd_Argc() - 1) strcat(buf, " ");
	}
	return buf;
}

// HELPER: UI_FindMenu
menuFrameWork_t *UI_FindMenu(const char *name) {
	menuFrameWork_t *m;
	for (m = ui_menus; m; m = m->next) {
		if (!strcmp(m->name, name))
			return m;
	}
	return NULL;
}

static color_t UI_ParseColor(const char *s) {
	color_t c = { .u32 = 0xFFFFFFFF }; // Default White
	if (!s) return c;
	if (s[0] == '#') s++;
	
	uint32_t val = (uint32_t)strtoul(s, NULL, 16);
	int len = strlen(s);
	
	if (len == 6) {
		// RRGGBB -> RRGGBBFF
		c.r = (val >> 16) & 0xFF;
		c.g = (val >> 8) & 0xFF;
		c.b = val & 0xFF;
		c.a = 0xFF;
	} else if (len == 8) {
		// RRGGBBAA
		c.r = (val >> 24) & 0xFF;
		c.g = (val >> 16) & 0xFF;
		c.b = (val >> 8) & 0xFF;
		c.a = val & 0xFF;
	}
	return c;
}

static void Menu_AddItem(menuFrameWork_t *menu, void *item) {
	// Resize items array
	// internal logic to grow array
	// For now, let's assume a fixed max or implement realloc
	if (!menu->items) {
		menu->items = UI_Mallocz(sizeof(void *) * MAX_MENU_ITEMS);
	}
	if (menu->nitems < MAX_MENU_ITEMS) {
		menu->items[menu->nitems++] = item;
		((menuCommon_t *)item)->parent = menu;
	}
}

// ========================================================================
// PARSERS
// ========================================================================

static void Parse_Range(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 4) return;

	menuSlider_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SLIDER;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvar = Cvar_WeakGet(Cmd_Argv(2));
	s->minvalue = atof(Cmd_Argv(3));
	s->maxvalue = atof(Cmd_Argv(4));
	
	if (Cmd_Argc() > 5)
		s->step = atof(Cmd_Argv(5));
	else
		s->step = (s->maxvalue - s->minvalue) / SLIDER_RANGE;

	Menu_AddItem(menu, s);
}

static void Parse_Toggle(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;

	menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_TOGGLE; // Default to toggle
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvar = Cvar_WeakGet(Cmd_Argv(2));
	
	// Check for bitfield syntax ~1, ~2 etc.
	// Basic toggle implies 0/1.
	// Q2Pro logic:
	// toggle "name" cvar [~][bit]
	if (Cmd_Argc() > 3) {
		char *b = Cmd_Argv(3);
		if (*b == '~') {
			s->negate = true;
			b++;
		}
		if (*b) {
			int bit = atoi(b);
			s->mask = (1 << bit);
			s->generic.type = MTYPE_BITFIELD;
		}
	}
	
	// Toggles usually have "no", "yes" items
	// We can static alloc these or use a shared array
	static char *yes_no[] = { "no", "yes", NULL };
	s->itemnames = yes_no;
	s->numItems = 2;

	Menu_AddItem(menu, s);
}

static void Parse_Action(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;
	menuAction_t *a = UI_Mallocz(sizeof(*a));
	a->generic.type = MTYPE_ACTION;
	a->generic.name = UI_CopyString(Cmd_Argv(1));
	a->cmd = UI_CopyString(UI_ArgsFrom(2)); 
	Menu_AddItem(menu, a);
}

static void Parse_Bitmap(menuFrameWork_t *menu) {
	// bitmap <image> <command>
	if (Cmd_Argc() < 3) return;
	
	menuBitmap_t *b = UI_Mallocz(sizeof(*b));
	b->generic.type = MTYPE_BITMAP;
	b->generic.name = UI_CopyString(Cmd_Argv(1)); 
	b->picName = UI_CopyString(Cmd_Argv(1));
	b->cmd = UI_CopyString(UI_ArgsFrom(2));
	
	Com_Printf("Debug: Parsing bitmap %s cmd %s\n", b->generic.name, b->cmd);
	Menu_AddItem(menu, b);
}

static qboolean Parse_File(const char *path, int depth) {
	char *raw, *data, *p, *cmd;
	int len;
	menuFrameWork_t *menu = NULL;
	
	len = FS_LoadFile(path, (void **)&raw);
	if (!raw) {
		Com_Printf("Could not load menu file: %s\n", path);
		return false;
	}

	Com_Printf("Parsing menu script: %s (%d bytes)\n", path, len);

	// Simple line-by-line parser
	data = raw;
	qboolean in_comment = false;
	while (*data) {
		// Find end of line
		p = strchr(data, '\n');
		if (p) {
			*p = 0; // Terminate line
		}

		// Tokenize line
		if (strncmp(data, "//", 2) == 0) {
			 data = p ? p + 1 : NULL;
			 if (!data) break; // Should loop handle it, but here we manually step
			 continue; // Wait, data modified? No. p set end to 0.
		}
		// Handle Block comments crudely?
		// Handle Block comments
		if (in_comment) {
			char *end = strstr(data, "*/");
			if (end) {
				in_comment = false;
				data = end + 2;
			} else {
				 if (p) data = p + 1;
				 continue; // Skip entire line
			}
		}
		
		char *start = strstr(data, "/*");
		if (start) {
			// Check if closed on same line
			char *end = strstr(start + 2, "*/");
			if (end) {
				 // Clear comment part? Or just skip if it covers the command?
				 // For mkdc.menu simplicity, assume comment starts line or block.
				 // If command is before /*, we should parse it.
				 // But mkdc.menu has headers.
				 in_comment = false; // Closed
				 // Hack: terminate string at start
				 *start = 0; 
			} else {
				 in_comment = true;
				 *start = 0; // Ignore rest of line
			}
		}

		Cmd_TokenizeString(data, false); // false = no macro expansion here yet
		
		if (Cmd_Argc()) {
			cmd = Cmd_Argv(0);
			// Com_Printf("DEBUG: Token0='%s' in_menu='%s'\n", cmd, menu ? menu->name : "none");
			
			if (menu) {
				// INSIDE MENU BLOCK
				if (!strcmp(cmd, "end")) {
					// Finish menu
					if (menu->nitems) {
						Com_Printf("  Parsed menu '%s' with %d items.\n", menu->name, menu->nitems);
						// Link to global list (prepend)
						menu->next = ui_menus;
						ui_menus = menu;
					} else {
						// Empty menu, free it
						// Z_Free(menu); // Free logic later
					}
					menu = NULL;
				}
				else if (!strcmp(cmd, "action")) {
					Parse_Action(menu);
				}
				else if (!strcmp(cmd, "range")) {
					Parse_Range(menu);
				}
				else if (!strcmp(cmd, "toggle")) {
					Parse_Toggle(menu);
				}
				else if (!strcmp(cmd, "title")) {
					menu->title = UI_CopyString(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "background")) {
					menu->bgName = UI_CopyString(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "banner")) {
					menu->bannerName = UI_CopyString(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "plaque")) {
					menu->plaqueName = UI_CopyString(Cmd_Argv(1));
					if (Cmd_Argc() > 2) menu->logoName = UI_CopyString(Cmd_Argv(2));
				}
				else if (!strcmp(cmd, "bitmap")) {
					Parse_Bitmap(menu);
				}
				else if (!strcmp(cmd, "blank")) {
					menuCommon_t *s = UI_Mallocz(sizeof(*s));
					s->type = MTYPE_SEPARATOR;
					Menu_AddItem(menu, s);
				}
				else if (!strcmp(cmd, "style")) {
					if (Cmd_Argc() > 1 && !strcmp(Cmd_Argv(1), "--compact"))
						menu->compact = true;
				}
				else if (!strcmp(cmd, "values")) {
					if (Cmd_Argc() < 4) return true;
					menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
					s->generic.type = MTYPE_SPINCONTROL;
					s->generic.name = UI_CopyString(Cmd_Argv(1));
					s->cvar = Cvar_WeakGet(Cmd_Argv(2));
					s->numItems = Cmd_Argc() - 3;
					s->itemnames = UI_Mallocz(sizeof(char *) * s->numItems);
					for (int i = 0; i < s->numItems; i++)
						s->itemnames[i] = UI_CopyString(Cmd_Argv(i + 3));
					Menu_AddItem(menu, s);
				}
				else if (!strcmp(cmd, "field")) {
					if (Cmd_Argc() < 3) return true;
					menuField_t *f = UI_Mallocz(sizeof(*f));
					f->generic.type = MTYPE_FIELD;
					f->generic.name = UI_CopyString(Cmd_Argv(1));
					f->cvar = Cvar_WeakGet(Cmd_Argv(2));
					Menu_AddItem(menu, f);
				}
				else if (!strcmp(cmd, "space")) {
					if (Cmd_Argc() >= 3) {
						char *axis = Cmd_Argv(1);
						int val = atoi(Cmd_Argv(2));
						if (!strcmp(axis, "x")) menu->spacing.val_spacing_x = val;
						else if (!strcmp(axis, "y")) menu->spacing.item_spacing_y = val;
						else if (!strcmp(axis, "char")) menu->spacing.char_w = val;
					}
				}
				else if (!strcmp(cmd, "item_h")) {
					if (Cmd_Argc() >= 2) menu->spacing.item_h = atoi(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "bind")) {
					if (Cmd_Argc() >= 3) {
						menuKeybind_t *k = UI_Mallocz(sizeof(*k));
						k->generic.type = MTYPE_KEYBIND;
						k->generic.name = UI_CopyString(Cmd_Argv(1));
						k->cmd = UI_CopyString(UI_ArgsFrom(2));
						// Com_Printf("DEBUG: Bind '%s' to '%s'\n", k->generic.name, k->cmd);
						Menu_AddItem(menu, k);
					}
				}
				// Ignore others for now
			} 
			else {
				// GLOBAL SCOPE
				if (!strcmp(cmd, "begin")) {
					char *name = Cmd_Argv(1);
					if (*name) {
						// Check if exists (and remove/update? For now just new)
						// menu = UI_FindMenu(name); ...
						menu = UI_Mallocz(sizeof(*menu));
						menu->name = UI_CopyString(name);
						// Com_Printf("Debug: Begin menu %s\n", name);
						// menu->items allocated in AddItem
					}
				}
				else if (!strcmp(cmd, "background")) {
					uis.fallbackBgName = UI_CopyString(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "color")) {
					if (Cmd_Argc() >= 3) {
						char *type = Cmd_Argv(1);
						color_t c = UI_ParseColor(Cmd_Argv(2));
						if (!strcmp(type, "normal")) uis.color.normal = c;
						else if (!strcmp(type, "active")) uis.color.active = c;
						else if (!strcmp(type, "selection")) uis.color.selection = c;
						else if (!strcmp(type, "disabled")) uis.color.disabled = c;
					}
				}
				else if (!strcmp(cmd, "space")) {
					if (Cmd_Argc() >= 3) {
						char *axis = Cmd_Argv(1);
						int val = atoi(Cmd_Argv(2));
						if (!strcmp(axis, "x")) uis.spacing.val_spacing_x = val;
						else if (!strcmp(axis, "y")) uis.spacing.item_spacing_y = val;
						else if (!strcmp(axis, "char")) uis.spacing.char_w = val;
					}
				}
				else if (!strcmp(cmd, "item_h")) {
					if (Cmd_Argc() >= 2) uis.spacing.item_h = atoi(Cmd_Argv(1));
				}
				else if (!strcmp(cmd, "cursor")) {
					if (Cmd_Argc() >= 2) Q_strlcpy(uis.cursorText, Cmd_Argv(1), sizeof(uis.cursorText));
				}
			}
		}

		if (!p) break; // End of file
		data = p + 1; // Next line
	}
	
	FS_FreeFile(raw);
	return true;
}


void UI_LoadScript(void) {
	Parse_File(UI_DEFAULT_FILE, 0);
}
