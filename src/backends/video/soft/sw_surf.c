/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */
// sw_surf.c: surface-related refresh code

#include "header/local.h"

static int		sourcetstep;
static void		*prowdestbase;
static unsigned char	*pbasesource;
static int		r_stepback;
static int		r_lightwidth;
static int		r_numvblocks;
static unsigned char	*r_source, *r_sourcemax;
static unsigned		*r_lightptr;

void R_BuildLightMap (drawsurf_t *drawsurf);

static int	sc_size;
static surfcache_t	*sc_rover;
surfcache_t	*sc_base;
static mem_buffer_t sc_base_buf = NULL;

/*
 * Apply lighting to a span of surface pixels.
 *
 * sw_lighting_quality 0 (Dreamcast): "Fuzzy Grey" fast-path.
 *   If the R/G/B light values are close enough to be "near-grey", use a
 *   single colormap lookup per pixel (fast path). Only uses the full
 *   split-channel RGB path when the light is genuinely strongly colored
 *   (e.g. rocket flashes, colored dynamic lights). This is the original
 *   Makroncast optimization adapted for the 64-grade colormap.
 *
 * sw_lighting_quality 1 (PC/Yamagi): full color via R_ApplyLight.
 *   Always uses the correct R/G/B per-channel path.
 */
static void
R_DrawSurfaceBlock_Light (pixel_t *prowdest, pixel_t *psource, int size,
			  int *i_light, int *i_lightstep)
{
	int i;

	pref(psource);

	if (sw_lighting_quality->value <= 0)
	{
		/* ---------- Mode 0: "Fuzzy Grey" Dreamcast fast-path ----------
		 * Original thresholds were (1024<<16) / (256<<16) for VID_CBITS=8.
		 * With VID_CBITS=6, blocklights values are 4x smaller, so we scale
		 * thresholds down by 4: (256<<16) for light, (64<<16) for step. */
		qboolean is_grey =
			(abs(i_light[0] - i_light[1]) < (256 << 16) &&
			 abs(i_light[0] - i_light[2]) < (256 << 16) &&
			 abs(i_lightstep[0] - i_lightstep[1]) < (64 << 16) &&
			 abs(i_lightstep[0] - i_lightstep[2]) < (64 << 16));

		if (is_grey)
		{
			/* Near-grey light: single colormap lookup (fastest path) */
			int step = i_lightstep[0];
			int l    = i_light[0];

			for (i = 0; i < size; i++)
			{
				prowdest[i] = vid_colormap[psource[i] + R_ClampLight(l >> 16)];
				l += step;
			}
		}
		else
		{
			/* Strongly colored light: full RGB path with black-dot safety */
			int ir = i_light[0], ig = i_light[1], ib = i_light[2];
			int isr = i_lightstep[0], isg = i_lightstep[1], isb = i_lightstep[2];

			for (i = 0; i < size; i++)
			{
				int l0 = R_ClampLight(ir >> 16);
				int l1 = R_ClampLight(ig >> 16);
				int l2 = R_ClampLight(ib >> 16);

				int i_c = vid_colormap_pre_r[l0 + psource[i]]
				        | (vid_colormap_pre_g[l1 + psource[i]] << 5)
				        | (vid_colormap_pre_b[l2 + psource[i]] << 10);

				pixel_t res;
				if (d_32768to8table)
				{
					res = d_32768to8table[i_c];
				}
				else if (d_16to8table)
				{
					int r5 = i_c & 31;
					int g5 = (i_c >> 5) & 31;
					int b5 = (i_c >> 10) & 31;
					int g6 = (g5 << 1) | (g5 >> 4);
					int idx16 = r5 | (g6 << 5) | (b5 << 11);
					res = d_16to8table[idx16 & 0xFFFF];
				}
				else
				{
					int min_l = l0 < l1 ? (l0 < l2 ? l0 : l2) : (l1 < l2 ? l1 : l2);
					res = vid_colormap[psource[i] + min_l];
				}

				if (res == 0 && psource[i] != 0)
				{
					/* 5-bit precision too low or palette mapping failed:
					 * fall back to grey path with the brightest channel */
					int min_l = l0 < l1 ? (l0 < l2 ? l0 : l2) : (l1 < l2 ? l1 : l2);
					prowdest[i] = vid_colormap[psource[i] + min_l];
				}
				else
				{
					prowdest[i] = res;
				}

				ir += isr; ig += isg; ib += isb;
			}
		}
	}
	else
	{
		/* ---------- Mode 1: PC / Yamagi full-color ---------- */
		for (i = 0; i < size; i++)
		{
			light3_t light;
			light[0] = i_light[0] >> 16;
			light[1] = i_light[1] >> 16;
			light[2] = i_light[2] >> 16;

			prowdest[i] = R_ApplyLight(psource[i], light);

			i_light[0] += i_lightstep[0];
			i_light[1] += i_lightstep[1];
			i_light[2] += i_lightstep[2];
		}
	}
}


/*
================
R_DrawSurfaceBlock8_anymip
================
*/
static void
R_DrawSurfaceBlock8_anymip (int level, int surfrowbytes)
{
	int		v, i, size;
	pixel_t	*psource, *prowdest;

	size = 1 << level;
	psource = pbasesource;
	prowdest = prowdestbase;

	// Optimization: Precalculate shift value for division by size
	// size = 1 << level
	// 1.0f / size * 65536.0f  ==>  (1 << 16) >> level  ==>  1 << (16 - level)
	int block_shift = 16 - level;
    
	for (v=0 ; v<r_numvblocks ; v++)
	{
		int j;
		int i_light[3], i_lightstep[3];
		int i_lightleft[3], i_lightright[3];
		int i_lightleftstep[3], i_lightrightstep[3];

		// the fractional light values should range from 0 to (VID_GRADES - 1) << 16
		for(j=0; j<3; j++)
		{
			i_lightleft[j] = r_lightptr[j] << 16;
			i_lightright[j] = r_lightptr[j+3] << 16;
			
			// Replace float math with integer shifts
			// (Delta) * (1/size) * 65536  --> (Delta) << (16 - level)
			i_lightleftstep[j] = (r_lightptr[j + r_lightwidth*3] - r_lightptr[j]) << block_shift;
			i_lightrightstep[j] = (r_lightptr[j+3 + r_lightwidth*3] - r_lightptr[j+3]) << block_shift;
		}
		r_lightptr += r_lightwidth * 3;

		for (i=0 ; i<size ; i++)
		{
			// Calculate step and start for the current line
			// (Right - Left) / size
			// (Right - Left) >> level
			for(j=0; j<3; j++)
			{
				i_lightstep[j] = (i_lightright[j] - i_lightleft[j]) >> level;
				i_light[j] = i_lightleft[j];
			}

			R_DrawSurfaceBlock_Light(prowdest, psource, size, i_light, i_lightstep);

			psource += sourcetstep;

			for(j=0; j<3; j++)
			{
				i_lightright[j] += i_lightrightstep[j];
				i_lightleft[j] += i_lightleftstep[j];
			}

			prowdest += surfrowbytes;
		}

		if (psource >= r_sourcemax)
			psource -= r_stepback;
	}
}


/*
===============
R_DrawSurface
===============
*/
static void
R_DrawSurface (drawsurf_t *drawsurf)
{
	unsigned char	*basetptr;
	int		smax, tmax, twidth;
	int		u;
	int		soffset, basetoffset, texwidth;
	int		blocksize;
	unsigned char	*pcolumndest;
	image_t		*mt;
	int		blockdivshift;
	int		r_numhblocks;

	mt = drawsurf->image;

	r_source = mt->pixels[drawsurf->surfmip];

	// the fractional light values should range from 0 to (VID_GRADES - 1) << 16
	// from a source range of 0 - 255

	texwidth = mt->width >> drawsurf->surfmip;

	blocksize = 16 >> drawsurf->surfmip;
	blockdivshift = NUM_MIPS - drawsurf->surfmip;

	r_lightwidth = (drawsurf->surf->extents[0]>>4)+1;

	r_numhblocks = drawsurf->surfwidth >> blockdivshift;
	r_numvblocks = drawsurf->surfheight >> blockdivshift;

	//==============================

	smax = mt->width >> drawsurf->surfmip;
	twidth = texwidth;
	tmax = mt->height >> drawsurf->surfmip;
	sourcetstep = texwidth;
	r_stepback = tmax * twidth;

	r_sourcemax = r_source + (tmax * smax);

	soffset = drawsurf->surf->texturemins[0];
	basetoffset = drawsurf->surf->texturemins[1];

	// << 16 components are to guarantee positive values for %
	soffset = ((soffset >> drawsurf->surfmip) + (smax << SHIFT16XYZ)) % smax;
	basetptr = &r_source[((((basetoffset >> drawsurf->surfmip)
		+ (tmax << SHIFT16XYZ)) % tmax) * twidth)];

	pcolumndest = drawsurf->surfdat;

	for (u=0 ; u<r_numhblocks; u++)
	{
		r_lightptr = (unsigned *)blocklights + u * 3;

		if (r_lightptr >= (unsigned *)blocklight_max)
		{
			r_outoflights = true;
			continue;
		}

		prowdestbase = pcolumndest;

		pbasesource = basetptr + soffset;

		R_DrawSurfaceBlock8_anymip(NUM_MIPS - drawsurf->surfmip, drawsurf->rowbytes);

		soffset = soffset + blocksize;
		if (soffset >= smax)
			soffset = 0;

		pcolumndest += blocksize;
	}
}


//=============================================================================

/*
================
R_InitCaches

================
*/
void
R_InitCaches (void)
{
	int		size;

	// calculate size to allocate
	int pix;
	// surface cache size at 320x240 — fixed 512KB, rover evicts LRU
	size = MEM_KB(512);

	pix = vid_buffer_width * vid_buffer_height;
	if (pix > 64000)
		size += (pix - 64000) * 3;

	if (r_farsee->value > 0)
		size *= 2;

	if (sw_surfcacheoverride->value > size)
	{
		size = sw_surfcacheoverride->value;
	}

	// round up to page size (8KB)
	size = (size + (MEM_KB(8) - 1)) & ~(MEM_KB(8) - 1);

	sc_size = size;
	/* Surface Cache: Allocate from Hunk (freed on each map load by CM_LoadMap).
	   R_InitCaches is re-entered on vid_restart — reuse the existing buffer
	   (it survives because the hunk is only cleared on map change) instead of
	   stranding a fresh 512KB allocation each restart. */
	sc_base_buf = Mem_BufferFind(hunk_island, "sw_surface_cache");
	if (sc_base_buf)
	{
		size_t cap = Mem_BufferCapacity(sc_base_buf);
		if (cap > 64 && size > (int)(cap - 64))
			size = cap - 64;
	}
	else
	{
		sc_base_buf = Mem_BufferCreate(hunk_island, "sw_surface_cache", sc_size + 64, TAG_SURFACE_CACHE);
	}
	sc_size = size;

	void *sc_base_unaligned = sc_base_buf ? Mem_BufferData(sc_base_buf) : NULL;

	if (!sc_base_unaligned)
	{
		Com_Error(ERR_FATAL, "%s: Can't allocate cache.", __func__);
		return;
	}

	/* DC: Ensure the whole sc_base block starts at 32-byte boundary */
	sc_base = (surfcache_t *)ALIGN_32((unsigned long)sc_base_unaligned);

	sc_rover = sc_base;

	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}

/*
 * R_RebuildWorldLightmaps
 *
 * Software renderer keeps its per-surface lightmap data in the surface cache,
 * which survives vid_restart (see R_InitCaches). Nothing GL-context-bound needs
 * rebuilding, so this is a no-op.
 */
void
R_RebuildWorldLightmaps(model_t *mod)
{
	(void)mod;
}


/*
==================
D_FlushCaches
==================
*/
void
D_FlushCaches (void)
{
	surfcache_t     *c;

	if (!sc_base)
		return;

	for (c = sc_base ; c ; c = c->next)
	{
		if (c->owner)
		{
			*c->owner = NULL;
			c->owner = NULL;
		}
	}

	sc_rover = sc_base;
	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}

/*
==================
D_ResetCaches
==================
*/
void
D_ResetCaches (void)
{
	if (!sc_base)
		return;

	sc_rover = sc_base;
	sc_base->next = NULL;
	sc_base->owner = NULL;
	sc_base->size = sc_size;
}

/*
=================
D_SCAlloc
=================
*/
static surfcache_t *
D_SCAlloc (int width, int size)
{
	surfcache_t	*new;

	if ((width < 0) || (width > 256))
	{
		Com_Error(ERR_FATAL, "%s: bad cache width %d\n", __func__, width);
	}

	if ((size <= 0) || (size > 0x10000))
	{
		Com_Error(ERR_FATAL, "%s: bad cache size %d\n", __func__, size);
	}

	// DC: Use 32-byte alignment for SH-4 Store Queues / Cache Lines
	size += ((char*)sc_base->data - (char*)sc_base);
	size = ALIGN_32(size);
	if (size > sc_size)
	{
		Com_Error(ERR_FATAL, "%s: %i > cache size of %i", __func__, size, sc_size);
	}

	// if there is not size bytes after the rover, reset to the start
	if ( !sc_rover || (byte *)sc_rover - (byte *)sc_base > sc_size - size)
	{
		sc_rover = sc_base;
	}

	// colect and free surfcache_t blocks until the rover block is large enough
	new = sc_rover;
	if (sc_rover->owner)
		*sc_rover->owner = NULL;

	while (new->size < size)
	{
		// free another
		sc_rover = sc_rover->next;
		if (!sc_rover)
		{
			Com_Error(ERR_FATAL, "%s: hit the end of memory", __func__);
		}
		if (sc_rover->owner)
			*sc_rover->owner = NULL;

		new->size += sc_rover->size;
		new->next = sc_rover->next;
	}

	// create a fragment out of any leftovers
	if (new->size - size > 256)
	{
		sc_rover = (surfcache_t *)( (byte *)new + size);
		sc_rover->size = new->size - size;
		sc_rover->next = new->next;
		sc_rover->width = 0;
		sc_rover->owner = NULL;
		new->next = sc_rover;
		new->size = size;
	}
	else
		sc_rover = new->next;

	new->width = width;
	// DEBUG
	if (width > 0)
		new->height = (size - sizeof(*new)) / width;

	new->owner = NULL; // should be set properly after return

	return new;
}

//=============================================================================

static drawsurf_t	r_drawsurf;

/*
================
D_CacheSurface
================
*/
surfcache_t *
D_CacheSurface (const entity_t *currententity, msurface_t *surface, int miplevel)
{
	surfcache_t	*cache;
	float		surfscale;

	//
	// if the surface is animating or flashing, flush the cache
	//
	r_drawsurf.image = R_TextureAnimation (currententity, surface->texinfo);
	r_drawsurf.lightadj[0] = r_newrefdef.lightstyles[surface->styles[0]].white * 128 * r_modulate->value;
	r_drawsurf.lightadj[1] = r_newrefdef.lightstyles[surface->styles[1]].white * 128 * r_modulate->value;
	r_drawsurf.lightadj[2] = r_newrefdef.lightstyles[surface->styles[2]].white * 128 * r_modulate->value;
	r_drawsurf.lightadj[3] = r_newrefdef.lightstyles[surface->styles[3]].white * 128 * r_modulate->value;

	//
	// see if the cache holds apropriate data
	//
	cache = surface->cachespots[miplevel];

	if (cache && !cache->dlight && surface->dlightframe != r_framecount
			&& cache->image == r_drawsurf.image
			&& cache->lightadj[0] == r_drawsurf.lightadj[0]
			&& cache->lightadj[1] == r_drawsurf.lightadj[1]
			&& cache->lightadj[2] == r_drawsurf.lightadj[2]
			&& cache->lightadj[3] == r_drawsurf.lightadj[3] )
		return cache;

	//
	// determine shape of surface
	//
	surfscale = 1.0 / (1<<miplevel);
	r_drawsurf.surfmip = miplevel;
	r_drawsurf.surfwidth = surface->extents[0] >> miplevel;
	r_drawsurf.rowbytes = r_drawsurf.surfwidth;
	r_drawsurf.surfheight = surface->extents[1] >> miplevel;

	//
	// allocate memory if needed
	//
	if (!cache) // if a texture just animated, don't reallocate it
	{
		cache = D_SCAlloc (r_drawsurf.surfwidth,
						   r_drawsurf.rowbytes * r_drawsurf.surfheight);
		surface->cachespots[miplevel] = cache;
		cache->owner = &surface->cachespots[miplevel];
		cache->mipscale = surfscale;
	}

	if (surface->dlightframe == r_framecount)
		cache->dlight = 1;
	else
		cache->dlight = 0;

	r_drawsurf.surfdat = (pixel_t *)cache->data;

	cache->image = r_drawsurf.image;
	cache->lightadj[0] = r_drawsurf.lightadj[0];
	cache->lightadj[1] = r_drawsurf.lightadj[1];
	cache->lightadj[2] = r_drawsurf.lightadj[2];
	cache->lightadj[3] = r_drawsurf.lightadj[3];

	//
	// draw and light the surface texture
	//
	r_drawsurf.surf = surface;

	c_surf++;

	// calculate the lightings
	R_BuildLightMap (&r_drawsurf);

	// rasterize the surface into the cache
	R_DrawSurface (&r_drawsurf);

	return cache;
}
