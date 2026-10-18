/*
 * Copyright (C) 2008 Andrey Nazarov
 * Ported to Makroncast by Shockblast 2026
 */

#include <stdlib.h>
#include <stdio.h>
#include "header/local.h"

static char *UI_ArgsFrom(int start) {
	static char buf[1024];
	buf[0] = 0;

	if (start >= Cmd_Argc()) return buf;

	for (int i = start; i < Cmd_Argc(); i++) {
		Q_strlcat(buf, Cmd_Argv(i), sizeof(buf));
		if (i < Cmd_Argc() - 1) Q_strlcat(buf, " ", sizeof(buf));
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

color_t UI_ParseColor(const char *s) {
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
	if (!menu->items) {
		menu->items = UI_Mallocz(sizeof(void *) * MAX_MENU_ITEMS);
	}
	if (menu->nitems < MAX_MENU_ITEMS) {
		menu->items[menu->nitems++] = item;
		((menuCommon_t *)item)->parent = menu;
	} else {
		Com_Printf("WARNING: Menu '%s' exceeded MAX_MENU_ITEMS (%d)\n", menu->name, MAX_MENU_ITEMS);
	}
}

// ========================================================================
// PARSERS
// ========================================================================

// Custom float parser - bypasses broken strtod/atof on SH4/newlib
static float Simple_ParseFloat(const char *str) {
	if (!str || !*str) return 0.0f;
	
	float result = 0.0f;
	float sign = 1.0f;
	int i = 0;
	
	// Skip whitespace
	while (str[i] == ' ') i++;

	// Handle sign
	if (str[i] == '-') { sign = -1.0f; i++; }
	else if (str[i] == '+') { i++; }
	
	// Integer part
	while (str[i] >= '0' && str[i] <= '9') {
		result = result * 10.0f + (str[i] - '0');
		i++;
	}
	
	// Decimal part
	if (str[i] == '.') {
		i++;
		float decimal = 0.1f;
		while (str[i] >= '0' && str[i] <= '9') {
			result += (float)(str[i] - '0') * decimal;
			decimal *= 0.1f;
			i++;
		}
	}
	
	return sign * result;
}

static int UI_SkipFlags(int start) {
    int i = start;
    const char *flagname;
    while (i < Cmd_Argc() && (flagname = Cmd_Argv(i))[0] == '-' && flagname[1] == '-') {
        i++;
        if (i < Cmd_Argc() && !strcmp(flagname, "--width"))
            i++;
    }
    return i;
}

static void Parse_Range(menuFrameWork_t *menu) {
	int argc = Cmd_Argc();
	if (argc < 4) return;

	menuSlider_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SLIDER;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(Cmd_Argv(2));
	s->generic.draw = Slider_Draw;
	s->generic.keydown = Slider_Keydown;

	// Parse using custom parser
	s->minvalue = Simple_ParseFloat(Cmd_Argv(3));
	s->maxvalue = Simple_ParseFloat(Cmd_Argv(4));
	
	if (argc > 5)
		s->step = Simple_ParseFloat(Cmd_Argv(5));
	else
		s->step = (s->maxvalue - s->minvalue) / SLIDER_RANGE;
	
	// Initialize curvalue from cvar if available
	if (s->cvarname) {
		s->curvalue = Cvar_VariableValue(s->cvarname);
		if (s->curvalue < s->minvalue) s->curvalue = s->minvalue;
		if (s->curvalue > s->maxvalue) s->curvalue = s->maxvalue;
	}

	Menu_AddItem(menu, s);
}

static void Parse_Toggle(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;

	menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_TOGGLE; // Default to toggle
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(Cmd_Argv(2));
	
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
	s->generic.draw = SpinControl_Draw;
	s->generic.keydown = SpinControl_Keydown;

	Menu_AddItem(menu, s);
}

static void Parse_Action(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;
	int arg = UI_SkipFlags(1);
	if (arg + 1 >= Cmd_Argc()) return;
	menuAction_t *a = UI_Mallocz(sizeof(*a));
	a->generic.type = MTYPE_ACTION;
	a->generic.name = UI_CopyString(Cmd_Argv(arg));
	a->cmd = UI_CopyString(UI_ArgsFrom(arg + 1));
	a->generic.draw = Action_Draw;
	a->generic.keydown = Action_Keydown;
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
	b->generic.draw = Bitmap_Draw;
	b->generic.keydown = Bitmap_Keydown;

	Com_Printf("Debug: Parsing bitmap %s cmd %s\n", b->generic.name, b->cmd);
	Menu_AddItem(menu, b);
}

static void Parse_SpinControl(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 4) return;
	menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SPINCONTROL;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(Cmd_Argv(2));
	
	int argc = Cmd_Argc();
	qboolean has_clamp = !strcmp(Cmd_Argv(argc - 1), "clamp");

	s->numItems = argc - 3;
	if (has_clamp) {
		s->numItems--;
		s->generic.flags |= QMF_CLAMP;
	}

	s->itemnames = UI_Mallocz(sizeof(char *) * s->numItems);
	for (int i = 0; i < s->numItems; i++)
		s->itemnames[i] = UI_CopyString(Cmd_Argv(i + 3));

	s->generic.draw = SpinControl_Draw;
	s->generic.keydown = SpinControl_Keydown;
	Menu_AddItem(menu, s);
}

static void Parse_Field(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;
	int arg = UI_SkipFlags(1);
	int remaining = Cmd_Argc() - arg;
	if (remaining < 1) return;
	menuField_t *f = UI_Mallocz(sizeof(*f));
	f->generic.type = MTYPE_FIELD;
	if (remaining >= 2) {
		f->generic.name = UI_CopyString(Cmd_Argv(arg));
		f->cvarname = UI_CopyString(Cmd_Argv(arg + 1));
	} else {
		f->generic.name = UI_CopyString("");
		f->cvarname = UI_CopyString(Cmd_Argv(arg));
	}
	f->generic.draw = Field_Draw;
	f->generic.keydown = Field_Keydown;
	Menu_AddItem(menu, f);
}

static void Parse_Keybind(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 3) return;
	menuKeybind_t *k = UI_Mallocz(sizeof(*k));
	k->generic.type = MTYPE_KEYBIND;
	k->generic.name = UI_CopyString(Cmd_Argv(1));
	k->cmd = UI_CopyString(UI_ArgsFrom(2));
	k->generic.draw = Keybind_Draw;
	k->generic.keydown = Keybind_Keydown;
	Menu_AddItem(menu, k);
}

static void Parse_Pairs(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 5) return;
	menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SPINCONTROL;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(Cmd_Argv(2));
	
	int argc = Cmd_Argc();
	qboolean has_clamp = !strcmp(Cmd_Argv(argc - 1), "clamp");

	s->numItems = (argc - 3);
	if (has_clamp) s->numItems--;
	s->numItems /= 2;

	s->itemnames = UI_Mallocz(sizeof(char *) * s->numItems);
	s->itemvalues = UI_Mallocz(sizeof(char *) * s->numItems);
	for (int i = 0; i < s->numItems; i++) {
		s->itemnames[i] = UI_CopyString(Cmd_Argv(i * 2 + 3));
		s->itemvalues[i] = UI_CopyString(Cmd_Argv(i * 2 + 4));
	}

	if (has_clamp) {
		s->generic.flags |= QMF_CLAMP;
	}

	s->generic.draw = SpinControl_Draw;
	s->generic.keydown = SpinControl_Keydown;
	Menu_AddItem(menu, s);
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
	int ifdef_depth = 0;
	qboolean ifdef_skip = false;
	while (*data) {
		p = strchr(data, '\n');
		if (p) *p = 0;

		if (in_comment) {
			char *end = strstr(data, "*/");
			if (end) {
				in_comment = false;
				data = end + 2;
			} else {
				if (p) data = p + 1;
				continue;
			}
		}

		if (!in_comment) {
			char *slash_slash = strstr(data, "//");
			if (slash_slash) *slash_slash = 0;

			char *slash_star = strstr(data, "/*");
			if (slash_star) {
				char *end = strstr(slash_star + 2, "*/");
				if (end) {
					*slash_star = 0;
				} else {
					in_comment = true;
					*slash_star = 0;
				}
			}
		}

		Cmd_TokenizeString(data, false);
		
		if (Cmd_Argc()) {
			cmd = Cmd_Argv(0);

			if (cmd[0] == '#') {
				if (!strcmp(cmd, "#ifdef") && Cmd_Argc() >= 2) {
					ifdef_depth++;
					cvar_t *c = Cvar_Get(Cmd_Argv(1), NULL, 0);
					if (!c) ifdef_skip = true;
				} else if (!strcmp(cmd, "#ifndef") && Cmd_Argc() >= 2) {
					ifdef_depth++;
					cvar_t *c = Cvar_Get(Cmd_Argv(1), NULL, 0);
					if (c) ifdef_skip = true;
				} else if (!strcmp(cmd, "#else")) {
					if (ifdef_depth > 0) ifdef_skip = !ifdef_skip;
				} else if (!strcmp(cmd, "#endif")) {
					if (ifdef_depth > 0) {
						ifdef_depth--;
						if (!ifdef_depth) ifdef_skip = false;
					}
				}
				if (!p) break;
				data = p + 1;
				continue;
			}

			if (ifdef_skip) {
				if (!p) break;
				data = p + 1;
				continue;
			}
			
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
				else if (!strcmp(cmd, "separator")) {
					if (Cmd_Argc() >= 2) {
						menuSeparator_t *s = UI_Mallocz(sizeof(*s));
						s->generic.type = MTYPE_SEPARATOR;
						s->generic.name = UI_CopyString(Cmd_Argv(1));
						s->generic.draw = Separator_Draw;
						Menu_AddItem(menu, &s->generic);
					}
				}
				else if (!strcmp(cmd, "style")) {
					if (Cmd_Argc() > 1 && !strcmp(Cmd_Argv(1), "--compact"))
						menu->compact = true;
				}
				else if (!strcmp(cmd, "values")) {
					Parse_SpinControl(menu);
				}
				else if (!strcmp(cmd, "pairs")) {
					Parse_Pairs(menu);
				}
				else if (!strcmp(cmd, "field")) {
					Parse_Field(menu);
				}
				else if (!strcmp(cmd, "bind")) {
					Parse_Keybind(menu);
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


static void UI_FreeItem(menuCommon_t *item) {
	if (!item) return;

	/* Strings owned by every item (all heap copies via UI_CopyString). */
	if (item->name) Z_Free(item->name);
	if (item->status) Z_Free(item->status);

	switch (item->type) {
	case MTYPE_SLIDER:
		if (((menuSlider_t *)item)->cvarname)
			Z_Free((void *)((menuSlider_t *)item)->cvarname);
		break;
	case MTYPE_SPINCONTROL:
	case MTYPE_PAIRS:
	case MTYPE_VALUES:
	case MTYPE_EPISODE:
	case MTYPE_UNIT:
		{
			menuSpinControl_t *s = (menuSpinControl_t *)item;
			if (s->cvarname) Z_Free((void *)s->cvarname);
			if (s->itemnames) {
				for (int i = 0; i < s->numItems; i++)
					if (s->itemnames[i]) Z_Free(s->itemnames[i]);
				Z_Free(s->itemnames);
			}
			/* Parse_SpinControl leaves itemvalues NULL; Parse_Pairs fills it. */
			if (s->itemvalues) {
				for (int i = 0; i < s->numItems; i++)
					if (s->itemvalues[i]) Z_Free(s->itemvalues[i]);
				Z_Free(s->itemvalues);
			}
		}
		break;
	case MTYPE_ACTION:
		if (((menuAction_t *)item)->cmd)
			Z_Free(((menuAction_t *)item)->cmd);
		break;
	case MTYPE_BITMAP:
		if (((menuBitmap_t *)item)->picName)
			Z_Free(((menuBitmap_t *)item)->picName);
		if (((menuBitmap_t *)item)->cmd)
			Z_Free(((menuBitmap_t *)item)->cmd);
		break;
	case MTYPE_FIELD:
		if (((menuField_t *)item)->cvarname)
			Z_Free((void *)((menuField_t *)item)->cvarname);
		break;
	case MTYPE_KEYBIND:
		if (((menuKeybind_t *)item)->cmd)
			Z_Free(((menuKeybind_t *)item)->cmd);
		break;
	default:
		break;
	}

	Z_Free(item);
}


void UI_ClearMenus(void) {
	menuFrameWork_t *m = ui_menus;
	while (m) {
		menuFrameWork_t *next = m->next;

		if (m->items) {
			for (int i = 0; i < m->nitems; i++)
				UI_FreeItem((menuCommon_t *)m->items[i]);
			Z_Free(m->items);
		}

		if (m->name) Z_Free(m->name);
		if (m->title) Z_Free(m->title);
		if (m->status) Z_Free(m->status);
		if (m->bgName) Z_Free(m->bgName);
		if (m->bannerName) Z_Free(m->bannerName);
		if (m->plaqueName) Z_Free(m->plaqueName);
		if (m->logoName) Z_Free(m->logoName);

		Z_Free(m);
		m = next;
	}
	ui_menus = NULL;

	/* Global fallback is re-parsed from the next script; drop the old copy
	   so switching menus never leaks it. Other uis fields are overwritten
	   scalars (colors, spacing) and need no handling. */
	if (uis.fallbackBgName) {
		Z_Free(uis.fallbackBgName);
		uis.fallbackBgName = NULL;
	}
}

qboolean UI_LoadMenuFile(const char *path) {
	char *probe;

	if (!path || !*path) {
		Com_Printf("UI_LoadMenuFile: empty path\n");
		return false;
	}

	/* Probe BEFORE clearing: a missing file keeps the current menu alive. */
	if (!FS_LoadFile(path, (void **)&probe) || !probe) {
		Com_Printf("UI_LoadMenuFile: not found: %s\n", path);
		return false;
	}
	FS_FreeFile(probe);

	/* Exclusive switch: close any open menu first so no pushed menu
	   dangles over the freed list, then drop the whole set and parse. */
	UI_ForceMenuOff();
	UI_ClearMenus();
	return Parse_File(path, 0);
}

void UI_Menu_Load_f(void) {
	if (Cmd_Argc() < 2) {
		Com_Printf("Usage: menu_load <file>\n");
		return;
	}
	if (UI_LoadMenuFile(Cmd_Argv(1))) {
		/* Seamless switch: reopen main so a menu action
		   like action "DEV mode" "menu_load mkdc_dev.menu"
		   keeps the user inside the new menu instead of
		   dropping to the game (depth 0). */
		menuFrameWork_t *m = UI_FindMenu("main");
		if (m) {
			UI_PushMenu(m);
		} else {
			Com_Printf("UI_Menu_Load_f: '%s' loaded but 'main' not found\n", Cmd_Argv(1));
		}
	}
}

void UI_LoadScript(void) {
	/* Boot path: unchanged behavior (no forcemenuoff at init). */
	UI_ClearMenus();
	Parse_File(UI_DEFAULT_FILE, 0);
}
