#include <stdlib.h>
#include "header/local.h"
#include "../header/screen.h"
#include "../../common/header/metrics.h"


uiStatic_t uis;
menuFrameWork_t *ui_menus = NULL; // Linked list head

static int UI_CellCenterX(menuCommon_t *item);
static int UI_LabelX(menuCommon_t *item, int len, int cw, float scale);
static void UI_BitmapBox(menuCommon_t *item, int *bx, int *by, int *bw, int *bh);
extern void R_SetGL2D(void);

/* True when the whole string is a decimal number (optional sign/dot). */
static qboolean UI_IsNumeric(const char *s) {
	int i = 0;
	qboolean dot = false;
	if (!s || !*s) return false;
	if (s[0] == '-' || s[0] == '+') i = 1;
	if (!s[i]) return false;
	for (; s[i]; i++) {
		if (s[i] == '.') {
			if (dot) return false;
			dot = true;
		} else if (s[i] < '0' || s[i] > '9') {
			return false;
		}
	}
	return true;
}

/* Bitmap pic with $cvar indirection: "/players/<skin>_i" live preview.
   The leading slash keeps R_FindPic from prepending "pics/".
   Returns b->picName unchanged when it isn't a reference. */
static const char *UI_BitmapPic(menuBitmap_t *b) {
	static char resolved[128];
	const char *skin = NULL;
	if (!b || !b->picName || b->picName[0] != '$') return b ? b->picName : NULL;
	skin = Cvar_VariableString(b->picName + 1);
	if (!skin || !*skin) return b->picName;
	Com_sprintf(resolved, sizeof(resolved), "/players/%s_i", skin);
	return resolved;
}

#define MAX_MENU_STACK 8
static menuFrameWork_t *menu_stack[MAX_MENU_STACK];
static int menu_depth = 0;

// ========================================================================
// STACK MANAGEMENT
// ========================================================================

void UI_PushMenu(menuFrameWork_t *menu) {
	int i;
	menuCommon_t *item;
	menuSlider_t *s;
	if (!menu) return;

	if (menu_depth >= MAX_MENU_STACK) return;

	/* VMU browser: refresh dynamic labels/cards on open so used
	   slots, free space and required blocks are current. */
	if (menu->name && (!strcmp(menu->name, "loadgame") ||
		!strcmp(menu->name, "savegame")))
	{
		UI_VMURefreshMenu(menu);
	}

	// If opening first menu, switch key dest
	if (menu_depth == 0) {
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
	for (i = 0; i < menu->nitems; i++) {
		if (UI_IsItemSelectable((menuCommon_t *)menu->items[i])) {
			menu->cursor = i;
			break;
		}
	}

	// Initialize slider curvalues from their cvars (Q2Pro: Slider_Push pattern)
	// and field buffers (editable text needs the current value + cursor).
	for (i = 0; i < menu->nitems; i++) {
		item = (menuCommon_t *)menu->items[i];
		if (item->type == MTYPE_SLIDER) {
			s = (menuSlider_t *)item;
			if (s->cvarname) {
				s->curvalue = Cvar_VariableValue(s->cvarname);
				// Clamp to valid range
				if (s->curvalue < s->minvalue) s->curvalue = s->minvalue;
				if (s->curvalue > s->maxvalue) s->curvalue = s->maxvalue;
			}
		} else if (item->type == MTYPE_FIELD) {
			menuField_t *f = (menuField_t *)item;
			const char *v = f->cvarname ? Cvar_VariableString(f->cvarname) : "";
			Q_strlcpy(f->buffer, v, sizeof(f->buffer));
			f->cursor = strlen(f->buffer);
			f->scroll = 0;
		}
	}

	menu->scroll = 0;
	menu_stack[menu_depth++] = menu;
}

void UI_PopMenu(void) {
	if (menu_depth > 0) {
		menu_depth--;
	}
	
	if (menu_depth == 0) {
		cls.key_dest = key_game;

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
		R_DrawCharScaled(x + (i * char_w * scale), y, s[i], scale);
	}
}

// ========================================================================
// WIDGET DRAWING
// ========================================================================

void Separator_Draw(menuCommon_t *item) {
    if (!item->name) return;
    float scale = SCR_GetMenuScale();
    int cw = item->parent->spacing.char_w ? item->parent->spacing.char_w : uis.spacing.char_w;
    int len = strlen(item->name);
    Draw_String(UI_LabelX(item, len, cw, scale), item->y, item->name, cw);
}

void Action_Draw(menuCommon_t *item) {
	menuAction_t *a = (menuAction_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = a->generic.parent->spacing.char_w ? a->generic.parent->spacing.char_w : uis.spacing.char_w;
	int len = strlen(a->generic.name);
	Draw_String(UI_LabelX(item, len, cw, scale), a->generic.y, a->generic.name, cw);
}

void Slider_Draw(menuCommon_t *item) {
	menuSlider_t *s = (menuSlider_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = s->generic.parent->spacing.val_spacing_x ? s->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = UI_CellCenterX(item);
	int len = strlen(s->generic.name);

	Draw_String(UI_LabelX(item, len, cw, scale), s->generic.y, s->generic.name, cw);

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
	int center_x = UI_CellCenterX(item);
	int len = strlen(s->generic.name);
	float v = s->cvarname ? Cvar_VariableValue(s->cvarname) : 0;
	int cur_idx = -1;
	int i = 0;
	const char *cur = "";

	Draw_String(UI_LabelX(item, len, cw, scale), s->generic.y, s->generic.name, cw);

	// For Pairs, find the index that matches the current value.
	// String lists (e.g. model/skin pairs) match by name instead.
	if (s->itemvalues && s->numItems > 0 && !UI_IsNumeric(s->itemvalues[0])) {
		cur = s->cvarname ? Cvar_VariableString(s->cvarname) : "";
		for (i = 0; i < s->numItems; i++) {
			if (!strcmp(s->itemvalues[i], cur)) {
				cur_idx = i;
				break;
			}
		}
		if (cur_idx < 0) cur_idx = 0;
	} else if (s->itemvalues) {
		for (i = 0; i < s->numItems; i++) {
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
	int center_x = UI_CellCenterX(item);
	int len = strlen(f->generic.name);
	int vx = 0;
	int start = 0;
	int vlen = 0;
	char vis[32];
	qboolean focused = false;

	Draw_String(UI_LabelX(item, len, cw, scale), f->generic.y, f->generic.name, cw);

	vx = (int)(center_x + (isx * scale));
	if (f->cursor > 24) start = f->cursor - 24;
	vlen = strlen(f->buffer + start);
	if (vlen > 25) vlen = 25;
	memcpy(vis, f->buffer + start, vlen);
	vis[vlen] = 0;
	Draw_String(vx, f->generic.y, vis, cw);

	if (f->generic.parent &&
		f->generic.parent->items[f->generic.parent->cursor] == item &&
		((uis.realtime / 250) % 2) == 0) {
		focused = true;
	}
	if (focused) {
		char cur[2];
		cur[0] = '_';
		cur[1] = 0;
		Draw_String(vx + (f->cursor - start) * cw * scale, f->generic.y, cur, cw);
	}
}

void Bitmap_Draw(menuCommon_t *item) {
	menuBitmap_t *b = (menuBitmap_t *)item;
	float scale = SCR_GetMenuScale();
	int bx = 0;
	int by = 0;
	int bw = 0;
	int bh = 0;

	if (!b->picName) return;
	UI_BitmapBox(item, &bx, &by, &bw, &bh);
	if (bw > 0) {
		R_DrawPicScaled(bx, by, UI_BitmapPic(b), scale);
	} else {
		int cw = b->generic.parent->spacing.char_w ? b->generic.parent->spacing.char_w : uis.spacing.char_w;
		int center_x = UI_CellCenterX(item);
		Draw_String(center_x, b->generic.y, b->picName, cw);
	}
}

/* List basenames matching subdir/pattern across every FS search path
   (FS_ListFiles alone is CWD-relative via raw opendir; the game may run
   from anywhere). Duplicates across paths are merged. */
static int UI_ScanDir(const char *subdir, const char *pattern, char ***out) {
	const char *dir = NULL;
	char find[MAX_OSPATH];
	char **found = NULL;
	int nfound = 0;
	char **names = NULL;
	int n = 0;
	int cap = 0;
	int i = 0;
	int k = 0;
	*out = NULL;
	for (dir = FS_NextPath(NULL); dir; dir = FS_NextPath(dir)) {
		Com_sprintf(find, sizeof(find), "%s/%s/%s", dir, subdir, pattern);
		found = FS_ListFiles(find, &nfound, 0, 0);
		if (!found) continue;
		for (i = 0; found[i]; i++) {
			char *base = strrchr(found[i], '/');
			base = base ? base + 1 : found[i];
			if (!*base) continue;
			for (k = 0; k < n; k++)
				if (!strcmp(names[k], base)) break;
			if (k < n) continue;
			if (n >= cap) {
				cap = cap ? cap * 2 : 8;
				names = names ? Z_Realloc(names, cap * sizeof(*names)) :
					Z_TagMalloc(cap * sizeof(*names), TAG_UI);
			}
			if (!names) break;
			names[n++] = UI_CopyString(base);
		}
		FS_FreeList(found, nfound);
	}
	*out = names;
	return n;
}
static void UI_ModelPaths(const char *cvar, char *mdl, size_t mdln, char *skn, size_t sknn, char *wpn, size_t wpnn) {
	const char *skin = cvar ? Cvar_VariableString(cvar) : "";
	char mdlname[64];
	char skinname[64];
	char *slash = NULL;
	if (!skin || !*skin) skin = "male/grunt";
	Q_strlcpy(mdlname, skin, sizeof(mdlname));
	Q_strlcpy(skinname, "grunt", sizeof(skinname));
	slash = strchr(mdlname, '/');
	if (slash) {
		*slash = 0;
		Q_strlcpy(skinname, slash + 1, sizeof(skinname));
		if (!mdlname[0]) Q_strlcpy(mdlname, "male", sizeof(mdlname));
		if (!skinname[0]) Q_strlcpy(skinname, "grunt", sizeof(skinname));
	} else {
		Q_strlcpy(mdlname, "male", sizeof(mdlname));
	}
	Com_sprintf(mdl, mdln, "players/%s/tris.md2", mdlname);
	Com_sprintf(skn, sknn, "players/%s/%s.pcx", mdlname, skinname);
	if (wpn && wpnn) Com_sprintf(wpn, wpnn, "players/%s/weapon.md2", mdlname);
}

static int UI_NameCmp(const void *pa, const void *pb) {
	const char *a = *(const char * const *)pa;
	const char *b = *(const char * const *)pb;
	/* male, female first (q2repro order), then alphabetical. */
	if (!Q_stricmp(a, "male")) return -1;
	if (!Q_stricmp(b, "male")) return 1;
	if (!Q_stricmp(a, "female")) return -1;
	if (!Q_stricmp(b, "female")) return 1;
	return Q_stricmp(a, b);
}

void UI_FreeNameList(char **list, int n) {
	int i = 0;
	if (!list) return;
	for (i = 0; i < n; i++)
		if (list[i]) Z_Free(list[i]);
	Z_Free(list);
}

/* Player model dirs under players/ with a tris model and >= 1 iconned
   skin. Icons (<skin>_i.<ext>) define the skin set, like q2repro. */
int UI_ScanPlayerModels(char ***out) {
	char **found = NULL;
	int nfound = 0;
	char **models = NULL;
	int nmodels = 0;
	int cap = 0;
	int i = 0;
	*out = NULL;
	nfound = UI_ScanDir("players", "*", &found);
	for (i = 0; i < nfound && found[i]; i++) {
		char probe[MAX_QPATH];
		Com_sprintf(probe, sizeof(probe), "players/%s/tris.md2", found[i]);
		if (!FS_FileExists(probe)) {
			Com_sprintf(probe, sizeof(probe), "players/%s/tris.mcmd2", found[i]);
			if (!FS_FileExists(probe)) continue;
		}
		if (nmodels >= cap) {
			cap = cap ? cap * 2 : 8;
			models = models ? Z_Realloc(models, cap * sizeof(*models)) :
				Z_TagMalloc(cap * sizeof(*models), TAG_UI);
		}
		if (!models) break;
		models[nmodels++] = UI_CopyString(found[i]);
	}
	UI_FreeNameList(found, nfound);
	if (nmodels > 1) qsort(models, nmodels, sizeof(*models), UI_NameCmp);
	*out = models;
	return nmodels;
}

/* Skin names of one model: files <skin>_i.<ext> with an existing body.
   Cooked and source extensions both count. */
int UI_ScanModelSkins(const char *model, char ***out) {
	static const char *exts[] = { "pcx", "dds", "pvr", "tga", NULL };
	char subdir[MAX_QPATH];
	char **found = NULL;
	int nfound = 0;
	char **skins = NULL;
	int nskins = 0;
	int cap = 0;
	int i = 0;
	*out = NULL;
	if (!model || !*model) return 0;
	Com_sprintf(subdir, sizeof(subdir), "players/%s", model);
	nfound = UI_ScanDir(subdir, "*_i.*", &found);
	for (i = 0; i < nfound && found[i]; i++) {
		char *us = NULL;
		char name[64];
		int e = 0;
		us = strstr(found[i], "_i.");
		if (!us || us == found[i]) continue;
		if ((size_t)(us - found[i]) >= sizeof(name)) continue;
		memcpy(name, found[i], us - found[i]);
		name[us - found[i]] = 0;
		for (e = 0; e < nskins; e++)
			if (!strcmp(skins[e], name)) break;
		if (e < nskins) continue;
		for (e = 0; exts[e]; e++) {
			char probe[MAX_QPATH];
			Com_sprintf(probe, sizeof(probe), "players/%s/%s.%s", model, name, exts[e]);
			if (FS_FileExists(probe)) break;
		}
		if (!exts[e]) continue;
		if (nskins >= cap) {
			cap = cap ? cap * 2 : 8;
			skins = skins ? Z_Realloc(skins, cap * sizeof(*skins)) :
				Z_TagMalloc(cap * sizeof(*skins), TAG_UI);
		}
		if (!skins) break;
		skins[nskins++] = UI_CopyString(name);
	}
	UI_FreeNameList(found, nfound);
	if (nskins > 1) qsort(skins, nskins, sizeof(*skins), UI_NameCmp);
	*out = skins;
	return nskins;
}

void ModelPreview_Draw(menuCommon_t *item) {
#ifdef PLATFORM_PC
	menuModel_t *m = (menuModel_t *)item;
	float scale = SCR_GetMenuScale();
	char mdlpath[128];
	char skinpath[128];
	char wpnpath[128];
	refdef_t refdef;
	entity_t entities[2];
	int curTime = 0;
	int bw = 0;
	int bh = 0;
	int bx = 0;
	int by = 0;
	int i = 0;
	static cvar_t *preview_start = NULL;
	static cvar_t *preview_end = NULL;
	int startFrame = 84;
	int endFrame = 94;

	/* Fixed 144x168 preview box centered in the item cell. */
	bw = (int)(144 * scale);
	bh = (int)(168 * scale);
	if (item->width > 0) bx = item->x + (item->width - bw) / 2;
	else bx = (viddef.width - bw) / 2;
	by = item->y;

	UI_ModelPaths(m->cvarname, mdlpath, sizeof(mdlpath), skinpath, sizeof(skinpath), wpnpath, sizeof(wpnpath));

	if (!preview_start) preview_start = Cvar_Get("cl_model_preview_start", "84", CVAR_ARCHIVE);
	if (!preview_end) preview_end = Cvar_Get("cl_model_preview_end", "94", CVAR_ARCHIVE);
	if (preview_start) startFrame = (int)preview_start->value;
	if (preview_end) endFrame = (int)preview_end->value;

	memset(&refdef, 0, sizeof(refdef));
	refdef.x = bx;
	refdef.y = by;
	refdef.width = bw;
	refdef.height = bh;
	refdef.fov_x = 40;
	refdef.fov_y = 40.0f * (float)bh / (float)bw;
	refdef.time = (float)uis.realtime * 0.001f;

	memset(&entities, 0, sizeof(entities));

	entities[0].model = R_RegisterModel(mdlpath);
	entities[0].skin = R_RegisterSkin(skinpath);
	if (!entities[0].model || !entities[0].skin) {
		/* Fall back to male/grunt like the client does. */
		entities[0].model = R_RegisterModel("players/male/tris.md2");
		entities[0].skin = R_RegisterSkin("players/male/grunt.pcx");
	}
	if (!entities[0].model) return;

	entities[1].model = R_RegisterModel(wpnpath);

	curTime = (int)(uis.realtime % 3000);
	for (i = 0; i < 2; i++) {
		entities[i].flags = RF_FULLBRIGHT;
		entities[i].origin[0] = 80;
		entities[i].origin[1] = 0;
		entities[i].origin[2] = 0;
		entities[i].oldorigin[0] = 80;
		entities[i].oldorigin[1] = 0;
		entities[i].oldorigin[2] = 0;
		entities[i].frame = 0;
		entities[i].oldframe = 0;
		entities[i].backlerp = 0.0f;
		/* One full turn per 3 s. */
		entities[i].angles[1] = (float)curTime * (360.0f / 3000.0f);
	}

	if (startFrame >= 0 && endFrame > startFrame) {
		int fr = (curTime / 100) % (endFrame - startFrame) + startFrame;
		entities[0].frame = fr;
		entities[1].frame = fr;
	}

	refdef.areabits = NULL;
	refdef.num_entities = entities[1].model ? 2 : 1;
	refdef.entities = entities;
	refdef.lightstyles = NULL;
	refdef.rdflags = RDF_NOWORLDMODEL;
	R_RenderFrame(&refdef);
	/* Nested render leaves the viewport at the preview box with a
	   perspective projection: restore 2D mode for the widgets below,
	   mirroring roq_dc.c. */
	R_SetGL2D();
#else
	(void)item;
#endif
}

void Keybind_Draw(menuCommon_t *item) {
	menuKeybind_t *k = (menuKeybind_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = k->generic.parent->spacing.char_w ? k->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = k->generic.parent->spacing.val_spacing_x ? k->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = UI_CellCenterX(item);
	int len = strlen(k->generic.name);
	char keyName[128];

	Draw_String(UI_LabelX(item, len, cw, scale), k->generic.y, k->generic.name, cw);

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

/* Split "model/skin" into parts (male/grunt fallback). */
static void UI_SplitModelSkin(const char *cvar, char *mdl, size_t mdln, char *skn, size_t sknn) {
	const char *cur = cvar ? Cvar_VariableString(cvar) : "";
	char *slash = NULL;
	if (!cur || !*cur) cur = "male/grunt";
	Q_strlcpy(mdl, cur, mdln);
	slash = strchr(mdl, '/');
	if (slash) {
		*slash = 0;
		Q_strlcpy(skn, slash + 1, sknn);
	} else {
		Q_strlcpy(mdl, "male", mdln);
		Q_strlcpy(skn, cur, sknn);
	}
	if (!mdl[0]) Q_strlcpy(mdl, "male", mdln);
	if (!skn[0]) Q_strlcpy(skn, "grunt", sknn);
}

/* Keep a skins widget in sync with the model part of its cvar. */
static void UI_SyncSkins(menuModelSkin_t *s) {
	char mdl[64];
	char skn[64];
	char **skins = NULL;
	int nskins = 0;
	int i = 0;
	UI_SplitModelSkin(s->cvarname, mdl, sizeof(mdl), skn, sizeof(skn));
	if (!strcmp(mdl, s->model) && s->items) return;
	nskins = UI_ScanModelSkins(mdl, &skins);
	if (nskins <= 0) {
		UI_FreeNameList(skins, nskins);
		return;
	}
	UI_FreeNameList(s->items, s->nitems);
	s->items = skins;
	s->nitems = nskins;
	Q_strlcpy(s->model, mdl, sizeof(s->model));
	s->cur = 0;
	for (i = 0; i < s->nitems; i++) {
		if (!Q_stricmp(s->items[i], skn)) {
			s->cur = i;
			break;
		}
	}
}

/* Current index of a models/skins widget (resyncs skins first). */
static int UI_ModelSkinCur(menuModelSkin_t *s) {
	char mdl[64];
	char skn[64];
	int i = 0;
	if (!s) return -1;
	if (!s->is_models) UI_SyncSkins(s);
	if (!s->items || s->nitems <= 0) return -1;
	UI_SplitModelSkin(s->cvarname, mdl, sizeof(mdl), skn, sizeof(skn));
	if (s->is_models) {
		for (i = 0; i < s->nitems; i++)
			if (!Q_stricmp(s->items[i], mdl)) return i;
		return 0;
	}
	for (i = 0; i < s->nitems; i++)
		if (!Q_stricmp(s->items[i], skn)) return i;
	return 0;
}

void ModelSkin_Draw(menuCommon_t *item) {
	menuModelSkin_t *s = (menuModelSkin_t *)item;
	float scale = SCR_GetMenuScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int isx = s->generic.parent->spacing.val_spacing_x ? s->generic.parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	int center_x = UI_CellCenterX(item);
	int len = strlen(s->generic.name);
	int cur_idx = UI_ModelSkinCur(s);

	Draw_String(UI_LabelX(item, len, cw, scale), s->generic.y, s->generic.name, cw);

	if (s->items && cur_idx >= 0 && cur_idx < s->nitems) {
		Draw_String(center_x + (isx * scale), s->generic.y, s->items[cur_idx], cw);
	} else if (s->nitems > 0) {
		Draw_String(center_x + (isx * scale), s->generic.y, "???", cw);
	} else {
		Draw_String(center_x + (isx * scale), s->generic.y, "none", cw);
	}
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

menuSound_t ModelSkin_Keydown(menuCommon_t *item, int key) {
	menuModelSkin_t *s = (menuModelSkin_t *)item;
	qboolean go_left = false;
	int cur_idx = -1;
	char mdl[64];
	char skn[64];
	char combined[MAX_QPATH];
	char **skins = NULL;
	int nskins = 0;
	if (!IsConfirmKey(key) && !IsLRKey(key)) return QMS_NOTHANDLED;
	if (!s->cvarname || s->nitems <= 0 || !s->items) return QMS_NOTHANDLED;
	go_left = (key == K_LEFTARROW || key == K_DPAD_LEFT);
	cur_idx = UI_ModelSkinCur(s);
	if (cur_idx < 0) cur_idx = 0;
	if (go_left) {
		cur_idx--;
		if (cur_idx < 0) cur_idx = s->nitems - 1;
	} else {
		cur_idx++;
		if (cur_idx >= s->nitems) cur_idx = 0;
	}
	s->cur = cur_idx;
	if (s->is_models) {
		/* Point the skin at the new model's first skin. */
		nskins = UI_ScanModelSkins(s->items[cur_idx], &skins);
		if (nskins > 0 && skins && skins[0]) {
			Com_sprintf(combined, sizeof(combined), "%s/%s", s->items[cur_idx], skins[0]);
			Cvar_Set(s->cvarname, combined);
		}
		UI_FreeNameList(skins, nskins);
	} else {
		UI_SplitModelSkin(s->cvarname, mdl, sizeof(mdl), skn, sizeof(skn));
		Com_sprintf(combined, sizeof(combined), "%s/%s", mdl, s->items[cur_idx]);
		Cvar_Set(s->cvarname, combined);
	}
	return QMS_BEEP;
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
	float v = 0.0f;
	qboolean go_left = false;
	int cur_idx = -1;
	int i = 0;
	const char *cur = "";
	if (IsConfirmKey(key) || IsLRKey(key)) {
		if (s->cvarname) {
			v = Cvar_VariableValue(s->cvarname);
			if (item->type == MTYPE_BITFIELD) {
				if ((int)v & s->mask) Cvar_SetValue(s->cvarname, (float)((int)v & ~s->mask));
				else Cvar_SetValue(s->cvarname, (float)((int)v | s->mask));
			} else {
				go_left = (key == K_LEFTARROW || key == K_DPAD_LEFT);
				if (s->numItems > 0) {
					// v is already Cvar_VariableValue

					// Find current index (string lists match by name)
					if (s->itemvalues && s->numItems > 0 && !UI_IsNumeric(s->itemvalues[0])) {
						cur = Cvar_VariableString(s->cvarname);
						for (i = 0; i < s->numItems; i++) {
							if (!strcmp(s->itemvalues[i], cur)) {
								cur_idx = i;
								break;
							}
						}
						if (cur_idx < 0) cur_idx = 0;
					} else if (s->itemvalues) {
						for (i = 0; i < s->numItems; i++) {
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
					
					// Update cvar (string lists set text, numeric set value)
					if (s->itemvalues && cur_idx >= 0 && cur_idx < s->numItems &&
						!UI_IsNumeric(s->itemvalues[0])) {
						Cvar_Set(s->cvarname, s->itemvalues[cur_idx]);
					} else if (s->itemvalues && cur_idx >= 0 && cur_idx < s->numItems) {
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
	menuField_t *f = (menuField_t *)item;
	int len = 0;
	if (!f) return QMS_NOTHANDLED;
	len = strlen(f->buffer);
	if (key == K_BACKSPACE || key == K_DEL) {
		if (f->cursor > 0 && f->cursor <= len) {
			memmove(f->buffer + f->cursor - 1, f->buffer + f->cursor, len - f->cursor + 1);
			f->cursor--;
			if (f->cvarname) Cvar_Set(f->cvarname, f->buffer);
			return QMS_BEEP;
		}
		return QMS_NOTHANDLED;
	}
	if (key == K_LEFTARROW || key == K_KP_LEFTARROW || key == K_DPAD_LEFT) {
		if (f->cursor > 0) {
			f->cursor--;
			return QMS_BEEP;
		}
		return QMS_NOTHANDLED;
	}
	if (key == K_RIGHTARROW || key == K_KP_RIGHTARROW || key == K_DPAD_RIGHT) {
		if (f->cursor < len) {
			f->cursor++;
			return QMS_BEEP;
		}
		return QMS_NOTHANDLED;
	}
	if (key >= 32 && key < 127) {
		if (len >= (int)sizeof(f->buffer) - 1) return QMS_NOTHANDLED;
		if (len >= 60) return QMS_NOTHANDLED;
		memmove(f->buffer + f->cursor + 1, f->buffer + f->cursor, len - f->cursor + 1);
		f->buffer[f->cursor] = (char)key;
		f->cursor++;
		if (f->cvarname) Cvar_Set(f->cvarname, f->buffer);
		return QMS_BEEP;
	}
	return QMS_NOTHANDLED;
}

menuSound_t Bitmap_Keydown(menuCommon_t *item, int key) {
	menuBitmap_t *b = (menuBitmap_t *)item;
	if (IsConfirmKey(key)) {
		if (b->cmd) {
			Cbuf_AddText(b->cmd);
			Cbuf_AddText("\n");
		}
		return QMS_IN;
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

static int UI_FindPaletteColor(uint8_t r, uint8_t g, uint8_t b)
{
	extern uint32_t *pal_base;

	if (!pal_base)
		return 0;

	int best_idx = 0;
	int best_dist = 999999999;

	for (int i = 0; i < 255; i++)
	{
		uint32_t v = LittleLong(pal_base[i]);
		int pr = (v >> 0) & 0xFF;
		int pg = (v >> 8) & 0xFF;
		int pb = (v >> 16) & 0xFF;
		int dr = (int)r - pr;
		int dg = (int)g - pg;
		int db = (int)b - pb;
		int dist = dr * dr + dg * dg + db * db;

		if (dist < best_dist)
		{
			best_dist = dist;
			best_idx = i;
		}
	}

	return best_idx;
}

void UI_DrawBackground(void) {
	if (menu_depth <= 0) return;

	extern float SCR_GetConsoleHeight(void);
	if (cls.key_dest == key_console || SCR_GetConsoleHeight() > 0 || cls.state == ca_connecting) return;

	menuFrameWork_t *menu = menu_stack[menu_depth - 1];
	char *bg = menu->bgName ? menu->bgName : uis.fallbackBgName;

	if (!bg || !strcmp(bg, "black")) {
		if (!bg)
			R_DrawFadeScreen();
		else
			R_DrawFill(0, 0, viddef.width, viddef.height, 0);
		return;
	}

	if (!strcmp(bg, "dither")) {
		/* No gameplay underneath (main menu, disconnected), RoQ movie
		   playing, or .cin cinematic active: opaque black instead of
		   the stipple. The DC RoQ player sets ca_active without ever
		   touching cl.cinematictime, so it needs its own check. */
		if (cls.state != ca_active || cl.cinematictime > 0 ||
			SCR_RoqPlaying())
		{
			R_DrawFill(0, 0, viddef.width, viddef.height, 0);
		}
		else
		{
			R_DrawDitherScreen();
		}
		return;
	}

	if (bg[0] == '#') {
		color_t c = UI_ParseColor(bg);
		int idx = UI_FindPaletteColor(c.r, c.g, c.b);
		R_DrawFill(0, 0, viddef.width, viddef.height, idx);
		return;
	}

	if (strchr(bg, '/') || strstr(bg, ".pcx") || strstr(bg, ".dds")) {
		R_DrawStretchPic(0, 0, viddef.width, viddef.height, bg);
		return;
	}

	R_DrawTileClear(0, 0, viddef.width, viddef.height, bg);
}

static int UI_CellCenterX(menuCommon_t *item) {
	menuFrameWork_t *parent;
	if (!item) return viddef.width / 2;
	parent = item->parent;
	if (parent && parent->grid_cols > 1 && item->width > 0)
		return item->x + item->width / 2;
	return viddef.width / 2;
}

/* Horizontal label origin honoring halign (default center = legacy). */
static int UI_LabelX(menuCommon_t *item, int len, int cw, float scale) {
	int cell_x = 0;
	int cell_w = viddef.width;
	int tw = (int)(len * cw * scale);
	if (item && item->width > 0) {
		cell_x = item->x;
		cell_w = item->width;
	}
	if (item && item->halign == MA_LEFT) return cell_x;
	if (item && item->halign == MA_RIGHT) return cell_x + cell_w - tw;
	return cell_x + (cell_w - tw) / 2;
}

/* Bitmap box: pinned overlays use their stored box; in-flow bitmaps are
   placed inside their cell (fullscreen when width == 0) by halign. */
static void UI_BitmapBox(menuCommon_t *item, int *bx, int *by, int *bw, int *bh) {
	menuBitmap_t *b = (menuBitmap_t *)item;
	float scale = SCR_GetMenuScale();
	const char *pic = UI_BitmapPic(b);
	int pic_w = 0;
	int pic_h = 0;
	int w = 0;
	int h = 0;
	int cell_x = 0;
	int cell_w = viddef.width;
	if (pic) R_DrawGetPicSize(&pic_w, &pic_h, pic);
	if (pic_w <= 0) {
		*bx = 0; *by = 0; *bw = 0; *bh = 0;
		return;
	}
	w = (int)(pic_w * scale);
	h = (int)(pic_h * scale);
	if (item->valign != MA_MIDDLE) {
		*bx = item->x;
		*by = item->y;
		*bw = w;
		*bh = h;
		return;
	}
	if (item->width > 0) {
		cell_x = item->x;
		cell_w = item->width;
	}
	if (item->halign == MA_LEFT) *bx = cell_x;
	else if (item->halign == MA_RIGHT) *bx = cell_x + cell_w - w;
	else *bx = cell_x + (cell_w - w) / 2;
	*by = item->y;
	*bw = w;
	*bh = h;
}

/* Pinned overlay (valign top/bottom): screen-relative box, takes no flow
   space. middle = in-flow (handled by the normal layout below). */
static void UI_PlacePinned(menuFrameWork_t *menu, menuCommon_t *item, float scale, int margin, int origin_y) {
	int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
	int cw = menu->spacing.char_w ? menu->spacing.char_w : uis.spacing.char_w;
	int bw = 0;
	int bh = 0;
	int len = 0;
	if (item->type == MTYPE_BITMAP) {
		menuBitmap_t *b = (menuBitmap_t *)item;
		int pic_w = 0;
		int pic_h = 0;
		if (b->picName) R_DrawGetPicSize(&pic_w, &pic_h, UI_BitmapPic(b));
		if (pic_w > 0) {
			bw = (int)(pic_w * scale);
			bh = (int)(pic_h * scale);
		} else {
			bw = (int)(64 * scale);
			bh = (int)((ih + 6) * scale);
		}
	} else {
		len = item->name ? strlen(item->name) : 0;
		bw = (int)(len * cw * scale);
		bh = (int)(ih * scale);
	}
	if (item->halign == MA_LEFT) item->x = margin;
	else if (item->halign == MA_RIGHT) item->x = viddef.width - margin - bw;
	else item->x = (viddef.width - bw) / 2;
	item->width = bw;
	if (item->valign == MA_TOP) item->y = origin_y;
	else item->y = viddef.height - margin - bh;
	item->height = bh;
}

void Menu_Size(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
	int isy = menu->spacing.item_spacing_y ? menu->spacing.item_spacing_y : uis.spacing.item_spacing_y;
	int i;
	int y = 20 * scale;
	int w = 0;
	int h = 0;
	int cols = 0;
	int pad_x = 0;
	int pad_y = 0;
	int margin = 0;
	int col_x[8];
	int col_ww[8];
	int wsum = 0;
	int avail_w = 0;
	int acc = 0;
	int ci = 0;
	int c2 = 0;
	int auto_col = 0;
	int auto_row = 0;
	int max_rows = 256;
	int r = 0;
	int col = 0;
	int row = 0;
	int span = 1;
	int item_h = 0;
	int pic_w = 0;
	int pic_h = 0;
	int bot = 0;
	int my = 0;
	menuCommon_t *item = NULL;
	menuBitmap_t *b = NULL;
	static int row_h[256];
	static int row_y[256];
	static int col_y[8];
	if (menu->bannerName) {
		w = 0;
		h = 0;
		R_DrawGetPicSize(&w, &h, menu->bannerName);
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

	menu->content_h = 0;
	if (menu->origin_y > 0) y = (int)(menu->origin_y * scale);

	/* Margin in px (x scale); menu value wins, 0 falls back to global. */
	margin = (int)(((menu->spacing.margin ? menu->spacing.margin : uis.spacing.margin)) * scale);
	if (margin < 0) margin = 0;

	/* Pinned overlays don't participate in flow. */
	for (i = 0; i < menu->nitems; i++) {
		item = (menuCommon_t *)menu->items[i];
		if (item->valign != MA_MIDDLE)
			UI_PlacePinned(menu, item, scale, margin, y);
	}

	/* Legacy single column: keep exact behavior, tag items fullscreen.
	   Left-aligned bitmaps share one column like yquake2's main menu:
	   x = center(widest) + 35 (InitMainMenu: (width - widest + 70) / 2). */
	if (menu->grid_cols <= 1) {
		int widest = 0;
		int left_x = 0;
		for (i = 0; i < menu->nitems; i++) {
			item = (menuCommon_t *)menu->items[i];
			if (item->valign == MA_MIDDLE && item->halign == MA_LEFT &&
				item->type == MTYPE_BITMAP) {
				b = (menuBitmap_t *)item;
				pic_w = 0;
				pic_h = 0;
				if (b->picName) R_DrawGetPicSize(&pic_w, &pic_h, UI_BitmapPic(b));
				if (pic_w * scale > widest) widest = (int)(pic_w * scale);
			}
		}
		if (widest > 0) left_x = (viddef.width - widest) / 2 + (int)(35 * scale);
		for (i = 0; i < menu->nitems; i++) {
			item = (menuCommon_t *)menu->items[i];
			if (item->valign != MA_MIDDLE) continue;
			if (item->halign == MA_LEFT && widest > 0) {
				item->x = left_x;
				item->width = viddef.width - left_x;
			} else {
				item->x = 0;
				item->width = 0;
			}
			item_h = 0;
			item->y = y;

			if (item->type == MTYPE_BITMAP) {
				b = (menuBitmap_t *)item;
				pic_w = 0;
				pic_h = 0;
				if (b->picName) {
					R_DrawGetPicSize(&pic_w, &pic_h, UI_BitmapPic(b));
					if (pic_h > 0) item_h = (pic_h * scale);
					else item_h = (ih + 6) * scale;
				}
			} else if (item->type == MTYPE_MODEL) {
#ifdef PLATFORM_PC
				item_h = (int)(168 * scale);
#else
				item_h = 0;
#endif
			} else {
				item_h = ih * scale;
			}
			item->height = item_h;

			if (item->type == MTYPE_SEPARATOR)
				y += (menu->compact ? (isy / 2) : isy) * scale;
			else
				y += item_h + (menu->compact ? 0 : isy * scale);
		}
		menu->sized_w = viddef.width;
		menu->sized_h = viddef.height;
		menu->content_h = y;
		return;
	}

	/* Grid flow: auto-place + explicit cells, then per-row heights.
	   Columns share the width equally unless grid_weight[] holds
	   proportions (e.g. grid 40 60). */
	cols = menu->grid_cols;
	pad_x = menu->grid_pad_x ? (int)(menu->grid_pad_x * scale) : (int)(8 * scale);
	pad_y = menu->grid_pad_y ? (int)(menu->grid_pad_y * scale) : (int)(isy * scale);
	auto_col = 0;
	auto_row = 0;
	if (cols < 2) cols = 2;
	if (cols > 8) cols = 8;
	wsum = 0;
	for (ci = 0; ci < cols; ci++)
		wsum += menu->grid_weight[ci] > 0 ? menu->grid_weight[ci] : 1;
	avail_w = viddef.width - margin * 2 - (cols - 1) * pad_x;
	if (avail_w < cols * 8) avail_w = cols * 8;
	acc = margin;
	for (ci = 0; ci < cols; ci++) {
		int wgt = menu->grid_weight[ci] > 0 ? menu->grid_weight[ci] : 1;
		col_x[ci] = acc;
		col_ww[ci] = avail_w * wgt / wsum;
		if (col_ww[ci] < 8) col_ww[ci] = 8;
		acc += col_ww[ci] + pad_x;
	}
	/* Rounding remainder goes to the last column. */
	col_ww[cols - 1] += (viddef.width - margin) - (col_x[cols - 1] + col_ww[cols - 1]);

	/* Column-major flow: independent per-column stacks from the origin.
	   `col` switches column; `row`/separator/wide resync all columns. */
	if (menu->grid_flow == 1) {
		for (c2 = 0; c2 < cols; c2++) col_y[c2] = y;
		auto_col = 0;
		for (i = 0; i < menu->nitems; i++) {
			item = (menuCommon_t *)menu->items[i];
			if (item->valign != MA_MIDDLE) continue;
			if (item->grid_newcol) auto_col = (auto_col + 1) % cols;
			col = auto_col;
			item_h = 0;
			if (item->type == MTYPE_BITMAP) {
				b = (menuBitmap_t *)item;
				pic_w = 0;
				pic_h = 0;
				if (b->picName) {
					R_DrawGetPicSize(&pic_w, &pic_h, UI_BitmapPic(b));
					if (pic_h > 0) item_h = (int)(pic_h * scale);
					else item_h = (int)((ih + 6) * scale);
				}
			} else if (item->type == MTYPE_SEPARATOR) {
				item_h = (int)((menu->compact ? (isy / 2) : isy) * scale);
			} else if (item->type == MTYPE_MODEL) {
#ifdef PLATFORM_PC
				item_h = (int)(168 * scale);
#else
				item_h = 0;
#endif
			} else {
				item_h = (int)(ih * scale);
			}
			item->height = item_h;
			if ((item->type == MTYPE_SEPARATOR && item->name) ||
				(item->grid_explicit && item->grid_row == -3)) {
				/* Resync: full-width row of its own. A nameless
				   `blank` stays in-column (gap without resync). */
				my = col_y[0];
				for (c2 = 1; c2 < cols; c2++)
					if (col_y[c2] > my) my = col_y[c2];
				col = 0;
				item->grid_col = 0;
				item->grid_span = cols;
				item->grid_row = -1;
				item->x = col_x[0];
				item->width = 0;
				for (c2 = 0; c2 < cols; c2++) {
					item->width += col_ww[c2];
					if (c2) item->width += pad_x;
				}
				item->y = my;
				my += item_h + (menu->compact ? 0 : pad_y);
				for (c2 = 0; c2 < cols; c2++) col_y[c2] = my;
				auto_col = 0;
			} else {
				if (item->grid_explicit && item->grid_row == -2) {
					/* `row`: resync all columns. */
					my = col_y[0];
					for (c2 = 1; c2 < cols; c2++)
						if (col_y[c2] > my) my = col_y[c2];
					for (c2 = 0; c2 < cols; c2++) col_y[c2] = my;
				}
				item->grid_col = col;
				item->grid_span = 1;
				item->grid_row = -1;
				item->x = col_x[col];
				item->width = col_ww[col];
				item->y = col_y[col];
				col_y[col] = col_y[col] + item_h + (menu->compact ? 0 : pad_y);
			}
			if (item->halign != MA_LEFT && item->halign != MA_RIGHT)
				item->halign = MA_CENTER;
			if (item->valign != MA_TOP && item->valign != MA_BOTTOM)
				item->valign = MA_MIDDLE;
			bot = item->y + item->height;
			if (bot > menu->content_h) menu->content_h = bot;
		}
		menu->sized_w = viddef.width;
		menu->sized_h = viddef.height;
		return;
	}
	for (r = 0; r < max_rows; r++) row_h[r] = 0;

	for (i = 0; i < menu->nitems; i++) {
		item = (menuCommon_t *)menu->items[i];
		if (item->valign != MA_MIDDLE) continue;
		item_h = 0;
		span = item->grid_span < 1 ? 1 : item->grid_span;
		col = 0;
		row = 0;
		if (item->type == MTYPE_SEPARATOR) span = cols;
		if (span > cols) span = cols;
		if (item->grid_explicit && item->grid_row == -3) {
			/* `wide`: full-width row of its own. */
			if (auto_col > 0) auto_row++;
			if (auto_row >= max_rows) auto_row = max_rows - 1;
			col = 0;
			row = auto_row;
			span = cols;
			item->grid_col = 0;
			item->grid_row = row;
			item->grid_span = span;
			auto_col = 0;
			auto_row = row + 1;
		} else if (item->grid_explicit && item->grid_row != -2) {
			col = item->grid_col;
			row = item->grid_row;
			if (col < 0) col = 0;
			if (row < 0) row = 0;
			if (col >= cols) col = cols - 1;
			if (col + span > cols) span = cols - col;
			if (row >= max_rows) row = max_rows - 1;
			item->grid_col = col;
			item->grid_row = row;
			item->grid_span = span;
			if (row == auto_row && col + span > auto_col)
				auto_col = col + span;
			if (col + span >= cols) {
				auto_col = 0;
				if (row >= auto_row) auto_row = row + 1;
			} else if (row > auto_row) {
				auto_col = col + span;
				auto_row = row;
			}
		} else {
			if (item->grid_explicit && item->grid_row == -2) {
				/* `row` break: start of next auto row. */
				auto_col = 0;
				auto_row++;
			}
			if (item->grid_newcol) auto_col = (auto_col + 1) % cols;
			if (auto_col + span > cols) {
				auto_col = 0;
				auto_row++;
			}
			if (auto_row >= max_rows) auto_row = max_rows - 1;
			col = auto_col;
			row = auto_row;
			item->grid_col = col;
			item->grid_row = row;
			item->grid_span = span;
			item->grid_explicit = false;
			auto_col += span;
			if (auto_col >= cols) {
				auto_col = 0;
				auto_row++;
			}
		}
			if (item->type == MTYPE_BITMAP) {
				b = (menuBitmap_t *)item;
				pic_w = 0;
				pic_h = 0;
				if (b->picName) {
					R_DrawGetPicSize(&pic_w, &pic_h, UI_BitmapPic(b));
					if (pic_h > 0) item_h = (int)(pic_h * scale);
					else item_h = (int)((ih + 6) * scale);
				}
			} else if (item->type == MTYPE_SEPARATOR) {
				item_h = (int)((menu->compact ? (isy / 2) : isy) * scale);
			} else if (item->type == MTYPE_MODEL) {
#ifdef PLATFORM_PC
				item_h = (int)(168 * scale);
#else
				item_h = 0;
#endif
			} else {
				item_h = (int)(ih * scale);
			}
			item->height = item_h;
			if (row < max_rows && item_h > row_h[row])
				row_h[row] = item_h;
		}

		row_y[0] = y;
		for (r = 1; r < max_rows; r++)
			row_y[r] = row_y[r - 1] + row_h[r - 1] + (menu->compact ? 0 : pad_y);

		for (i = 0; i < menu->nitems; i++) {
			item = (menuCommon_t *)menu->items[i];
			if (item->valign != MA_MIDDLE) continue;
			col = item->grid_col;
			row = item->grid_row;
			span = item->grid_span < 1 ? 1 : item->grid_span;
			if (col < 0) col = 0;
			if (col >= cols) col = cols - 1;
			if (row < 0) row = 0;
			item->x = col_x[col];
			item->width = col_ww[col];
			for (c2 = 1; c2 < span && col + c2 < cols; c2++)
				item->width += pad_x + col_ww[col + c2];
			item->y = row_y[row];
			if (item->halign != MA_LEFT && item->halign != MA_RIGHT)
				item->halign = MA_CENTER;
			bot = item->y + item->height;
			if (bot > menu->content_h) menu->content_h = bot;
		}
		menu->sized_w = viddef.width;
		menu->sized_h = viddef.height;
}

static void UI_ClampScrollToCursor(menuFrameWork_t *menu) {
	menuCommon_t *item = NULL;
	int top = 0;
	int bottom = 0;
	int maxscroll = 0;
	int j = 0;
	qboolean below = false;
	qboolean above = false;
	if (!menu || menu->nitems <= 0) return;
	if (menu->cursor < 0) menu->cursor = 0;
	if (menu->cursor >= menu->nitems) menu->cursor = menu->nitems - 1;
	if (menu->content_h <= viddef.height) {
		menu->scroll = 0;
		return;
	}
	if (menu->scroll < 0) menu->scroll = 0;
	maxscroll = menu->content_h - viddef.height;
	if (menu->scroll > maxscroll) menu->scroll = maxscroll;
	item = (menuCommon_t *)menu->items[menu->cursor];
	top = item->y;
	bottom = item->y + item->height;
	if (top < menu->scroll) menu->scroll = top;
	else if (bottom > menu->scroll + viddef.height)
		menu->scroll = bottom - viddef.height;
	/* Snap to the very bottom when nothing selectable lies below,
	   to the very top when nothing lies above, so the trailing gap
	   never keeps a marker lit. */
	for (j = menu->cursor + 1; j < menu->nitems; j++) {
		if (UI_IsItemSelectable((menuCommon_t *)menu->items[j])) {
			below = true;
			break;
		}
	}
	for (j = menu->cursor - 1; j >= 0; j--) {
		if (UI_IsItemSelectable((menuCommon_t *)menu->items[j])) {
			above = true;
			break;
		}
	}
	if (!below) menu->scroll = maxscroll;
	else if (!above) menu->scroll = 0;
}

static void Menu_Draw(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	int cw = menu->spacing.char_w ? menu->spacing.char_w : uis.spacing.char_w;
	int i = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	menuCommon_t *item = NULL;
	int cursor_w = 0;
	int ch = 0;
	int frame = 0;
	char cursorName[64];
	int cursor_x = 0;
	int pic_w = 0;
	int pic_h = 0;
	int text_len = 0;
	int yoff = 0;
	int iy = 0;
	int bx = 0;
	int by = 0;

	/* Cached layout: recompute only on resolution change. */
	if (menu->sized_w != viddef.width || menu->sized_h != viddef.height)
		Menu_Size(menu);

	/* Keep the cursor visible: the scroll window follows it. */
	UI_ClampScrollToCursor(menu);
	yoff = menu->scroll;

	// 1. Banner
	y = 20 * scale;
	if (menu->bannerName) {
		w = 0;
		h = 0;
		R_DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) {
			R_DrawPicScaled((viddef.width - w * scale) / 2, y, menu->bannerName, scale);
		}
	} else if (menu->title) {
		Draw_String((viddef.width - strlen(menu->title) * cw * scale) / 2, y, menu->title, cw);
	}

	// 2. Plaque
	if (menu->plaqueName) {
		w = 0;
		h = 0;
		R_DrawGetPicSize(&w, &h, menu->plaqueName);
		if (w > 0) {
			R_DrawPicScaled((viddef.width - w * scale) / 2, (viddef.height - h * scale) / 2, menu->plaqueName, scale);
		}
	}

	// 3. Draw Items (windowed by menu->scroll; item->y stays in layout
	// coords, shifted to screen coords for the duration of the draw).
	for (i = 0; i < menu->nitems; i++) {
		item = (menuCommon_t *)menu->items[i];

		iy = item->y - yoff;
		if (iy + item->height <= 0) continue;
		if (iy > viddef.height) break;
		item->y = iy;

		// Draw Cursor
		if (i == menu->cursor) {
			cursor_w = 0;
			ch = 0;
			frame = (int)(uis.realtime / 100) % 15;
			cursor_x = 0;
			sprintf(cursorName, "m_cursor%d", frame);

			R_DrawGetPicSize(&cursor_w, &ch, cursorName);
			if (cursor_w <= 0 && frame > 0) {
				R_DrawGetPicSize(&cursor_w, &ch, "m_cursor0");
				if (cursor_w > 0) Q_strlcpy(cursorName, "m_cursor0", sizeof(cursorName));
			}

			if (item->type == MTYPE_BITMAP) {
				UI_BitmapBox(item, &bx, &by, &pic_w, &pic_h);
				cursor_x = bx - (cursor_w * scale) - (8 * scale);
			} else {
				text_len = item->name ? strlen(item->name) : 0;
				cursor_x = UI_LabelX(item, text_len, cw, scale) - (cursor_w * scale) - (8 * scale);
			}

			if (cursor_x < 0) cursor_x = 4 * scale;

			if (cursor_w > 0) {
				R_DrawPicScaled(cursor_x, item->y + (item->height / 2) - (ch * scale) / 2, cursorName, scale);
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
			case MTYPE_MODEL: ModelPreview_Draw(item); break;
			case MTYPE_MODELS:
			case MTYPE_SKINS: ModelSkin_Draw(item); break;
			case MTYPE_KEYBIND: Keybind_Draw(item); break;
			default: break;
			}
		}

		item->y = iy + yoff;
	}

	// Scroll markers (conchars-safe glyphs).
	if (menu->content_h > viddef.height) {
		if (menu->scroll > 0)
			Draw_String(viddef.width - 2 * cw * scale, 2 * scale, "^", cw);
		if (menu->scroll + viddef.height < menu->content_h)
			Draw_String(viddef.width - 2 * cw * scale, viddef.height - 10 * scale, "v", cw);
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

// Command: menu_key <up|down|left|right|enter|escape|code> (dev: inject a key)
void UI_Menu_Key_f(void) {
	char *a = NULL;
	int key = 0;
	if (menu_depth <= 0) {
		Com_Printf("menu_key: no menu open\n");
		return;
	}
	if (Cmd_Argc() < 2) {
		Com_Printf("Usage: menu_key <up|down|left|right|enter|escape|code>\n");
		return;
	}
	a = Cmd_Argv(1);
	if (!strcmp(a, "up")) key = K_UPARROW;
	else if (!strcmp(a, "down")) key = K_DOWNARROW;
	else if (!strcmp(a, "left")) key = K_LEFTARROW;
	else if (!strcmp(a, "right")) key = K_RIGHTARROW;
	else if (!strcmp(a, "enter")) key = K_ENTER;
	else if (!strcmp(a, "escape")) key = K_ESCAPE;
	else key = atoi(a);
	UI_Key_Event(key);
}

// Command: menu_goto <index> (debug/dev: jump the cursor, scroll follows)
void UI_Menu_Goto_f(void) {
	menuFrameWork_t *active = NULL;
	menuCommon_t *item = NULL;
	int n = 0;
	if (menu_depth <= 0) {
		Com_Printf("menu_goto: no menu open\n");
		return;
	}
	if (Cmd_Argc() < 2) {
		Com_Printf("Usage: menu_goto <index>\n");
		return;
	}
	active = menu_stack[menu_depth - 1];
	n = atoi(Cmd_Argv(1));
	if (n < 0 || n >= active->nitems) {
		Com_Printf("menu_goto: index %d out of range (0..%d)\n", n, active->nitems - 1);
		return;
	}
	item = (menuCommon_t *)active->items[n];
	if (!UI_IsItemSelectable(item)) {
		Com_Printf("menu_goto: item %d not selectable\n", n);
		return;
	}
	active->cursor = n;
}

// Command: menu_info (debug/dev: dump active menu layout)
void UI_Menu_Info_f(void) {
	menuFrameWork_t *active = NULL;
	int i = 0;
	menuCommon_t *item = NULL;
	if (menu_depth <= 0) {
		Com_Printf("menu_info: no menu open\n");
		return;
	}
	active = menu_stack[menu_depth - 1];
	Com_Printf("menu '%s': nitems=%d cursor=%d scroll=%d content_h=%d grid=%d sized=%dx%d\n",
		active->name ? active->name : "?", active->nitems, active->cursor,
		active->scroll, active->content_h, active->grid_cols,
		active->sized_w, active->sized_h);
	for (i = 0; i < active->nitems; i++) {
		item = (menuCommon_t *)active->items[i];
		Com_Printf("  [%d] type=%d x=%d y=%d w=%d h=%d '%s'\n", i, item->type,
			item->x, item->y, item->width, item->height,
			item->name ? item->name : "-");
		if (item->type == MTYPE_ACTION && ((menuAction_t *)item)->cmd)
			Com_Printf("       cmd: %s\n", ((menuAction_t *)item)->cmd);
		if (item->type == MTYPE_SLIDER || item->type == MTYPE_SPINCONTROL ||
			item->type == MTYPE_TOGGLE || item->type == MTYPE_BITFIELD ||
			item->type == MTYPE_PAIRS || item->type == MTYPE_VALUES ||
			item->type == MTYPE_UNIT || item->type == MTYPE_FIELD ||
			item->type == MTYPE_MODEL || item->type == MTYPE_MODELS ||
			item->type == MTYPE_SKINS) {
			const char *cv = NULL;
			if (item->type == MTYPE_SLIDER)
				cv = ((menuSlider_t *)item)->cvarname;
			else if (item->type == MTYPE_FIELD)
				cv = ((menuField_t *)item)->cvarname;
			else if (item->type == MTYPE_MODEL)
				cv = ((menuModel_t *)item)->cvarname;
			else if (item->type == MTYPE_MODELS || item->type == MTYPE_SKINS)
				cv = ((menuModelSkin_t *)item)->cvarname;
			else
				cv = ((menuSpinControl_t *)item)->cvarname;
			if (cv)
				Com_Printf("       cvar %s = '%s'\n", cv, Cvar_VariableString(cv));
			if (item->type == MTYPE_MODELS || item->type == MTYPE_SKINS) {
				menuModelSkin_t *ms = (menuModelSkin_t *)item;
				int k = 0;
				Com_Printf("       items[%d]:", ms->nitems);
				for (k = 0; k < ms->nitems && k < 8; k++)
					Com_Printf(" %s", ms->items[k]);
				Com_Printf("%s\n", ms->nitems > 8 ? " ..." : "");
			}
			if (item->type == MTYPE_MODEL) {
				char mdlpath[128];
				char skinpath[128];
				char wpnpath[128];
				struct model_s *mo = NULL;
				struct image_s *sk = NULL;
				struct model_s *wp = NULL;
				UI_ModelPaths(cv, mdlpath, sizeof(mdlpath), skinpath, sizeof(skinpath), wpnpath, sizeof(wpnpath));
				mo = R_RegisterModel(mdlpath);
				sk = R_RegisterSkin(skinpath);
				wp = R_RegisterModel(wpnpath);
				Com_Printf("       model %s [%s] skin %s [%s] weapon %s [%s]\n",
					mdlpath, mo ? "ok" : "MISSING",
					skinpath, sk ? "ok" : "MISSING",
					wpnpath, wp ? "ok" : "MISSING");
			}
		}
	}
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
		R_DrawGetPicSize(&w, &h, name);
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
	uis.spacing.margin = 16;

	Q_strlcpy(uis.cursorText, "->", sizeof(uis.cursorText));

	// Precache cursor
	UI_Precache();

	// Load the script
	UI_LoadScript();
	
	Cmd_AddCommand("togglemenu", UI_Menu_Main_f);
	Cmd_AddCommand("menu_main", UI_Menu_Main_f);
	Cmd_AddCommand("pushmenu", UI_Menu_Push_f);
	Cmd_AddCommand("popmenu", UI_Menu_Pop_f);
	Cmd_AddCommand("menu_load", UI_Menu_Load_f);
	Cmd_AddCommand("menu_goto", UI_Menu_Goto_f);
	Cmd_AddCommand("menu_key", UI_Menu_Key_f);
	Cmd_AddCommand("menu_info", UI_Menu_Info_f);
	Cmd_AddCommand("menu_vmu_refresh", UI_VmuRefresh_f);
	Cmd_AddCommand("menu_vmu_confirm", UI_Menu_VmuConfirm_f);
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

	/* Hotplug (DC): a card inserted/removed with the browser open
	   re-probes once, no manual refresh needed. PC stub is 0. */
	if (active && active->name && (!strcmp(active->name, "loadgame") ||
		!strcmp(active->name, "savegame")) &&
		FS_VMUTopologyChanged())
	{
		UI_VMURefreshMenu(active);
	}
	
	// Ensure draw pointer is set (hack fix for now, should set in parser)
	if (!active->draw) active->draw = Menu_Draw;
	
	active->draw(active);
	Metrics_End();
}


static qboolean UI_MoveGrid(menuFrameWork_t *menu, int dx, int dy) {
	int cur = 0;
	int ccx = 0;
	int ccy = 0;
	int best = -1;
	float best_score = 0.0f;
	int wrap = -1;
	float wrap_score = 0.0f;
	int i = 0;
	menuCommon_t *c = NULL;
	menuCommon_t *o = NULL;
	int ocx = 0;
	int ocy = 0;
	int vx = 0;
	int vy = 0;
	int primary = 0;
	int perp = 0;
	float score = 0.0f;
	if (!menu || menu->nitems <= 0) return false;
	if (menu->cursor < 0 || menu->cursor >= menu->nitems) return false;
	cur = menu->cursor;
	c = (menuCommon_t *)menu->items[cur];
	ccx = (c->width > 0) ? c->x + c->width / 2 : viddef.width / 2;
	ccy = c->y + c->height / 2;
	for (i = 0; i < menu->nitems; i++) {
		if (i == cur) continue;
		o = (menuCommon_t *)menu->items[i];
		if (!UI_IsItemSelectable(o)) continue;
		ocx = (o->width > 0) ? o->x + o->width / 2 : viddef.width / 2;
		ocy = o->y + o->height / 2;
		vx = ocx - ccx;
		vy = ocy - ccy;
		primary = vx * dx + vy * dy;
		if (dx != 0) perp = vy < 0 ? -vy : vy;
		else perp = vx < 0 ? -vx : vx;
		if (primary > 4) {
			score = (float)primary + (float)perp * 4.0f;
			if (best < 0 || score < best_score) {
				best = i;
				best_score = score;
			}
		} else {
			score = (float)-primary + (float)perp * 4.0f;
			if (wrap < 0 || score < wrap_score) {
				wrap = i;
				wrap_score = score;
			}
		}
	}
	if (best >= 0) {
		menu->cursor = best;
		return true;
	}
	if (wrap >= 0) {
		menu->cursor = wrap;
		return true;
	}
	return false;
}

void UI_Key_Event(int key) {
	menuFrameWork_t *active = NULL;
	menuCommon_t *item = NULL;
	menuSound_t s = QMS_NOTHANDLED;
	if (menu_depth <= 0) return;
	active = menu_stack[menu_depth - 1];

	// Back / Escape (K_ESCAPE, Controller B=EAST, Back)
	if (key == K_ESCAPE || key == K_BTN_EAST || key == K_BTN_BACK) {
		UI_PopMenu();
		S_StartLocalSound("misc/menu3.wav");
		return;
	}

	// Grid 2D navigation: up/down geometric, left/right to widget first.
	if (active->grid_cols > 1) {
		if (key == K_UPARROW || key == K_DPAD_UP) {
			if (UI_MoveGrid(active, 0, -1)) S_StartLocalSound("misc/menu2.wav");
			return;
		}
		if (key == K_DOWNARROW || key == K_DPAD_DOWN) {
			if (UI_MoveGrid(active, 0, 1)) S_StartLocalSound("misc/menu2.wav");
			return;
		}
		if (key == K_LEFTARROW || key == K_DPAD_LEFT || key == K_RIGHTARROW || key == K_DPAD_RIGHT) {
			if (active->cursor >= 0 && active->cursor < active->nitems) {
				item = (menuCommon_t *)active->items[active->cursor];
				s = QMS_NOTHANDLED;
				if (item->keydown) s = item->keydown(item, key);
				if (s != QMS_NOTHANDLED) {
					if (s == QMS_BEEP || s == QMS_MOVE) S_StartLocalSound("misc/menu2.wav");
					else if (s == QMS_IN) S_StartLocalSound("misc/menu1.wav");
					else if (s == QMS_OUT) S_StartLocalSound("misc/menu3.wav");
					return;
				}
			}
			if (key == K_LEFTARROW || key == K_DPAD_LEFT) {
				if (UI_MoveGrid(active, -1, 0)) S_StartLocalSound("misc/menu2.wav");
			} else {
				if (UI_MoveGrid(active, 1, 0)) S_StartLocalSound("misc/menu2.wav");
			}
			return;
		}
	} else {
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
	}

	if (active->cursor < 0 || active->cursor >= active->nitems) return;
	item = (menuCommon_t *)active->items[active->cursor];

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

	s = QMS_NOTHANDLED;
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
		case MTYPE_MODELS:
		case MTYPE_SKINS: s = ModelSkin_Keydown(item, key); break;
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

/* ================= VMU browser (load/save/card menus) =================
   Dynamic VMU UI on top of the static script layout. The script only
   declares rows (_vmucard, _loadgame/_savegame, _vmuheader); everything
   else (labels, visibility, used slots, confirm flows) is rebuilt on
   menu open + after every op. DC-only paths are #ifdef'd: PC keeps
   classic behavior. */

#include "../../backends/filesystem/header/filesystem.h"
#include "../../backends/hal_fs.h"
#include "../../common/header/vmu.h"

#define VMU_MENU_SLOTS 10
#define VMU_MENU_CARDS 8
#define VMU_MENU_FILES 40
#define VMU_MENU_PAYLOAD 4096

static char ui_confirm_title[128];
static char ui_confirm_question[256];
static char ui_confirm_cmd[256];
static menuFrameWork_t *ui_confirm_menu = NULL;
static menuAction_t *ui_confirm_yes = NULL;
static int ui_copy_mark = -1;

static const char *UI_VMUCardName(int port, int unit)
{
	static char names[4][2][8];
	static qboolean inited = false;
	int p, u;

	if (!inited)
	{
		for (p = 0; p < 4; p++)
		{
			for (u = 1; u <= 2; u++)
			{
				Com_sprintf(names[p][u - 1], sizeof(names[p][u - 1]),
					"%c%d", 'a' + p, u);
			}
		}

		inited = true;
	}

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2))
	{
		return "?";
	}

	return names[port][unit - 1];
}

/* Generic modal confirm: title + question + YES/NO. YES runs cmd,
   NO just pops. One static menu, reused; no nesting. */
void UI_PushConfirm(const char *title, const char *question,
	const char *cmd)
{
	menuAction_t *q;
	menuAction_t *no;

	if (!ui_confirm_menu)
	{
		ui_confirm_menu = UI_Mallocz(sizeof(menuFrameWork_t));
		ui_confirm_menu->name = UI_CopyString("confirm");
		ui_confirm_menu->items =
			UI_Mallocz(sizeof(void *) * MAX_MENU_ITEMS);
		ui_confirm_menu->bgName = "#0000AA";

		q = UI_Mallocz(sizeof(menuAction_t));
		q->generic.type = MTYPE_ACTION;
		q->generic.flags |= QMF_GRAYED | QMF_DISABLED;
		q->generic.draw = Action_Draw;
		q->generic.keydown = Action_Keydown;
		Menu_AddItem(ui_confirm_menu, q);

		ui_confirm_yes = UI_Mallocz(sizeof(menuAction_t));
		ui_confirm_yes->generic.type = MTYPE_ACTION;
		ui_confirm_yes->generic.name = UI_CopyString("YES");
		ui_confirm_yes->generic.draw = Action_Draw;
		ui_confirm_yes->generic.keydown = Action_Keydown;
		Menu_AddItem(ui_confirm_menu, ui_confirm_yes);

		no = UI_Mallocz(sizeof(menuAction_t));
		no->generic.type = MTYPE_ACTION;
		no->generic.name = UI_CopyString("NO");
		no->generic.draw = Action_Draw;
		no->generic.keydown = Action_Keydown;
		no->cmd = "popmenu";
		Menu_AddItem(ui_confirm_menu, no);
	}
	else
	{
		q = (menuAction_t *)ui_confirm_menu->items[0];
	}

	Q_strlcpy(ui_confirm_title, title ? title : "CONFIRM",
		sizeof(ui_confirm_title));
	Q_strlcpy(ui_confirm_question, question ? question : "Are you sure?",
		sizeof(ui_confirm_question));
	Q_strlcpy(ui_confirm_cmd, cmd ? cmd : "", sizeof(ui_confirm_cmd));
	ui_confirm_menu->title = ui_confirm_title;
	q->generic.name = ui_confirm_question;
	ui_confirm_yes->cmd = ui_confirm_cmd;
	UI_PushMenu(ui_confirm_menu);
}

/* used[i] + map name for slot i of the selected card (fresh probe) */
typedef struct
{
	qboolean used;
	char map[32];
} vmu_slotinfo_t;

static void UI_VMUProbeSlots(int port, int unit, vmu_slotinfo_t *info,
	int count)
{
	static unsigned char payload[VMU_MENU_PAYLOAD];
	char names[VMU_MENU_FILES][16];
	int n, i, s;
	char slotname[8];
	char err[128];
	unsigned len = 0;

	for (i = 0; i < count; i++)
	{
		info[i].used = false;
		info[i].map[0] = 0;
	}

	n = FS_VMUList(port, unit, FS_Gamedir(), names, VMU_MENU_FILES);

	if (n <= 0)
	{
		return;
	}

	for (i = 0; i < n; i++)
	{
		if (strlen(names[i]) != 7 ||
			strncmp(names[i], "MKQ2_S", 6))
		{
			continue;
		}

		s = names[i][6] - '0';

		if ((s < 0) || (s >= count))
		{
			continue;
		}

		Com_sprintf(slotname, sizeof(slotname), "S%d", s);

		if (FS_VMURead(port, unit, FS_Gamedir(), slotname, payload,
			sizeof(payload), &len, err, sizeof(err)) != 0)
		{
			continue;
		}

		if ((len < VMU_BASE_SIZE) || memcmp(payload, "MKV1", 4) ||
			(payload[4] != VMU_VERSION))
		{
			continue;
		}

		info[s].used = true;

		if (payload[8] < (unsigned)VMU_MAP_COUNT)
		{
			Q_strlcpy(info[s].map, vmu_map_names[payload[8]],
				sizeof(info[s].map));
		}
	}
}

void UI_VMURefreshMenu(menuFrameWork_t *menu)
{
	int i, p, u;
#ifdef PLATFORM_DC
	int blocks;
#endif
	vmu_slotinfo_t slots[VMU_MENU_SLOTS];
	qboolean is_save;
	cvar_t *pc, *uc;
	int required;

	if (!menu || !menu->name)
	{
		return;
	}

	is_save = !strcmp(menu->name, "savegame");

	if (strcmp(menu->name, "loadgame") && !is_save)
	{
		return;
	}

	pc = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
	uc = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);
	p = (int)pc->value;
	u = (int)uc->value;

	if ((p < 0) || (p > 3))
	{
		p = 0;
	}

	if ((u < 1) || (u > 2))
	{
		u = 1;
	}

	UI_VMUProbeSlots(p, u, slots, VMU_MENU_SLOTS);
	required = SV_VMURequiredBlocks();

	for (i = 0; i < menu->nitems; i++)
	{
		menuCommon_t *it = (menuCommon_t *)menu->items[i];

		if (!it)
		{
			continue;
		}

		if (it->type == MTYPE_VMUHEADER)
		{
			menuHeader_t *h = (menuHeader_t *)it;

#ifdef PLATFORM_DC
			it->flags &= ~QMF_HIDDEN;
#else
			/* PC: classic saves have no cards/blocks; hide header. */
			it->flags |= QMF_HIDDEN;
			it->name = h->label;
			continue;
#endif

			if (required >= 0)
			{
				Com_sprintf(h->label, sizeof(h->label),
					"CARD %s -- REQ ~%d BLKS",
					UI_VMUCardName(p, u), required);
			}
			else
			{
				Com_sprintf(h->label, sizeof(h->label),
					"CARD %s", UI_VMUCardName(p, u));
			}

			if (ui_copy_mark >= 0)
			{
				Q_strlcat(h->label, " -- COPY SRC: S",
					sizeof(h->label));
				{
					char digit[2];

					digit[0] = '0' + ui_copy_mark;
					digit[1] = 0;
					Q_strlcat(h->label, digit,
						sizeof(h->label));
				}
			}

			it->name = h->label;
		}
		else if (it->type == MTYPE_VMUCARD)
		{
			menuCard_t *c = (menuCard_t *)it;
#ifdef PLATFORM_DC
			int st = FS_VMUCardStatus(c->port, c->unit, &blocks);

			if (st == IO_VMU_NODEV)
			{
				it->flags |= QMF_HIDDEN;
				continue;
			}

			it->flags &= ~QMF_HIDDEN;

			if (st != IO_VMU_OK)
			{
				Com_sprintf(c->label, sizeof(c->label),
					"%s .... not usable",
					UI_VMUCardName(c->port, c->unit));
				it->flags |= QMF_GRAYED | QMF_DISABLED;
			}
			else
			{
				it->flags &= ~(QMF_GRAYED | QMF_DISABLED);

				if ((c->port == p) && (c->unit == u))
				{
					Com_sprintf(c->label, sizeof(c->label),
						"%s * .. %3d FREE",
						UI_VMUCardName(c->port, c->unit),
						blocks);
				}
				else
				{
					Com_sprintf(c->label, sizeof(c->label),
						"%s .... %3d FREE",
						UI_VMUCardName(c->port, c->unit),
						blocks);
				}
			}
#else
			it->flags |= QMF_HIDDEN;
#endif
			it->name = c->label;
		}
		else if ((it->type == MTYPE_SAVEGAME) ||
			(it->type == MTYPE_LOADGAME))
		{
			menuSaveGame_t *s = (menuSaveGame_t *)it;

			if ((s->slot < 0) || (s->slot >= VMU_MENU_SLOTS))
			{
#ifdef PLATFORM_DC
				it->flags |= QMF_HIDDEN;
#else
				Com_sprintf(s->label, sizeof(s->label), "%s",
					s->dirname);
#endif
				it->name = s->label;
				continue;
			}

#ifdef PLATFORM_DC
			s->used = slots[s->slot].used;

			if (slots[s->slot].used)
			{
				Com_sprintf(s->label, sizeof(s->label),
					"S%d: %s", s->slot,
					slots[s->slot].map[0] ?
					slots[s->slot].map : "???");
			}
			else
			{
				Com_sprintf(s->label, sizeof(s->label),
					"S%d: ---", s->slot);
			}
#else
			{
				char probe[MAX_QPATH];

				/* FS paths are gamedir-relative (absolute OS paths
				   never match). */
				Com_sprintf(probe, sizeof(probe),
					"save/%s/game.ssv", s->dirname);
				s->used = FS_FileExists(probe) ? true : false;
				Com_sprintf(s->label, sizeof(s->label), "%s",
					s->dirname);
			}
#endif
			it->name = s->label;
		}
	}
}

menuSound_t SaveGame_Keydown(menuCommon_t *item, int key)
{
	menuSaveGame_t *s = (menuSaveGame_t *)item;
	qboolean is_save;
	char cmd[128];
	char title[64];
	char question[256];
	char loadcmd[64];
	char savecmd[64];

	if (!item || ((item->type != MTYPE_SAVEGAME) &&
		(item->type != MTYPE_LOADGAME)))
	{
		return QMS_NOTHANDLED;
	}

	is_save = (item->type == MTYPE_SAVEGAME) ? true : false;

#ifdef PLATFORM_DC
	Com_sprintf(loadcmd, sizeof(loadcmd), "loadvmu %d", s->slot);
	Com_sprintf(savecmd, sizeof(savecmd), "savevmu %d", s->slot);
#else
	Com_sprintf(loadcmd, sizeof(loadcmd), "load %s", s->dirname);
	Com_sprintf(savecmd, sizeof(savecmd), "save %s", s->dirname);
#endif

	if (IsConfirmKey(key))
	{
		if (!is_save)
		{
			if (!s->used)
			{
				return QMS_BEEP;
			}

			Com_sprintf(title, sizeof(title), "LOAD SLOT %d?",
				s->slot);
			Com_sprintf(question, sizeof(question),
				"Load SLOT %d? Unsaved progress will be lost.",
				s->slot);
			Com_sprintf(cmd, sizeof(cmd),
				"forcemenuoff; %s", loadcmd);
			UI_PushConfirm(title, question, cmd);
			return QMS_IN;
		}

		if (s->used)
		{
			Com_sprintf(title, sizeof(title), "OVERWRITE SLOT %d?",
				s->slot);
			Com_sprintf(question, sizeof(question),
				"Overwrite SLOT %d?", s->slot);
			Com_sprintf(cmd, sizeof(cmd),
				"%s; popmenu; menu_vmu_refresh", savecmd);
			UI_PushConfirm(title, question, cmd);
			return QMS_IN;
		}

		Com_sprintf(cmd, sizeof(cmd), "%s; menu_vmu_refresh",
			savecmd);
		Cbuf_AddText(cmd);
		Cbuf_AddText("\n");
		return QMS_IN;
	}

#ifdef PLATFORM_DC
	if ((key == K_DEL) || (key == K_BACKSPACE))
	{
		if (!s->used)
		{
			return QMS_SILENT;
		}

		Com_sprintf(title, sizeof(title), "DELETE SLOT %d?",
			s->slot);
		Com_sprintf(question, sizeof(question),
			"Delete SLOT %d? This cannot be undone.", s->slot);
		Com_sprintf(cmd, sizeof(cmd),
			"vmu_del %d; popmenu; menu_vmu_refresh", s->slot);
		UI_PushConfirm(title, question, cmd);
		return QMS_IN;
	}

	if ((key == 'c') || (key == 'C'))
	{
		if (ui_copy_mark < 0)
		{
			if (!s->used)
			{
				return QMS_SILENT;
			}

			ui_copy_mark = s->slot;
			UI_VMURefreshMenu(item->parent);
			return QMS_IN;
		}

		if (ui_copy_mark == s->slot)
		{
			ui_copy_mark = -1;
			UI_VMURefreshMenu(item->parent);
			return QMS_IN;
		}

		Com_sprintf(title, sizeof(title), "COPY S%d TO S%d?",
			ui_copy_mark, s->slot);
		Com_sprintf(question, sizeof(question),
			"Copy S%d to S%d?", ui_copy_mark, s->slot);
		Com_sprintf(cmd, sizeof(cmd),
			"vmu_copy %d %d; popmenu; menu_vmu_refresh",
			ui_copy_mark, s->slot);
		ui_copy_mark = -1;
		UI_PushConfirm(title, question, cmd);
		return QMS_IN;
	}
#endif

	return QMS_NOTHANDLED;
}

menuSound_t Card_Keydown(menuCommon_t *item, int key)
{
	menuCard_t *c = (menuCard_t *)item;
	char val[16];

	if (!item || (item->type != MTYPE_VMUCARD))
	{
		return QMS_NOTHANDLED;
	}

	if (!IsConfirmKey(key) && !IsLRKey(key))
	{
		return QMS_NOTHANDLED;
	}

	/* Apply immediately (not via Cbuf) so the refresh below reads
	   the new selection. */
	Com_sprintf(val, sizeof(val), "%d", c->port);
	Cvar_Set("vmu_port", val);
	Com_sprintf(val, sizeof(val), "%d", c->unit);
	Cvar_Set("vmu_unit", val);
	UI_VMURefreshMenu(item->parent);
	return QMS_IN;
}

/* menu_vmu_refresh: rebuild VMU labels of the top load/save menu. */
void UI_VmuRefresh_f(void)
{
	menuFrameWork_t *active;

	if (menu_depth <= 0)
	{
		return;
	}

	active = menu_stack[menu_depth - 1];

	if (active)
	{
		UI_VMURefreshMenu(active);
	}
}

/* menu_vmu_confirm (dev/test): push the generic confirm dialog.
   Usage: menu_vmu_confirm "Title" "Question" "command to run" */
void UI_Menu_VmuConfirm_f(void)
{
	const char *title = "CONFIRM";
	const char *question = "Are you sure?";
	const char *cmd = "";

	if (Cmd_Argc() > 1)
	{
		title = Cmd_Argv(1);
	}

	if (Cmd_Argc() > 2)
	{
		question = Cmd_Argv(2);
	}

	if (Cmd_Argc() > 3)
	{
		cmd = Cmd_Argv(3);
	}

	UI_PushConfirm(title, question, cmd);
}

