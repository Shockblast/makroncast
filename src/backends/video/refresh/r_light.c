/*
 * Makroncast - r_light.c
 * 
 * Unified Dynamic Lighting Manager.
 * Provides shared BSP marking and light population logic for all renderers.
 */

#include <math.h>
#include "r_shared.h"

int r_dlightframecount;
vec3_t lightspot;
cplane_t *lightplane;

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

	surf = r_worldmodel->surfaces + node->firstsurface;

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
		 *    minus the DLIGHT_CUTOFF threshold, it cannot possibly illuminate it.
		 */
		float abs_dist = (dist < 0) ? -dist : dist;
		if (abs_dist >= light->intensity - DLIGHT_CUTOFF)
			continue;

		/* 2. Texture-Space Bounding Box Overlap Check:
		 *    Verify if the projection of the light's sphere onto the surface's
		 *    plane actually intersects the physical boundaries of the surface texture.
		 */
		mtexinfo_t *tex = surf->texinfo;
		if (tex)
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

		if (surf->dlightframe != lightframecount)
		{
			surf->dlightbits = 0;
			surf->dlightframe = lightframecount;
		}

		surf->dlightbits |= bit;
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

	if (node->contents != CONTENTS_NODE)
		return;

	splitplane = node->plane;

	/* [Makroncast Optimization: SH-4 Prefetch]
	 * Pull both BSP children into the operand cache before evaluating the
	 * FPU load/math. Hides memory latency through spatial evaluation.
	 */
	CPU_Prefetch(node->children[0]);
	CPU_Prefetch(node->children[1]);

	dist = DotProduct(light->origin, splitplane->normal) - splitplane->dist;
	intensity = light->intensity;

	if (dist > intensity - DLIGHT_CUTOFF)
	{
		R_MarkLights(light, bit, node->children[0], lightframecount, mark_surface_lights);
		return;
	}

	if (dist < -intensity + DLIGHT_CUTOFF)
	{
		R_MarkLights(light, bit, node->children[1], lightframecount, mark_surface_lights);
		return;
	}

	mark_surface_lights(light, bit, node, lightframecount);

	R_MarkLights(light, bit, node->children[0], lightframecount, mark_surface_lights);
	R_MarkLights(light, bit, node->children[1], lightframecount, mark_surface_lights);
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

	if (!model)
		return;

	/* because the count has already advanced for this frame */
	r_dlightframecount = r_framecount;

	l = r_newrefdef.dlights;

	for (i = 0; i < r_newrefdef.num_dlights; i++, l++)
	{
		VectorSet(mins, l->origin[0] - l->intensity, l->origin[1] - l->intensity, l->origin[2] - l->intensity);
		VectorSet(maxs, l->origin[0] + l->intensity, l->origin[1] + l->intensity, l->origin[2] + l->intensity);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		R_MarkLights(l, 1 << i, model->nodes + model->firstnode, r_dlightframecount, 
			R_MarkSurfaceLights);
	}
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
	int			i, j, maps;
	int			ds, dt, s, t;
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

		lightmap += 3 * (dt * ((surf->extents[0] >> 4) + 1) + ds);

		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
		{
			const float *rgb = r_newrefdef.lightstyles[surf->styles[maps]].rgb;
			float scale = r_modulate->value / 255.0f;

			for (j = 0; j < 3; j++)
				out_color[j] += lightmap[j] * rgb[j] * scale;

			lightmap += 3 * ((surf->extents[0] >> 4) + 1) * ((surf->extents[1] >> 4) + 1);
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
		VectorCopy(pointcolor, color);

	/* add dynamic lights */
	dl = r_newrefdef.dlights;
	for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++, dl++)
	{
		float add;
		VectorSubtract(currententity->origin, dl->origin, dist);
		add = (dl->intensity - VectorLength(dist)) * (1.0f / 256.0f);
		
		if (add > 0)
			VectorMA(color, add, dl->color, color);
	}
}

/* Shared brightness tables (moved from gl/gl_image.c R_InitRendererImages
 * so both renderers read identical values; behavior unchanged). */

byte r_intensitytable[256];
byte r_minlighttable[256];

void
R_BuildIntensityTable(void)
{
	int i;

	if (!r_intensity)
		return;

	/* init intensity conversions */
	if (r_intensity->value <= 1)
	{
		Cvar_Set("gl_intensity", "1");
	}

	for (i = 0; i < 256; i++)
	{
		int j;

		j = (int)(i * r_intensity->value);
		j = Q_min(j, 255);

		r_intensitytable[i] = (byte)j;
	}
}

byte
R_LightPackGamma(int v)
{
	if (v < 0)
		v = 0;
	if (v > 255)
		v = 255;
	return pal_gammatable[r_minlighttable[v]];
}

void
R_BuildMinlightTable(void)
{
	int i, m;

	if (!r_minlight)
		return;

	// I know, minimum light level's calculation is much simpler than gamma.
	// But will still need a vid_restart to apply its values to currently loaded
	// lightmaps. Also, memory is cheaper than CPU.
	m = Q_clamp((int)r_minlight->value, 0, 255);

	if (m == 0)	// minlight == 0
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
}
