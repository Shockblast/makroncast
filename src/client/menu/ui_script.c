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

static int ui_pend_col = -1;
static int ui_pend_row = -1;
static int ui_pend_span = 1;
static menuAlign_t ui_pend_align = MA_CENTER;
static menuAlign_t ui_pend_valign = MA_MIDDLE;
static qboolean ui_pend_set = false;
static qboolean ui_pend_wide = false;
static qboolean ui_pend_coladv = false;

static void UI_ResetGridPending(void) {
	ui_pend_col = -1;
	ui_pend_row = -1;
	ui_pend_span = 1;
	ui_pend_align = MA_CENTER;
	ui_pend_valign = MA_MIDDLE;
	ui_pend_set = false;
	ui_pend_wide = false;
	ui_pend_coladv = false;
}

/* $-sigil: marks a cvar reference in widget lines. Commands keep their $
   for runtime macro expansion, so only cvar slots go through here. */
static const char *UI_CvarName(const char *s) {
	if (s && s[0] == '$') return s + 1;
	return s;
}

static void UI_LinkMenu(menuFrameWork_t *menu) {
	if (!menu) return;
	if (menu->nitems) {
		Com_Printf("  Parsed menu '%s' with %d items.\n", menu->name, menu->nitems);
		menu->next = ui_menus;
		ui_menus = menu;
	}
	/* Empty menus are dropped (leak kept as before); the linter flags them. */
}

/* key = value settings (v2). menu == NULL means [global] scope. */
static void UI_ApplySetting(menuFrameWork_t *menu, const char *key, const char *path, int lineno) {
	int argc = Cmd_Argc();
	int *ih;
	int *isy;
	int *ivx;
	int *icw;
	if (menu) {
		ih = &menu->spacing.item_h;
		isy = &menu->spacing.item_spacing_y;
		ivx = &menu->spacing.val_spacing_x;
		icw = &menu->spacing.char_w;
	} else {
		ih = &uis.spacing.item_h;
		isy = &uis.spacing.item_spacing_y;
		ivx = &uis.spacing.val_spacing_x;
		icw = &uis.spacing.char_w;
	}
	if (!strcmp(key, "grid")) {
		int n = argc - 2;
		int k;
		if (!menu) {
			Com_Printf("  %s:%d: 'grid' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			if (n == 1) {
				menu->grid_cols = atoi(Cmd_Argv(2));
				for (k = 0; k < 8; k++) menu->grid_weight[k] = 0;
			} else {
				if (n > 8) n = 8;
				menu->grid_cols = n;
				for (k = 0; k < n; k++) {
					menu->grid_weight[k] = atoi(Cmd_Argv(2 + k));
					if (menu->grid_weight[k] < 1) menu->grid_weight[k] = 1;
				}
				for (; k < 8; k++) menu->grid_weight[k] = 0;
			}
			if (menu->grid_cols < 0) menu->grid_cols = 0;
			if (menu->grid_cols > 8) menu->grid_cols = 8;
		} else {
			Com_Printf("  %s:%d: 'grid' needs a column count\n", path, lineno);
		}
	}
	else if (!strcmp(key, "item_h")) { if (argc >= 3) *ih = atoi(Cmd_Argv(2)); }
	else if (!strcmp(key, "spacing_y")) { if (argc >= 3) *isy = atoi(Cmd_Argv(2)); }
	else if (!strcmp(key, "val_x")) { if (argc >= 3) *ivx = atoi(Cmd_Argv(2)); }
	else if (!strcmp(key, "char_w")) { if (argc >= 3) *icw = atoi(Cmd_Argv(2)); }
	else if (!strcmp(key, "margin")) {
		int *m = menu ? &menu->spacing.margin : &uis.spacing.margin;
		if (argc >= 3) *m = atoi(Cmd_Argv(2));
	}
	else if (!strcmp(key, "origin")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'origin' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			menu->origin_y = atoi(Cmd_Argv(2));
			if (menu->origin_y < 0) menu->origin_y = 0;
		}
	}
	else if (!strcmp(key, "pad_x")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'pad_x' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			menu->grid_pad_x = atoi(Cmd_Argv(2));
			if (menu->grid_pad_x < 0) menu->grid_pad_x = 0;
		}
	}
	else if (!strcmp(key, "pad_y")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'pad_y' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			menu->grid_pad_y = atoi(Cmd_Argv(2));
			if (menu->grid_pad_y < 0) menu->grid_pad_y = 0;
		}
	}
	else if (!strcmp(key, "flow")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'flow' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			menu->grid_flow = !strcmp(Cmd_Argv(2), "col") ? 1 : 0;
		}
	}
	else if (!strcmp(key, "title")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'title' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			if (menu->title) Z_Free(menu->title);
			menu->title = UI_CopyString(Cmd_Argv(2));
		}
	}
	else if (!strcmp(key, "background")) {
		if (argc >= 3) {
			if (menu) {
				if (menu->bgName) Z_Free(menu->bgName);
				menu->bgName = UI_CopyString(Cmd_Argv(2));
			} else {
				if (uis.fallbackBgName) Z_Free(uis.fallbackBgName);
				uis.fallbackBgName = UI_CopyString(Cmd_Argv(2));
			}
		}
	}
	else if (!strcmp(key, "banner")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'banner' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			if (menu->bannerName) Z_Free(menu->bannerName);
			menu->bannerName = UI_CopyString(Cmd_Argv(2));
		}
	}
	else if (!strcmp(key, "plaque")) {
		if (!menu) {
			Com_Printf("  %s:%d: 'plaque' outside a section\n", path, lineno);
		} else if (argc >= 3) {
			if (menu->plaqueName) Z_Free(menu->plaqueName);
			if (menu->logoName) Z_Free(menu->logoName);
			menu->plaqueName = UI_CopyString(Cmd_Argv(2));
			if (argc >= 4) menu->logoName = UI_CopyString(Cmd_Argv(3));
			else menu->logoName = NULL;
		}
	}
	else if (!strcmp(key, "cursor")) {
		if (menu) {
			Com_Printf("  %s:%d: 'cursor' only in [global]\n", path, lineno);
		} else if (argc >= 3) {
			Q_strlcpy(uis.cursorText, Cmd_Argv(2), sizeof(uis.cursorText));
		}
	}
	else if (!strcmp(key, "color")) {
		if (menu) {
			Com_Printf("  %s:%d: 'color' only in [global]\n", path, lineno);
		} else if (argc >= 4) {
			char *type = Cmd_Argv(2);
			color_t c = UI_ParseColor(Cmd_Argv(3));
			if (!strcmp(type, "normal")) uis.color.normal = c;
			else if (!strcmp(type, "active")) uis.color.active = c;
			else if (!strcmp(type, "selection")) uis.color.selection = c;
			else if (!strcmp(type, "disabled")) uis.color.disabled = c;
			else Com_Printf("  %s:%d: unknown color '%s'\n", path, lineno, type);
		} else {
			Com_Printf("  %s:%d: 'color' needs type + value\n", path, lineno);
		}
	}
	else {
		Com_Printf("  %s:%d: unknown setting '%s'\n", path, lineno, key);
	}
}

static qboolean ui_warned_placeholder = false;

void Menu_AddItem(menuFrameWork_t *menu, void *item);

/* Disabled stand-in for unimplemented internal widgets (_loadgame,
   _savegame, _strings). Keeps the menu visible (aesthetics) with zero
   backend dependency; cursor skips it via QMF_GRAYED|QMF_DISABLED. */
static void Parse_Models(menuFrameWork_t *menu) {
	/* models "label" <cvar> : spin over player model dirs (scanned).
	   Writes "<model>/<firstskin>" so the paired skins widget stays
	   valid. */
	char **models = NULL;
	int nmodels = 0;
	menuModelSkin_t *s = NULL;
	if (Cmd_Argc() < 3) return;

	s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_MODELS;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
	s->is_models = true;
	nmodels = UI_ScanPlayerModels(&models);
	if (nmodels > 0) {
		s->items = models;
		s->nitems = nmodels;
		Com_Printf("  models: %d found, e.g. '%s'\n", nmodels, models[0]);
	} else {
		UI_FreeNameList(models, nmodels);
		Com_Printf("  models: none found under players/\n");
	}
	s->generic.draw = ModelSkin_Draw;
	s->generic.keydown = ModelSkin_Keydown;
	Menu_AddItem(menu, s);
}

static void Parse_Skins(menuFrameWork_t *menu) {
	/* skins "label" <cvar> : spin over skins of the cvar's current
	   model. List rebuilds whenever the model changes (UI_SyncSkins). */
	menuModelSkin_t *s = NULL;
	if (Cmd_Argc() < 3) return;

	s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SKINS;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
	s->is_models = false;
	s->model[0] = 0;
	s->generic.draw = ModelSkin_Draw;
	s->generic.keydown = ModelSkin_Keydown;
	Menu_AddItem(menu, s);
}

static void Parse_Placeholder(menuFrameWork_t *menu, const char *label) {
	menuAction_t *a = UI_Mallocz(sizeof(*a));
	a->generic.type = MTYPE_ACTION;
	a->generic.name = UI_CopyString(label);
	a->generic.flags |= (QMF_GRAYED | QMF_DISABLED);
	a->cmd = NULL;
	a->generic.draw = Action_Draw;
	a->generic.keydown = Action_Keydown;
	Menu_AddItem(menu, a);
}

/* Real backends for the VMU browser (replaces placeholders). The
   script only declares rows; labels/visibility refresh on open. */
static void Parse_SaveGame(menuFrameWork_t *menu, const char *arg,
	qboolean is_save)
{
	menuSaveGame_t *s = UI_Mallocz(sizeof(*s));
	const char *p = arg;
	int n = 0;

	while (*p && (*p < '0' || *p > '9'))
	{
		p++;
	}

	while (*p >= '0' && *p <= '9')
	{
		n = n * 10 + (*p - '0');
		p++;
	}

	s->generic.type = is_save ? MTYPE_SAVEGAME : MTYPE_LOADGAME;
	Q_strlcpy(s->dirname, arg, sizeof(s->dirname));
	s->slot = n;
	s->used = false;
	Com_sprintf(s->label, sizeof(s->label), "%s", arg);
	s->generic.name = s->label;
	s->generic.draw = Action_Draw;
	s->generic.keydown = SaveGame_Keydown;
	Menu_AddItem(menu, s);
}

static void Parse_VmuCard(menuFrameWork_t *menu, const char *arg)
{
	menuCard_t *c = UI_Mallocz(sizeof(*c));
	int port = 0, unit = 1;

	if (arg && arg[0] >= 'a' && arg[0] <= 'd' &&
		arg[1] >= '1' && arg[1] <= '2' && arg[2] == 0)
	{
		port = arg[0] - 'a';
		unit = arg[1] - '0';
	}

	c->generic.type = MTYPE_VMUCARD;
	c->port = port;
	c->unit = unit;
	Com_sprintf(c->label, sizeof(c->label), "%c%d",
		'a' + port, unit);
	c->generic.name = c->label;
	c->generic.draw = Action_Draw;
	c->generic.keydown = Card_Keydown;
	Menu_AddItem(menu, c);
}

static void Parse_VmuHeader(menuFrameWork_t *menu)
{
	menuHeader_t *h = UI_Mallocz(sizeof(*h));

	h->generic.type = MTYPE_VMUHEADER;
	Com_sprintf(h->label, sizeof(h->label), "VMU");
	h->generic.name = h->label;
	h->generic.flags |= QMF_GRAYED | QMF_DISABLED;
	h->generic.draw = Action_Draw;
	h->generic.keydown = Action_Keydown;
	Menu_AddItem(menu, h);
}

void Menu_AddItem(menuFrameWork_t *menu, void *item) {
	menuCommon_t *c = (menuCommon_t *)item;
	if (!menu->items) {
		menu->items = UI_Mallocz(sizeof(void *) * MAX_MENU_ITEMS);
	}
	if (menu->nitems < MAX_MENU_ITEMS) {
		if (ui_pend_wide) {
			c->grid_col = 0;
			c->grid_row = -3;
			c->grid_span = 1;
			c->grid_newcol = ui_pend_coladv;
			c->halign = ui_pend_align;
			c->valign = ui_pend_valign;
			c->grid_explicit = true;
		} else if (ui_pend_set) {
			c->grid_col = ui_pend_col;
			c->grid_row = ui_pend_row;
			c->grid_span = ui_pend_span < 1 ? 1 : ui_pend_span;
			c->grid_newcol = ui_pend_coladv;
			c->halign = ui_pend_align;
			c->valign = ui_pend_valign;
			c->grid_explicit = true;
		} else {
			c->grid_col = -1;
			c->grid_row = -1;
			c->grid_span = 1;
			c->grid_newcol = ui_pend_coladv;
			c->halign = ui_pend_align;
			c->valign = ui_pend_valign;
			c->grid_explicit = false;
		}
		menu->items[menu->nitems++] = item;
		c->parent = menu;
	} else {
		Com_Printf("WARNING: Menu '%s' exceeded MAX_MENU_ITEMS (%d)\n", menu->name, MAX_MENU_ITEMS);
	}
	UI_ResetGridPending();
	/* Keep sticky align for the next item (cell resets span only). */
	ui_pend_align = c->halign;
	ui_pend_valign = c->valign;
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
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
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
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
	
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
	// bitmap <image> [command]; no command = decorative (not selectable)
	if (Cmd_Argc() < 2) return;

	menuBitmap_t *b = UI_Mallocz(sizeof(*b));
	b->generic.type = MTYPE_BITMAP;
	b->generic.name = UI_CopyString(Cmd_Argv(1));
	b->picName = UI_CopyString(Cmd_Argv(1));
	if (Cmd_Argc() >= 3) b->cmd = UI_CopyString(UI_ArgsFrom(2));
	else {
		b->cmd = NULL;
		b->generic.flags |= QMF_DISABLED;
	}
	b->generic.draw = Bitmap_Draw;
	b->generic.keydown = Bitmap_Keydown;

	if (b->cmd) Com_Printf("Debug: Parsing bitmap %s cmd %s\n", b->generic.name, b->cmd);
	Menu_AddItem(menu, b);
}

static void Parse_ModelPreview(menuFrameWork_t *menu) {
	// model <cvar> : spinning 3D preview (PC only; DC keeps the icon)
	if (Cmd_Argc() < 2) return;

	menuModel_t *m = UI_Mallocz(sizeof(*m));
	m->generic.type = MTYPE_MODEL;
	m->generic.name = UI_CopyString("");
	m->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(1)));
	m->generic.flags |= QMF_DISABLED;
	m->generic.draw = ModelPreview_Draw;
	Menu_AddItem(menu, m);
}

static void Parse_SpinControl(menuFrameWork_t *menu) {
	if (Cmd_Argc() < 4) return;
	menuSpinControl_t *s = UI_Mallocz(sizeof(*s));
	s->generic.type = MTYPE_SPINCONTROL;
	s->generic.name = UI_CopyString(Cmd_Argv(1));
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
	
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
		f->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(arg + 1)));
	} else {
		f->generic.name = UI_CopyString("");
		f->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(arg)));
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
	s->cvarname = UI_CopyString(UI_CvarName(Cmd_Argv(2)));
	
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
	int lineno = 1;
	menuFrameWork_t *menu = NULL;
	
	len = FS_LoadFile(path, (void **)&raw);
	if (!raw) {
		Com_Printf("Could not load menu file: %s\n", path);
		return false;
	}

	ui_warned_placeholder = false;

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
				lineno++;
				continue;
			}
		}

		if (!in_comment) {
			char *s = data;
			char quote = 0;
			/* Quote-aware // strip: the naive strstr cut breaks URLs
			   inside action strings (e.g. "+http://..."). */
			while (*s) {
				if (quote) {
					if (*s == quote) quote = 0;
				} else if (*s == '"' || *s == '\'') {
					quote = *s;
				} else if (s[0] == '/' && s[1] == '/') {
					*s = 0;
					break;
				}
				s++;
			}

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
				lineno++;
				continue;
			}

			if (ifdef_skip) {
				if (!p) break;
				data = p + 1;
				lineno++;
				continue;
			}

			/* v2 sections: [name] closes the previous menu and opens a new
			   one; [global] returns to global scope. */
			if (cmd[0] == '[') {
				size_t slen = strlen(cmd);
				if (slen < 3 || cmd[slen - 1] != ']') {
					Com_Printf("  %s:%d: malformed section '%s'\n", path, lineno, cmd);
				} else {
					char secname[64];
					size_t nlen = slen - 2;
					if (nlen >= sizeof(secname)) nlen = sizeof(secname) - 1;
					memcpy(secname, cmd + 1, nlen);
					secname[nlen] = 0;
					UI_LinkMenu(menu);
					menu = NULL;
					UI_ResetGridPending();
					if (strcmp(secname, "global")) {
						menu = UI_Mallocz(sizeof(*menu));
						menu->name = UI_CopyString(secname);
					}
				}
				if (!p) break;
				data = p + 1;
				lineno++;
				continue;
			}

			/* v2 settings: key = value (argv-conservative: only a bare "="
			   in second position counts, so quoted action scripts with ==
			   never match). */
			if (Cmd_Argc() >= 3 && !strcmp(Cmd_Argv(1), "=")) {
				UI_ApplySetting(menu, cmd, path, lineno);
				if (!p) break;
				data = p + 1;
				lineno++;
				continue;
			}
			
			if (menu) {
				// INSIDE MENU BLOCK (v2: sections, no begin/end)
				if (!strcmp(cmd, "begin") || !strcmp(cmd, "end")) {
					Com_Printf("  %s:%d: '%s' is v1 format (use [section])\n", path, lineno, cmd);
				}
				else if (!strcmp(cmd, "action")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'action' needs label + command\n", path, lineno);
					else Parse_Action(menu);
				}
				else if (!strcmp(cmd, "range")) {
					if (Cmd_Argc() < 5) Com_Printf("  %s:%d: 'range' needs label + cvar + min + max\n", path, lineno);
					else Parse_Range(menu);
				}
				else if (!strcmp(cmd, "toggle")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'toggle' needs label + cvar\n", path, lineno);
					else Parse_Toggle(menu);
				}
				else if (!strcmp(cmd, "bitmap")) {
					if (Cmd_Argc() < 2) Com_Printf("  %s:%d: 'bitmap' needs an image\n", path, lineno);
					else Parse_Bitmap(menu);
				}
				else if (!strcmp(cmd, "model")) {
					if (Cmd_Argc() < 2) Com_Printf("  %s:%d: 'model' needs a cvar\n", path, lineno);
					else Parse_ModelPreview(menu);
				}
				else if (!strcmp(cmd, "models")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'models' needs label + cvar\n", path, lineno);
					else Parse_Models(menu);
				}
				else if (!strcmp(cmd, "skins")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'skins' needs label + cvar\n", path, lineno);
					else Parse_Skins(menu);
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
					if (Cmd_Argc() < 4) Com_Printf("  %s:%d: 'values' needs label + cvar + items\n", path, lineno);
					else Parse_SpinControl(menu);
				}
				else if (!strcmp(cmd, "pairs")) {
					if (Cmd_Argc() < 5) Com_Printf("  %s:%d: 'pairs' needs label + cvar + pairs\n", path, lineno);
					else Parse_Pairs(menu);
				}
				else if (!strcmp(cmd, "field")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'field' needs label/cvar\n", path, lineno);
					else Parse_Field(menu);
				}
				else if (!strcmp(cmd, "bind")) {
					if (Cmd_Argc() < 3) Com_Printf("  %s:%d: 'bind' needs label + command\n", path, lineno);
					else Parse_Keybind(menu);
				}
				else if (!strcmp(cmd, "title") || !strcmp(cmd, "background") ||
					!strcmp(cmd, "banner") || !strcmp(cmd, "plaque") ||
					!strcmp(cmd, "space") || !strcmp(cmd, "item_h")) {
					Com_Printf("  %s:%d: '%s' is v1 format (use %s = ...)\n", path, lineno, cmd, cmd);
				}
				else if (!strcmp(cmd, "grid")) {
					Com_Printf("  %s:%d: 'grid ...' is v1 format (use grid = ...)\n", path, lineno);
				}
				else if (!strcmp(cmd, "cell")) {
					Com_Printf("  %s:%d: 'cell' removed (use row/wide)\n", path, lineno);
				}
				else if (!strcmp(cmd, "row")) {
					/* Start a new row: the next item opens a horizontal group
					   that fills left to right and wraps per grid. */
					ui_pend_col = 0;
					ui_pend_row = -2;
					ui_pend_span = 1;
					ui_pend_set = true;
				}
				else if (!strcmp(cmd, "wide")) {
					/* Next item spans the full width on its own row. */
					ui_pend_wide = true;
				}
				else if (!strcmp(cmd, "col")) {
					/* Next item starts in the next column and the flow
					   stays there (column-major); in row-major it just
					   advances one column. */
					ui_pend_coladv = true;
				}
				else if (!strcmp(cmd, "align")) {
					if (Cmd_Argc() >= 2) {
						int k = 0;
						int n = 0;
						/* Bitmask style: any combo of h + v, space- or
						   |-separated, any order. Sticky until changed. */
						for (k = 1; k < Cmd_Argc(); k++) {
							char *a = Cmd_Argv(k);
							char part[16];
							int pi = 0;
							int si = 0;
							for (si = 0; ; si++) {
								if (a[si] == '|' || a[si] == 0) {
									part[pi] = 0;
									if (!strcmp(part, "left")) ui_pend_align = MA_LEFT;
									else if (!strcmp(part, "right")) ui_pend_align = MA_RIGHT;
									else if (!strcmp(part, "center")) ui_pend_align = MA_CENTER;
									else if (!strcmp(part, "top")) ui_pend_valign = MA_TOP;
									else if (!strcmp(part, "bottom")) ui_pend_valign = MA_BOTTOM;
									else if (!strcmp(part, "middle")) ui_pend_valign = MA_MIDDLE;
									else if (part[0]) Com_Printf("  %s:%d: unknown align '%s'\n", path, lineno, part);
									pi = 0;
									n++;
									if (a[si] == 0) break;
								} else if (pi < (int)sizeof(part) - 1) {
									part[pi++] = a[si];
								}
							}
						}
						if (!n) ui_pend_align = MA_CENTER;
						/* Sticky: applies to next item via Menu_AddItem. */
					}
				}
				/* Internal widgets (not console commands/cvars by design).
				   _loadgame/_savegame/_vmucard/_vmuheader have real
				   backends; only _strings is still a placeholder. */
				else if (!strcmp(cmd, "_loadgame"))
				{
					if (Cmd_Argc() >= 2)
					{
						Parse_SaveGame(menu, Cmd_Argv(1),
							false);
					}
					else
					{
						Parse_Placeholder(menu, cmd);
					}
				}
				else if (!strcmp(cmd, "_savegame"))
				{
					if (Cmd_Argc() >= 2)
					{
						Parse_SaveGame(menu, Cmd_Argv(1),
							true);
					}
					else
					{
						Parse_Placeholder(menu, cmd);
					}
				}
				else if (!strcmp(cmd, "_vmucard"))
				{
					if (Cmd_Argc() >= 2)
					{
						Parse_VmuCard(menu, Cmd_Argv(1));
					}
					else
					{
						Parse_VmuCard(menu, "a1");
					}
				}
				else if (!strcmp(cmd, "_vmuheader"))
				{
					Parse_VmuHeader(menu);
				}
				else if (!strcmp(cmd, "_strings"))
				{
					if (!ui_warned_placeholder) {
						Com_Printf("  %s:%d: widget '%s' has no backend yet (placeholder)\n",
							path, lineno, cmd);
						ui_warned_placeholder = true;
					}
					else
					{
						Parse_Placeholder(menu, cmd);
					}
				}
				/* Legacy names: redirect to the _ convention. */
				else if (!strcmp(cmd, "loadgame") || !strcmp(cmd, "savegame") ||
					!strcmp(cmd, "strings")) {
					Com_Printf("  %s:%d: rename '%s' to '_%s'\n",
						path, lineno, cmd, cmd);
				}
				else {
					Com_Printf("  %s:%d: unknown menu command '%s'\n",
						path, lineno, cmd);
				}
			} 
			else {
				// GLOBAL SCOPE (v2: only [global] settings above)
				if (!strcmp(cmd, "begin") || !strcmp(cmd, "end")) {
					Com_Printf("  %s:%d: '%s' is v1 format (use [section])\n", path, lineno, cmd);
				}
				else if (!strcmp(cmd, "background") || !strcmp(cmd, "color") ||
					!strcmp(cmd, "space") || !strcmp(cmd, "item_h") ||
					!strcmp(cmd, "cursor")) {
					Com_Printf("  %s:%d: '%s' is v1 format (use %s = ...)\n", path, lineno, cmd, cmd);
				}
				else {
					Com_Printf("  %s:%d: unknown global command '%s'\n",
						path, lineno, cmd);
				}
			}
		}

		if (!p) break; // End of file
		data = p + 1; // Next line
		lineno++;
	}

	/* v2 has no `end`: link whatever section was left open. */
	UI_LinkMenu(menu);
	menu = NULL;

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
	case MTYPE_MODEL:
		if (((menuModel_t *)item)->cvarname)
			Z_Free((void *)((menuModel_t *)item)->cvarname);
		break;
	case MTYPE_MODELS:
	case MTYPE_SKINS:
		if (((menuModelSkin_t *)item)->cvarname)
			Z_Free((void *)((menuModelSkin_t *)item)->cvarname);
		if (((menuModelSkin_t *)item)->items)
			UI_FreeNameList(((menuModelSkin_t *)item)->items,
				((menuModelSkin_t *)item)->nitems);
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
