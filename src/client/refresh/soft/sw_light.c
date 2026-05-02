/*
 * Makroncast - sw_light.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Software Render Dynamic Lighting Module.
 * 
 * Optimizations for PVR and SH-4 Architecture:
 * - Injected SH-4 Prefetching into BSP transversals to hide latency (RecursiveLightPoint).
 * - Fast floating-point standard library alternatives (fabs bypass).
 * - Implemented direct Frustum Box Culling checks during light population.
 * - Standardized contiguous heap commands onto memory tags API (Mem_Set).
 * 
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// sw_light.c

#include "header/local.h"

/*
=============================================================================

DYNAMIC LIGHTS

=============================================================================
*/

static void
R_MarkSurfaceLights(dlight_t *light, int bit, mnode_t *node, int lightframecount)
{
	msurface_t	*surf;
	int			i;

	// mark the polygons
	surf = r_worldmodel->surfaces + node->firstsurface;
	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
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
R_PushDlights
=============
*/
void
R_PushDlights (const model_t *model)
{
	int		i;
	dlight_t	*l;

	for (i=0, l = r_newrefdef.dlights ; i<r_newrefdef.num_dlights ; i++, l++)
	{
		// [DC] Frustum Culling for lights
		// Only cull if it's completely outside
		vec3_t mins, maxs;
		VectorSet(mins, l->origin[0] - l->intensity, l->origin[1] - l->intensity, l->origin[2] - l->intensity);
		VectorSet(maxs, l->origin[0] + l->intensity, l->origin[1] + l->intensity, l->origin[2] + l->intensity);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		R_MarkLights ( l, 1<<i,
			model->nodes + model->firstnode,
			r_framecount, R_MarkSurfaceLights);
	}
}


/*
=============================================================================

LIGHT SAMPLING

=============================================================================
*/
static int
RecursiveLightPoint (mnode_t *node, vec3_t start, vec3_t end, vec3_t pointcolor)
{
	float		front, back, frac;
	qboolean	side;
	cplane_t	*plane;
	vec3_t		mid;
	msurface_t	*surf;
	int		s, t, ds, dt;
	int		i;
	mtexinfo_t	*tex;
	int		maps;
	int		r;

	if (node->contents != CONTENTS_NODE)
		return -1; // didn't hit anything

	// calculate mid point

	// FIXME: optimize for axial
	plane = node->plane;
	front = DotProduct (start, plane->normal) - plane->dist;
	back = DotProduct (end, plane->normal) - plane->dist;
	side = front < 0;

	if ( (back < 0) == side)
	{
		sh4_prefetch(node->children[side]);
		return RecursiveLightPoint (node->children[side], start, end, pointcolor);
	}

	frac = front / (front-back);
	mid[0] = start[0] + (end[0] - start[0])*frac;
	mid[1] = start[1] + (end[1] - start[1])*frac;
	mid[2] = start[2] + (end[2] - start[2])*frac;
	if (plane->type < 3)	// axial planes
		mid[plane->type] = plane->dist;

	// go down front side
	sh4_prefetch(node->children[side]);
	r = RecursiveLightPoint (node->children[side], start, mid, pointcolor);
	if (r >= 0)
		return r;	// hit something

	// check for impact on this node
	surf = r_worldmodel->surfaces + node->firstsurface;
	for (i=0 ; i<node->numsurfaces ; i++, surf++)
	{
		byte		*lightmap;

		pref(surf + 1);

		if (surf->flags&(SURF_DRAWTURB|SURF_DRAWSKY))
			continue;	// no lightmaps

		tex = surf->texinfo;

		s = DotProduct (mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct (mid, tex->vecs[1]) + tex->vecs[1][3];
		if (s < surf->texturemins[0] ||
		t < surf->texturemins[1])
			continue;

		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];

		if ( ds > surf->extents[0] || dt > surf->extents[1] )
			continue;

		if (!surf->samples)
			return 0;

		ds >>= 4;
		dt >>= 4;

		lightmap = surf->samples;
		VectorCopy (vec3_origin, pointcolor);

		lightmap += 3 * (dt * ((surf->extents[0] >> 4) + 1) + ds);

		for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
				maps++)
		{
			const float *rgb;
			int j;

			rgb = r_newrefdef.lightstyles[surf->styles[maps]].rgb;

			/* Apply light level to models */
			for (j = 0; j < 3; j++)
			{
				float	scale;

				scale = rgb[j] * r_modulate->value;
				pointcolor[j] += lightmap[j] * scale * (1.0 / 255);
			}

			lightmap += 3 * ((surf->extents[0] >> 4) + 1) *
						((surf->extents[1] >> 4) + 1);
		}

		return 1;
	}

	// go down back side
	sh4_prefetch(node->children[!side]);
	return RecursiveLightPoint (node->children[!side], mid, end, pointcolor);
}

/*
===============
R_LightPoint
===============
*/
void
R_LightPoint (const entity_t *currententity, vec3_t p, vec3_t color)
{
	vec3_t		end;
	float		r;
	int			lnum;
	dlight_t	*dl;
	vec3_t		dist;
	vec3_t		pointcolor;

	if (!r_worldmodel->lightdata)
	{
		color[0] = color[1] = color[2] = 1.0;
		return;
	}

	end[0] = p[0];
	end[1] = p[1];
	end[2] = p[2] - 2048;

	r = RecursiveLightPoint (r_worldmodel->nodes, p, end, pointcolor);

	if (r == -1)
	{
		VectorCopy (vec3_origin, color);
	}
	else
	{
		VectorCopy (pointcolor, color);
	}

	//
	// add dynamic lights
	//
	for (lnum=0 ; lnum<r_newrefdef.num_dlights ; lnum++)
	{
		float add;

		dl = &r_newrefdef.dlights[lnum];
		VectorSubtract (currententity->origin,
						dl->origin,
						dist);
		add = dl->intensity - VectorLength(dist);
		add *= (1.0/256);
		if (add > 0)
		{
			VectorMA (color, add, dl->color, color);
		}
	}
}

//===================================================================


extern light_t	*blocklights, *blocklight_max;

/*
===============
R_AddDynamicLights
===============
*/
static void
R_AddDynamicLights (drawsurf_t* drawsurf)
{
	msurface_t 	*surf;
	int		lnum;
	int		smax, tmax;
	mtexinfo_t	*tex;

	surf = drawsurf->surf;
	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	tex = surf->texinfo;

	if (blocklight_max <= blocklights + smax*tmax*3)
	{
		r_outoflights = true;
		return;
	}

	for (lnum=0; lnum < r_newrefdef.num_dlights; lnum++)
	{
		vec3_t impact, local, color;
		float	dist, rad, minlight;
		int		i;
		dlight_t	*dl;
		int		negativeLight;

		if (!(surf->dlightbits & (1<<lnum)))
			continue;	// not lit by this light

		dl = &r_newrefdef.dlights[lnum];
		rad = dl->intensity;

		if(r_colorlight->value == 0)
		{
			for(i=0; i<3; i++)
				color[i] = 256;
		}
		else
		{
			for(i=0; i<3; i++)
				color[i] = 256 * dl->color[i];
		}

		//=====
		negativeLight = 0;
		if(rad < 0)
		{
			negativeLight = 1;
			rad = -rad;
		}
		//=====

		dist = DotProduct (dl->origin, surf->plane->normal) -
				surf->plane->dist;
		rad -= (dist < 0) ? -dist : dist; // Fast fabs
		minlight = DLIGHT_CUTOFF;	// dl->minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;

		for (i=0 ; i<3 ; i++)
		{
			impact[i] = dl->origin[i] -
					surf->plane->normal[i]*dist;
		}

		local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3];
		local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3];

		local[0] -= surf->texturemins[0];
		local[1] -= surf->texturemins[1];

		{
			int t, t_start, t_end, s_start, s_end;

			t_start = (int)((local[1] - minlight) * 0.0625f);
			if (t_start < 0) t_start = 0;
			t_end = (int)((local[1] + minlight) * 0.0625f) + 1;
			if (t_end > tmax) t_end = tmax;

			s_start = (int)((local[0] - minlight) * 0.0625f);
			if (s_start < 0) s_start = 0;
			s_end = (int)((local[0] + minlight) * 0.0625f) + 1;
			if (s_end > smax) s_end = smax;

			const float frad = rad;
			const float fiminlight = minlight;
			const float fsd_start = local[0] - (s_start * 16.0f);
			float ftd = local[1] - (t_start * 16.0f);
			
			const int ic0 = (int)color[0];
			const int ic1 = (int)color[1];
			const int ic2 = (int)color[2];

			for (t = t_start ; t < t_end ; t++, ftd -= 16.0f)
			{
				const float abs_ftd = (ftd < 0) ? -ftd : ftd;
				light_t *ps = blocklights + (t * smax + s_start) * 3;
				float fsd = fsd_start;
				int s;

				if (!negativeLight)
				{
					if (r_colorlight->value != 0)
					{
						for (s = s_start ; s < s_end ; s++, fsd -= 16.0f, ps += 3)
						{
							const float abs_fsd = (fsd < 0) ? -fsd : fsd;
							float fdist = (abs_fsd > abs_ftd) ? abs_fsd + (abs_ftd * 0.5f) : abs_ftd + (abs_fsd * 0.5f);

							if (fdist < fiminlight)
							{
								const int intensity = (int)(frad - fdist);
								ps[0] += intensity * ic0;
								ps[1] += intensity * ic1;
								ps[2] += intensity * ic2;
							}
						}
					}
					else
					{
						for (s = s_start ; s < s_end ; s++, fsd -= 16.0f, ps += 3)
						{
							const float abs_fsd = (fsd < 0) ? -fsd : fsd;
							float fdist = (abs_fsd > abs_ftd) ? abs_fsd + (abs_ftd * 0.5f) : abs_ftd + (abs_fsd * 0.5f);

							if (fdist < fiminlight)
							{
								const int val = (int)(frad - fdist) << 8;
								ps[0] += val; ps[1] += val; ps[2] += val;
							}
						}
					}
				}
				else
				{
					// Negative light
					for (s = s_start ; s < s_end ; s++, fsd -= 16.0f, ps += 3)
					{
						const float abs_fsd = (fsd < 0) ? -fsd : fsd;
						float fdist = (abs_fsd > abs_ftd) ? abs_fsd + (abs_ftd * 0.5f) : abs_ftd + (abs_fsd * 0.5f);

						if (fdist < fiminlight)
						{
							const int intensity = (int)(frad - fdist);
							if (r_colorlight->value != 0) {
								ps[0] -= intensity * ic0; if (ps[0] < 0) ps[0] = 0;
								ps[1] -= intensity * ic1; if (ps[1] < 0) ps[1] = 0;
								ps[2] -= intensity * ic2; if (ps[2] < 0) ps[2] = 0;
							} else {
								const int sub = intensity << 8;
								ps[0] -= sub; if (ps[0] < 0) ps[0] = 0;
								ps[1] -= sub; if (ps[1] < 0) ps[1] = 0;
								ps[2] -= sub; if (ps[2] < 0) ps[2] = 0;
							}
						}
					}
				}
			}
		}
	}
}

/*
===============
R_BuildLightMap

Combine and scale multiple lightmaps into the 8.8 format in blocklights
===============
*/
void
R_BuildLightMap (drawsurf_t* drawsurf)
{
	int			smax, tmax;
	int			size;
	byte		*lightmap;
	msurface_t	*surf;

	int			pix_count;

	surf = drawsurf->surf;

	smax = (surf->extents[0]>>4)+1;
	tmax = (surf->extents[1]>>4)+1;
	pix_count = smax*tmax;
	size = pix_count*3;

	if (blocklight_max <= blocklights + size)
	{
		r_outoflights = true;
		return;
	}

	// clear to no light
	Mem_Set(blocklights, 0, size * sizeof(light_t));

	if (r_fullbright->value || !r_worldmodel->lightdata)
	{
		return;
	}

	// add all the lightmaps
	lightmap = surf->samples;
	if (lightmap)
	{
		int maps;

		for (maps = 0 ; maps < MAXLIGHTMAPS && surf->styles[maps] != 255 ;
			 maps++)
		{
			unsigned scale;
			light_t  *curr_light, *max_light;

			curr_light = blocklights;
			max_light = blocklights + size;

			scale = drawsurf->lightadj[maps];	// 8.8 fraction

			if(r_colorlight->value == 0)
			{
				do
				{
					light_t light;

					light = lightmap[0];
					if (light < lightmap[1])
						light = lightmap[1];
					if (light < lightmap[2])
						light = lightmap[2];

					light *= scale;

					*curr_light += light;
					curr_light++;
					*curr_light += light;
					curr_light++;
					*curr_light += light;
					curr_light++;

					lightmap += 3; /* skip to next lightmap */
				}
				while(curr_light < max_light);
			}
			else
			{
				do
				{
					*curr_light += *lightmap * scale;
					curr_light++;
					lightmap ++; /* skip to next lightmap */
				}
				while(curr_light < max_light);
			}
		}
	}

	// add all the dynamic lights
	if (surf->dlightframe == r_framecount)
		R_AddDynamicLights (drawsurf);

	// bound, invert, and shift
	{
		light_t *curr_light = blocklights;
		const int max_val = 255 * 256;
		const int shift = 8 - VID_CBITS;
		const int max_grade = (VID_GRADES - 1) * 256; // = 63 * 256 = 16128
		int count = pix_count;

		while (count--)
		{
			// Red
			int t = curr_light[0];
			t = (max_val - t) >> shift;
			if (t < 0) t = 0; else if (t > max_grade) t = max_grade;
			curr_light[0] = t;

			// Green
			t = curr_light[1];
			t = (max_val - t) >> shift;
			if (t < 0) t = 0; else if (t > max_grade) t = max_grade;
			curr_light[1] = t;

			// Blue
			t = curr_light[2];
			t = (max_val - t) >> shift;
			if (t < 0) t = 0; else if (t > max_grade) t = max_grade;
			curr_light[2] = t;

			curr_light += 3;
		}
	}
}
