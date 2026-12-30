/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Lightmaps and dynamic lighting
 *
 * =======================================================================
 */

/*
 * Makroncast - r_light.c
 * 
 * Unified Dynamic Lighting Manager.
 * Provides shared BSP marking and light population logic for all renderers.
 */

#include <math.h>
#include "r_shared.h"
#include "../../../common/header/memory.h"

int r_dlightframecount;
vec3_t lightspot;
cplane_t *lightplane;
qboolean r_lightdata565;

/* Per-frame dlight stats: reset in R_PushDlights. */
int r_dlight_marked;
int r_dlight_dynbuilds;

int
R_DlightWorldLimit(void)
{
	int v;
	if (!r_dlights_atlasmax)
		return 4;
	v = (int)r_dlights_atlasmax->value;
	if (v < 0)
		v = 0;
	if (v > MAX_DLIGHTS)
		v = MAX_DLIGHTS;
	return v;
}

float
R_DlightCutoff(void)
{
	float v;
	if (!r_dlight_cutoff)
		return (float)DLIGHT_CUTOFF;
	v = r_dlight_cutoff->value;
	if (v < 0.0f)
		v = 0.0f;
	return v;
}

/* Shared flashblend rim trig table (17 angles, cos/sin interleaved). Lives
 * in managed RAM (TAG_RENDERER, 136 B) instead of .rodata on the 16 MB DC
 * target. Built once, read-only afterwards; both renderers avoid per-vertex
 * trig calls per light per frame. */
static mem_buffer_t r_dlight_trig_buf;
static float *r_dlight_trig;
static qboolean r_dlight_trig_tried;

const float *
R_DlightFanTrig(void)
{
	int j;
	size_t bytes;
	float *t;

	if (r_dlight_trig_tried)
		return r_dlight_trig;
	r_dlight_trig_tried = true;

	bytes = (size_t)(R_DLIGHT_FAN_SEGS + 1) * 2u * sizeof(float);
	r_dlight_trig_buf = Mem_BufferCreateDynamic("r_dlight_trig",
		bytes, bytes, TAG_RENDERER);
	if (!r_dlight_trig_buf)
		return NULL;
	t = (float *)Mem_BufferData(r_dlight_trig_buf);
	if (!t)
		return NULL;

	for (j = 0; j <= R_DLIGHT_FAN_SEGS; j++)
	{
		float a = (float)j / (float)R_DLIGHT_FAN_SEGS * 6.2831853f;
		t[j * 2 + 0] = cosf(a);
		t[j * 2 + 1] = sinf(a);
	}
	r_dlight_trig = t;
	return t;
}

/*
=============
R_MarkSurfaceLights

Marks the surfaces in a node that are lit by a dynamic light.
Unified version with backface culling.
=============
*/
void R_MarkSurfaceLights(dlight_t *light, int bit, mnode_t *node, int lightframecount)
{
	msurface_t	*surf;
	int			i;
	float		cutoff;

	surf = r_worldmodel->surfaces + node->firstsurface;
	cutoff = R_DlightCutoff();

	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		int sidebit;
		float dist;

		/* [Makroncast Optimization] 
		 * Only mark surfaces that are facing the light.
		 */
		dist = DotProduct(light->origin, surf->plane->normal) - surf->plane->dist;
		sidebit = (dist >= 0) ? 0 : SURF_PLANEBACK;

		if ((surf->flags & SURF_PLANEBACK) != sidebit)
			continue;

		/* [Makroncast Optimization: Exact Range and Projection Culling]
		 * 1. Perpendicular Distance Check:
		 *    If the perpendicular distance is greater than the light's radius
		 *    minus the cutoff threshold, it cannot possibly illuminate it.
		 */
		float abs_dist = (dist < 0) ? -dist : dist;
		if (abs_dist >= light->intensity - cutoff)
			continue;

		/* 2. Texture-Space Bounding Box Overlap Check:
		 *    Verify if the projection of the light's sphere onto the surface's
		 *    plane actually intersects the physical boundaries of the surface texture.
		 */
		mtexinfo_t *tex = surf->texinfo;
		if (tex)
		{
			if (r_dlight_fastcull && r_dlight_fastcull->value)
			{
				/* Q2P LordHavoc fast path: squared distance from the
				 * light impact to the clamped surface extents, no
				 * sqrtf. Cheaper but less precise than the AABB
				 * projection below (default); cvar-gated for
				 * low-budget frames. */
				vec3_t impact;
				float local0, local1, s, t, dist2;
				float maxdist = (light->intensity - cutoff) * (light->intensity - cutoff);

				impact[0] = light->origin[0] - surf->plane->normal[0] * dist;
				impact[1] = light->origin[1] - surf->plane->normal[1] * dist;
				impact[2] = light->origin[2] - surf->plane->normal[2] * dist;

				local0 = DotProduct(impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
				local1 = DotProduct(impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

				s = local0 + 0.5f;
				if (s < 0)
					s = 0;
				else if (s > surf->extents[0])
					s = surf->extents[0];
				s = local0 - s;

				t = local1 + 0.5f;
				if (t < 0)
					t = 0;
				else if (t > surf->extents[1])
					t = surf->extents[1];
				t = local1 - t;

				dist2 = s * s + t * t + dist * dist;
				if (dist2 >= maxdist)
					continue;
			}
			else
			{
				vec3_t impact;
				float local[2];
				float minlight = sqrtf(light->intensity * light->intensity - abs_dist * abs_dist);

				impact[0] = light->origin[0] - surf->plane->normal[0] * dist;
				impact[1] = light->origin[1] - surf->plane->normal[1] * dist;
				impact[2] = light->origin[2] - surf->plane->normal[2] * dist;

				local[0] = DotProduct(impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
				local[1] = DotProduct(impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

				if (local[0] + minlight < 0 || local[0] - minlight > surf->extents[0] ||
					local[1] + minlight < 0 || local[1] - minlight > surf->extents[1])
				{
					continue;
				}
			}
		}

		if (surf->dlightframe != lightframecount)
		{
			surf->dlightbits = 0;
			surf->dlightframe = lightframecount;
		}

		surf->dlightbits |= bit;
		r_dlight_marked++;
	}
}

/*
=============
R_MarkLights

Recursively marks the BSP nodes affected by a dynamic light.
bit: 1 << i for light number i, will be or'ed into msurface_t::dlightbits
=============
*/
void R_MarkLights(dlight_t *light, int bit, mnode_t *node, int lightframecount,
	marksurfacelights_t mark_surface_lights)
{
	cplane_t	*splitplane;
	float		dist;
	int			intensity;
	float		cutoff;

	if (node->contents != CONTENTS_NODE)
		return;

	splitplane = node->plane;
	cutoff = R_DlightCutoff();

	/* [Makroncast Optimization: SH-4 Prefetch]
	 * Single prefetch of the child about to be visited (one in flight
	 * only: back-to-back prefs stall, the SH-4 has no prefetch queue).
	 * Issued after the side test so the prefetched child is the one
	 * actually recursed into.
	 */
	dist = DotProduct(light->origin, splitplane->normal) - splitplane->dist;
	intensity = light->intensity;

	if (dist > intensity - cutoff)
	{
		CPU_Prefetch(node->children[0]);
		R_MarkLights(light, bit, node->children[0], lightframecount, mark_surface_lights);
		return;
	}

	if (dist < -intensity + cutoff)
	{
		CPU_Prefetch(node->children[1]);
		R_MarkLights(light, bit, node->children[1], lightframecount, mark_surface_lights);
		return;
	}

	mark_surface_lights(light, bit, node, lightframecount);

	CPU_Prefetch(node->children[0]);
	R_MarkLights(light, bit, node->children[0], lightframecount, mark_surface_lights);
	CPU_Prefetch(node->children[1]);
	R_MarkLights(light, bit, node->children[1], lightframecount, mark_surface_lights);
}

/*
=============
R_MarkLightsEntity

Marks surfaces of an inline brush model (elevators, trains, doors) for a
dynamic light. The submodel BSP stays in map coordinates; the entity
transform moves it at render time. Fold the light origin into the entity's
model space first, matching the projection used by the Q3 blob pass and
R_AddDynamicLights -- otherwise a moved brush is tested against its
spawn-pose geometry and a light near the current pose never marks it.
=============
*/
void R_MarkLightsEntity(const entity_t *ent, dlight_t *light, int bit,
	mnode_t *node, int lightframecount, marksurfacelights_t mark_surface_lights)
{
	dlight_t local;
	vec3_t forward, right, up, tmp;

	local = *light;
	if (ent)
	{
		VectorSubtract(light->origin, ent->origin, local.origin);

		if (ent->angles[0] || ent->angles[1] || ent->angles[2])
		{
			AngleVectors(ent->angles, forward, right, up);
			VectorCopy(local.origin, tmp);
			local.origin[0] = DotProduct(tmp, forward);
			local.origin[1] = -DotProduct(tmp, right);
			local.origin[2] = DotProduct(tmp, up);
		}
	}

	R_MarkLights(&local, bit, node, lightframecount, mark_surface_lights);
}

/*
=============
R_PushDlights

Marks the world surfaces that are lit by dynamic lights.
Unified version with optional Frustum Culling optimization.
=============
*/
void R_PushDlights(const model_t *model)
{
	int i;
	dlight_t *l;
	vec3_t mins, maxs;
	int limit;

	if (!model)
		return;

	/* because the count has already advanced for this frame */
	r_dlightframecount = r_framecount;

	/* Reset per-frame stats; apply the world-path dlight budget. */
	r_dlight_marked = 0;
	r_dlight_dynbuilds = 0;
	limit = R_DlightWorldLimit();

	l = r_newrefdef.dlights;

	for (i = 0; i < r_newrefdef.num_dlights; i++, l++)
	{
		if (i >= limit)
			continue;
		VectorSet(mins, l->origin[0] - l->intensity, l->origin[1] - l->intensity, l->origin[2] - l->intensity);
		VectorSet(maxs, l->origin[0] + l->intensity, l->origin[1] + l->intensity, l->origin[2] + l->intensity);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		R_MarkLights(l, 1u << i, model->nodes + model->firstnode, r_dlightframecount,
			R_MarkSurfaceLights);
	}

	if (r_speeds && r_speeds->value)
		Com_Printf("dlights: active %d budget %d marked %d\n",
			r_newrefdef.num_dlights, limit, r_dlight_marked);
}

/*
=============
R_RecursiveLightPoint

Recursively samples the lightmap data at a given BSP point.
Unified version with SH-4 prefetch optimizations.
=============
*/
static float R_RecursiveLightPoint(mnode_t *node, vec3_t start, vec3_t end, vec3_t out_color)
{
	float		front, back, frac;
	int			side;
	vec3_t		mid;
	cplane_t	*plane;
	float		r;
	msurface_t	*surf;
	int			i, maps;
	int			ds, dt, s, t;
	int			lb, rr, gg, bb;
	mtexinfo_t	*tex;
	byte		*lightmap;

	if (node->contents != CONTENTS_NODE)
		return -1;		// didn't hit anything

	plane = node->plane;
	front = DotProduct(start, plane->normal) - plane->dist;
	back = DotProduct(end, plane->normal) - plane->dist;
	side = front < 0;

	if ((back < 0) == side)
		return R_RecursiveLightPoint(node->children[side], start, end, out_color);

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	/* [Makroncast Optimization: SH-4 Prefetch] */
	CPU_Prefetch(node->children[side]);

	/* go down front side */
	r = R_RecursiveLightPoint(node->children[side], start, mid, out_color);
	if (r >= 0)
		return r;		// hit something

	if ((back < 0) == side)
		return -1;		// didn't hit anything

	/* check for impact on this node */
	VectorCopy(mid, lightspot);
	lightplane = plane;

	surf = r_worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		/* [Makroncast Optimization: SH-4 Prefetch] */
		CPU_Prefetch(surf + 1);

		if (surf->flags & (SURF_DRAWTURB | SURF_DRAWSKY))
			continue;	// no lightmaps

		tex = surf->texinfo;

		s = DotProduct(mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct(mid, tex->vecs[1]) + tex->vecs[1][3];

		if (s < surf->texturemins[0] || t < surf->texturemins[1])
			continue;

		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];

		if (ds > surf->extents[0] || dt > surf->extents[1])
			continue;

		if (!surf->samples)
			return 0;

		ds >>= 4;
		dt >>= 4;

		lightmap = surf->samples;
		VectorCopy(vec3_origin, out_color);

		lb = r_lightdata565 ? 2 : 3;
		lightmap += (size_t)(dt * ((surf->extents[0] >> 4) + 1) + ds) * lb;

		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
		{
			const float *rgb = r_newrefdef.lightstyles[surf->styles[maps]].rgb;
			float scale = r_modulate->value / 255.0f;

			LM_DecodeLuxel(lightmap, r_lightdata565, &rr, &gg, &bb);
			out_color[0] += rr * rgb[0] * scale;
			out_color[1] += gg * rgb[1] * scale;
			out_color[2] += bb * rgb[2] * scale;

			lightmap += (size_t)((surf->extents[0] >> 4) + 1) *
				((surf->extents[1] >> 4) + 1) * lb;
		}

		return 1;
	}

	/* go down back side */
	return R_RecursiveLightPoint(node->children[side ^ 1], mid, end, out_color);
}

/*
=============
R_LightPoint

Samples the light level at a given point in space, including dynamic lights.
Unified version used for entity lighting.
=============
*/
void R_LightPoint(const entity_t *currententity, vec3_t p, vec3_t color)
{
	vec3_t		end;
	float		r;
	int			lnum;
	dlight_t	*dl;
	vec3_t		dist;
	vec3_t		pointcolor;
	float		sat;
	float		grey;

	/* r_worldmodel can be NULL during a map change: the server clears the
	   hunk (and invalidates r_worldmodel) while the loading plaque still
	   renders. Guard before dereferencing. */
	if (!r_worldmodel || !r_worldmodel->lightdata || !currententity)
	{
		VectorSet(color, 1.0f, 1.0f, 1.0f);
		return;
	}

	VectorCopy(p, end);
	end[2] -= 2048;

	r = R_RecursiveLightPoint(r_worldmodel->nodes, p, end, pointcolor);

	if (r == -1)
		VectorCopy(vec3_origin, color);
	else
	{
		VectorCopy(pointcolor, color);

		/* jitlight saturation (Q2P): entity lighting matches the
		 * desaturated lightmaps; default 1.0 is an exact no-op. */
		sat = 1.0f;
		if (r_lightmap_saturation)
		{
			sat = r_lightmap_saturation->value;
			if (sat < 0.0f)
				sat = 0.0f;
			if (sat > 1.0f)
				sat = 1.0f;
		}
		if (sat < 1.0f)
		{
			grey = color[0] * 0.33f + color[1] * 0.34f + color[2] * 0.33f;
			color[0] = color[0] * sat + grey * (1.0f - sat);
			color[1] = color[1] * sat + grey * (1.0f - sat);
			color[2] = color[2] * sat + grey * (1.0f - sat);
		}
	}

	/* add dynamic lights (entities keep all lights: no atlas budget here).
	 * Squared reject before the sqrt: most entities are out of range. */
	dl = r_newrefdef.dlights;
	for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++, dl++)
	{
		float add;
		float dist2;
		VectorSubtract(currententity->origin, dl->origin, dist);
		dist2 = DotProduct(dist, dist);
		if (dist2 >= dl->intensity * dl->intensity)
			continue;
		add = (dl->intensity - sqrtf(dist2)) * (1.0f / 256.0f);
		
		if (add > 0)
			VectorMA(color, add, dl->color, color);
	}
}

/* Shared brightness tables (moved from gl/gl_image.c R_InitRendererImages
 * so both renderers read identical values; behavior unchanged). */

byte r_intensitytable[256];
byte r_minlighttable[256];
byte r_lightpacktable[256];
static qboolean r_minlight_ready;

void
R_BuildIntensityTable(void)
{
	int i;

	if (!r_intensity)
		return;

	/* init intensity conversions */
	if (r_intensity->value <= 1)
	{
		Cvar_Set("r_intensity", "1");
	}

	for (i = 0; i < 256; i++)
	{
		int j;

		j = (int)(i * r_intensity->value);
		j = Q_min(j, 255);

		r_intensitytable[i] = (byte)j;
	}
}

void
R_BuildLightPackTable(void)
{
	int i;

	if (!pal_gammatable)
		return;

	if (!r_minlight_ready)
	{
		for (i = 0; i < 256; i++)
		{
			r_lightpacktable[i] = pal_gammatable[i];
		}
		return;
	}

	for (i = 0; i < 256; i++)
	{
		r_lightpacktable[i] = pal_gammatable[r_minlighttable[i]];
	}
}

byte
R_LightPackGamma(int v)
{
	if (v < 0)
		v = 0;
	if (v > 255)
		v = 255;
	return r_lightpacktable[v];
}

/* Shared lightmap builder core (moved verbatim from gl/gl_light.c so both
 * renderers bake identical lightmaps; behavior unchanged). The byte width is
 * a parameter: GL passes gl_lightmap_bytes (2- or 4-byte atlas mode), PVR
 * always builds 4-byte RGBA and packs to RGB565 at upload. */

static float s_blocklights[34 * 34 * 3];

static void
R_AddDynamicLights(msurface_t *surf)
{
	int lnum;
	int sd, td;
	float fdist, frad, fminlight;
	vec3_t impact, local;
	vec3_t dlorigin, tmp;
	vec3_t forward, right, up;
	const struct entity_s *ent;
	qboolean rotated;
	int s, t;
	int i;
	int smax, tmax;
	mtexinfo_t *tex;
	dlight_t *dl;
	float *pfBL;
	float fsacc, ftacc;
	int limit;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	tex = surf->texinfo;
	limit = R_DlightWorldLimit();
	r_dlight_dynbuilds++;

	/* Entity transform for brush models (func_door, func_rotating):
	 * marking stays world-space (Q2P approximation), the bake folds
	 * the light into model space (Q2DOS). World surfaces keep the
	 * direct path. */
	ent = surf->entity;
	rotated = false;
	if (ent && (ent->angles[0] || ent->angles[1] || ent->angles[2]))
	{
		rotated = true;
		AngleVectors(ent->angles, forward, right, up);
	}

	for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++)
	{
		if (lnum >= limit)
			continue;
		if (!(surf->dlightbits & (1u << lnum)))
		{
			continue; /* not lit by this light */
		}

		dl = &r_newrefdef.dlights[lnum];
		frad = dl->intensity;

		if (ent)
		{
			VectorSubtract(dl->origin, ent->origin, dlorigin);
			if (rotated)
			{
				VectorCopy(dlorigin, tmp);
				dlorigin[0] = DotProduct(tmp, forward);
				dlorigin[1] = -DotProduct(tmp, right);
				dlorigin[2] = DotProduct(tmp, up);
			}
		}
		else
		{
			VectorCopy(dl->origin, dlorigin);
		}

		fdist = DotProduct(dlorigin, surf->plane->normal) -
				surf->plane->dist;
		frad -= fabsf(fdist);

		/* rad is now the highest intensity on the plane */
		fminlight = R_DlightCutoff();

		if (frad < fminlight)
		{
			continue;
		}

		fminlight = frad - fminlight;

		for (i = 0; i < 3; i++)
		{
			impact[i] = dlorigin[i] -
						surf->plane->normal[i] * fdist;
		}

		local[0] = DotProduct(impact,
				   tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
		local[1] = DotProduct(impact,
				   tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

		pfBL = s_blocklights;

		for (t = 0, ftacc = 0; t < tmax; t++, ftacc += 16)
		{
			td = (int)(local[1] - ftacc);

			if (td < 0)
			{
				td = -td;
			}

			for (s = 0, fsacc = 0; s < smax; s++, fsacc += 16, pfBL += 3)
			{
				/* Bruceleeto: prefetch next luxel iteration */
				CPU_Prefetch(pfBL + 3);

				sd = Q_ftol(local[0] - fsacc);

				if (sd < 0)
				{
					sd = -sd;
				}

				if (sd > td)
				{
					fdist = sd + (td >> 1);
				}
				else
				{
					fdist = td + (sd >> 1);
				}

				if (fdist < fminlight)
				{
					pfBL[0] += (frad - fdist) * dl->color[0];
					pfBL[1] += (frad - fdist) * dl->color[1];
					pfBL[2] += (frad - fdist) * dl->color[2];
				}
			}
		}
	}
}

void
R_SetCacheState(msurface_t *surf)
{
	int maps;

	for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255;
		 maps++)
	{
		surf->cached_light[maps] =
			r_newrefdef.lightstyles[surf->styles[maps]].white;
	}
}

/* Animated-style rebuild band (shared with the PVR dynamic path):
 * the reference is the baked value, not an exact compare or a fixed
 * grid. CL_RunLightStyles steps every style at 10Hz, and flicker styles
 * oscillate rather than ramp -- an exact compare rebuilds ten times a
 * second for sub-perceptual wobble. 0.3 drops the wobble and keeps every
 * real animation; >1.0 also silences the stock flicker. */
qboolean
LM_StyleMoved(const msurface_t *surf)
{
	float eps = 0.3f;
	int maps;

	if (r_lightstyle_epsilon)
	{
		eps = r_lightstyle_epsilon->value;
	}

	for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
	{
		float d = r_newrefdef.lightstyles[surf->styles[maps]].white -
			surf->cached_light[maps];

		if (d > eps || d < -eps)
		{
			return true;
		}
	}

	return false;
}

/*
 * Combine and scale multiple lightmaps into the floating format in blocklights
 */
void
R_BuildLightMap(msurface_t *surf, byte *dest, int stride, int bytes)
{
	int smax, tmax;
	int r, g, b, a, max, grey;
	int i, j, size;
	int lb, rr, gg, bb;
	byte *lightmap;
	float scale[4];
	int nummaps;
	float *bl;
	float sat;

	if (surf->texinfo->flags &
		(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
	{
		Com_DPrintf("%s: surf %p texinfo %p flags 0x%x image %s extents %d %d styles %d %d %d %d ret %p surfFlags 0x%x\n",
			__func__, (void *)surf, (void *)surf->texinfo, surf->texinfo->flags,
			surf->texinfo->image ? surf->texinfo->image->name : "(null)",
			surf->extents[0], surf->extents[1],
			surf->styles[0], surf->styles[1], surf->styles[2], surf->styles[3],
			__builtin_return_address(0), surf->flags);
		Com_Error(ERR_DROP, "%s called for non-lit surface", __func__);
	}

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;

	/* jitlight saturation (Q2P gl_lightmap_saturation), hoisted once
	 * per surface: 1.0 (default) disables it exactly (skipped per texel). */
	sat = 1.0f;
	if (r_lightmap_saturation)
	{
		sat = r_lightmap_saturation->value;
		if (sat < 0.0f)
			sat = 0.0f;
		if (sat > 1.0f)
			sat = 1.0f;
	}

	if (size > (sizeof(s_blocklights) >> 4))
	{
		Com_Error(ERR_DROP, "%s: Bad s_blocklights size", __func__);
	}

	/* set to full bright if no light data */
	if (!surf->samples)
	{
		for (i = 0; i < size * 3; i++)
		{
			s_blocklights[i] = 255;
		}

		goto store;
	}

	/* count the # of maps */
	for (nummaps = 0; nummaps < MAXLIGHTMAPS && surf->styles[nummaps] != 255;
		 nummaps++)
	{
	}

	lightmap = surf->samples;
	lb = r_lightdata565 ? 2 : 3;

	/* Guard against truncated/mismatched light data (defensive: the
	   container may be stale or corrupt): never read past the buffer. */
	if (lightmap && r_worldmodel && r_worldmodel->lightdata &&
		lightmap + (size_t)size * lb * nummaps >
			r_worldmodel->lightdata + r_worldmodel->lightdata_filelen)
	{
		for (i = 0; i < size * 3; i++)
		{
			s_blocklights[i] = 255;
		}

		goto store;
	}

	/* add all the lightmaps */
	if (nummaps == 1)
	{
		int maps;

		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
		{
			bl = s_blocklights;

			for (i = 0; i < 3; i++)
			{
				scale[i] = r_modulate->value *
						   r_newrefdef.lightstyles[surf->styles[maps]].rgb[i];
			}

			if ((scale[0] == 1.0F) &&
				(scale[1] == 1.0F) &&
				(scale[2] == 1.0F))
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					LM_DecodeLuxel(lightmap + (size_t)i * lb,
						r_lightdata565, &rr, &gg, &bb);
					bl[0] = rr;
					bl[1] = gg;
					bl[2] = bb;
				}
			}
			else
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					LM_DecodeLuxel(lightmap + (size_t)i * lb,
						r_lightdata565, &rr, &gg, &bb);
					bl[0] = rr * scale[0];
					bl[1] = gg * scale[1];
					bl[2] = bb * scale[2];
				}
			}

			lightmap += (size_t)size * lb;
		}
	}
	else
	{
		int maps;

		Mem_Zero(s_blocklights, sizeof(s_blocklights[0]) * size * 3);

		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
		{
			bl = s_blocklights;

			for (i = 0; i < 3; i++)
			{
				scale[i] = r_modulate->value *
						   r_newrefdef.lightstyles[surf->styles[maps]].rgb[i];
			}

			if ((scale[0] == 1.0F) &&
				(scale[1] == 1.0F) &&
				(scale[2] == 1.0F))
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					LM_DecodeLuxel(lightmap + (size_t)i * lb,
						r_lightdata565, &rr, &gg, &bb);
					bl[0] += rr;
					bl[1] += gg;
					bl[2] += bb;
				}
			}
			else
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					LM_DecodeLuxel(lightmap + (size_t)i * lb,
						r_lightdata565, &rr, &gg, &bb);
					bl[0] += rr * scale[0];
					bl[1] += gg * scale[1];
					bl[2] += bb * scale[2];
				}
			}

			lightmap += (size_t)size * lb;
		}
	}

	/* add all the dynamic lights */
	if (surf->dlightframe == r_framecount)
	{
		R_AddDynamicLights(surf);
	}

store:

	/* Split store loops by byte width (no per-texel branch). Both paths
	 * keep the exact historical packing: 16-bit is RGB1555 with gamma +
	 * 5-bit quant + alpha bit, 32-bit is gamma-corrected RGBA8. Both
	 * apply jitlight saturation (Q2P) toward grey before the overbright
	 * rescale; sat == 1.0 (default) skips it exactly. */
	bl = s_blocklights;

	if (bytes == 2)
	{
		uint16_t *dest16 = (uint16_t *)dest;
		int stride16 = (stride >> 1) - smax;

		for (i = 0; i < tmax; i++, dest16 += stride16)
		{
			for (j = 0; j < smax; j++)
			{
				r = Q_ftol(bl[0]);
				g = Q_ftol(bl[1]);
				b = Q_ftol(bl[2]);

				/* catch negative lights */
				if (r < 0)
				{
					r = 0;
				}

				if (g < 0)
				{
					g = 0;
				}

				if (b < 0)
				{
					b = 0;
				}

				/* determine the brightest of the three color components */
				if (r > g)
				{
					max = r;
				}
				else
				{
					max = g;
				}

				if (b > max)
				{
					max = b;
				}

				/* jitlight saturation: pull toward grey before rescale */
				if (sat < 1.0f)
				{
					grey = (int)(r * 0.33f + g * 0.34f + b * 0.33f);
					r = (int)(r * sat + grey * (1.0f - sat));
					g = (int)(g * sat + grey * (1.0f - sat));
					b = (int)(b * sat + grey * (1.0f - sat));
				}

				/* alpha is ONLY used for the mono lightmap case. For this
				   reason we set it to the brightest of the color components
				   so that things don't get too dim. */
				a = max;

				/* rescale all the color components if the
				   intensity of the greatest channel exceeds
				   1.0 */
				if (max > 255)
				{
#ifdef PLATFORM_DC
					float t = 255.0f * shz_invf((float)max);
#else
					float t = 255.0F / max;
#endif

					r = (int)(r * t);
					g = (int)(g * t);
					b = (int)(b * t);
					a = (int)(a * t);
				}

				/* Combined minlight + gamma LUT, then 5-bit quant
				 * per the GL_LIGHTMAP_PACK_RGB1555 convention. */
				*dest16++ = (uint16_t)
					((((a > 0) ? 1 : 0) << 15) |
					 (pal_quant5[r_lightpacktable[r]] << 10) |
					 (pal_quant5[r_lightpacktable[g]] << 5) |
					 pal_quant5[r_lightpacktable[b]]);

				bl += 3;
			}
		}
	}
	else
	{
		stride -= (smax << 2);

		for (i = 0; i < tmax; i++, dest += stride)
		{
			for (j = 0; j < smax; j++)
			{
				r = Q_ftol(bl[0]);
				g = Q_ftol(bl[1]);
				b = Q_ftol(bl[2]);

				/* catch negative lights */
				if (r < 0)
				{
					r = 0;
				}

				if (g < 0)
				{
					g = 0;
				}

				if (b < 0)
				{
					b = 0;
				}

				/* determine the brightest of the three color components */
				if (r > g)
				{
					max = r;
				}
				else
				{
					max = g;
				}

				if (b > max)
				{
					max = b;
				}

				/* jitlight saturation: pull toward grey before rescale */
				if (sat < 1.0f)
				{
					grey = (int)(r * 0.33f + g * 0.34f + b * 0.33f);
					r = (int)(r * sat + grey * (1.0f - sat));
					g = (int)(g * sat + grey * (1.0f - sat));
					b = (int)(b * sat + grey * (1.0f - sat));
				}

				/* alpha is ONLY used for the mono lightmap case. For this
				   reason we set it to the brightest of the color components
				   so that things don't get too dim. */
				a = max;

				/* rescale all the color components if the
				   intensity of the greatest channel exceeds
				   1.0 */
				if (max > 255)
				{
#ifdef PLATFORM_DC
					float t = 255.0f * shz_invf((float)max);
#else
					float t = 255.0F / max;
#endif

					r = (int)(r * t);
					g = (int)(g * t);
					b = (int)(b * t);
					a = (int)(a * t);
				}

				/* Combined minlight + gamma LUT (single lookup). */
				dest[0] = r_lightpacktable[r];
				dest[1] = r_lightpacktable[g];
				dest[2] = r_lightpacktable[b];
				dest[3] = (byte)a;
				dest += 4;

				bl += 3;
			}
		}
	}
}

void
R_BuildMinlightTable(void)
{
	int i, m;

	m = r_minlight ? Q_clamp((int)r_minlight->value, 0, 255) : 0;

	/* minlight != 0 still needs a vid_restart to affect lightmaps that are
	 * already baked; vertex-lit geometry follows the live table. */
	if (m == 0)
	{
		for (i = 0; i < 256; i++)
		{
			r_minlighttable[i] = (byte)i;
		}
	}
	else
	{
		for (i = 0; i < 256; i++)
		{
			float inf = (255.0f - m) * (float)i / 255.0f + m;
			inf = Q_clamp(inf, 0, 255);
			r_minlighttable[i] = (byte)inf;
		}
	}

	r_minlight_ready = true;
	R_BuildLightPackTable();
}

/* Q3 R_CreateDlightImage: centered inverse-square falloff blob for the
 * r_dynamic 2 projected pass. White RGB, alpha opaque (MODULATE carries
 * the color, DST_COLOR,ONE carries the blend). The outer ring is forced
 * to 0 so CLAMPED sampling past [0,1] (partial tris on coarse polys)
 * fades out instead of smearing the dim (up to ~94) natural border
 * into streaks. Ordered 4x4 Bayer dither (+-4 LSB): invisible on RGBA8,
 * and breaks the RGB565 contour banding on PVR (5-bit channels show
 * rings on big smooth pools otherwise). */

image_t *r_dlighttexture;    /* Q3-style inverse-square blob for r_dynamic 2 */

#define DLIGHT_SIZE 16

static const int dlight_bayer[4][4] = {
	{ 0, 8, 2, 10 },
	{ 12, 4, 14, 6 },
	{ 3, 11, 1, 9 },
	{ 15, 7, 13, 5 }
};

static void
R_DlightTextureData(byte out[DLIGHT_SIZE][DLIGHT_SIZE][4])
{
	int x, y;
	float d;
	int b;

	for (x = 0; x < DLIGHT_SIZE; x++)
	{
		for (y = 0; y < DLIGHT_SIZE; y++)
		{
			d = (DLIGHT_SIZE / 2 - 0.5f - x) * (DLIGHT_SIZE / 2 - 0.5f - x) +
				(DLIGHT_SIZE / 2 - 0.5f - y) * (DLIGHT_SIZE / 2 - 0.5f - y);
			b = (int)(4000.0f / d) +
				(dlight_bayer[y & 3][x & 3] - 8) / 2;

			if (b > 255)
			{
				b = 255;
			}
			else if (b < 75)
			{
				b = 0;
			}
			if (x == 0 || y == 0 ||
			    x == DLIGHT_SIZE - 1 || y == DLIGHT_SIZE - 1)
			{
				b = 0;
			}
			out[y][x][0] = (byte)b;
			out[y][x][1] = (byte)b;
			out[y][x][2] = (byte)b;
			out[y][x][3] = 255;
		}
	}
}

void
R_InitDlightTexture(void)
{
	byte dlightData[DLIGHT_SIZE][DLIGHT_SIZE][4];

	R_DlightTextureData(dlightData);

	r_dlighttexture = R_LoadPic("***dlight***", (byte *)dlightData, NULL,
			DLIGHT_SIZE, 0, DLIGHT_SIZE, 0, DLIGHT_SIZE * DLIGHT_SIZE, it_wall, 32);
	/* Same pinning discipline as the particle texture (the PVR
	 * R_LoadPic does not stamp the sequence): the slot survives
	 * R_FreeUnusedImages mid-registration on both renderers. */
	if (r_dlighttexture)
		r_dlighttexture->registration_sequence = registration_sequence;
}
