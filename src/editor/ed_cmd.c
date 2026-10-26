/*
 * Makroncast - flare editor: console command handlers.
 *
 * PC-only (FLARE_EDITOR).
 */

#include "ed_local.h"

#include <stdlib.h>
#include <string.h>

static void ED_AddOne(const vec3_t center, const vec3_t normal,
		const byte rgb[3], int size, int variant, int value,
		int cluster);
void ED_FlareAdd_f(void);
void ED_FlareAddCenter_f(void);
void ED_FlareAddAll_f(void);
void ED_FlareRemove_f(void);
void ED_FlareSet_f(void);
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

/*
 * Shared add: face resolved, color sampled. use_center selects between
 * the exact aim point (manual control) and the face centroid.
 */
static void
ED_FlareAddCommon(qboolean use_center, int size, int variant, int value)
{
	vec3_t hit, center, normal, origin;
	msurface_t *surf;
	mleaf_t *leaf, *cleaf;
	byte rgb[3];

	surf = NULL;
	leaf = NULL;

	if (!ED_AimFace(hit, center, normal, &surf, &leaf))
	{
		Com_Printf("[FLARE-ED] Not aiming at a flareable face.\n");
		return;
	}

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

	size = 20;
	variant = 0;
	value = 200;

	if (Cmd_Argc() > 1)
		size = atoi(Cmd_Argv(1));
	if (Cmd_Argc() > 2)
		variant = atoi(Cmd_Argv(2));
	if (Cmd_Argc() > 3)
		value = atoi(Cmd_Argv(3));

	ED_FlareAddCommon(false, size, variant, value);
}

void
ED_FlareAddCenter_f(void)
{
	int size, variant, value;

	size = 20;
	variant = 0;
	value = 200;

	if (Cmd_Argc() > 1)
		size = atoi(Cmd_Argv(1));
	if (Cmd_Argc() > 2)
		variant = atoi(Cmd_Argv(2));
	if (Cmd_Argc() > 3)
		value = atoi(Cmd_Argv(3));

	ED_FlareAddCommon(true, size, variant, value);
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
		ED_AddOne(center, normal, rgb, 20, 0, 200,
				cleaf ? cleaf->cluster : 0);
		added++;
	}

	Com_Printf("[FLARE-ED] flare_add_all: %d added, %d skipped (list full).\n",
			added, skipped);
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

	/* Order by value desc (insertion sort on parallel index list). */
	kept = 0;
	removed = 0;

	{
		int order[MAX_FLARES];
		byte drop[MAX_FLARES];
		int oi, oj, tmp;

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
	}

	/* Fade arrays are position-indexed: reset after reordering. */
	Mem_Zero(r_flarefade, sizeof(r_flarefade));
	Mem_Zero(r_flarehide, sizeof(r_flarehide));

	r_numflares = kept;
	ed_selected = -1;

	Com_Printf("[FLARE-ED] dedupe: %d kept, %d removed (thr=%.1f dot=%.2f).\n",
			kept, removed, threshold, dot_min);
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
