/*
 * Makroncast - ui_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include <stdlib.h>
#include "header/local.h"
#include "../header/screen.h"
#include "../../common/header/metrics.h"
#include "../../common/header/vmusave.h"
#include "../../backends/filesystem/header/filesystem.h"

static void UI_VMU_RefreshMenu(menuFrameWork_t *menu);
static void UI_Confirm_Draw(menuFrameWork_t *menu);
static void UI_LoadAction_Draw(menuFrameWork_t *menu);
static qboolean IsConfirmKey(int key);


uiStatic_t uis;
menuFrameWork_t *ui_menus = NULL; // Linked list head

static int UI_CellCenterX(menuCommon_t *item);
static int UI_LabelX(menuCommon_t *item, int len, int cw, float scale);
static int UI_ValueX(menuCommon_t *item, int len, int cw, float tscale);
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

/* CRT safe-area inset for menus, mirroring the HUD scr_padding_x/y
   (virtual 320x240 px). X follows the menu scale (column chrome), Y the
   text scale (row rhythm). Symmetric top/bottom. */
static int UI_MenuPadX(void) {
	float scale = SCR_GetMenuScale();
	float v = scr_padding_x ? scr_padding_x->value : 0.0f;
	int pad;
	if (v < 0.0f) v = 0.0f;
	pad = (int)(v * scale);
	if (pad > viddef.width / 2 - 8) pad = viddef.width / 2 - 8;
	if (pad < 0) pad = 0;
	return pad;
}

static int UI_MenuPadY(void) {
	float tscale = SCR_GetMenuTextScale();
	float v = scr_padding_y ? scr_padding_y->value : 0.0f;
	int pad;
	if (v < 0.0f) v = 0.0f;
	pad = (int)(v * tscale);
	if (pad * 2 > viddef.height - 40) pad = (viddef.height - 40) / 2;
	if (pad < 0) pad = 0;
	return pad;
}

/* Bottom of the fixed header (title/banner) in screen coords. Scrolled
   rows are culled above it so they never overdraw the title: on a TV the
   safe-area pad pushes the title down into the scroll path. Falls back
   to the pad when there is no header. */
static int UI_HeaderBottom(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	float tscale = SCR_GetMenuTextScale();
	int ty = (int)(20 * scale);
	int pad = UI_MenuPadY();
	int w = 0;
	int h = 0;
	if (ty < pad) ty = pad;
	if (menu->bannerName) {
		R_DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) return ty + (int)(h * scale);
	} else if (menu->title) {
		return ty + (int)(8 * tscale);
	}
	return pad;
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

	// If opening first menu, switch key dest
	if (menu_depth == 0) {
		cls.key_dest = key_menu;

		// Pause if single player
		cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
		qboolean is_multiplayer = (maxclients && maxclients->value > 1);
		if (!is_multiplayer && !cl.attractloop &&
		    (!cl_unpaused_menus || !cl_unpaused_menus->value)) {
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

	if (menu->name && (!strcmp(menu->name, "loadgame") ||
		!strcmp(menu->name, "savegame")))
	{
		UI_VMU_RefreshMenu(menu);
	}
}

/* ================= VMU slot labels (load/save menus) =================
   The script declares one action per manual slot (SLOT0..SLOT7) plus
   the AUTO continue entry. Every time the menu opens or "refresh list"
   runs, fill their labels from the card/save listing so the player can
   see what is on the VMU and which slot is free. */

typedef struct {
	qboolean listed;
	qboolean ok;
	char map[32];
	int year;
	int month;
	int day;
	int hour;
	int min;
	int blocks;
} ui_vmu_slot_t;

typedef struct {
	ui_vmu_slot_t auto_slot;
	ui_vmu_slot_t slots[8];
	int status;
	int files;
	int free_blocks;
} ui_vmu_scan_t;

static fs_vmu_scan_result_t ui_vmu_cache;
static qboolean ui_vmu_cache_valid = false;
static qboolean ui_vmu_scan_pending = false;
static int ui_vmu_delete_pending = -1;
static unsigned ui_vmu_delete_gen = 0;
static char ui_vmu_delete_slot[16];

static void
UI_VMU_Convert(const fs_vmu_scan_result_t *res, ui_vmu_scan_t *scan)
{
	int i;

	memset(scan, 0, sizeof(*scan));
	if (!res)
	{
		return;
	}
	scan->status = res->status;
	scan->files = res->files;
	scan->free_blocks = res->free_blocks;

	for (i = 0; i < res->count; i++)
	{
		const fs_vmu_scan_entry_t *e = &res->entries[i];
		ui_vmu_slot_t *dst = NULL;
		const char *name = e->name;
		size_t nlen = strlen(name);
		char pfx[5];
		char pfx7[8];

		Q_strlcpy(pfx, name, sizeof(pfx));
		Q_strlcpy(pfx7, name, sizeof(pfx7));

		if (!Q_stricmp(name, FS_VMU_AUTO_SLOT) ||
			!Q_stricmp(name, "MKQ2_AUTO") ||
			!Q_stricmp(name, "Q2_AUTO"))
		{
			dst = &scan->auto_slot;
		}
		else if ((nlen == 5) && !Q_stricmp(pfx, "SLOT") &&
			(name[4] >= '0') && (name[4] <= '7'))
		{
			dst = &scan->slots[name[4] - '0'];
		}
		else if ((nlen == 8) && !Q_stricmp(pfx7, "Q2_SLOT") &&
			(name[7] >= '0') && (name[7] <= '7'))
		{
			dst = &scan->slots[name[7] - '0'];
		}
		else
		{
			continue;
		}

		dst->listed = true;
		dst->year = e->year;
		dst->month = e->month;
		dst->day = e->day;
		dst->hour = e->hour;
		dst->min = e->min;
		dst->blocks = e->blocks;

		if ((e->status != FS_VMU_OK) || (e->map_id < 0))
		{
			continue;
		}
		dst->ok = true;
		if ((e->map_id >= 0) && (e->map_id < mkvl_map_count))
		{
			Q_strlcpy(dst->map, mkvl_map_names[e->map_id],
				sizeof(dst->map));
		}
		else
		{
			Q_strlcpy(dst->map, "?", sizeof(dst->map));
		}
	}
}

static void
UI_VMU_SetLabel(menuCommon_t *item, const char *text)
{
	char *copy;

	if (!item || !text)
	{
		return;
	}

	copy = UI_CopyString(text);

	if (!copy)
	{
		return;
	}

	if (item->name)
	{
		Z_Free(item->name);
	}

	item->name = copy;
}

static const char *
UI_VMU_SlotText(const ui_vmu_slot_t *s)
{
	if (!s->listed)
	{
		return "empty";
	}

	if (!s->ok)
	{
		return "bad save";
	}

	return s->map[0] ? s->map : "save";
}

static void
UI_VMU_DateText(const ui_vmu_slot_t *s, char *out, size_t cap)
{
	out[0] = 0;

	if ((s->year >= 1970) && (s->month >= 1) && (s->month <= 12) &&
		(s->day >= 1) && (s->day <= 31) &&
		(s->hour >= 0) && (s->hour <= 23) &&
		(s->min >= 0) && (s->min <= 59))
	{
		Com_sprintf(out, cap, "%02d/%02d %02d:%02d",
			s->day, s->month, s->hour, s->min);
	}
}

static qboolean
UI_VMU_IsRefreshCmd(const char *cmd)
{
	while (cmd && (*cmd == ' '))
	{
		cmd++;
	}
	if (!cmd)
	{
		return false;
	}
	return (!strncmp(cmd, "ui_vmu_refresh", 14) ||
		!strncmp(cmd, "menu_vmu_refresh", 16));
}

static int
UI_VMU_CmdSlot(const char *cmd)
{
	const char *p = NULL;

	if (!cmd)
	{
		return -1;
	}
	if (!strncmp(cmd, "loadvmu SLOT", 12))
	{
		p = cmd + 12;
	}
	else if (!strncmp(cmd, "savevmu SLOT", 12))
	{
		p = cmd + 12;
	}
	else if (!strncmp(cmd, "ui_vmu_save SLOT", 16))
	{
		p = cmd + 16;
	}
	else if (!strncmp(cmd, "ui_vmu_load SLOT", 16))
	{
		p = cmd + 16;
	}
	if (!p || (p[0] < '0') || (p[0] > '7'))
	{
		return -1;
	}
	return p[0] - '0';
}

static void
UI_VMU_ApplyLabels(menuFrameWork_t *menu, const ui_vmu_scan_t *scan,
	qboolean scanning)
{
	menuCommon_t *it;
	menuAction_t *a;
	const char *cmd;
	char buf[64];
	char date[16];
	int i;
	int slot;

	if (!menu || !scan || !menu->name)
	{
		return;
	}
	if (strcmp(menu->name, "loadgame") && strcmp(menu->name, "savegame"))
	{
		return;
	}

	for (i = 0; i < menu->nitems; i++)
	{
		it = (menuCommon_t *)menu->items[i];

		if (!it || (it->type != MTYPE_ACTION))
		{
			continue;
		}

		a = (menuAction_t *)it;
		cmd = a->cmd;

		if (!cmd)
		{
			continue;
		}

		if (UI_VMU_IsRefreshCmd(cmd))
		{
#ifdef PLATFORM_DC
			if (scanning)
			{
				Q_strlcpy(buf, "refresh list (scanning...)",
					sizeof(buf));
			}
			else if ((scan->status == FS_VMU_OK) &&
				(scan->free_blocks >= 0))
			{
				Com_sprintf(buf, sizeof(buf),
					"refresh list (%d free)",
					scan->free_blocks);
			}
			else if (scan->status == FS_VMU_ERR_NO_CARD)
			{
				Q_strlcpy(buf, "refresh list (no card)",
					sizeof(buf));
			}
			else
			{
				Q_strlcpy(buf, "refresh list (error)",
					sizeof(buf));
			}
#else
			Q_strlcpy(buf, "refresh list", sizeof(buf));
#endif
			UI_VMU_SetLabel(it, buf);
		}
		else if (strstr(cmd, "vmu_continue"))
		{
			if (!scan->auto_slot.listed)
			{
				Q_strlcpy(buf, "AUTO: no save", sizeof(buf));
			}
			else if (!scan->auto_slot.ok)
			{
				Q_strlcpy(buf, "AUTO: bad save", sizeof(buf));
			}
			else
			{
				UI_VMU_DateText(&scan->auto_slot, date,
					sizeof(date));
				if (date[0])
				{
					Com_sprintf(buf, sizeof(buf),
						"AUTO: %s %db %s",
						UI_VMU_SlotText(&scan->auto_slot),
						scan->auto_slot.blocks, date);
				}
				else
				{
					Com_sprintf(buf, sizeof(buf),
						"AUTO: %s %db",
						UI_VMU_SlotText(&scan->auto_slot),
						scan->auto_slot.blocks);
				}
			}
			UI_VMU_SetLabel(it, buf);
		}
		else if ((slot = UI_VMU_CmdSlot(cmd)) >= 0)
		{
			UI_VMU_DateText(&scan->slots[slot], date, sizeof(date));

			if (scan->slots[slot].listed &&
				scan->slots[slot].ok)
			{
				if (date[0])
				{
					Com_sprintf(buf, sizeof(buf),
						"slot %d: %s %db %s", slot,
						UI_VMU_SlotText(&scan->slots[slot]),
						scan->slots[slot].blocks, date);
				}
				else
				{
					Com_sprintf(buf, sizeof(buf),
						"slot %d: %s %db", slot,
						UI_VMU_SlotText(&scan->slots[slot]),
						scan->slots[slot].blocks);
				}
			}
			else if (scan->slots[slot].listed)
			{
				Com_sprintf(buf, sizeof(buf),
					"slot %d: bad save %db", slot,
					scan->slots[slot].blocks);
			}
			else
			{
				Com_sprintf(buf, sizeof(buf),
					"slot %d: empty", slot);
			}
			UI_VMU_SetLabel(it, buf);
		}
	}
}

static void
UI_VMU_RefreshMenu(menuFrameWork_t *menu)
{
	ui_vmu_scan_t scan;
	fs_vmu_scan_result_t res;

	if (!menu || !menu->name)
	{
		return;
	}
	if (strcmp(menu->name, "loadgame") && strcmp(menu->name, "savegame"))
	{
		return;
	}

	if (ui_vmu_cache_valid)
	{
		UI_VMU_Convert(&ui_vmu_cache, &scan);
		UI_VMU_ApplyLabels(menu, &scan, false);
	}

#ifdef PLATFORM_DC
	if (FS_VMU_ScanAsync() > 0)
	{
		int i;

		ui_vmu_scan_pending = true;
		/* Only touch the refresh row: keep cached slot labels on screen
		   until the worker publishes the new snapshot. */
		for (i = 0; i < menu->nitems; i++)
		{
			menuCommon_t *it = (menuCommon_t *)menu->items[i];

			if (it && (it->type == MTYPE_ACTION))
			{
				menuAction_t *a = (menuAction_t *)it;
				if (UI_VMU_IsRefreshCmd(a->cmd))
				{
					UI_VMU_SetLabel(it, "refresh list (scanning...)");
				}
			}
		}
		return;
	}
#endif

	FS_VMU_ScanSync(&res);
	ui_vmu_cache = res;
	ui_vmu_cache_valid = true;
	ui_vmu_scan_pending = false;
	UI_VMU_Convert(&ui_vmu_cache, &scan);
	UI_VMU_ApplyLabels(menu, &scan, false);
}

static void
UI_VMU_PollScan(void)
{
	fs_vmu_scan_result_t res;
	ui_vmu_scan_t scan;
	menuFrameWork_t *active;

	if (!ui_vmu_scan_pending)
	{
		return;
	}
	if (!FS_VMU_ScanPoll(&res))
	{
		return;
	}

	ui_vmu_cache = res;
	ui_vmu_cache_valid = true;
	ui_vmu_scan_pending = false;

	if (ui_vmu_delete_pending >= 0)
	{
#ifdef PLATFORM_DC
		if (ui_vmu_delete_gen && (res.seq < ui_vmu_delete_gen))
		{
			/* Stale pre-delete snapshot: wait for the requested scan. */
			ui_vmu_scan_pending = true;
		}
		else
#endif
		{
			UI_VMU_Convert(&ui_vmu_cache, &scan);
			if (scan.slots[ui_vmu_delete_pending].listed)
			{
				S_StartLocalSound("misc/keytry.wav");
			}
			else
			{
				S_StartLocalSound("misc/power2.wav");
			}
			ui_vmu_delete_pending = -1;
			ui_vmu_delete_gen = 0;
		}
	}

	if (menu_depth <= 0)
	{
		return;
	}
	active = menu_stack[menu_depth - 1];
	if (!active || !active->name)
	{
		return;
	}
	if (strcmp(active->name, "loadgame") && strcmp(active->name, "savegame"))
	{
		return;
	}
	UI_VMU_Convert(&ui_vmu_cache, &scan);
	UI_VMU_ApplyLabels(active, &scan, false);
}

/* ---------------- confirmation / load-action modals ---------------- */

static menuFrameWork_t ui_confirm_menu;
static menuAction_t ui_confirm_no;
static menuAction_t ui_confirm_yes;
static void *ui_confirm_items[2];
static char ui_confirm_no_cmd[] = "popmenu";
static char ui_confirm_yes_cmd[160];
static char ui_confirm_line1[64];
static char ui_confirm_line2[64];
static char ui_confirm_line3[80];

static menuFrameWork_t ui_load_menu;
static menuAction_t ui_load_act_load;
static menuAction_t ui_load_act_delete;
static void *ui_load_items[2];
static char ui_load_cmd_load[128];
static char ui_load_cmd_delete[128];
static char ui_load_line1[64];
static char ui_load_line2[96];

static char ui_load_slot[16];
static qboolean ui_load_pending = false;
static unsigned ui_load_start = 0;
#define UI_LOAD_SOUND_MS 2150

static int
UI_VMU_SlotIndex(const char *slot)
{
	if (!slot || Q_strncasecmp(slot, "SLOT", 4) ||
		(slot[4] < '0') || (slot[4] > '7') || (slot[5] != 0))
	{
		return -1;
	}
	return slot[4] - '0';
}

static void
UI_VMU_SlotDetail(const ui_vmu_slot_t *info, char *out, size_t cap)
{
	char date[16];

	if (!out || !cap)
	{
		return;
	}
	out[0] = 0;
	if (!info || !info->listed)
	{
		Q_strlcpy(out, "Existing save will be lost.", cap);
		return;
	}
	if (!info->ok)
	{
		Q_strlcpy(out, "Existing save is unreadable.", cap);
		return;
	}

	UI_VMU_DateText(info, date, sizeof(date));
	if (info->map[0] && date[0])
	{
		Com_sprintf(out, cap, "%s %db %s", info->map,
			info->blocks, date);
	}
	else if (info->map[0])
	{
		Com_sprintf(out, cap, "%s %db", info->map, info->blocks);
	}
	else
	{
		Q_strlcpy(out, "Existing save will be lost.", cap);
	}
}

static void
UI_ConfirmInit(void)
{
	if (ui_confirm_menu.items)
	{
		return;
	}
	memset(&ui_confirm_menu, 0, sizeof(ui_confirm_menu));
	memset(&ui_confirm_no, 0, sizeof(ui_confirm_no));
	memset(&ui_confirm_yes, 0, sizeof(ui_confirm_yes));
	memset(ui_confirm_items, 0, sizeof(ui_confirm_items));

	ui_confirm_no.generic.type = MTYPE_ACTION;
	ui_confirm_no.generic.name = "NO";
	ui_confirm_no.cmd = ui_confirm_no_cmd;

	ui_confirm_yes.generic.type = MTYPE_ACTION;
	ui_confirm_yes.generic.name = "YES";
	ui_confirm_yes.cmd = ui_confirm_yes_cmd;

	ui_confirm_items[0] = &ui_confirm_no.generic;
	ui_confirm_items[1] = &ui_confirm_yes.generic;

	ui_confirm_menu.name = "confirm";
	ui_confirm_menu.cursorName = "glyph";
	ui_confirm_menu.items = ui_confirm_items;
	ui_confirm_menu.nitems = 2;
	ui_confirm_menu.confirm_modal = true;
	ui_confirm_menu.draw = UI_Confirm_Draw;
	ui_confirm_menu.compact = true;
	ui_confirm_menu.grid_cols = 1;
}

static void
UI_PushConfirmDialog(const char *line1, const char *line2, const char *line3,
	const char *yes_cmd)
{
	UI_ConfirmInit();
	Q_strlcpy(ui_confirm_line1, line1 ? line1 : "",
		sizeof(ui_confirm_line1));
	Q_strlcpy(ui_confirm_line2, line2 ? line2 : "",
		sizeof(ui_confirm_line2));
	Q_strlcpy(ui_confirm_line3, line3 ? line3 : "",
		sizeof(ui_confirm_line3));
	Q_strlcpy(ui_confirm_yes_cmd, yes_cmd ? yes_cmd : "popmenu",
		sizeof(ui_confirm_yes_cmd));
	ui_confirm_menu.cursor = 0; /* default NO */
	UI_PushMenu(&ui_confirm_menu);
	S_StartLocalSound("misc/comp_up.wav");
}

static void
UI_PushConfirm(int slot, const char *slot_arg, const ui_vmu_slot_t *info)
{
	char line2[64];
	char yes_cmd[160];

	Q_strlcpy(ui_confirm_line1, "Are you sure?", sizeof(ui_confirm_line1));
	if (slot >= 0)
	{
		Com_sprintf(line2, sizeof(line2), "Overwrite slot %d?", slot);
	}
	else
	{
		Q_strlcpy(line2, "Overwrite this slot?", sizeof(line2));
	}
	UI_VMU_SlotDetail(info, ui_confirm_line3, sizeof(ui_confirm_line3));
	Com_sprintf(yes_cmd, sizeof(yes_cmd),
		"popmenu; savevmu %s; ui_vmu_refresh",
		(slot_arg && slot_arg[0]) ? slot_arg : "SLOT0");
	UI_PushConfirmDialog(ui_confirm_line1, line2, ui_confirm_line3, yes_cmd);
}

static void
UI_LoadActionInit(void)
{
	if (ui_load_menu.items)
	{
		return;
	}
	memset(&ui_load_menu, 0, sizeof(ui_load_menu));
	memset(&ui_load_act_load, 0, sizeof(ui_load_act_load));
	memset(&ui_load_act_delete, 0, sizeof(ui_load_act_delete));
	memset(ui_load_items, 0, sizeof(ui_load_items));

	ui_load_act_load.generic.type = MTYPE_ACTION;
	ui_load_act_load.generic.name = "load";
	ui_load_act_load.cmd = ui_load_cmd_load;

	ui_load_act_delete.generic.type = MTYPE_ACTION;
	ui_load_act_delete.generic.name = "delete";
	ui_load_act_delete.cmd = ui_load_cmd_delete;

	ui_load_items[0] = &ui_load_act_load.generic;
	ui_load_items[1] = &ui_load_act_delete.generic;

	ui_load_menu.name = "loadaction";
	ui_load_menu.cursorName = "glyph";
	ui_load_menu.items = ui_load_items;
	ui_load_menu.nitems = 2;
	ui_load_menu.confirm_modal = true;
	ui_load_menu.draw = UI_LoadAction_Draw;
	ui_load_menu.compact = true;
	ui_load_menu.grid_cols = 1;
}

static void
UI_PushLoadAction(int slot, const char *slot_arg, const ui_vmu_slot_t *info)
{
	char detail[80];
	char line2[96];

	UI_LoadActionInit();
	Q_strlcpy(ui_load_line1, "Load game?", sizeof(ui_load_line1));
	UI_VMU_SlotDetail(info, detail, sizeof(detail));
	if (slot >= 0)
	{
		Com_sprintf(line2, sizeof(line2), "slot %d: %s", slot, detail);
	}
	else
	{
		Q_strlcpy(line2, detail, sizeof(line2));
	}
	Q_strlcpy(ui_load_line2, line2, sizeof(ui_load_line2));

	Com_sprintf(ui_load_cmd_load, sizeof(ui_load_cmd_load),
		"popmenu; ui_vmu_start_load %s",
		(slot_arg && slot_arg[0]) ? slot_arg : "SLOT0");
	Com_sprintf(ui_load_cmd_delete, sizeof(ui_load_cmd_delete),
		"ui_vmu_ask_delete %s",
		(slot_arg && slot_arg[0]) ? slot_arg : "SLOT0");

	ui_load_menu.cursor = 0; /* default load */
	UI_PushMenu(&ui_load_menu);
	S_StartLocalSound("misc/comp_up.wav");
}

static void
UI_VMU_Save_f(void)
{
	const char *slot;
	char cmd[160];
	int idx = -1;
	ui_vmu_scan_t scan;
	ui_vmu_slot_t *info = NULL;
	qboolean occupied = true;

	if (Cmd_Argc() < 2)
	{
		return;
	}
	slot = Cmd_Argv(1);
	if (!slot || !slot[0])
	{
		return;
	}
	ui_load_pending = false;
	idx = UI_VMU_SlotIndex(slot);

	if ((idx >= 0) && ui_vmu_cache_valid)
	{
		UI_VMU_Convert(&ui_vmu_cache, &scan);
		info = &scan.slots[idx];
		occupied = info->listed;
	}

	if (!occupied)
	{
		Com_sprintf(cmd, sizeof(cmd),
			"savevmu %s; ui_vmu_refresh", slot);
		Cbuf_AddText(cmd);
		Cbuf_AddText("\n");
		return;
	}

	UI_PushConfirm(idx, slot, info);
}

static void
UI_VMU_Load_f(void)
{
	const char *slot;
	int idx;
	ui_vmu_scan_t scan;
	ui_vmu_slot_t *info = NULL;
	qboolean valid = false;

	if (Cmd_Argc() < 2)
	{
		return;
	}
	slot = Cmd_Argv(1);
	if (!slot || !slot[0])
	{
		return;
	}
	ui_load_pending = false;
	idx = UI_VMU_SlotIndex(slot);
	if ((idx >= 0) && ui_vmu_cache_valid)
	{
		UI_VMU_Convert(&ui_vmu_cache, &scan);
		info = &scan.slots[idx];
		valid = (info->listed && info->ok);
	}
	if (!valid)
	{
		S_StartLocalSound("misc/keytry.wav");
		return;
	}
	UI_PushLoadAction(idx, slot, info);
}

static void
UI_VMU_StartLoad_f(void)
{
	const char *slot;

	if (Cmd_Argc() < 2)
	{
		return;
	}
	slot = Cmd_Argv(1);
	if (!slot || !slot[0])
	{
		return;
	}
	Q_strlcpy(ui_load_slot, slot, sizeof(ui_load_slot));
	ui_load_pending = true;
	ui_load_start = (unsigned)cls.realtime;
	S_StartLocalSound("misc/tele_up.wav");
}

static void
UI_VMU_AskDelete_f(void)
{
	const char *slot;
	char line2[64];
	char yes_cmd[160];
	int idx;
	ui_vmu_scan_t scan;
	ui_vmu_slot_t *info = NULL;

	if (Cmd_Argc() < 2)
	{
		return;
	}
	slot = Cmd_Argv(1);
	if (!slot || !slot[0])
	{
		return;
	}
	idx = UI_VMU_SlotIndex(slot);
	if ((idx >= 0) && ui_vmu_cache_valid)
	{
		UI_VMU_Convert(&ui_vmu_cache, &scan);
		info = &scan.slots[idx];
	}
	if (idx >= 0)
	{
		Com_sprintf(line2, sizeof(line2), "Delete slot %d?", idx);
	}
	else
	{
		Q_strlcpy(line2, "Delete this slot?", sizeof(line2));
	}
	UI_VMU_SlotDetail(info, ui_confirm_line3, sizeof(ui_confirm_line3));
	Com_sprintf(yes_cmd, sizeof(yes_cmd),
		"popmenu; popmenu; vmu_del %s; ui_vmu_delete_wait %s",
		slot, slot);
	UI_PushConfirmDialog("Are you sure?", line2, ui_confirm_line3, yes_cmd);
}

static void
UI_VMU_DeleteWait_f(void)
{
	const char *slot;
	int idx;

	if (Cmd_Argc() < 2)
	{
		return;
	}
	slot = Cmd_Argv(1);
	if (!slot || !slot[0])
	{
		return;
	}
	idx = UI_VMU_SlotIndex(slot);
	if (idx < 0)
	{
		return;
	}
	Q_strlcpy(ui_vmu_delete_slot, slot, sizeof(ui_vmu_delete_slot));
	ui_vmu_delete_pending = idx;
	ui_vmu_delete_gen = 0;
	if (menu_depth > 0)
	{
		UI_VMU_RefreshMenu(menu_stack[menu_depth - 1]);
	}
#ifdef PLATFORM_DC
	{
		int gen = FS_VMU_ScanAsync();
		if (gen > 0)
		{
			ui_vmu_delete_gen = (unsigned)gen;
			return;
		}
	}
#endif
	/* PC / sync fallback: cache is already refreshed. */
	{
		ui_vmu_scan_t scan;
		UI_VMU_Convert(&ui_vmu_cache, &scan);
		if (scan.slots[idx].listed)
		{
			S_StartLocalSound("misc/keytry.wav");
		}
		else
		{
			S_StartLocalSound("misc/power2.wav");
		}
		ui_vmu_delete_pending = -1;
	}
}

static void
UI_VMU_Result_f(void)
{
	const char *action = NULL;
	const char *sound = NULL;
	int ok = 0;

	if (Cmd_Argc() < 3)
	{
		return;
	}
	action = Cmd_Argv(1);
	ok = atoi(Cmd_Argv(2));
	if (!Q_stricmp(action, "save"))
	{
		sound = ok ? "misc/keyuse.wav" : "misc/keytry.wav";
	}
	else if (!Q_stricmp(action, "delete"))
	{
		sound = ok ? "misc/power2.wav" : "misc/keytry.wav";
	}
	else if (!Q_stricmp(action, "load") && !ok)
	{
		sound = "misc/keytry.wav";
	}
	if (sound)
	{
		S_StartLocalSound(sound);
	}
}

static void
UI_VMU_PollPendingLoad(void)
{
	char cmd[64];

	if (!ui_load_pending)
	{
		return;
	}
	if ((unsigned)(cls.realtime - ui_load_start) < UI_LOAD_SOUND_MS)
	{
		return;
	}
	ui_load_pending = false;
	Com_sprintf(cmd, sizeof(cmd), "loadvmu %s", ui_load_slot);
	Cbuf_AddText(cmd);
	Cbuf_AddText("\n");
}

void
UI_VMU_RefreshActive(void)
{
	if (menu_depth > 0)
	{
		UI_VMU_RefreshMenu(menu_stack[menu_depth - 1]);
	}
}

static void
UI_VMU_Refresh_f(void)
{
	UI_VMU_RefreshActive();
}

void UI_PopMenu(void) {
	if (menu_depth > 0) {
		menu_depth--;
	}
	
	if (menu_depth == 0) {
		cls.key_dest = key_game;
		ui_load_pending = false;
		ui_vmu_delete_pending = -1;
		ui_vmu_delete_gen = 0;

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
	float scale = SCR_GetMenuTextScale();
	R_DrawStringRow(x, y, s, strlen(s), scale, (int)(char_w * scale), 0);
}

static int
UI_ResolveCursor(const char *spec, char *pic, size_t piccap, float ts,
	int *w, int *h)
{
	int pw = 0;
	int ph = 0;
	int frame = 0;
	int n = 0;

	*w = 0;
	*h = 0;
	if (pic && piccap)
	{
		pic[0] = 0;
	}
	if (!spec || !spec[0] || !strcmp(spec, "none"))
	{
		return 0;
	}
	if (!strcmp(spec, "glyph"))
	{
		*w = (int)(8.0f * ts);
		*h = (int)(8.0f * ts);
		return 1;
	}

	n = (int)strlen(spec);
	while ((n > 0) && (spec[n - 1] >= '0') && (spec[n - 1] <= '9'))
	{
		n--;
	}
	if ((n > 0) && (n < 60) && pic && piccap)
	{
		frame = (int)(uis.realtime / 100) % 15;
		if (n > (int)piccap - 8)
		{
			n = (int)piccap - 8;
		}
		memcpy(pic, spec, n);
		pic[n] = 0;
		Com_sprintf(pic + n, piccap - n, "%d", frame);
		R_DrawGetPicSize(&pw, &ph, pic);
		if ((pw <= 0) && (frame > 0))
		{
			Com_sprintf(pic + n, piccap - n, "0");
			R_DrawGetPicSize(&pw, &ph, pic);
		}
		if (pw > 0)
		{
			*w = (int)(pw * ts);
			*h = (int)(ph * ts);
			return 2;
		}
		pic[0] = 0;
	}

	*w = (int)(strlen(spec) * 8.0f * ts);
	*h = (int)(8.0f * ts);
	return 3;
}

static void
UI_Confirm_Draw(menuFrameWork_t *menu)
{
	const char *lines[8];
	const char *spec = NULL;
	char pic[64];
	char opts[32];
	int ctype = 0;
	int cw = 0;
	int chh = 0;
	int n = 0;
	int i = 0;
	int maxw = 0;
	int rows = 0;
	int cols = 0;
	int opt_cells = 0;
	int opt_row = 0;
	int opt_block_w = 0;
	int opt_block_x = 0;
	int opts_x = 0;
	float ts = SCR_GetMenuTextScale();
	int cell = (int)(8.0f * ts);
	int gap = 0;
	int boxw = 0;
	int boxh = 0;
	int bx = 0;
	int by = 0;
	int r = 0;
	int c = 0;
	qboolean selected_yes = false;
	int curx = 0;
	int cury = 0;

	if (!menu)
	{
		return;
	}
	if (cell < 1)
	{
		cell = 1;
	}
	gap = cell;

	lines[n++] = ui_confirm_line1;
	lines[n++] = ui_confirm_line2;
	if (ui_confirm_line3[0])
	{
		lines[n++] = ui_confirm_line3;
	}

	spec = menu->cursorName ? menu->cursorName : uis.cursorText;
	ctype = UI_ResolveCursor(spec, pic, sizeof(pic), ts, &cw, &chh);
	Q_strlcpy(opts, "no      yes", sizeof(opts));
	opt_row = n + 2;
	opt_block_w = cw + (cw > 0 ? gap : 0) + (int)strlen(opts) * cell;
	opt_cells = (opt_block_w + cell - 1) / cell;

	for (i = 0; i < n; i++)
	{
		int len = (int)strlen(lines[i]);
		if (len > maxw)
		{
			maxw = len;
		}
	}
	if (opt_cells > maxw)
	{
		maxw = opt_cells;
	}

	cols = maxw + 4;
	rows = n + 4;
	boxw = cols * cell;
	boxh = rows * cell;
	bx = (viddef.width - boxw) / 2;
	by = (viddef.height - boxh) / 2;
	if (bx < 0)
	{
		bx = 0;
	}
	if (by < 0)
	{
		by = 0;
	}

	R_DrawFill(bx, by, boxw, boxh, 0);

	for (r = 0; r < rows; r++)
	{
		for (c = 0; c < cols; c++)
		{
			int glyph;

			if (r == 0)
			{
				glyph = (c == 0) ? 1 : (c == cols - 1) ? 3 : 2;
			}
			else if (r == rows - 1)
			{
				glyph = (c == 0) ? 7 : (c == cols - 1) ? 9 : 8;
			}
			else
			{
				glyph = (c == 0) ? 4 : (c == cols - 1) ? 6 : 5;
			}
			R_DrawCharScaled(bx + c * cell, by + r * cell, glyph, ts);
		}
	}

	for (i = 0; i < n; i++)
	{
		int len = (int)strlen(lines[i]);
		int tx = bx + ((cols - len) / 2) * cell;
		int ty = by + (i + 1) * cell;
		if (len > 0)
		{
			Draw_String(tx, ty, lines[i], 8);
		}
	}

	opt_block_x = bx + (boxw - opt_block_w) / 2;
	if (opt_block_x < bx + cell)
	{
		opt_block_x = bx + cell;
	}
	opts_x = opt_block_x + cw + (cw > 0 ? gap : 0);
	Draw_String(opts_x, by + opt_row * cell, opts, 8);

	if (ctype > 0)
	{
		/* YES starts 8 cells into "no      yes". */
		selected_yes = (menu->cursor == 1);
		if (selected_yes)
		{
			curx = opts_x + 8 * cell - gap - cw;
		}
		else
		{
			curx = opt_block_x;
		}
		cury = by + opt_row * cell + (cell - chh) / 2;
		if (cury < by + opt_row * cell)
		{
			cury = by + opt_row * cell;
		}
		if (ctype == 1)
		{
			R_DrawCharScaled(curx, cury, 12 + ((uis.realtime / 250) & 1), ts);
		}
		else if (ctype == 2)
		{
			R_DrawPicScaled(curx, cury, pic, ts);
		}
		else
		{
			Draw_String(curx, cury, spec, 8);
		}
	}
}

static void
UI_LoadAction_Draw(menuFrameWork_t *menu)
{
	const char *lines[4];
	const char *spec = NULL;
	const char *labels[2] = { "load", "delete" };
	char pic[64];
	int ctype = 0;
	int cw = 0;
	int chh = 0;
	int n = 0;
	int i = 0;
	int maxw = 0;
	int rows = 0;
	int cols = 0;
	int opt_cells = 0;
	int opt_block_w = 0;
	int opt_block_x = 0;
	int opt_x = 0;
	float ts = SCR_GetMenuTextScale();
	int cell = (int)(8.0f * ts);
	int gap = 0;
	int boxw = 0;
	int boxh = 0;
	int bx = 0;
	int by = 0;
	int r = 0;
	int c = 0;
	int curx = 0;
	int cury = 0;
	int sel = 0;

	if (!menu)
	{
		return;
	}
	if (cell < 1)
	{
		cell = 1;
	}
	gap = cell;

	lines[n++] = ui_load_line1;
	if (ui_load_line2[0])
	{
		lines[n++] = ui_load_line2;
	}

	spec = menu->cursorName ? menu->cursorName : uis.cursorText;
	ctype = UI_ResolveCursor(spec, pic, sizeof(pic), ts, &cw, &chh);
	opt_block_w = cw + (cw > 0 ? gap : 0) + 6 * cell;
	opt_cells = (opt_block_w + cell - 1) / cell;

	for (i = 0; i < n; i++)
	{
		int len = (int)strlen(lines[i]);
		if (len > maxw)
		{
			maxw = len;
		}
	}
	if (opt_cells > maxw)
	{
		maxw = opt_cells;
	}

	cols = maxw + 4;
	rows = n + 5;
	boxw = cols * cell;
	boxh = rows * cell;
	bx = (viddef.width - boxw) / 2;
	by = (viddef.height - boxh) / 2;
	if (bx < 0)
	{
		bx = 0;
	}
	if (by < 0)
	{
		by = 0;
	}

	R_DrawFill(bx, by, boxw, boxh, 0);

	for (r = 0; r < rows; r++)
	{
		for (c = 0; c < cols; c++)
		{
			int glyph;

			if (r == 0)
			{
				glyph = (c == 0) ? 1 : (c == cols - 1) ? 3 : 2;
			}
			else if (r == rows - 1)
			{
				glyph = (c == 0) ? 7 : (c == cols - 1) ? 9 : 8;
			}
			else
			{
				glyph = (c == 0) ? 4 : (c == cols - 1) ? 6 : 5;
			}
			R_DrawCharScaled(bx + c * cell, by + r * cell, glyph, ts);
		}
	}

	for (i = 0; i < n; i++)
	{
		int len = (int)strlen(lines[i]);
		int tx = bx + ((cols - len) / 2) * cell;
		int ty = by + (i + 1) * cell;
		if (len > 0)
		{
			Draw_String(tx, ty, lines[i], 8);
		}
	}

	opt_block_x = bx + (boxw - opt_block_w) / 2;
	if (opt_block_x < bx + cell)
	{
		opt_block_x = bx + cell;
	}
	opt_x = opt_block_x + cw + (cw > 0 ? gap : 0);

	for (i = 0; i < 2; i++)
	{
		int ty = by + (n + 2 + i) * cell;
		Draw_String(opt_x, ty, labels[i], 8);
	}

	if (ctype > 0)
	{
		sel = (menu->cursor == 1) ? 1 : 0;
		curx = opt_block_x;
		cury = by + (n + 2 + sel) * cell + (cell - chh) / 2;
		if (cury < by + (n + 2 + sel) * cell)
		{
			cury = by + (n + 2 + sel) * cell;
		}
		if (ctype == 1)
		{
			R_DrawCharScaled(curx, cury, 12 + ((uis.realtime / 250) & 1), ts);
		}
		else if (ctype == 2)
		{
			R_DrawPicScaled(curx, cury, pic, ts);
		}
		else
		{
			Draw_String(curx, cury, spec, 8);
		}
	}
}

// ========================================================================
// WIDGET DRAWING
// ========================================================================

void Separator_Draw(menuCommon_t *item) {
    if (!item->name) return;
    float scale = SCR_GetMenuTextScale();
    int cw = item->parent->spacing.char_w ? item->parent->spacing.char_w : uis.spacing.char_w;
    int len = strlen(item->name);
    Draw_String(UI_LabelX(item, len, cw, scale), item->y, item->name, cw);
}

void Action_Draw(menuCommon_t *item) {
	menuAction_t *a = (menuAction_t *)item;
	float scale = SCR_GetMenuTextScale();
	int cw = a->generic.parent->spacing.char_w ? a->generic.parent->spacing.char_w : uis.spacing.char_w;
	int len = strlen(a->generic.name);
	Draw_String(UI_LabelX(item, len, cw, scale), a->generic.y, a->generic.name, cw);
}

void Slider_Draw(menuCommon_t *item) {
	menuSlider_t *s = (menuSlider_t *)item;
	float scale = SCR_GetMenuTextScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int len = strlen(s->generic.name);

	Draw_String(UI_LabelX(item, len, cw, scale), s->generic.y, s->generic.name, cw);

	if (s->cvarname) s->curvalue = Cvar_VariableValue(s->cvarname);
	char val_buf[64];
	Com_sprintf(val_buf, sizeof(val_buf), "%.4f", s->curvalue);
	Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, val_buf, cw);
}

void SpinControl_Draw(menuCommon_t *item) {
	menuSpinControl_t *s = (menuSpinControl_t *)item;
	float scale = SCR_GetMenuTextScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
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
	} else if (s->generic.type == MTYPE_TOGGLE) {
		/* Toggles are boolean even if a config/cvar holds a
		   fractional or >1 value (e.g. r_flare 0.75). */
		cur_idx = (v != 0.0f) ? 1 : 0;
	} else {
		cur_idx = (int)v;
	}

	if (s->generic.type == MTYPE_BITFIELD) cur_idx = ((int)v & s->mask) ? 1 : 0;

	// Safety check for itemnames index
	if (s->itemnames && cur_idx >= 0 && cur_idx < s->numItems) {
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, s->itemnames[cur_idx], cw);
	} else if (s->itemnames && s->numItems > 0) {
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, "???", cw);
	} else {
		char val_buf[128];
		Com_sprintf(val_buf, sizeof(val_buf), "%.1f", v);
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, val_buf, cw);
	}
}

void Field_Draw(menuCommon_t *item) {
	menuField_t *f = (menuField_t *)item;
	float scale = SCR_GetMenuTextScale();
	int cw = f->generic.parent->spacing.char_w ? f->generic.parent->spacing.char_w : uis.spacing.char_w;
	int len = strlen(f->generic.name);
	int vx = 0;
	int start = 0;
	int vlen = 0;
	char vis[32];
	qboolean focused = false;

	Draw_String(UI_LabelX(item, len, cw, scale), f->generic.y, f->generic.name, cw);

	vx = (int)(UI_ValueX(item, len, cw, scale));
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
	const char *pic = NULL;
	int bx = 0;
	int by = 0;
	int bw = 0;
	int bh = 0;
	int sw = 0;
	int sh = 0;
	static char sel[128];

	if (!b->picName) return;
	UI_BitmapBox(item, &bx, &by, &bw, &bh);
	pic = UI_BitmapPic(b);
	/* Original _sel swap: focused bitmap shows <pic>_sel when it exists.
	   $-references (skin preview) and missing assets keep the base pic. */
	if (b->picName[0] != '$' && b->cmd && !(item->flags & QMF_DISABLED) &&
		item->parent &&
		item->parent->cursor >= 0 && item->parent->cursor < item->parent->nitems &&
		item->parent->items[item->parent->cursor] == (void *)item) {
		Com_sprintf(sel, sizeof(sel), "%s_sel", b->picName);
		R_DrawGetPicSize(&sw, &sh, sel);
		if (sw > 0) pic = sel;
	}
	if (bw > 0) {
		R_DrawPicScaled(bx, by, pic, scale);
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
	char **grown;
	char *copy;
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
				int newcap = cap ? cap * 2 : 8;
				grown = names ? Z_Realloc(names, newcap * sizeof(*names)) :
					Z_TagMalloc(newcap * sizeof(*names), TAG_UI);
				if (!grown) break;
				names = grown;
				cap = newcap;
			}
			copy = UI_CopyString(base);
			if (!copy) break;
			names[n++] = copy;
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

/* Availability probes for the player setup menu. */
static qboolean UI_PlayerModelExists(const char *name) {
	char probe[MAX_QPATH];
	if (!name || !*name) return false;
#ifdef WITH_MCMD2
	Com_sprintf(probe, sizeof(probe), "players/%s/tris.mcmd2", name);
	if (FS_FileExists(probe)) return true;
#endif
	Com_sprintf(probe, sizeof(probe), "players/%s/tris.md2", name);
	return FS_FileExists(probe) ? true : false;
}

static qboolean UI_PlayerSkinExists(const char *model, const char *skin) {
	static const char *exts[] = { "pvr", "dds", "pcx", NULL };
	char probe[MAX_QPATH];
	int e = 0;
	if (!model || !*model || !skin || !*skin) return false;
	for (e = 0; exts[e]; e++) {
		Com_sprintf(probe, sizeof(probe), "players/%s/%s.%s", model, skin, exts[e]);
		if (FS_FileExists(probe)) return true;
	}
	return false;
}

/* Append a lowercase, case-insensitively unique entry to a name list. */
static void UI_AddName(char ***names, int *count, int *cap, const char *name) {
	char *copy = NULL;
	int i = 0;
	if (!name || !*name) return;
	for (i = 0; i < *count; i++)
		if ((*names)[i] && !Q_stricmp((*names)[i], name)) return;
	if (*count >= *cap) {
		int newcap = *cap ? *cap * 2 : 8;
		char **grown = *names ? Z_Realloc(*names, newcap * sizeof(*grown)) :
			Z_TagMalloc(newcap * sizeof(*grown), TAG_UI);
		if (!grown) return;
		*names = grown;
		*cap = newcap;
	}
	copy = UI_CopyString(name);
	if (!copy) return;
	Q_strlwr(copy);
	(*names)[(*count)++] = copy;
}

/* Player model dirs under players/ with a tris model and >= 1 iconned
   skin. Icons (<skin>_i.<ext>) define the skin set, like q2repro.
   Standard models are always probed explicitly as a fallback: on
   Dreamcast the ISO directory enumerator has had bugs that made a raw
   directory scan return nothing, which left the model row empty. */
int UI_ScanPlayerModels(char ***out) {
	static const char *known[] = { "male", "female", "cyborg", NULL };
	char **found = NULL;
	int nfound = 0;
	char **models = NULL;
	int nmodels = 0;
	int cap = 0;
	int i = 0;
	*out = NULL;
	nfound = UI_ScanDir("players", "*", &found);
	for (i = 0; i < nfound && found[i]; i++) {
		if (!strcmp(found[i], ".") || !strcmp(found[i], "..")) continue;
		if (UI_PlayerModelExists(found[i]))
			UI_AddName(&models, &nmodels, &cap, found[i]);
	}
	UI_FreeNameList(found, nfound);
	for (i = 0; known[i]; i++)
		if (UI_PlayerModelExists(known[i]))
			UI_AddName(&models, &nmodels, &cap, known[i]);
	if (nmodels > 1) qsort(models, nmodels, sizeof(*models), UI_NameCmp);
	*out = models;
	return nmodels;
}

/* Skin names of one model: files <skin>_i.<ext> with an existing body.
   Cooked and source extensions both count. The icon match is
   case-insensitive because ISO9660 entries may come back upper-case. */
int UI_ScanModelSkins(const char *model, char ***out) {
	static const struct {
		const char *model;
		const char *skins[16];
	} known[] = {
		{ "male", { "cipher", "claymore", "flak", "grunt", "howitzer",
			"major", "nightops", "pointman", "psycho", "rampage",
			"razor", "recon", "scout", "sniper", "viper", NULL } },
		{ "female", { "athena", "brianna", "cobalt", "ensign", "jezebel",
			"jungle", "lotus", "stiletto", "venus", "voodoo", NULL } },
		{ "cyborg", { "oni911", "ps9000", "tyr574", NULL } },
		{ NULL, { NULL } }
	};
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
	/* Keep the usual scan narrow (only icon files) so the transient
	 * directory list stays tiny on DC; retry upper-case ISO names and
	 * finally all entries only if neither icon pattern matched. */
	nfound = UI_ScanDir(subdir, "*_i.*", &found);
	if (nfound == 0)
		nfound = UI_ScanDir(subdir, "*_I.*", &found);
	if (nfound == 0)
		nfound = UI_ScanDir(subdir, "*", &found);
	for (i = 0; i < nfound && found[i]; i++) {
		char *us = NULL;
		char name[64];
		size_t nlen = 0;
		us = Q_strcasestr(found[i], "_i.");
		if (!us || us == found[i]) continue;
		nlen = (size_t)(us - found[i]);
		if (nlen >= sizeof(name)) continue;
		memcpy(name, found[i], nlen);
		name[nlen] = 0;
		Q_strlwr(name);
		if (!UI_PlayerSkinExists(model, name)) continue;
		UI_AddName(&skins, &nskins, &cap, name);
	}
	UI_FreeNameList(found, nfound);
	/* Defensive fallback if directory enumeration returned no icons. */
	if (nskins == 0) {
		for (i = 0; known[i].model; i++) {
			int j = 0;
			if (Q_stricmp(known[i].model, model)) continue;
			for (j = 0; known[i].skins[j]; j++)
				if (UI_PlayerSkinExists(model, known[i].skins[j]))
					UI_AddName(&skins, &nskins, &cap, known[i].skins[j]);
			break;
		}
	}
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
	float scale = SCR_GetMenuTextScale();
	int cw = k->generic.parent->spacing.char_w ? k->generic.parent->spacing.char_w : uis.spacing.char_w;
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
	Draw_String(UI_ValueX(item, len, cw, scale), k->generic.y, keyName, cw);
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
	float scale = SCR_GetMenuTextScale();
	int cw = s->generic.parent->spacing.char_w ? s->generic.parent->spacing.char_w : uis.spacing.char_w;
	int len = strlen(s->generic.name);
	int cur_idx = UI_ModelSkinCur(s);

	Draw_String(UI_LabelX(item, len, cw, scale), s->generic.y, s->generic.name, cw);

	if (s->items && cur_idx >= 0 && cur_idx < s->nitems) {
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, s->items[cur_idx], cw);
	} else if (s->nitems > 0) {
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, "???", cw);
	} else {
		Draw_String(UI_ValueX(item, len, cw, scale), s->generic.y, "none", cw);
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
					} else if (item->type == MTYPE_TOGGLE) {
						cur_idx = (v != 0.0f) ? 1 : 0;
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

/* Value column honoring long labels: the classic fixed offset from the
   cell center, pushed right (one glyph gap) when the label rendered at
   text scale would run into it. Short labels keep the classic look. */
static int UI_ValueX(menuCommon_t *item, int len, int cw, float tscale) {
	int isx = 0;
	int center_x = 0;
	int label_end = 0;
	int vx = 0;
	int need = 0;
	if (item && item->parent)
		isx = item->parent->spacing.val_spacing_x ?
			item->parent->spacing.val_spacing_x : uis.spacing.val_spacing_x;
	else
		isx = uis.spacing.val_spacing_x;
	center_x = UI_CellCenterX(item);
	label_end = UI_LabelX(item, len, cw, tscale) + (int)(len * cw * tscale);
	vx = center_x + (int)(isx * tscale);
	need = label_end + (int)(8 * tscale);
	if (vx < need)
		vx = need;
	return vx;
}

/* Text-kind rows (draw glyphs): everything except bitmaps, the model
   preview and blank spacers. Named separators draw text. */
static qboolean UI_IsTextRow(menuCommon_t *item) {
	if (!item)
		return false;
	if (item->type == MTYPE_BITMAP || item->type == MTYPE_MODEL)
		return false;
	if (item->type == MTYPE_SEPARATOR && !item->name)
		return false;
	return true;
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
static void UI_PlacePinned(menuFrameWork_t *menu, menuCommon_t *item, float scale, float tscale, int margin, int origin_y) {
	int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
	int cw = menu->spacing.char_w ? menu->spacing.char_w : uis.spacing.char_w;
	int bw = 0;
	int bh = 0;
	int len = 0;
	if (ih < 8)
		ih = 8;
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
		bw = (int)(len * cw * tscale);
		bh = (int)(ih * tscale);
	}
	if (item->halign == MA_LEFT) item->x = margin;
	else if (item->halign == MA_RIGHT) item->x = viddef.width - margin - bw;
	else item->x = (viddef.width - bw) / 2;
	item->width = bw;
	if (item->valign == MA_TOP) item->y = origin_y;
	else item->y = viddef.height - margin - UI_MenuPadY() - bh;
	item->height = bh;
}

void Menu_Size(menuFrameWork_t *menu) {
	float scale = SCR_GetMenuScale();
	float tscale = SCR_GetMenuTextScale();
	int ih = menu->spacing.item_h ? menu->spacing.item_h : uis.spacing.item_h;
	int isy = menu->spacing.item_spacing_y ? menu->spacing.item_spacing_y : uis.spacing.item_spacing_y;
	/* Text rows draw 8px glyphs: a smaller box overlaps the next row.
	   Bitmap/model rows size from their asset and are untouched. */
	if (ih < 8)
		ih = 8;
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
	int sep_adv = 0;
	float gscale = 0;
	int has_text = 0;
	int ti = 0;
	int pic_w = 0;
	int pic_h = 0;
	int bot = 0;
	int my = 0;
	int pad_top = 0;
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

	/* CRT safe-area: the flow starts below the top overscan pad so the
	   first row is never hidden on a TV. */
	pad_top = UI_MenuPadY();
	if (y < pad_top) y = pad_top;
	menu->sized_pady = pad_top;

	/* Margin in px (x scale); menu value wins, 0 falls back to global. */
	margin = (int)(((menu->spacing.margin ? menu->spacing.margin : uis.spacing.margin)) * scale);
	if (margin < 0) margin = 0;

	/* Gap scale follows content: menus with text rows need
	   tscale-sized gaps/blank lines, bitmap-only menus keep
	   menu-scale gaps so pics don't drift apart. */
	has_text = 0;
	for (ti = 0; ti < menu->nitems; ti++)
	{
		if (UI_IsTextRow((menuCommon_t *)menu->items[ti]))
		{
			has_text = 1;
			break;
		}
	}
	gscale = has_text ? tscale : scale;

	/* Pinned overlays don't participate in flow. */
	for (i = 0; i < menu->nitems; i++) {
		item = (menuCommon_t *)menu->items[i];
		if (item->valign != MA_MIDDLE)
			UI_PlacePinned(menu, item, scale, tscale, margin, y);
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
				/* Text rows follow the text scale so glyphs fit. */
				item_h = ih * tscale;
			}
			item->height = item_h;

			if (item->type == MTYPE_SEPARATOR && !item->name && has_text)
				y += (menu->compact ? ih : ih + isy) * gscale;
			else if (item->type == MTYPE_SEPARATOR && !item->name)
				y += (menu->compact ? (isy / 2) : isy) * scale;
			else if (item->type == MTYPE_SEPARATOR)
			{
				/* Named separators draw text: reserve a glyph row. */
				sep_adv = menu->compact ? (isy / 2) : isy;
				if (sep_adv < 8)
					sep_adv = 8;
				y += sep_adv * gscale;
			}
			else
				y += item_h + (menu->compact ? 0 : isy * gscale);
		}
		menu->sized_w = viddef.width;
		menu->sized_h = viddef.height;
		menu->sized_scale = scale;
		menu->sized_tscale = tscale;
		menu->content_h = y;
		return;
	}

	/* Grid flow: auto-place + explicit cells, then per-row heights.
	   Columns share the width equally unless grid_weight[] holds
	   proportions (e.g. grid 40 60). */
	cols = menu->grid_cols;
	pad_x = menu->grid_pad_x ? (int)(menu->grid_pad_x * scale) : (int)(8 * scale);
	pad_y = menu->grid_pad_y ? (int)(menu->grid_pad_y * scale) : (int)(isy * gscale);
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
			} else if (item->type == MTYPE_SEPARATOR && !item->name) {
				if (has_text)
					item_h = (int)((menu->compact ? ih : ih + isy) * gscale);
				else
					item_h = (int)((menu->compact ? (isy / 2) : isy) * scale);
			} else if (item->type == MTYPE_SEPARATOR) {
				/* Named separators draw text: reserve a glyph row. */
				sep_adv = menu->compact ? (isy / 2) : isy;
				if (sep_adv < 8)
					sep_adv = 8;
				item_h = (int)(sep_adv * gscale);
			} else if (item->type == MTYPE_MODEL) {
#ifdef PLATFORM_PC
				item_h = (int)(168 * scale);
#else
				item_h = 0;
#endif
			} else {
				item_h = (int)(ih * tscale);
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
		menu->sized_scale = scale;
		menu->sized_tscale = tscale;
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
			} else if (item->type == MTYPE_SEPARATOR && !item->name) {
				if (has_text)
					item_h = (int)((menu->compact ? ih : ih + isy) * gscale);
				else
					item_h = (int)((menu->compact ? (isy / 2) : isy) * scale);
			} else if (item->type == MTYPE_SEPARATOR) {
				/* Named separators draw text: reserve a glyph row. */
				sep_adv = menu->compact ? (isy / 2) : isy;
				if (sep_adv < 8)
					sep_adv = 8;
				item_h = (int)(sep_adv * gscale);
			} else if (item->type == MTYPE_MODEL) {
#ifdef PLATFORM_PC
				item_h = (int)(168 * scale);
#else
				item_h = 0;
#endif
			} else {
				item_h = (int)(ih * tscale);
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
		menu->sized_scale = scale;
		menu->sized_tscale = tscale;
}

static void UI_ClampScrollToCursor(menuFrameWork_t *menu) {
	menuCommon_t *item = NULL;
	int top = 0;
	int bottom = 0;
	int maxscroll = 0;
	int j = 0;
	int pad = 0;
	int view_top = 0;
	int view_bottom = 0;
	qboolean below = false;
	qboolean above = false;
	if (!menu || menu->nitems <= 0) return;
	if (menu->cursor < 0) menu->cursor = 0;
	if (menu->cursor >= menu->nitems) menu->cursor = menu->nitems - 1;
	/* CRT safe-area: the cursor must stay inside the unclipped viewport,
	   below the fixed header so scrolled rows never cover the title. */
	pad = UI_MenuPadY();
	view_top = UI_HeaderBottom(menu);
	view_bottom = viddef.height - pad;
	if (view_bottom < view_top + 40) view_bottom = view_top + 40;
	if (menu->content_h <= view_bottom - view_top) {
		menu->scroll = 0;
		return;
	}
	if (menu->scroll < 0) menu->scroll = 0;
	maxscroll = menu->content_h - view_bottom;
	if (menu->scroll > maxscroll) menu->scroll = maxscroll;
	item = (menuCommon_t *)menu->items[menu->cursor];
	top = item->y;
	bottom = item->y + item->height;
	if (top - menu->scroll < view_top) menu->scroll = top - view_top;
	else if (bottom - menu->scroll > view_bottom)
		menu->scroll = bottom - view_bottom;
	if (menu->scroll < 0) menu->scroll = 0;
	if (menu->scroll > maxscroll) menu->scroll = maxscroll;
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
	float tscale = SCR_GetMenuTextScale();
	float cs = 0;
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
	const char *spec = NULL;
	qboolean want_glyph = false;
	qboolean want_none = false;
	int edge = 0;
	int n = 0;
	int pad_top = 0;
	int pad_bottom = 0;
	int pad_x = 0;
	int clip_top = 0;

	/* Cached layout: recompute on resolution, scale or safe-area change. */
	if (menu->sized_w != viddef.width || menu->sized_h != viddef.height ||
		menu->sized_scale != scale || menu->sized_tscale != tscale ||
		menu->sized_pady != UI_MenuPadY())
		Menu_Size(menu);

	/* Keep the cursor visible: the scroll window follows it. */
	UI_ClampScrollToCursor(menu);
	yoff = menu->scroll;
	pad_top = UI_MenuPadY();
	pad_bottom = pad_top;
	pad_x = UI_MenuPadX();
	clip_top = UI_HeaderBottom(menu);

	// 1. Banner
	y = 20 * scale;
	if (y < pad_top) y = pad_top;
	if (menu->bannerName) {
		w = 0;
		h = 0;
		R_DrawGetPicSize(&w, &h, menu->bannerName);
		if (w > 0) {
			R_DrawPicScaled((viddef.width - w * scale) / 2, y, menu->bannerName, scale);
		}
	} else if (menu->title) {
		Draw_String((viddef.width - strlen(menu->title) * cw * tscale) / 2, y, menu->title, cw);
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
		if (iy + item->height <= clip_top) continue;
		if (iy >= viddef.height - pad_bottom) break;
		item->y = iy;

		// Draw Cursor (per-menu spec, NULL = global).
		// "glyph" = original submenu cursor (conchars 12/13 blink),
		// "none" = hidden, otherwise an animated pic series whose
		// trailing digits are the frame slot ("m_cursor0"), with a
		// literal-text fallback when no pics match.
		if (i == menu->cursor) {
			spec = menu->cursorName ? menu->cursorName : uis.cursorText;
			want_glyph = spec && !strcmp(spec, "glyph");
			want_none = !spec || !*spec || !strcmp(spec, "none");
			cursor_w = 0;
			ch = 0;
			frame = (int)(uis.realtime / 100) % 15;
			cursor_x = 0;
			cursorName[0] = 0;
			edge = 0;
			n = 0;

			if (item->type == MTYPE_BITMAP) {
				UI_BitmapBox(item, &bx, &by, &pic_w, &pic_h);
				edge = bx;
			} else {
				text_len = item->name ? strlen(item->name) : 0;
				edge = UI_LabelX(item, text_len, cw, tscale);
			}

			/* Cursor tracks its row kind: bitmap rows use menu scale,
			   text rows use the text scale. */
			cs = (item->type == MTYPE_BITMAP) ? scale : tscale;

			if (!want_none) {
				if (want_glyph) {
					cursor_w = 8;
					ch = 8;
				} else {
					n = strlen(spec);
					while (n > 0 && spec[n - 1] >= '0' && spec[n - 1] <= '9') n--;
					if (n > 0 && n < 60) {
						memcpy(cursorName, spec, n);
						cursorName[n] = 0;
						Com_sprintf(cursorName + n, sizeof(cursorName) - n, "%d", frame);
						R_DrawGetPicSize(&cursor_w, &ch, cursorName);
						if (cursor_w <= 0 && frame > 0) {
							Com_sprintf(cursorName + n, sizeof(cursorName) - n, "0");
							R_DrawGetPicSize(&cursor_w, &ch, cursorName);
						}
					}
					if (cursor_w <= 0) cursorName[0] = 0;
				}
				cursor_x = edge - (cursor_w * cs) - (8 * cs);
			}

			if (cursor_x < 0) cursor_x = 4 * cs;

			if (want_none) {
				/* hidden */
			} else if (want_glyph && item->type == MTYPE_BITMAP) {
				/* Bitmaps already flag focus via their _sel swap
				   (original Menu_Draw skipped them too). */
			} else if (want_glyph) {
				/* Top-aligned with the text row (original Menu_Draw
				   drew at menu->y + item->y, not centered: text rows
				   are 8*scale tall and Menu_Size guarantees the box
				   fits them, so this matches the glyph origin). */
				R_DrawCharScaled(cursor_x, item->y,
					12 + ((uis.realtime / 250) & 1), cs);
			} else if (cursor_w > 0) {
				R_DrawPicScaled(cursor_x, item->y + (item->height / 2) - (ch * cs) / 2, cursorName, cs);
			} else {
				Draw_String(cursor_x, item->y, spec, cw);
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

	// Scroll markers (conchars-safe glyphs), inside the safe area.
	if (menu->content_h > viddef.height - pad_top - pad_bottom) {
		if (menu->scroll > 0)
			Draw_String(viddef.width - pad_x - 2 * cw * tscale, pad_top + 2 * tscale, "^", cw);
		if (menu->scroll + viddef.height - pad_bottom < menu->content_h)
			Draw_String(viddef.width - pad_x - 2 * cw * tscale, viddef.height - pad_bottom - 10 * tscale, "v", cw);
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

// Command: menu_loadgame (game DLL, single-player death: open the load
// menu so the run can continue from a checkpoint/slot; the dev menu has
// no loadgame section, fall back to main there).
void UI_Menu_LoadGame_f(void) {
	menuFrameWork_t *m = UI_FindMenu("loadgame");
	if (m) {
		UI_PushMenu(m);
		S_StartLocalSound("misc/menu1.wav");
	} else {
		UI_Menu_Main_f();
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
	Com_Printf("menu '%s': nitems=%d cursor=%d scroll=%d content_h=%d grid=%d sized=%dx%d scale=%.2f tscale=%.2f\n",
		active->name ? active->name : "?", active->nitems, active->cursor,
		active->scroll, active->content_h, active->grid_cols,
		active->sized_w, active->sized_h,
		SCR_GetMenuScale(), SCR_GetMenuTextScale());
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
	ui_load_pending = false;
	ui_vmu_delete_pending = -1;
	ui_vmu_delete_gen = 0;
	cls.key_dest = key_game;
	Key_MarkAllUp(); 
	
	// Unpause
	cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
	if (maxclients && maxclients->value == 1) {
		Cvar_Set("paused", "0");
	}
}

static void UI_Precache(void) {
	int w = 0;
	int h = 0;
	int i = 0;
	menuFrameWork_t *m = NULL;
	menuCommon_t *it = NULL;
	menuBitmap_t *b = NULL;
	char sel[128];
	char name[32];
	for (i = 0; i < 15; i++) {
		Com_sprintf(name, sizeof(name), "m_cursor%i", i);
		R_DrawGetPicSize(&w, &h, name);
	}
	/* Focused bitmap variants (<pic>_sel), probed like the draw path. */
	for (m = ui_menus; m; m = m->next) {
		if (!m->items) continue;
		for (i = 0; i < m->nitems; i++) {
			it = (menuCommon_t *)m->items[i];
			if (!it || it->type != MTYPE_BITMAP) continue;
			b = (menuBitmap_t *)it;
			if (!b->picName || b->picName[0] == '$') continue;
			R_DrawGetPicSize(&w, &h, b->picName);
			/* Only selectable bitmaps can ever show the _sel variant;
			 * decorative art (plaque, logo) has no _sel asset and
			 * probing it only logged bogus load failures. */
			if (!b->cmd || (it->flags & QMF_DISABLED)) continue;
			Com_sprintf(sel, sizeof(sel), "%s_sel", b->picName);
			R_DrawGetPicSize(&w, &h, sel);
		}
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

	// Load the script
	UI_LoadScript();

	// Precache cursor + _sel variants (needs the parsed menus)
	UI_Precache();
	
	Cmd_AddCommand("togglemenu", UI_Menu_Main_f);
	Cmd_AddCommand("menu_main", UI_Menu_Main_f);
	Cmd_AddCommand("menu_loadgame", UI_Menu_LoadGame_f);
	Cmd_AddCommand("pushmenu", UI_Menu_Push_f);
	Cmd_AddCommand("popmenu", UI_Menu_Pop_f);
	Cmd_AddCommand("menu_load", UI_Menu_Load_f);
	Cmd_AddCommand("menu_goto", UI_Menu_Goto_f);
	Cmd_AddCommand("menu_key", UI_Menu_Key_f);
	Cmd_AddCommand("menu_info", UI_Menu_Info_f);
	Cmd_AddCommand("forcemenuoff", UI_ForceMenuOff);
	Cmd_AddCommand("ui_vmu_refresh", UI_VMU_Refresh_f);
	Cmd_AddCommand("ui_vmu_save", UI_VMU_Save_f);
	Cmd_AddCommand("ui_vmu_load", UI_VMU_Load_f);
	Cmd_AddCommand("ui_vmu_start_load", UI_VMU_StartLoad_f);
	Cmd_AddCommand("ui_vmu_ask_delete", UI_VMU_AskDelete_f);
	Cmd_AddCommand("ui_vmu_delete_wait", UI_VMU_DeleteWait_f);
	Cmd_AddCommand("ui_vmu_result", UI_VMU_Result_f);
}

void UI_Shutdown(void) {
	menu_depth = 0;
}

void UI_Draw(void) {
	Metrics_Begin("M_Draw");
	UI_VMU_PollPendingLoad();
	UI_VMU_PollScan();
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

	if (active->confirm_modal && menu_depth > 1)
	{
		menuFrameWork_t *under = menu_stack[menu_depth - 2];
		if (under)
		{
			if (!under->draw) under->draw = Menu_Draw;
			under->draw(under);
		}
	}
	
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

qboolean UI_KeyWaitActive(void) {
	if (menu_depth <= 0) return false;
	if (!menu_stack[menu_depth - 1]) return false;
	return menu_stack[menu_depth - 1]->keywait ? true : false;
}

void UI_Key_Event(int key) {
	menuFrameWork_t *active = NULL;
	menuCommon_t *item = NULL;
	menuSound_t s = QMS_NOTHANDLED;
	int i;
	qboolean found;
	if (menu_depth <= 0) return;
	active = menu_stack[menu_depth - 1];

	if (active->confirm_modal)
	{
		if (key == K_ESCAPE || key == K_BTN_EAST || key == K_BTN_BACK)
		{
			UI_PopMenu();
			S_StartLocalSound("misc/menu3.wav");
			return;
		}
		if (key == K_UPARROW || key == K_DOWNARROW ||
			key == K_LEFTARROW || key == K_RIGHTARROW ||
			key == K_DPAD_UP || key == K_DPAD_DOWN ||
			key == K_DPAD_LEFT || key == K_DPAD_RIGHT)
		{
			active->cursor = (active->cursor == 0) ? 1 : 0;
			S_StartLocalSound("misc/menu2.wav");
			return;
		}
		if (IsConfirmKey(key))
		{
			qboolean silent = false;

			if ((active->cursor >= 0) && (active->cursor < active->nitems))
			{
				menuAction_t *a = (menuAction_t *)active->items[active->cursor];
				if (a && a->cmd)
				{
					if (strstr(a->cmd, "ui_vmu_ask_delete") ||
						strstr(a->cmd, "ui_vmu_start_load"))
					{
						silent = true;
					}
					Cbuf_AddText(a->cmd);
					Cbuf_AddText("\n");
				}
			}
			if (!silent)
			{
				S_StartLocalSound("misc/menu1.wav");
			}
		}
		return;
	}

	// Handle key assignment before navigation/back handling so every key
	// (including D-pad, controller B/Back and triggers) can be captured.
	if (active->keywait) {
		if (active->cursor >= 0 && active->cursor < active->nitems) {
			item = (menuCommon_t *)active->items[active->cursor];
			if (item->type == MTYPE_KEYBIND && key != K_ESCAPE) {
				Key_SetBinding(key, ((menuKeybind_t *)item)->cmd);
				S_StartLocalSound("misc/menu2.wav");
			}
		}
		active->keywait = false;
		return;
	}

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
			found = false;
			for (i = 0; i < active->nitems; i++) {
				active->cursor--;
				if (active->cursor < 0) active->cursor = active->nitems - 1;
				if (UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor])) {
					found = true;
					break;
				}
			}
			if (found) S_StartLocalSound("misc/menu2.wav");
			return;
		}

		// Down (Arrow, D-Pad Down)
		if (key == K_DOWNARROW || key == K_DPAD_DOWN) {
			found = false;
			for (i = 0; i < active->nitems; i++) {
				active->cursor++;
				if (active->cursor >= active->nitems) active->cursor = 0;
				if (UI_IsItemSelectable((menuCommon_t *)active->items[active->cursor])) {
					found = true;
					break;
				}
			}
			if (found) S_StartLocalSound("misc/menu2.wav");
			return;
		}
	}

	if (active->cursor < 0 || active->cursor >= active->nitems) return;
	item = (menuCommon_t *)active->items[active->cursor];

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

	if ((s == QMS_IN) && (item->type == MTYPE_ACTION)) {
		menuAction_t *a = (menuAction_t *)item;
		if (a->cmd && (!strncmp(a->cmd, "ui_vmu_save ", 12) ||
			!strncmp(a->cmd, "ui_vmu_load ", 12))) {
			s = QMS_SILENT; /* modal/result sound plays instead */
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

qboolean menu_startdemoloop = false;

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
