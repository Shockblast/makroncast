/*
 * Makroncast - flare editor: selection state + command registration.
 *
 * PC-only (FLARE_EDITOR). Registered from R_RegisterShared so the
 * commands exist wherever the renderer runs on PC.
 */

#include "ed_local.h"

int ed_selected = -1;
int ed_values[MAX_FLARES];

/* Property clipboard (flare_copy / flare_paste). */
byte ed_clip_color[3] = {255, 240, 200};
int ed_clip_size = 20;
int ed_clip_variant = 0;
int ed_clip_value = 200;
qboolean ed_clip_valid = false;

/* Authoritative map name from the last R_LoadMapFlares call. */
static char ed_lastmap[MAX_QPATH];

void
ED_NoteMap(const char *mapname)
{
	if (mapname && mapname[0])
		Q_strlcpy(ed_lastmap, mapname, sizeof(ed_lastmap));
	else
		ed_lastmap[0] = '\0';
}

/* Command handlers live in ed_cmd.c / ed_pick.c (single definitions). */
void ED_FlarePick_f(void);
void ED_FlareAdd_f(void);
void ED_FlareAddCenter_f(void);
void ED_FlareAddAll_f(void);
void ED_FlareRemove_f(void);
void ED_FlareSet_f(void);
void ED_FlareCopy_f(void);
void ED_FlarePaste_f(void);
void ED_FlareNudge_f(void);
void ED_FlarePush_f(void);
void ED_FlareList_f(void);
void ED_FlareDedupe_f(void);
void ED_FlareSave_f(void);
void ED_FlareReload_f(void);

void
ED_Register(void)
{
	Cmd_AddCommand("flare_pick", ED_FlarePick_f);
	Cmd_AddCommand("flare_add", ED_FlareAdd_f);
	Cmd_AddCommand("flare_add_center", ED_FlareAddCenter_f);
	Cmd_AddCommand("flare_add_all", ED_FlareAddAll_f);
	Cmd_AddCommand("flare_remove", ED_FlareRemove_f);
	Cmd_AddCommand("flare_set", ED_FlareSet_f);
	Cmd_AddCommand("flare_copy", ED_FlareCopy_f);
	Cmd_AddCommand("flare_paste", ED_FlarePaste_f);
	Cmd_AddCommand("flare_nudge", ED_FlareNudge_f);
	Cmd_AddCommand("flare_push", ED_FlarePush_f);
	Cmd_AddCommand("flare_list", ED_FlareList_f);
	Cmd_AddCommand("flare_dedupe", ED_FlareDedupe_f);
	Cmd_AddCommand("flare_save", ED_FlareSave_f);
	Cmd_AddCommand("flare_reload", ED_FlareReload_f);
}

void
ED_MapName(char *out, int outsize)
{
	const char *name;
	const char *base;
	const char *dot;
	int len;

	/* The name the engine itself used to load the map. */
	if (ed_lastmap[0])
	{
		Q_strlcpy(out, ed_lastmap, outsize);
		return;
	}

	name = "";
	if (r_worldmodel && r_worldmodel->name[0])
		name = r_worldmodel->name;

	base = strrchr(name, '/');
	base = base ? base + 1 : name;
	dot = strrchr(base, '.');
	len = dot ? (int)(dot - base) : (int)strlen(base);

	if (len >= outsize)
		len = outsize - 1;

	memcpy(out, base, len);
	out[len] = '\0';
}

void
ED_PrintFlare(int idx)
{
	const mk_flare_entry_t *fl;
	vec3_t delta;
	float dist;

	if (idx < 0 || idx >= r_numflares || !r_flares)
	{
		Com_Printf("[FLARE-ED] No flare #%d.\n", idx);
		return;
	}

	fl = &r_flares[idx];
	VectorSubtract(fl->origin, r_origin, delta);
	dist = VectorLength(delta);

	Com_Printf("[FLARE-ED] #%d dist=%.0f origin=(%.2f %.2f %.2f) "
		"normal=(%.2f %.2f %.2f) color=(%d %d %d) size=%d "
		"value=%d variant=%d cluster=%d%s\n",
		idx, dist,
		fl->origin[0], fl->origin[1], fl->origin[2],
		fl->normal[0], fl->normal[1], fl->normal[2],
		fl->color[0], fl->color[1], fl->color[2],
		fl->size, ed_values[idx], fl->flags, fl->cluster,
		idx == ed_selected ? " [selected]" : "");
}
