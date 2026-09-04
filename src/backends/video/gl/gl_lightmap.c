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
 * =======================================================================
 */

#include "header/local.h"
#include "../display/metrics_vram.h"

#ifndef RENDERER_PVR
extern gllightmapstate_t gl_lms;

int gl_lightmap_bytes = 4;

void R_SetCacheState(msurface_t *surf);
void R_BuildLightMap(msurface_t *surf, byte *dest, int stride);

void
LM_FreeLightmapBuffers(void)
{
	for (int i=0; i<MAX_LIGHTMAPS; i++)
	{
		if (gl_lms.lightmap_buffer[i])
		{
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

	if (!gl_lms.lightmap_buffer[buffer])
	{
		gl_lms.lightmap_buffer[buffer] = Mem_AllocTagged (lightmap_size, TAG_RENDERER);
	}
	if (!gl_lms.lightmap_buffer[buffer])
	{
		Com_Error(ERR_FATAL, "%s: Could not allocate lightmap buffer %d\n",
			__func__, buffer);
	}
	if (clean)
	{
		Mem_Zero (gl_lms.lightmap_buffer[buffer], lightmap_size);
	}
}

void
LM_InitBlock(void)
{
	Mem_Zero(gl_lms.allocated, sizeof(gl_lms.allocated));

	if (gl_config.multitexture)
	{
		LM_AllocLightmapBuffer(gl_lms.current_lightmap_texture, false);
	}
}

void
LM_UploadBlock(qboolean dynamic)
{
	const int texture = (dynamic)? 0 : gl_lms.current_lightmap_texture;
	const int buffer = (gl_config.multitexture)? gl_lms.current_lightmap_texture : 0;
	const GLenum internal_fmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_INTERNAL_16 : GL_RGBA;
	const GLenum data_type = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_DATA_TYPE_16 : GL_UNSIGNED_BYTE;
	const GLenum data_fmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_FORMAT_16 : GL_RGBA;
	int height = 0, i;

	R_Bind(gl_state.lightmap_textures + texture);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	if (dynamic)
	{
		for (i = 0; i < BLOCK_WIDTH; i++)
		{
			if (gl_lms.allocated[i] > height)
			{
				height = gl_lms.allocated[i];
			}
		}

		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, BLOCK_WIDTH,
				height, data_fmt, data_type,
				gl_lms.lightmap_buffer[buffer]);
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
 * returns a texture number and the position inside it
 */
qboolean
LM_AllocBlock(int w, int h, int *x, int *y)
{
	int i, j;
	int best, best2;

	best = BLOCK_HEIGHT;

	for (i = 0; i < BLOCK_WIDTH - w; i++)
	{
		best2 = 0;

		for (j = 0; j < w; j++)
		{
			if (gl_lms.allocated[i + j] >= best)
			{
				break;
			}

			if (gl_lms.allocated[i + j] > best2)
			{
				best2 = gl_lms.allocated[i + j];
			}
		}

		if (j == w)
		{
			/* this is a valid spot */
			*x = i;
			*y = best = best2;
		}
	}

	if (best + h > BLOCK_HEIGHT)
	{
		return false;
	}

	for (i = 0; i < w; i++)
	{
		gl_lms.allocated[*x + i] = best + h;
	}
	*x += best;
	return true;
}

#endif /* !RENDERER_PVR */

void
LM_BuildPolygonFromSurface(model_t *currentmodel, msurface_t *fa)
{
	int i, lindex, lnumverts;
	medge_t *pedges, *r_pedge;
	float *vec;
	float s, t;
	glpoly_t *poly;
	vec3_t total;

	/* reconstruct the polygon */
	pedges = currentmodel->edges;
	lnumverts = fa->numedges;

	VectorClear(total);

	/* draw texture */
	poly = Hunk_Alloc(sizeof(glpoly_t) +
		   (lnumverts - 4) * VERTEXSIZE * sizeof(float));
	poly->next = fa->polys;
	poly->flags = fa->flags;
	fa->polys = poly;
	poly->numverts = lnumverts;

	for (i = 0; i < lnumverts; i++)
	{
		lindex = currentmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			vec = currentmodel->vertexes[r_pedge->v[0]].position;
		}
		else
		{
			r_pedge = &pedges[-lindex];
			vec = currentmodel->vertexes[r_pedge->v[1]].position;
		}

		s = DotProduct(vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s /= fa->texinfo->image->width;

		t = DotProduct(vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t /= fa->texinfo->image->height;

		VectorAdd(total, vec, total);
		VectorCopy(vec, poly->verts[i]);
		poly->verts[i][3] = s;
		poly->verts[i][4] = t;

		/* lightmap texture coordinates */
		s = DotProduct(vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s * 16;
		s += 8;
		s /= BLOCK_WIDTH * 16; /* fa->texinfo->texture->width; */

		t = DotProduct(vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t * 16;
		t += 8;
		t /= BLOCK_HEIGHT * 16; /* fa->texinfo->texture->height; */

		poly->verts[i][5] = s;
		poly->verts[i][6] = t;
	}
}

#ifndef RENDERER_PVR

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
	buffer = (gl_config.multitexture)? surf->lightmaptexturenum : 0;

	base = gl_lms.lightmap_buffer[buffer];
	base += (surf->light_t * BLOCK_WIDTH + surf->light_s) * gl_lightmap_bytes;

	R_SetCacheState(surf);
	R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes);
}

void
LM_BeginBuildingLightmaps(model_t *m)
{
	static lightstyle_t lightstyles[MAX_LIGHTSTYLES];
	int i;

	gl_lightmap_bytes = ((int)r_lightmap_format->value) ? 2 : 4;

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
	int i;

	if (!mod || mod->type != mod_brush)
		return;

	/* Fresh Mod_LoadFaces already (re)allocated the buffers - nothing to do. */
	if (gl_lms.lightmap_buffer[0] || gl_lms.lightmap_buffer[1])
		return;

	LM_BeginBuildingLightmaps(mod);

	for (i = 0; i < mod->numsurfaces; i++)
	{
		msurface_t *surf = mod->surfaces + i;
		if (surf->texinfo->flags &
			(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
			continue;
		LM_CreateSurfaceLightmap(surf);
	}

	LM_EndBuildingLightmaps();
}

#else /* RENDERER_PVR: no lightmap textures -- per-vertex lighting reads
         surf->samples directly (set by the loader); these are no-ops. */

void
LM_BeginBuildingLightmaps(model_t *m) { (void)m; }

void
LM_CreateSurfaceLightmap(msurface_t *surf) { (void)surf; }

void
LM_EndBuildingLightmaps(void) {}

void
R_RebuildWorldLightmaps(model_t *mod) { (void)mod; }

#endif /* RENDERER_PVR */

