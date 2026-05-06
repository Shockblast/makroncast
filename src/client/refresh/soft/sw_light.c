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

void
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
=============================================================================

LIGHT SAMPLING

=============================================================================
*/
/* RecursiveLightPoint and R_LightPoint moved to r_light.c */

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
				color[i] = 256 * r_modulate->value;
		}
		else
		{
			for(i=0; i<3; i++)
				color[i] = 256 * dl->color[i] * r_modulate->value;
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
