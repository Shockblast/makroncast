/*
 * Makroncast - flare editor: console command handlers.
 *
 * PC-only (FLARE_EDITOR).
 */

#include "ed_local.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void ED_AddOne(const vec3_t center, const vec3_t normal,
		const byte rgb[3], int size, int variant, int value,
		int cluster);

/* Shared dedupe: brightest of each co-located group survives. */
static void ED_DedupeCore(float threshold, float dot_min,
		int *kept_out, int *removed_out);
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

/* Same exclusion set as the cooker (cook_flares.py EXCLUDE_FLAGS). */
#define ED_EXCLUDE_FLAGS (SURF_SKY | SURF_WARP | SURF_TRANS33 | \
		SURF_TRANS66 | SURF_FLOWING | SURF_NODRAW)

static void
ED_AddOne(const vec3_t center, const vec3_t normal,
		const byte rgb[3], int size, int variant, int value,
		int cluster)
{
	mk_flare_entry_t *fl;
	int idx;

	if (r_numflares >= MAX_FLARES)
	{
		Com_Printf("[FLARE-ED] Flare list full (%d).\n", MAX_FLARES);
		return;
	}

	idx = r_numflares;
	fl = &r_flares[idx];

	VectorMA(center, 2.0f, normal, fl->origin);
	VectorCopy(normal, fl->normal);
	fl->color[0] = rgb[0];
	fl->color[1] = rgb[1];
	fl->color[2] = rgb[2];
	fl->size = (uint8_t)(size < 0 ? 0 : size > 255 ? 255 : size);
	fl->cluster = (uint16_t)(cluster < 0 ? 0 : cluster);
	fl->flags = (uint16_t)(variant < 0 ? 0 : variant);
	ed_values[idx] = value;

	r_numflares++;
	r_flarefade[idx] = 1.0f;
	r_flarehide[idx] = 0;
	ed_selected = idx;

	ED_PrintFlare(idx);
}

static void
ED_FlareAddCommon(qboolean use_center, int size, int variant, int value,
		msurface_t *surf)
{
	vec3_t hit, center, normal, origin;
	mleaf_t *leaf, *cleaf;
	byte rgb[3];

	leaf = NULL;

	if (!ED_AimFace(hit, center, normal, &surf, &leaf) || !surf)
	{
		Com_Printf("[FLARE-ED] Not aiming at a flareable face.\n");
		return;
	}

	/* Auto size from the face area (extents are ~world units):
	 * 16x16 -> 20, 64x64 -> 32, clamped 12..40. Explicit size wins. */
	if (size < 0 && surf->extents[0] > 0 && surf->extents[1] > 0)
	{
		float area;

		area = (float)(surf->extents[0] * surf->extents[1]);
		size = (int)(16.0f + sqrtf(area) / 4.0f);

		if (size < 12)
			size = 12;
		if (size > 40)
			size = 40;
	}
	if (size < 0)
		size = 20;

	if (use_center)
		VectorCopy(center, origin);
	else
		VectorCopy(hit, origin);

	ED_SampleFaceColor(surf, rgb);

	/* Cluster at the placed origin (matters near face edges). */
	cleaf = NULL;

	if (r_worldmodel && r_worldmodel->nodes)
		cleaf = Mod_PointInLeaf(origin, r_worldmodel->nodes);

	ED_AddOne(origin, normal, rgb, size, variant, value,
			cleaf ? cleaf->cluster : (leaf ? leaf->cluster : 0));
}

void
ED_FlareAdd_f(void)
{
	int size, variant, value;

	size = -1;
	variant = 0;
	value = 200;

	if (Cmd_Argc() > 1)
		size = atoi(Cmd_Argv(1));
	if (Cmd_Argc() > 2)
		variant = atoi(Cmd_Argv(2));
	if (Cmd_Argc() > 3)
		value = atoi(Cmd_Argv(3));

	ED_FlareAddCommon(false, size, variant, value, NULL);
}

void
ED_FlareAddCenter_f(void)
{
	int size, variant, value;

	size = -1;
	variant = 0;
	value = 200;

	if (Cmd_Argc() > 1)
		size = atoi(Cmd_Argv(1));
	if (Cmd_Argc() > 2)
		variant = atoi(Cmd_Argv(2));
	if (Cmd_Argc() > 3)
		value = atoi(Cmd_Argv(3));

	ED_FlareAddCommon(true, size, variant, value, NULL);
}

void
ED_FlareAddAll_f(void)
{
	vec3_t hit_center, hit_normal, dummy;
	msurface_t *aimed;
	mleaf_t *leaf;
	float radius;
	model_t *world;
	int i, added, skipped;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: flare_add_all <radius>\n");
		return;
	}

	radius = (float)atof(Cmd_Argv(1));

	if (radius <= 0.0f)
	{
		Com_Printf("[FLARE-ED] Radius must be positive.\n");
		return;
	}

	aimed = NULL;
	leaf = NULL;

	if (!ED_AimFace(hit_center, dummy, hit_normal, &aimed, &leaf))
	{
		Com_Printf("[FLARE-ED] Not aiming at a flareable face.\n");
		return;
	}

	world = r_worldmodel;
	added = 0;
	skipped = 0;

	for (i = 0; i < world->numsurfaces; i++)
	{
		msurface_t *surf;
		vec3_t center, normal, delta;
		mleaf_t *cleaf;
		byte rgb[3];

		surf = &world->surfaces[i];

		if (!(surf->texinfo->flags & SURF_LIGHT))
			continue;
		if (surf->texinfo->flags & ED_EXCLUDE_FLAGS)
			continue;

		/* Reuse the aim-face center/collector logic per surface. */
		VectorClear(center);

		{
			glpoly_t *p;
			int v, n;
			vec3_t sum;

			VectorClear(sum);
			n = 0;

			for (p = surf->polys; p; p = p->next)
			{
				for (v = 0; v < p->numverts; v++)
				{
					sum[0] += p->verts[v][0];
					sum[1] += p->verts[v][1];
					sum[2] += p->verts[v][2];
					n++;
				}
			}

			if (n == 0)
				continue;

			center[0] = sum[0] / n;
			center[1] = sum[1] / n;
			center[2] = sum[2] / n;
		}

		VectorSubtract(center, hit_center, delta);

		if (VectorLength(delta) > radius)
			continue;

		if (r_numflares >= MAX_FLARES)
		{
			skipped++;
			continue;
		}

		VectorCopy(surf->plane->normal, normal);

		if (DotProduct(normal, vpn) > 0.0f)
			VectorNegate(normal, normal);

		cleaf = Mod_PointInLeaf(center, world->nodes);
		ED_SampleFaceColor(surf, rgb);

		/* Auto size from the face area (see ED_FlareAddCommon). */
		{
			float area;
			int asize;

			asize = 20;

			if (surf->extents[0] > 0 && surf->extents[1] > 0)
			{
				area = (float)(surf->extents[0] * surf->extents[1]);
				asize = (int)(16.0f + sqrtf(area) / 4.0f);

				if (asize < 12)
					asize = 12;
				if (asize > 40)
					asize = 40;
			}

			ED_AddOne(center, normal, rgb, asize, 0, 200,
					cleaf ? cleaf->cluster : 0);
		}
		added++;
	}

	/* Immediate feedback for new maps: merge what the bulk add duplicated. */
	{
		int kept, removed;

		ED_DedupeCore(16.0f, 0.8f, &kept, &removed);

		Com_Printf("[FLARE-ED] flare_add_all: %d added, %d skipped "
				"(list full), auto-dedupe removed %d.\n",
				added, skipped, removed);
	}
}

void
ED_FlareRemove_f(void)
{
	int idx, i;

	idx = ed_selected;

	if (Cmd_Argc() > 1)
		idx = atoi(Cmd_Argv(1));

	if (idx < 0 || idx >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing to remove (pick one first).\n");
		return;
	}

	ED_PrintFlare(idx);
	Com_Printf("[FLARE-ED] Removed #%d.\n", idx);

	for (i = idx; i < r_numflares - 1; i++)
	{
		r_flares[i] = r_flares[i + 1];
		ed_values[i] = ed_values[i + 1];
	}

	r_numflares--;
	ed_selected = -1;
	Mem_Zero(r_flarefade, sizeof(r_flarefade));
	Mem_Zero(r_flarehide, sizeof(r_flarehide));
}

void
ED_FlareSet_f(void)
{
	mk_flare_entry_t *fl;
	const char *field;

	if (ed_selected < 0 || ed_selected >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing selected (use flare_pick).\n");
		return;
	}

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: flare_set size|variant|value|color ...\n");
		return;
	}

	fl = &r_flares[ed_selected];
	field = Cmd_Argv(1);

	if (!strcmp(field, "size") && Cmd_Argc() > 2)
		fl->size = (uint8_t)atoi(Cmd_Argv(2));
	else if (!strcmp(field, "variant") && Cmd_Argc() > 2)
		fl->flags = (uint16_t)atoi(Cmd_Argv(2));
	else if (!strcmp(field, "value") && Cmd_Argc() > 2)
		ed_values[ed_selected] = atoi(Cmd_Argv(2));
	else if (!strcmp(field, "color") && Cmd_Argc() > 4)
	{
		fl->color[0] = (byte)atoi(Cmd_Argv(2));
		fl->color[1] = (byte)atoi(Cmd_Argv(3));
		fl->color[2] = (byte)atoi(Cmd_Argv(4));
	}
	else
	{
		Com_Printf("Usage: flare_set size|variant|value|color ...\n");
		return;
	}

	r_flarefade[ed_selected] = 1.0f;
	ED_PrintFlare(ed_selected);
}

void
ED_FlareList_f(void)
{
	float radius;
	int i, shown;
	vec3_t delta;

	radius = -1.0f;

	if (Cmd_Argc() > 1)
		radius = (float)atof(Cmd_Argv(1));

	shown = 0;

	for (i = 0; i < r_numflares; i++)
	{
		if (radius >= 0.0f)
		{
			VectorSubtract(r_flares[i].origin, r_origin, delta);

			if (VectorLength(delta) > radius)
				continue;
		}

		ED_PrintFlare(i);
		shown++;
	}

	Com_Printf("[FLARE-ED] %d flare(s) listed.\n", shown);
}

static void
ED_DedupeCore(float threshold, float dot_min,
		int *kept_out, int *removed_out)
{
	int order[MAX_FLARES];
	byte drop[MAX_FLARES];
	int oi, oj, tmp;
	int kept, removed;

	/* Order by value desc (insertion sort on parallel index list). */
	kept = 0;
	removed = 0;

	for (oi = 0; oi < r_numflares; oi++)
	{
		order[oi] = oi;
		drop[oi] = 0;
	}

	for (oi = 1; oi < r_numflares; oi++)
	{
		tmp = order[oi];
		oj = oi - 1;

		while (oj >= 0 && ed_values[order[oj]] < ed_values[tmp])
		{
			order[oj + 1] = order[oj];
			oj--;
		}

		order[oj + 1] = tmp;
	}

	/* Brightest of each co-located group survives. */
	for (oi = 0; oi < r_numflares; oi++)
	{
		int ci, cj;
		vec3_t d;

		ci = order[oi];

		if (drop[ci])
			continue;

		for (oj = oi + 1; oj < r_numflares; oj++)
		{
			cj = order[oj];

			if (drop[cj])
				continue;

			VectorSubtract(r_flares[ci].origin,
					r_flares[cj].origin, d);

			if (VectorLength(d) < threshold &&
					DotProduct(r_flares[ci].normal,
						r_flares[cj].normal) > dot_min)
			{
				drop[cj] = 1;
				removed++;
			}
		}
	}

	/* Compact survivors, preserving map order. */
	for (oi = 0; oi < r_numflares; oi++)
	{
		if (drop[oi])
			continue;

		r_flares[kept] = r_flares[oi];
		ed_values[kept] = ed_values[oi];
		kept++;
	}

	/* Fade arrays are position-indexed: reset after reordering. */
	Mem_Zero(r_flarefade, sizeof(r_flarefade));
	Mem_Zero(r_flarehide, sizeof(r_flarehide));

	r_numflares = kept;
	ed_selected = -1;

	if (kept_out)
		*kept_out = kept;
	if (removed_out)
		*removed_out = removed;
}

void
ED_FlareDedupe_f(void)
{
	float threshold, dot_min;
	int kept, removed;

	threshold = 16.0f;
	dot_min = 0.8f;

	if (Cmd_Argc() > 1)
		threshold = (float)atof(Cmd_Argv(1));
	if (Cmd_Argc() > 2)
		dot_min = (float)atof(Cmd_Argv(2));

	ED_DedupeCore(threshold, dot_min, &kept, &removed);

	Com_Printf("[FLARE-ED] dedupe: %d kept, %d removed (thr=%.1f dot=%.2f).\n",
			kept, removed, threshold, dot_min);
}

void
ED_FlareNudge_f(void)
{
	mk_flare_entry_t *fl;
	mleaf_t *cleaf;
	vec3_t d;

	if (ed_selected < 0 || ed_selected >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing selected (use flare_pick).\n");
		return;
	}

	if (Cmd_Argc() < 4)
	{
		Com_Printf("Usage: flare_nudge <dx> <dy> <dz>\n");
		return;
	}

	fl = &r_flares[ed_selected];
	d[0] = (float)atof(Cmd_Argv(1));
	d[1] = (float)atof(Cmd_Argv(2));
	d[2] = (float)atof(Cmd_Argv(3));

	VectorAdd(fl->origin, d, fl->origin);

	cleaf = NULL;

	if (r_worldmodel && r_worldmodel->nodes)
		cleaf = Mod_PointInLeaf(fl->origin, r_worldmodel->nodes);

	if (cleaf)
		fl->cluster = (uint16_t)cleaf->cluster;

	r_flarefade[ed_selected] = 1.0f;
	ED_PrintFlare(ed_selected);
}

void
ED_FlarePush_f(void)
{
	mk_flare_entry_t *fl;
	float dist;

	if (ed_selected < 0 || ed_selected >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing selected (use flare_pick).\n");
		return;
	}

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: flare_push <dist> (along the face normal)\n");
		return;
	}

	fl = &r_flares[ed_selected];
	dist = (float)atof(Cmd_Argv(1));

	VectorMA(fl->origin, dist, fl->normal, fl->origin);
	r_flarefade[ed_selected] = 1.0f;
	ED_PrintFlare(ed_selected);
}

void
ED_FlareCopy_f(void)
{
	mk_flare_entry_t *fl;

	if (ed_selected < 0 || ed_selected >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing selected (use flare_pick).\n");
		return;
	}

	fl = &r_flares[ed_selected];
	ed_clip_color[0] = fl->color[0];
	ed_clip_color[1] = fl->color[1];
	ed_clip_color[2] = fl->color[2];
	ed_clip_size = fl->size;
	ed_clip_variant = fl->flags;
	ed_clip_value = ed_values[ed_selected];
	ed_clip_valid = true;

	Com_Printf("[FLARE-ED] Copied #%d: color=(%d %d %d) size=%d "
		"variant=%d value=%d.\n",
		ed_selected, ed_clip_color[0], ed_clip_color[1],
		ed_clip_color[2], ed_clip_size, ed_clip_variant,
		ed_clip_value);
}

void
ED_FlarePaste_f(void)
{
	mk_flare_entry_t *fl;

	if (!ed_clip_valid)
	{
		Com_Printf("[FLARE-ED] Clipboard empty (use flare_copy).\n");
		return;
	}

	if (ed_selected < 0 || ed_selected >= r_numflares)
	{
		Com_Printf("[FLARE-ED] Nothing selected (use flare_pick).\n");
		return;
	}

	fl = &r_flares[ed_selected];
	fl->color[0] = ed_clip_color[0];
	fl->color[1] = ed_clip_color[1];
	fl->color[2] = ed_clip_color[2];
	fl->size = (uint8_t)ed_clip_size;
	fl->flags = (uint16_t)ed_clip_variant;
	ed_values[ed_selected] = ed_clip_value;
	r_flarefade[ed_selected] = 1.0f;

	Com_Printf("[FLARE-ED] Pasted to #%d.\n", ed_selected);
	ED_PrintFlare(ed_selected);
}

void
ED_FlareSave_f(void)
{
	char map[MAX_QPATH];

	ED_MapName(map, sizeof(map));
	ED_SaveJson(map);
}

void
ED_FlareReload_f(void)
{
	char map[MAX_QPATH];

	ED_MapName(map, sizeof(map));

	if (!map[0])
	{
		Com_Printf("[FLARE-ED] No map loaded.\n");
		return;
	}

	R_LoadMapFlares(map);
}
