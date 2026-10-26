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
 * Lightmap handling
 *
 * GL-only: lightmap atlas allocation/upload and the LM_* registration
 * callbacks. The shared geometry builder LM_BuildPolygonFromSurface moved
 * to refresh/r_lightmap.c (used by the native-PVR build as well); the
 * PVR no-op stubs live in pvr_lightmap.c.
 *
 * =======================================================================
 */

#include "header/local.h"
#include "../display/metrics_vram.h"

extern gllightmapstate_t gl_lms;

int gl_lightmap_bytes = 4;

/* Named zone regions for the lightmap atlas buffers (RAMView mem-tree).
   Paired with the buffers below: created on alloc, untracked on free. */
static mem_region_t lm_regions[MAX_LIGHTMAPS];

void R_SetCacheState(msurface_t *surf);
void R_BuildLightMap(msurface_t *surf, byte *dest, int stride, int bytes);

void
LM_FreeLightmapBuffers(void)
{
	for (int i=0; i<MAX_LIGHTMAPS; i++)
	{
		if (gl_lms.lightmap_buffer[i])
		{
			MEM_ZoneRegionUntrack(lm_regions[i]);
			lm_regions[i] = NULL;
			Mem_Free(gl_lms.lightmap_buffer[i]);
		}
		gl_lms.lightmap_buffer[i] = NULL;
	}
}

static void
LM_AllocLightmapBuffer(int buffer, qboolean clean)
{
	const unsigned int lightmap_size =
		BLOCK_WIDTH * BLOCK_HEIGHT * gl_lightmap_bytes;
	qboolean fresh = false;

	if (!gl_lms.lightmap_buffer[buffer])
	{
		fresh = true;
		gl_lms.lightmap_buffer[buffer] = Mem_AllocTagged (lightmap_size, TAG_RENDERER);
		if (gl_lms.lightmap_buffer[buffer])
		{
			char region_name[32];
			Com_sprintf(region_name, sizeof(region_name), "lightmap%d", buffer);
			lm_regions[buffer] = MEM_ZoneRegionTrack(region_name,
				gl_lms.lightmap_buffer[buffer], lightmap_size,
				TAG_RENDERER);
		}
	}
	if (!gl_lms.lightmap_buffer[buffer])
	{
		Com_Error(ERR_FATAL, "%s: Could not allocate lightmap buffer %d\n",
			__func__, buffer);
	}
	if (clean || fresh)
	{
		/* Gaps to white (modulate-neutral 1.0), not black: the packer
		 * leaves unused texels between blocks and LINEAR filtering
		 * bleeds block edges into them. Black gaps would darken seams;
		 * 0xFF is white in both RGBA8 and RGB1555 (alpha bit set). */
		Mem_Set(gl_lms.lightmap_buffer[buffer], 0xFF, lightmap_size);
	}
}

void
LM_InitBlock(void)
{
	R_LMAtlasReset(gl_lms.allocated, BLOCK_WIDTH);

	gl_lms.dyn_dirty_top = BLOCK_HEIGHT;
	gl_lms.dyn_dirty_bottom = 0;

	if (gl_config.multitexture)
	{
		LM_AllocLightmapBuffer(gl_lms.current_lightmap_texture, false);
	}
}

void
LM_MarkDynamicDirty(int t, int tmax)
{
	if (t < gl_lms.dyn_dirty_top)
		gl_lms.dyn_dirty_top = t;
	if (t + tmax > gl_lms.dyn_dirty_bottom)
		gl_lms.dyn_dirty_bottom = t + tmax;
}

void
LM_UploadBlock(qboolean dynamic)
{
	const int texture = (dynamic)? 0 : gl_lms.current_lightmap_texture;
	const int buffer = (gl_config.multitexture)? gl_lms.current_lightmap_texture : 0;
	const GLenum internal_fmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_INTERNAL_16 : GL_RGBA;
	const GLenum data_type = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_DATA_TYPE_16 : GL_UNSIGNED_BYTE;
	const GLenum data_fmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_FORMAT_16 : GL_RGBA;
	int i;

	R_Bind(gl_state.lightmap_textures + texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	if (dynamic)
	{
		/* Dirty row range only (see LM_MarkDynamicDirty): most frames
		 * just a few surfaces carry dlights. Nothing placed means
		 * nothing samples the block, so skip the upload entirely. */
		if (gl_lms.dyn_dirty_bottom <= gl_lms.dyn_dirty_top)
		{
			return;
		}

		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, gl_lms.dyn_dirty_top, BLOCK_WIDTH,
				gl_lms.dyn_dirty_bottom - gl_lms.dyn_dirty_top,
				data_fmt, data_type,
				gl_lms.lightmap_buffer[buffer] +
				gl_lms.dyn_dirty_top * BLOCK_WIDTH * gl_lightmap_bytes);
	}
	else
	{
		glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt,
				BLOCK_WIDTH, BLOCK_HEIGHT,
				0, data_fmt, data_type,
				gl_lms.lightmap_buffer[buffer]);

	#if ENABLE_METRICS
		/* If the atlas is recreated (map change), reset the previous counter
		 * before accumulating the new one; if it's the first time, the reset
		 * is a no-op. */
		VRAM_ResetLightmaps();
		VRAM_AccountLightmap(BLOCK_WIDTH * BLOCK_HEIGHT * gl_lightmap_bytes);
	#endif

		if (gl_config.tilerendering && buffer != 0)
		{
			// Upload to all lightmap copies
			for (i = 1; i < MAX_LIGHTMAP_COPIES; i++)
			{
				R_Bind(gl_state.lightmap_textures + (MAX_LIGHTMAPS * i) + texture);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt,
					BLOCK_WIDTH, BLOCK_HEIGHT,
					0, data_fmt, data_type,
					gl_lms.lightmap_buffer[buffer]);
			}
		}

		if (++gl_lms.current_lightmap_texture == MAX_LIGHTMAPS)
		{
			Com_Error(ERR_DROP,
					"%s: MAX_LIGHTMAPS exceeded\n", __func__);
		}
	}
}

/*
 * returns a texture number and the position inside it.
 * Skyline packing itself lives in refresh/r_lmatlas.c (shared with PVR);
 * this keeps the GL signature/behavior and delegates the algorithm.
 */
qboolean
LM_AllocBlock(int w, int h, int *x, int *y)
{
	return R_LMAtlasAlloc(gl_lms.allocated, BLOCK_WIDTH, BLOCK_HEIGHT,
		w, h, x, y);
}

void
LM_CreateSurfaceLightmap(msurface_t *surf)
{
	int smax, tmax, buffer;
	byte *base;

	if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
	{
		return;
	}

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;

	if ((smax <= 0) || (tmax <= 0) ||
	    (smax > BLOCK_WIDTH) || (tmax > BLOCK_HEIGHT))
	{
		Com_Error(ERR_DROP, "%s: bad surface extents %dx%d\n",
				__func__, smax, tmax);
	}

	if (!LM_AllocBlock(smax, tmax, &surf->light_s, &surf->light_t))
	{
		LM_UploadBlock(false);
		LM_InitBlock();

		if (!LM_AllocBlock(smax, tmax, &surf->light_s, &surf->light_t))
		{
			Com_Error(ERR_FATAL, "%s: Consecutive calls to LM_AllocBlock(%d,%d) failed\n",
					__func__, smax, tmax);
		}
	}

	surf->lightmaptexturenum = gl_lms.current_lightmap_texture;
	surf->entity = NULL; /* static bake: no entity context */
	buffer = (gl_config.multitexture)? surf->lightmaptexturenum : 0;

	base = gl_lms.lightmap_buffer[buffer];
	base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * gl_lightmap_bytes;

	R_SetCacheState(surf);
	R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes,
			gl_lightmap_bytes);
}

void
LM_BeginBuildingLightmaps(model_t *m)
{
	static lightstyle_t lightstyles[MAX_LIGHTSTYLES];
	int i;

	gl_lightmap_bytes = ((int)r_lightmap_format->value) ? 2 : 4;

	const GLenum lm_dtype = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_DATA_TYPE_16 : GL_UNSIGNED_BYTE;
	const GLenum lm_dfmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_FORMAT_16 : GL_RGBA;
	const GLenum lm_ifmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_INTERNAL_16 : GL_RGBA;

	Mem_Zero(gl_lms.allocated, sizeof(gl_lms.allocated));
	LM_FreeLightmapBuffers();

	r_framecount = 1; /* no dlightcache */

	/* setup the base lightstyles so the lightmaps
	   won't have to be regenerated the first time
	   they're seen */
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		lightstyles[i].rgb[0] = 1;
		lightstyles[i].rgb[1] = 1;
		lightstyles[i].rgb[2] = 1;
		lightstyles[i].white = 3;
	}

	r_newrefdef.lightstyles = lightstyles;

	if (!gl_state.lightmap_textures)
	{
		gl_state.lightmap_textures = TEXNUM_LIGHTMAPS;
	}

	gl_lms.current_lightmap_texture = 1;

	if (gl_config.multitexture)
	{
		LM_AllocLightmapBuffer(gl_lms.current_lightmap_texture, false);
		return;
	}

	// dynamic lightmap for classic rendering path (no multitexture)
	LM_AllocLightmapBuffer(0, true);

	/* initialize the dynamic lightmap texture */
	R_Bind(gl_state.lightmap_textures + 0);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	/* Define texture-0 storage now (128x128, undefined contents). Without
	 * this, every LM_UploadBlock(true) targets an image-less texture:
	 * desktop GL errors and GLdc aborts the upload (INVALID_OPERATION,
	 * "Called glTexSubImage2D on unbound or uninitialized texture"),
	 * leaving all dynamic surfaces sampling an undefined texture. The
	 * first per-frame SubImage then only fills the used rows, exactly
	 * like the static atlases LM_UploadBlock(false) defines below. */
	glTexImage2D(GL_TEXTURE_2D, 0, lm_ifmt,
			BLOCK_WIDTH, BLOCK_HEIGHT,
			0, lm_dfmt, lm_dtype, NULL);
}

void
LM_EndBuildingLightmaps(void)
{
	LM_UploadBlock(false);
}

/*
 * R_RebuildWorldLightmaps
 *
 * When the world model is preserved across a vid_restart, Mod_LoadFaces is not
 * re-run, so the lightmap atlas was never rebuilt after R_Shutdown tore down
 * the GL context state (LM_FreeLightmapBuffers). Replay the atlas construction
 * pass that Mod_LoadFaces performs. Self-guards: a fresh load has buffers
 * allocated already and this becomes a no-op. The raw light data is untouched
 * (it lives in the preserved hunk), so only the GL-side upload is redone.
 */
void
R_RebuildWorldLightmaps(model_t *mod)
{
	int i, nsorted;
	msurface_t **sorted;

	if (!mod || mod->type != mod_brush)
		return;

	/* Fresh Mod_LoadFaces already (re)allocated the buffers - nothing to do. */
	if (gl_lms.lightmap_buffer[0] || gl_lms.lightmap_buffer[1])
		return;

	LM_BeginBuildingLightmaps(mod);

	/* Same allocation order as the load-time bake (large first). */
	sorted = NULL;
	nsorted = 0;
	if (mod->numsurfaces > 0)
	{
		sorted = (msurface_t **)Mem_AllocTagged(
			(size_t)mod->numsurfaces * sizeof(*sorted), TAG_TEMP);
		if (sorted)
			nsorted = R_LMSortLitSurfaces(mod, sorted, mod->numsurfaces);
	}

	for (i = 0; i < nsorted; i++)
		LM_CreateSurfaceLightmap(sorted[i]);

	if (sorted)
		Mem_Free(sorted);

	LM_EndBuildingLightmaps();
}

