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

/* Per-frame dlight stats (item 4): reset in R_PushDlights. */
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
	int limit;

	if (!model)
		return;

	/* because the count has already advanced for this frame */
	r_dlightframecount = r_framecount;

	/* item 4: reset per-frame stats; item 2: world-path budget */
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

		R_MarkLights(l, 1 << i, model->nodes + model->firstnode, r_dlightframecount, 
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

	for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++)
	{
		if (lnum >= limit)
			continue;
		if (!(surf->dlightbits & (1 << lnum)))
		{
			continue; /* not lit by this light */
		}

		dl = &r_newrefdef.dlights[lnum];
		frad = dl->intensity;
		fdist = DotProduct(dl->origin, surf->plane->normal) -
				surf->plane->dist;
		frad -= fabsf(fdist);

		/* rad is now the highest intensity on the plane */
		fminlight = DLIGHT_CUTOFF;

		if (frad < fminlight)
		{
			continue;
		}

		fminlight = frad - fminlight;

		for (i = 0; i < 3; i++)
		{
			impact[i] = dl->origin[i] -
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

/*
 * Combine and scale multiple lightmaps into the floating format in blocklights
 */
void
R_BuildLightMap(msurface_t *surf, byte *dest, int stride, int bytes)
{
	int smax, tmax;
	int r, g, b, a, max;
	int i, j, size;
	byte *lightmap;
	float scale[4];
	int nummaps;
	float *bl;

	if (surf->texinfo->flags &
		(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
	{
		Com_Error(ERR_DROP, "%s called for non-lit surface", __func__);
	}

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;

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

	/* Guard against truncated/mismatched light data (defensive: the
	   container may be stale or corrupt): never read past the buffer. */
	if (lightmap && r_worldmodel && r_worldmodel->lightdata &&
		lightmap + (size_t)size * 3 * nummaps >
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
					bl[0] = lightmap[i * 3 + 0];
					bl[1] = lightmap[i * 3 + 1];
					bl[2] = lightmap[i * 3 + 2];
				}
			}
			else
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					bl[0] = lightmap[i * 3 + 0] * scale[0];
					bl[1] = lightmap[i * 3 + 1] * scale[1];
					bl[2] = lightmap[i * 3 + 2] * scale[2];
				}
			}

			lightmap += size * 3;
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
					bl[0] += lightmap[i * 3 + 0];
					bl[1] += lightmap[i * 3 + 1];
					bl[2] += lightmap[i * 3 + 2];
				}
			}
			else
			{
				for (i = 0; i < size; i++, bl += 3)
				{
					bl[0] += lightmap[i * 3 + 0] * scale[0];
					bl[1] += lightmap[i * 3 + 1] * scale[1];
					bl[2] += lightmap[i * 3 + 2] * scale[2];
				}
			}

			lightmap += size * 3;
		}
	}

	/* add all the dynamic lights */
	if (surf->dlightframe == r_framecount)
	{
		R_AddDynamicLights(surf);
	}

store:

	stride -= (smax << (bytes == 2 ? 1 : 2));
	bl = s_blocklights;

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

			/* alpha is ONLY used for the mono lightmap case. For this
			   reason we set it to the brightest of the color components
			   so that things don't get too dim. */
			a = max;

			/* rescale all the color components if the
			   intensity of the greatest channel exceeds
			   1.0 */
			if (max > 255)
			{
				float t = 255.0F / max;

				r = (int)(r * t);
				g = (int)(g * t);
				b = (int)(b * t);
				a = (int)(a * t);
			}

			/* Minlight floor via the shared table (identity when r_minlight
			 * is 0, so the old minlight_set branch is folded in). Gamma
			 * is applied per-branch below: the 4-byte path gamma-corrects
			 * (GL parity), the 2-byte path packs raw (GL parity: it never
			 * applied gamma). */
			r = r_minlighttable[r];
			g = r_minlighttable[g];
			b = r_minlighttable[b];

			if (bytes == 2)
			{
				/* 16-bit packed path (GL only: PVR always builds 4-byte
				 * and packs to RGB565 at upload). Exact equivalent of
				 * GL_LIGHTMAP_PACK_RGB1555 (gamma + 5-bit quant + a>0). */
				int r5 = pal_quant5[pal_gammatable[r]];
				int g5 = pal_quant5[pal_gammatable[g]];
				int b5 = pal_quant5[pal_gammatable[b]];
				int a1 = (a > 0) ? 1 : 0;
				*(unsigned short *)dest = (unsigned short)
					((a1 << 15) | (r5 << 10) | (g5 << 5) | b5);
				dest += 2;
			}
			else
			{
				dest[0] = pal_gammatable[r];
				dest[1] = pal_gammatable[g];
				dest[2] = pal_gammatable[b];
				dest[3] = (byte)a;
				dest += 4;
			}

			bl += 3;
		}
	}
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
