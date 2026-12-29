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
 * Surface generation and drawing
 *
 * =======================================================================
 */

#include <assert.h>

#include "header/local.h"
#include "../../../common/header/metrics.h"


typedef struct
{
	int top, bottom, left, right;
} lmrect_t;

int c_visible_lightmaps;
int c_visible_textures;
int c_q3blob_marked, c_q3blob_surfs, c_q3blob_tris;

gllightmapstate_t gl_lms;
extern int cur_lm_copy;

void LM_InitBlock(void);
void LM_UploadBlock(qboolean dynamic);
qboolean LM_AllocBlock(int w, int h, int *x, int *y);

void R_SetCacheState(msurface_t *surf);
void R_BuildLightMap(msurface_t *surf, byte *dest, int stride, int bytes);

/* Shared with refresh/r_light.c (animated-style rebuild gate). */

static void
R_DrawGLPoly(msurface_t *fa)
{
	int i, nv;
	float *v, scroll;
	glpoly_t *p;

	if (fa->texinfo->flags & SURF_FLOWING)
	{
		/* Float-only: double constants (40.0) force an FPSCR.PR=1 toggle
		 * on SH-4 per flowing surface; a mistimed FTRV under PR=1 is
		 * undefined (Flycast warns, real HW hangs the TA). */
		scroll = -64.0f * ((r_newrefdef.time / 40.0f) - (int)(r_newrefdef.time / 40.0f));

		if (scroll == 0.0f)
		{
			scroll = -64.0f;
		}
	}
	else
	{
		scroll = 0.0f;
	}

	/* Ear-clipped surfaces chain several triangle polys off fa->polys;
	 * draw each (single-fan surfaces keep exactly one, unchanged path). */
	for (p = fa->polys; p; p = p->next)
	{
		v = p->verts[0];
		nv = p->numverts;

		R_SetBufferIndices(GL_TRIANGLE_FAN, nv);

		for (i = 0; i < nv; i++, v += VERTEXSIZE)
		{
			GLBUFFER_VERTEX(v[0], v[1], v[2])
			GLBUFFER_SINGLETEX(v[3] + scroll, v[4])
		}
	}
}

static void
R_DrawTriangleOutlines(void)
{
	int i, j;
	glpoly_t *p;

	if (!gl_showtris->value)
	{
		return;
	}

	glDisable(GL_TEXTURE_2D);
	glDisable(GL_DEPTH_TEST);
	glColor4f(1, 1, 1, 1);

	for (i = 0; i < MAX_LIGHTMAPS; i++)
	{
		msurface_t *surf;

		for (surf = gl_lms.lightmap_surfaces[i];
			 surf != 0;
			 surf = surf->lightmapchain)
		{
			p = surf->polys;

			for ( ; p; p = p->chain)
			{
				for (j = 2; j < p->numverts; j++)
				{
					GLfloat vtx[12];
					unsigned int k;

					for (k=0; k<3; k++)
					{
						vtx[0+k] = p->verts [ 0 ][ k ];
						vtx[3+k] = p->verts [ j - 1 ][ k ];
						vtx[6+k] = p->verts [ j ][ k ];
						vtx[9+k] = p->verts [ 0 ][ k ];
					}

					glEnableClientState( GL_VERTEX_ARRAY );

					glVertexPointer( 3, GL_FLOAT, 0, vtx );
					glDrawArrays( GL_LINE_STRIP, 0, 4 );

					glDisableClientState( GL_VERTEX_ARRAY );
				}
			}
		}
	}

	glEnable(GL_DEPTH_TEST);
	glEnable(GL_TEXTURE_2D);
}

/*
 * Face-boundary overlay (experimental, PC A/B of surface fusion):
 * draws one LINE_LOOP per visible polygon (no fan diagonals, unlike
 * R_DrawTriangleOutlines above) over the textured world, depth-tested
 * so only visible faces contribute edges. gl_showedges 1 to enable.
 */
static void
R_DrawFaceOutlines(void)
{
	int i;
	float *v;

	if (!gl_showedges->value)
	{
		return;
	}

	glDisable(GL_TEXTURE_2D);
	glPolygonOffset(-1.0f, -1.0f);
	glEnable(GL_POLYGON_OFFSET_LINE);
	glColor4f(0.0f, 1.0f, 1.0f, 1.0f);

	for (i = 0; i < MAX_LIGHTMAPS; i++)
	{
		msurface_t *surf;

		for (surf = gl_lms.lightmap_surfaces[i];
			 surf != 0;
			 surf = surf->lightmapchain)
		{
			glpoly_t *p;

			for (p = surf->polys; p; p = p->chain)
			{
				v = p->verts[0];

				glEnableClientState(GL_VERTEX_ARRAY);
				glVertexPointer(3, GL_FLOAT,
					VERTEXSIZE * sizeof(GLfloat), v);
				glDrawArrays(GL_LINE_LOOP, 0, p->numverts);
				glDisableClientState(GL_VERTEX_ARRAY);
			}
		}
	}

	glDisable(GL_POLYGON_OFFSET_LINE);
	glEnable(GL_TEXTURE_2D);
}

static void
R_DrawGLPolyChain(glpoly_t *p, float soffset, float toffset)
{
	if ((soffset == 0) && (toffset == 0))
	{
		for ( ; p != 0; p = p->chain)
		{
			float *v;

			v = p->verts[0];

			glEnableClientState( GL_VERTEX_ARRAY );
			glEnableClientState( GL_TEXTURE_COORD_ARRAY );

			glVertexPointer( 3, GL_FLOAT, VERTEXSIZE*sizeof(GLfloat), v );
			glTexCoordPointer( 2, GL_FLOAT, VERTEXSIZE*sizeof(GLfloat), v+5 );
			glDrawArrays( GL_TRIANGLE_FAN, 0, p->numverts );

			glDisableClientState( GL_VERTEX_ARRAY );
			glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		}
	}
	else
	{
		// workaround for lack of VLAs (=> our workaround uses alloca() which is bad in loops)
#ifdef _MSC_VER
		int maxNumVerts = 0;
		for (glpoly_t* tmp = p; tmp; tmp = tmp->chain)
		{
			if ( tmp->numverts > maxNumVerts )
				maxNumVerts = tmp->numverts;
		}

		YQ2_VLA( GLfloat, tex, 2 * maxNumVerts );
#endif

		for ( ; p != 0; p = p->chain)
		{
			float *v;
			int j;

			v = p->verts[0];
#ifndef _MSC_VER // we have real VLAs, so it's safe to use one in this loop
			YQ2_VLA(GLfloat, tex, 2*p->numverts);
#endif

			unsigned int index_tex = 0;

			for ( j = 0; j < p->numverts; j++, v += VERTEXSIZE )
			{
				tex[index_tex++] = v [ 5 ] - soffset;
				tex[index_tex++] = v [ 6 ] - toffset;
			}

			v = p->verts [ 0 ];

			glEnableClientState( GL_VERTEX_ARRAY );
			glEnableClientState( GL_TEXTURE_COORD_ARRAY );

			glVertexPointer( 3, GL_FLOAT, VERTEXSIZE*sizeof(GLfloat), v );
			glTexCoordPointer( 2, GL_FLOAT, 0, tex );
			glDrawArrays( GL_TRIANGLE_FAN, 0, p->numverts );

			glDisableClientState( GL_VERTEX_ARRAY );
			glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		}

		YQ2_VLAFREE( tex );
	}
}

/*
 * This routine takes all the given light mapped surfaces
 * in the world and blends them into the framebuffer.
 */
static void
R_BlendLightmaps(const model_t *currentmodel, const entity_t *currententity)
{
	/* don't bother if we're set to fullbright or multitexture is enabled */
	if (gl_config.multitexture || r_fullbright->value || !r_worldmodel->lightdata)
	{
		return;
	}

	Metrics_Begin("R_BlendLightmaps");
	int i;

	msurface_t *surf, *newdrawsurf = 0;


	/* don't bother writing Z */
	glDepthMask(GL_FALSE);

	/* set the appropriate blending mode unless
	   we're only looking at the lightmaps. */
	if (!r_lightmap->value)
	{
		glEnable(GL_BLEND);

		if (gl_saturatelighting->value)
		{
			glBlendFunc(GL_ONE, GL_ONE);
		}
		else
		{
			glBlendFunc(GL_ZERO, GL_SRC_COLOR);
		}
	}

	if (currentmodel == r_worldmodel)
	{
		c_visible_lightmaps = 0;
	}

	/* render static lightmaps first */
	for (i = 1; i < MAX_LIGHTMAPS; i++)
	{
		if (gl_lms.lightmap_surfaces[i])
		{
			if (currentmodel == r_worldmodel)
			{
				c_visible_lightmaps++;
			}

			R_Bind(gl_state.lightmap_textures + i);

			for (surf = gl_lms.lightmap_surfaces[i];
				 surf != 0;
				 surf = surf->lightmapchain)
			{
				/* Q3 mode keeps world + brush chains in one list so the
				 * blob pass can see them; when blending a brush's static
				 * lightmap only touch that entity's surfaces. */
				if (currententity && surf->entity != currententity)
				{
					continue;
				}

				if (surf->polys)
				{
					// GL_COMBINE is not supported on GLdc, use GL_MODULATE
					R_TexEnv(GL_MODULATE);

					R_DrawGLPolyChain(surf->polys, 0, 0);
				}
			}
		}
	}

	/* render dynamic lightmaps (Q2 bake only: r_dynamic == 1;
	 * Q3 mode (2) keeps the static pages + flashblend/vertex). */
	if (r_dynamic->value == 1)
	{
#ifdef DC_GLDC
		(void)newdrawsurf;
		/* Deferred GLdc (queues geometry until swap): texture 0 may be
		 * written exactly once per frame -- every queued poly samples the
		 * final VRAM content. Surfaces that do not fit fall back to their
		 * static page (correct light, no dlight) instead of re-uploading
		 * the block mid-frame, which would leave ALL dynamic surfaces
		 * sampling the last upload. Inline brush models skip the dynamic
		 * block entirely (static fallback) so a later R_BlendLightmaps
		 * call cannot overwrite the world's block. Shared single-write
		 * policy: R_LMDynPlace in refresh/r_lmdyn.c. */
		if (currentmodel == r_worldmodel)
		{
			LM_InitBlock();

			c_visible_lightmaps++;

			for (surf = gl_lms.lightmap_surfaces[0];
				 surf != 0;
				 surf = surf->lightmapchain)
			{
				byte *base;

				if (!surf->polys)
				{
					continue;
				}

				if (R_LMDynPlace(surf, gl_lms.allocated,
						BLOCK_WIDTH, BLOCK_HEIGHT))
				{
					base = gl_lms.lightmap_buffer[0];
					base += (surf->dlight_t * BLOCK_WIDTH +
							surf->dlight_s) * gl_lightmap_bytes;

					R_BuildLightMap(surf, base,
							BLOCK_WIDTH * gl_lightmap_bytes,
							gl_lightmap_bytes);

					LM_MarkDynamicDirty(surf->dlight_t,
							(surf->extents[1] >> 4) + 1);

					R_Bind(gl_state.lightmap_textures + 0);
					R_TexEnv(GL_MODULATE);

					R_DrawGLPolyChain(surf->polys,
							(surf->light_s - surf->dlight_s) * (float)(1.0 / BLOCK_WIDTH),
							(surf->light_t - surf->dlight_t) * (float)(1.0 / BLOCK_HEIGHT));
				}
				else
				{
					R_Bind(gl_state.lightmap_textures + surf->lightmaptexturenum);
					R_TexEnv(GL_MODULATE);

					R_DrawGLPolyChain(surf->polys, 0, 0);
				}
			}

			LM_UploadBlock(true);
		}
		else
		{
			for (surf = gl_lms.lightmap_surfaces[0];
				 surf != 0;
				 surf = surf->lightmapchain)
			{
				if (!surf->polys)
				{
					continue;
				}

				R_Bind(gl_state.lightmap_textures + surf->lightmaptexturenum);
				R_TexEnv(GL_MODULATE);

				R_DrawGLPolyChain(surf->polys, 0, 0);
			}
		}
#else
		LM_InitBlock();

		R_Bind(gl_state.lightmap_textures + 0);

		if (currentmodel == r_worldmodel)
		{
			c_visible_lightmaps++;
		}

		newdrawsurf = gl_lms.lightmap_surfaces[0];

		for (surf = gl_lms.lightmap_surfaces[0];
			 surf != 0;
			 surf = surf->lightmapchain)
		{
			int smax, tmax;
			byte *base;

			smax = (surf->extents[0] >> 4) + 1;
			tmax = (surf->extents[1] >> 4) + 1;

			if (LM_AllocBlock(smax, tmax, &surf->dlight_s, &surf->dlight_t))
			{
				base = gl_lms.lightmap_buffer[0];
				base += (surf->dlight_t * BLOCK_WIDTH +
						surf->dlight_s) * gl_lightmap_bytes;

				R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes,
						gl_lightmap_bytes);
				LM_MarkDynamicDirty(surf->dlight_t, tmax);
			}
			else
			{
				msurface_t *drawsurf;

				/* upload what we have so far */
				LM_UploadBlock(true);

				/* draw all surfaces that use this lightmap */
				for (drawsurf = newdrawsurf;
					 drawsurf != surf;
					 drawsurf = drawsurf->lightmapchain)
				{
					if (drawsurf->polys)
					{
						// GL_COMBINE is not supported on GLdc, use GL_MODULATE
						R_TexEnv(GL_MODULATE);

						R_DrawGLPolyChain(drawsurf->polys,
								(drawsurf->light_s - drawsurf->dlight_s) * (float)(1.0 / BLOCK_WIDTH),
								(drawsurf->light_t - drawsurf->dlight_t) * (float)(1.0 / BLOCK_HEIGHT));
					}
				}

				newdrawsurf = drawsurf;

				/* clear the block */
				LM_InitBlock();

				/* try uploading the block now */
				if (!LM_AllocBlock(smax, tmax, &surf->dlight_s, &surf->dlight_t))
				{
					Com_Error(ERR_FATAL,
							"%s: Consecutive calls to LM_AllocBlock(%d,%d) failed (dynamic)\n",
							__func__, smax, tmax);
				}

				base = gl_lms.lightmap_buffer[0];
				base += (surf->dlight_t * BLOCK_WIDTH +
						surf->dlight_s) * gl_lightmap_bytes;

				R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes,
						gl_lightmap_bytes);
				LM_MarkDynamicDirty(surf->dlight_t, tmax);
			}
		}

		/* draw remainder of dynamic lightmaps that haven't been uploaded yet */
		if (newdrawsurf)
		{
			LM_UploadBlock(true);
		}

		for (surf = newdrawsurf; surf != 0; surf = surf->lightmapchain)
		{
			if (surf->polys)
			{
				// GL_COMBINE is not supported on GLdc, use GL_MODULATE
				R_TexEnv(GL_MODULATE);

				R_DrawGLPolyChain(surf->polys,
						(surf->light_s - surf->dlight_s) * (float)(1.0 / BLOCK_WIDTH),
						(surf->light_t - surf->dlight_t) * (float)(1.0 / BLOCK_HEIGHT));
			}
		}
#endif
	}

	/* restore state */
	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask(GL_TRUE);
	Metrics_End();
}


static void
R_RenderBrushPoly(msurface_t *fa, const entity_t *ent)
{
	int maps;
	qboolean is_dynamic = false;

	c_brush_polys++;

	/* Entity owner for the dlight-space transform (Q2DOS surf->entity):
	 * world draws pass NULL, brush draws their entity. */
	fa->entity = ent;

	if (fa->flags & SURF_DRAWTURB)
	{
		R_EmitWaterPolys(fa);
		return;
	}

	R_DrawGLPoly(fa);

	if (gl_config.multitexture)
	{
		return;	// lighting already done at this point for mtex
	}

	/* check for lightmap modification (banded: see LM_StyleMoved).
	 * The count loop is kept: maps is read below for the style test. */
	for (maps = 0; maps < MAXLIGHTMAPS && fa->styles[maps] != 255; maps++)
	{
	}

	if (LM_StyleMoved(fa))
	{
		goto dynamic;
	}

	/* dynamic this frame or dynamic previously */
	if (fa->dlightframe == r_framecount)
	{
	dynamic:

		/* Q2 bake only (== 1): Q3 mode (2) leaves the surface on its
		 * static page (correct light, no dlight) for the PC test path;
		 * on PVR the vertex path still adds the dlight. */
		if (r_dynamic->value == 1)
		{
			if (!(fa->texinfo->flags &
				  (SURF_SKY | SURF_TRANS33 |
				   SURF_TRANS66 | SURF_WARP)))
			{
				is_dynamic = true;
			}
		}
	}

	if (is_dynamic)
	{
#ifdef DC_GLDC
		/* GLdc wipes the whole texture outside a converted partial
		 * glTexSubImage2D (zeroed full-size convert buffer + full copy),
		 * so the in-place static page update below would destroy the
		 * entire page on maps with animated lightstyles (everything goes
		 * dark, firing only masks it via the dynamic block). Route
		 * style-animated surfaces through the per-frame dynamic block
		 * instead (fully rebuilt + uploaded whole every frame). */
		fa->lightmapchain = gl_lms.lightmap_surfaces[0];
		gl_lms.lightmap_surfaces[0] = fa;
#else
		if (maps < MAXLIGHTMAPS &&
			((fa->styles[maps] >= 32) ||
			 (fa->styles[maps] == 0)) &&
			  (fa->dlightframe != r_framecount))
		{
			unsigned char temp[34 * 34 * LIGHTMAP_BYTES_MAX];
			int smax, tmax;

			smax = (fa->extents[0] >> 4) + 1;
			tmax = (fa->extents[1] >> 4) + 1;

			R_BuildLightMap(fa, (void *)temp, smax * gl_lightmap_bytes,
					gl_lightmap_bytes);
			R_SetCacheState(fa);

			R_Bind(gl_state.lightmap_textures + fa->lightmaptexturenum);

			const GLenum lm_dtype = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_DATA_TYPE_16 : GL_UNSIGNED_BYTE;
			const GLenum lm_dfmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_FORMAT_16 : GL_RGBA;
			glTexSubImage2D(GL_TEXTURE_2D, 0, fa->light_s, fa->light_t,
					smax, tmax, lm_dfmt, lm_dtype, temp);

			fa->lightmapchain = gl_lms.lightmap_surfaces[fa->lightmaptexturenum];
			gl_lms.lightmap_surfaces[fa->lightmaptexturenum] = fa;
		}
		else
		{
			fa->lightmapchain = gl_lms.lightmap_surfaces[0];
			gl_lms.lightmap_surfaces[0] = fa;
		}
#endif
	}
	else
	{
		fa->lightmapchain = gl_lms.lightmap_surfaces[fa->lightmaptexturenum];
		gl_lms.lightmap_surfaces[fa->lightmaptexturenum] = fa;
	}
}

/*
 * Draw water surfaces and windows.
 * The BSP tree is waled front to back, so unwinding the chain
 * of alpha_surfaces will draw back to front, giving proper ordering.
 */
typedef struct {
	int texnum;
	msurface_t *head;
	msurface_t *tail;
} alpha_bucket_t;

#define MAX_ALPHA_BUCKETS 16

void R_DrawAlphaSurfaces(void)
{
	if (!r_alpha_surfaces)
	{
		return;
	}

	Metrics_Begin("R_DrawAlphaSurfaces");
	msurface_t *s;
	msurface_t *next;
	float alpha;

	alpha_bucket_t buckets[MAX_ALPHA_BUCKETS];
	int num_buckets = 0;
	msurface_t *overflow_head = NULL;
	msurface_t *overflow_tail = NULL;
	Mem_Zero(buckets, sizeof(buckets));

	// Group transparent surfaces by texture in O(N) to minimize state changes
	for (s = r_alpha_surfaces; s; s = next)
	{
		int texnum;
		int bucket_idx = -1;
		int i;

		next = s->texturechain;
		if (!s->texinfo || !s->texinfo->image)
		{
			continue;
		}
		texnum = s->texinfo->image->texnum;

		for (i = 0; i < num_buckets; i++)
		{
			if (buckets[i].texnum == texnum)
			{
				bucket_idx = i;
				break;
			}
		}

		if (bucket_idx == -1 && num_buckets < MAX_ALPHA_BUCKETS)
		{
			bucket_idx = num_buckets++;
			buckets[bucket_idx].texnum = texnum;
		}

		s->texturechain = NULL;
		if (bucket_idx != -1)
		{
			if (!buckets[bucket_idx].head)
			{
				buckets[bucket_idx].head = s;
			}
			else
			{
				buckets[bucket_idx].tail->texturechain = s;
			}
			buckets[bucket_idx].tail = s;
		}
		else
		{
			/* >16 distinct translucent textures: keep them in an
			 * overflow chain instead of silently dropping them. */
			if (!overflow_head)
				overflow_head = s;
			else
				overflow_tail->texturechain = s;
			overflow_tail = s;
		}
	}

	/* go back to the world matrix */
	glLoadMatrixf(r_world_matrix);

	/* The sprite/entity pass toggles ALPHA_TEST per-sprite (and the 2D
	 * pass leaves it enabled with ref 0.666). A leftover ON state would
	 * discard these blended surfaces (vertex alpha 0.33/0.66 < 0.666),
	 * making water/glass vanish intermittently. Blend handles the
	 * translucency here; save, force off, restore below. */
	GLboolean alpha_test = glIsEnabled(GL_ALPHA_TEST);
	glDisable(GL_ALPHA_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask(GL_TRUE); // Translucent world surfaces write depth to mask Pass 2 entities
	R_TexEnv(GL_MODULATE);

	// Draw transparent surfaces grouped by texture
	for (int b = 0; b < num_buckets; b++)
	{
		for (s = buckets[b].head; s; s = s->texturechain)
		{
			c_brush_polys++;

			if (s->texinfo->flags & SURF_TRANS33)
			{
				alpha = 0.33f;
			}
			else if (s->texinfo->flags & SURF_TRANS66)
			{
				alpha = 0.66f;
			}
			else
			{
				alpha = 1.0f;
			}

			R_UpdateGLBuffer(buf_alpha, buckets[b].texnum, 0,
				(s->flags & SURF_DRAWTURB) ? SURF_DRAWTURB : 0, alpha);

			if (s->flags & SURF_DRAWTURB)
			{
				R_EmitWaterPolys(s);
			}
			else
			{
				R_DrawGLPoly(s);
			}
		}
	}
	for (s = overflow_head; s; s = s->texturechain)
	{
		c_brush_polys++;
		alpha = (s->texinfo->flags & SURF_TRANS33) ? 0.33f :
			((s->texinfo->flags & SURF_TRANS66) ? 0.66f : 1.0f);
		R_UpdateGLBuffer(buf_alpha, s->texinfo->image->texnum, 0,
			(s->flags & SURF_DRAWTURB) ? SURF_DRAWTURB : 0, alpha);
		if (s->flags & SURF_DRAWTURB)
		{
			R_EmitWaterPolys(s);
		}
		else
		{
			R_DrawGLPoly(s);
		}
	}
	R_ApplyGLBuffer();

	// Cleanup state
	if (alpha_test)
	{
		glEnable(GL_ALPHA_TEST);
	}
	R_TexEnv(GL_REPLACE);
	glColor4f(1, 1, 1, 1);
	glDisable(GL_BLEND);

	Metrics_End();
	r_alpha_surfaces = NULL;
}


static void
R_RenderLightmappedPoly(msurface_t *surf)
{
	int nv;
	int i;
	float scroll;
	float *v;
	glpoly_t *p;

	c_brush_polys++;

	if (surf->texinfo->flags & SURF_FLOWING)
	{
		/* Float-only, see R_DrawGLPoly: doubles toggle FPSCR.PR=1 on SH-4. */
		scroll = -64.0f * ((r_newrefdef.time / 40.0f) - (int) (r_newrefdef.time / 40.0f));

		if (scroll == 0.0f)
		{
			scroll = -64.0f;
		}
	}
	else
	{
		scroll = 0.0f;
	}

	/* Ear-clipped surfaces chain several triangle polys off surf->polys
	 * (single-fan surfaces keep exactly one, unchanged path). */
	for (p = surf->polys; p; p = p->next)
	{
		nv = p->numverts;
		v = p->verts[0];

		R_SetBufferIndices(GL_TRIANGLE_FAN, nv);

		for (i = 0; i < nv; i++, v += VERTEXSIZE)
		{
			GLBUFFER_VERTEX( v[0], v[1], v[2] )
			GLBUFFER_MULTITEX( v[3] + scroll, v[4], v[5], v[6] )
		}
	}
}

/* Add "adding" area to "obj" */
static void
R_JoinAreas(lmrect_t *adding, lmrect_t *obj)
{
	if (adding->top < obj->top)
	{
		obj->top = adding->top;
	}
	if (adding->bottom > obj->bottom)
	{
		obj->bottom = adding->bottom;
	}
	if (adding->left < obj->left)
	{
		obj->left = adding->left;
	}
	if (adding->right > obj->right)
	{
		obj->right = adding->right;
	}
}

/* Upload dynamic lights to each lightmap texture (multitexture path only) */
static void
R_RegenAllLightmaps(void)
{
	if ( !gl_config.multitexture || r_fullbright->value || !r_dynamic->value )
	{
		return;
	}

	Metrics_Begin("R_RegenAllLightmaps");


	static lmrect_t lmchange[MAX_LIGHTMAPS][MAX_LIGHTMAP_COPIES];

	static qboolean altered[MAX_LIGHTMAPS][MAX_LIGHTMAP_COPIES];

	int i, lmtex, df;
	qboolean pixelstore_set = false;

	if (gl_config.tilerendering)
	{
		cur_lm_copy = (cur_lm_copy + 1) % MAX_LIGHTMAP_COPIES;	// select the next lightmap copy
		lmtex = MAX_LIGHTMAPS * cur_lm_copy;	// ...and its corresponding texture
	}
	else
	{
		lmtex = 0;
	}

	for (i = 1; i < MAX_LIGHTMAPS; i++)
	{
		lmrect_t current, best;
		msurface_t *surf;
		byte *base;
		qboolean affected_lightmap;

		if (!gl_lms.lightmap_surfaces[i] || !gl_lms.lightmap_buffer[i])
		{
			continue;
		}

		affected_lightmap = false;
		best.top = BLOCK_HEIGHT;
		best.left = BLOCK_WIDTH;
		best.bottom = best.right = 0;

		for (surf = gl_lms.lightmap_surfaces[i];
			 surf != 0;
			 surf = surf->lightmapchain)
		{
			int map;

			if (surf->texinfo->flags & (SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
			{
				continue;
			}

			// Any dynamic lights on this surface, or an animated
			// style drifted past the rebuild band?
			if (LM_StyleMoved(surf))
			{
				goto dynamic_surf;
			}

			// Surface is considered to have dynamic lights if it had them in the previous frame
			if ( surf->dlightframe != r_framecount && !surf->dirty_lightmap )
			{
				continue;	// no dynamic lights affect this surface in this frame
			}

dynamic_surf:
			/* Q3 mode (r_dynamic == 2) owns all dlight rendering: static
			 * texels must never contain dlights, or flicker walls
			 * double-light (baked + blob) and 1->2 toggles leave baked
			 * pools behind. Lit surfaces are left alone -- remembered
			 * via dirty for the single clean rebuild once the light
			 * dies (self-healing, no replay needed). */
			if (r_dynamic->value == 2 && !LM_StyleMoved(surf))
			{
				if (surf->dlightframe == r_framecount)
				{
					surf->dirty_lightmap = true;
					continue;
				}
				if (!surf->dirty_lightmap)
				{
					continue;
				}
			}
			affected_lightmap = true;

			current.left = surf->light_s;
			current.right = surf->light_s + (surf->extents[0] >> 4) + 1;	// + smax
			current.top = surf->light_t;
			current.bottom = surf->light_t + (surf->extents[1] >> 4) + 1;	// + tmax

			base = gl_lms.lightmap_buffer[i];
			base += (current.top * BLOCK_WIDTH + current.left) * gl_lightmap_bytes;

			df = surf->dlightframe;
			if (r_dynamic->value == 2)
			{
				/* Style-only bake: the Q3 pass owns dlights. */
				surf->dlightframe = 0;
			}

			R_BuildLightMap(surf, base, BLOCK_WIDTH * gl_lightmap_bytes,
					gl_lightmap_bytes);

			surf->dlightframe = df;

			surf->dirty_lightmap = (surf->dlightframe == r_framecount);
			if (!surf->dirty_lightmap || gl_config.tilerendering)
			{
				for (map = 0; map < MAXLIGHTMAPS && surf->styles[map] != 255; map++)
				{
					if ( (surf->styles[map] >= 32) || (surf->styles[map] == 0) )
					{
						R_SetCacheState(surf);
						break;
					}
				}
			}
			R_JoinAreas(&current, &best);
		}

		if (!gl_config.tilerendering && !affected_lightmap)
		{
			continue;
		}

		if (gl_config.tilerendering)
		{
			// Add all the changes that have happened in the last few frames,
			// at least just for consistency between them.
			qboolean apply_changes = affected_lightmap;
			current = best;		// save state for next frames... +

			for (int k = 0; k < MAX_LIGHTMAP_COPIES; k++)
			{
				if (altered[i][k])
				{
					apply_changes = true;
					R_JoinAreas(&lmchange[i][k], &best);
				}
			}

			altered[i][cur_lm_copy] = affected_lightmap;
			if (affected_lightmap)
			{
				lmchange[i][cur_lm_copy] = current;	// + ...here
			}

			if (!apply_changes)
			{
				continue;
			}
		}

		if (!pixelstore_set)
		{
			glPixelStorei(GL_UNPACK_ROW_LENGTH, BLOCK_WIDTH);
			pixelstore_set = true;
		}

		// upload changes
		base = gl_lms.lightmap_buffer[i];

		base += (best.top * BLOCK_WIDTH + best.left) * gl_lightmap_bytes;

		R_Bind(gl_state.lightmap_textures + i + lmtex);

		{
			const GLenum lm_dtype = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_DATA_TYPE_16 : GL_UNSIGNED_BYTE;
			const GLenum lm_dfmt = (gl_lightmap_bytes == 2) ? GL_LIGHTMAP_FORMAT_16 : GL_RGBA;
			glTexSubImage2D(GL_TEXTURE_2D, 0, best.left, best.top,
				best.right - best.left, best.bottom - best.top,
				lm_dfmt, lm_dtype, base);
		}
	}

	if (pixelstore_set)
	{
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
	}
	Metrics_End();
}


static void
R_DrawTextureChains(void)
{
	Metrics_Begin("R_DrawTextureChains");
	int i;

	msurface_t *s;
	image_t *image;

	c_visible_textures = 0;

	if (!gl_config.multitexture)	// classic path
	{
		for (i = 0, image = gltextures; i < numgltextures; i++, image++)
		{
			if (!image->registration_sequence)
			{
				continue;
			}

			s = image->texturechain;

			if (!s)
			{
				continue;
			}

			c_visible_textures++;

			for ( ; s; s = s->texturechain)
			{
				R_UpdateGLBuffer(buf_singletex, image->texnum, 0, s->flags, 1);
				R_RenderBrushPoly(s, NULL);
			}

			image->texturechain = NULL;
		}
		R_ApplyGLBuffer();	// Flush the last batched array
	}
	else	// multitexture
	{
		for (i = 0, image = gltextures; i < numgltextures; i++, image++)
		{
			if (!image->registration_sequence || !image->texturechain)
			{
				continue;
			}

			c_visible_textures++;

			for (s = image->texturechain; s; s = s->texturechain)
			{
				if (!(s->flags & SURF_DRAWTURB))
				{
					R_UpdateGLBuffer(buf_mtex, image->texnum, s->lightmaptexturenum, 0, 1);
					R_RenderLightmappedPoly(s);
				}
			}
		}
		R_ApplyGLBuffer();

		R_EnableMultitexture(false);	// force disabling, SURF_DRAWTURB surfaces may not exist

		if (r_glow->value)
		{
			/* Additive glow pass: redraw brush surfaces that carry a *_glow
			   overlay with that glow texture only (no lightmap bound), so the
			   glow brightness is independent of the scene lighting. The
			   GL_ONE,GL_ONE blend sums just the bright pixels. Animated
			   textures are stepped to the current world frame, matching the
			   base texture animation (see R_RecursiveWorldNode). */
			const int animframe = (int)(r_newrefdef.time * 2);
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			R_TexEnv(GL_MODULATE);

			for (i = 0, image = gltextures; i < numgltextures; i++, image++)
			{
				if (!image->registration_sequence || !image->texturechain)
				{
					continue;
				}

				for (s = image->texturechain; s; s = s->texturechain)
				{
					if (s->flags & SURF_DRAWTURB)
					{
						continue;
					}

					mtexinfo_t *tex = R_TextureAnimationFrame(s->texinfo, animframe);
					image_t *glow = tex->glow_image;
					if (glow)
					{
						R_UpdateGLBuffer(buf_singletex, glow->texnum, 0, s->flags, 1);
						R_DrawGLPoly(s);
					}
				}
			}

			R_ApplyGLBuffer();
			R_TexEnv(GL_REPLACE);
			glDisable(GL_BLEND);
		}

		for (i = 0, image = gltextures; i < numgltextures; i++, image++)
		{
			if (!image->registration_sequence || !image->texturechain)
			{
				continue;
			}

			for (s = image->texturechain; s; s = s->texturechain)
			{
				if (s->flags & SURF_DRAWTURB)
				{
					R_UpdateGLBuffer(buf_singletex, image->texnum, 0, s->flags, 1);
					R_RenderBrushPoly(s, NULL);
				}
			}

			image->texturechain = NULL;
		}
		R_ApplyGLBuffer();
	}
}

static void
R_DrawInlineBModel(entity_t *currententity, const model_t *currentmodel)
{
	int i, k;
	cplane_t *pplane;
	float dot;
	msurface_t *psurf;
	dlight_t *lt;
	image_t *image;

	/* calculate dynamic lighting for bmodel */
	if (!gl_config.multitexture && !r_flashblend->value)
	{
		int limit = R_DlightWorldLimit();
		lt = r_newrefdef.dlights;

		for (k = 0; k < r_newrefdef.num_dlights; k++, lt++)
		{
			if (k >= limit)
				continue;
			R_MarkLightsEntity(currententity, lt, 1u << k,
				currentmodel->nodes + currentmodel->firstnode,
				r_dlightframecount, R_MarkSurfaceLights);
		}
	}

	psurf = &currentmodel->surfaces[currentmodel->firstmodelsurface];

	if (currententity->flags & RF_TRANSLUCENT)
	{
		glEnable(GL_BLEND);
		glColor4f(1, 1, 1, 0.25);
		R_TexEnv(GL_MODULATE);
	}

	/* draw texture */
	for (i = 0; i < currentmodel->nummodelsurfaces; i++, psurf++)
	{
		/* find which side of the node we are on */
		pplane = psurf->plane;

		dot = DotProduct(modelorg, pplane->normal) - pplane->dist;

		/* draw the polygon */
		if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
			(!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
		{
			if (psurf->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
			{
				/* add to the translucent chain */
				psurf->texturechain = r_alpha_surfaces;
				r_alpha_surfaces = psurf;
			}
			else
			{
				image = R_TextureAnimation(currententity, psurf->texinfo);

				if (gl_config.multitexture && !(psurf->flags & SURF_DRAWTURB))
				{
					// Dynamic lighting already generated in R_GetBrushesLighting()
					R_UpdateGLBuffer(buf_mtex, image->texnum, psurf->lightmaptexturenum, 0, 1);
					R_RenderLightmappedPoly(psurf);
				}
				else
				{
					R_UpdateGLBuffer(buf_singletex, image->texnum, 0, psurf->flags, 1);
					R_RenderBrushPoly(psurf, currententity);
				}
			}
		}
	}
	R_ApplyGLBuffer();

	if (!(currententity->flags & RF_TRANSLUCENT))
	{
		R_BlendLightmaps(currentmodel, currententity);
	}
	else
	{
		glDisable(GL_BLEND);
		glColor4f(1, 1, 1, 1);
		R_TexEnv(GL_REPLACE);
	}

	if (r_glow->value && !(currententity->flags & RF_TRANSLUCENT))
	{
		/* Additive glow overlay for animated inline brush models (doors,
		   platforms, buttons, ...). Uses the entity's own animation frame,
		   stepping the texinfo chain to match the base texture animation.
		   Warped surfaces (water/lava) are skipped. */
		int g;
		msurface_t *gpsurf;

		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		glColor4f(1, 1, 1, 1);
		R_TexEnv(GL_MODULATE);

		gpsurf = &currentmodel->surfaces[currentmodel->firstmodelsurface];
		for (g = 0; g < currentmodel->nummodelsurfaces; g++, gpsurf++)
		{
			pplane = gpsurf->plane;
			dot = DotProduct(modelorg, pplane->normal) - pplane->dist;

			if (((gpsurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
				(!(gpsurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
			{
				if (gpsurf->flags & SURF_DRAWTURB)
				{
					continue;
				}

				mtexinfo_t *tex = R_TextureAnimationFrame(gpsurf->texinfo, currententity->frame);
				image_t *glow = tex->glow_image;
				if (glow)
				{
					R_UpdateGLBuffer(buf_singletex, glow->texnum, 0, gpsurf->flags, 1);
					R_DrawGLPoly(gpsurf);
				}
			}
		}

		R_ApplyGLBuffer();
		R_TexEnv(GL_REPLACE);
		glDisable(GL_BLEND);
	}
}

void
R_DrawBrushModel(entity_t *currententity, const model_t *currentmodel)
{
	vec3_t mins, maxs;
	int i;
	qboolean rotated;

	if (currentmodel->nummodelsurfaces == 0)
	{
		return;
	}

	gl_state.currenttextures[0] = gl_state.currenttextures[1] = -1;

	if (currententity->angles[0] || currententity->angles[1] || currententity->angles[2])
	{
		rotated = true;

		for (i = 0; i < 3; i++)
		{
			mins[i] = currententity->origin[i] - currentmodel->radius;
			maxs[i] = currententity->origin[i] + currentmodel->radius;
		}
	}
	else
	{
		rotated = false;
		VectorAdd(currententity->origin, currentmodel->mins, mins);
		VectorAdd(currententity->origin, currentmodel->maxs, maxs);
	}

	if (r_cull->value && R_CullBox(mins, maxs, frustum))
	{
		return;
	}

	if (gl_zfix->value)
	{
		glEnable(GL_POLYGON_OFFSET_FILL);
	}

	glColor4f(1, 1, 1, 1);

	/* Multitex chains are prebuilt once in R_DrawWorld (world walk +
	 * R_GetBrushesLighting) and consumed after the entity pass
	 * (R_RenderDlightsQ3); R_RenderBrushPoly doesn't re-chain in
	 * multitex, so clearing here would wipe the world chains. In the
	 * classic !multitex path each brush rebuilds its lightmap chains via
	 * R_RenderBrushPoly and R_BlendLightmaps blends them filtered by
	 * entity; Q3 mode keeps them accumulated alongside the world chains
	 * so R_RenderDlightsQ3 sees every visible brush surface. Other
	 * classic modes keep the per-brush clear (or when the world was not
	 * drawn this frame). */
	if (!gl_config.multitexture &&
		(r_dynamic->value != 2 || !r_drawworld->value))
	{
		Mem_Zero(gl_lms.lightmap_surfaces, sizeof(gl_lms.lightmap_surfaces));
	}

	VectorSubtract(r_newrefdef.vieworg, currententity->origin, modelorg);

	if (rotated)
	{
		vec3_t temp;
		vec3_t forward, right, up;

		VectorCopy(modelorg, temp);
		AngleVectors(currententity->angles, forward, right, up);
		modelorg[0] = DotProduct(temp, forward);
		modelorg[1] = -DotProduct(temp, right);
		modelorg[2] = DotProduct(temp, up);
	}

	glPushMatrix();
	currententity->angles[0] = -currententity->angles[0];
	currententity->angles[2] = -currententity->angles[2];
	R_RotateForEntity(currententity);
	currententity->angles[0] = -currententity->angles[0];
	currententity->angles[2] = -currententity->angles[2];

	if (r_lightmap->value)
	{
		R_TexEnv(GL_REPLACE);
	}
	else
	{
		R_TexEnv(GL_MODULATE);
	}

	R_DrawInlineBModel(currententity, currentmodel);

	glPopMatrix();

	if (gl_zfix->value)
	{
		glDisable(GL_POLYGON_OFFSET_FILL);
	}
}

/*
 * This is for the RegenAllLightmaps() function to be able to regenerate
 * lighting not only for the world, but also for the brushes in the entity list.
 * Logic extracted from R_DrawBrushModel() & R_DrawInlineBModel().
 */
static void
R_GetBrushesLighting(void)
{
	int i, k;
	vec3_t mins, maxs;
	vec3_t vieworg, tmp, forward, right, up;
	msurface_t *surf;
	cplane_t *pplane;
	dlight_t *lt;
	float dot;

	if (!gl_config.multitexture || !r_drawentities->value || r_flashblend->value)
	{
		return;
	}

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];

		if (currententity->flags & RF_BEAM)
		{
			continue;
		}

		const model_t *currentmodel = currententity->model;

		if (!currentmodel || currentmodel->type != mod_brush || currentmodel->nummodelsurfaces == 0)
		{
			continue;
		}

		// from R_DrawBrushModel()
		if (currententity->angles[0] || currententity->angles[1] || currententity->angles[2])
		{
			for (k = 0; k < 3; k++)
			{
				mins[k] = currententity->origin[k] - currentmodel->radius;
				maxs[k] = currententity->origin[k] + currentmodel->radius;
			}
		}
		else
		{
			VectorAdd(currententity->origin, currentmodel->mins, mins);
			VectorAdd(currententity->origin, currentmodel->maxs, maxs);
		}

		if (r_cull->value && R_CullBox(mins, maxs, frustum))
		{
			continue;
		}

		// Viewpoint in the entity's model space (R_DrawBrushModel does the
		// same before its backface test): a moved elevator/door stays at
		// its spawn coords, so comparing the world-space vieworg against
		// its model-space planes drops the surfaces that should be chained
		// and the Q3 blob pass then has nothing to draw on them.
		VectorSubtract(r_newrefdef.vieworg, currententity->origin, vieworg);
		if (currententity->angles[0] || currententity->angles[1] || currententity->angles[2])
		{
			AngleVectors(currententity->angles, forward, right, up);
			VectorCopy(vieworg, tmp);
			vieworg[0] = DotProduct(tmp, forward);
			vieworg[1] = -DotProduct(tmp, right);
			vieworg[2] = DotProduct(tmp, up);
		}

		// from R_DrawInlineBModel()
		lt = r_newrefdef.dlights;

		for (k = 0; k < r_newrefdef.num_dlights; k++, lt++)
		{
			if (k >= R_DlightWorldLimit())
				continue;
			R_MarkLightsEntity(currententity, lt, 1u << k,
				currentmodel->nodes + currentmodel->firstnode,
				r_dlightframecount, R_MarkSurfaceLights);
		}

		surf = &currentmodel->surfaces[currentmodel->firstmodelsurface];

		for (k = 0; k < currentmodel->nummodelsurfaces; k++, surf++)
		{
			if (surf->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66 | SURF_WARP)
				|| surf->flags & SURF_DRAWTURB || surf->lmchain_frame == r_framecount)
			{
				continue;	// either not affected by light, or already in the chain
			}

			// find which side of the node we are on
			pplane = surf->plane;
			dot = DotProduct(vieworg, pplane->normal) - pplane->dist;

			if (((surf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
				(!(surf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
			{
				surf->lmchain_frame = r_framecount;	// don't add this twice to the chain
				surf->entity = currententity;	// owner for the dlight-space transform
				surf->lightmapchain = gl_lms.lightmap_surfaces[surf->lightmaptexturenum];
				gl_lms.lightmap_surfaces[surf->lightmaptexturenum] = surf;
			}
		}
	}
}

/* Match the historical byte color quantization (byte value normalized by
 * 255) while using GL_FLOAT colors so GLdc's attribute fast path stays on. */
static inline float
R_DlightQ3Color(float v)
{
	return (float)(byte)v * (1.0f / 255.0f);
}

/*
 * Q3-style dynamic pass for r_dynamic == 2 (additive, no lightmap rebake).
 *
 * Port of ioq3 ProjectDlightTexture (renderergl1/tr_shade.c) to Q2 polys:
 * per (surface, dlight) the light is folded to model space (Q2DOS,
 * surf->entity), UVs are projected on a planar basis of the plane
 * (circular pool on any orientation), vertex colors carry
 * lightColor * height-modulate(perp distance), fan triangles fully
 * outside the blob are clipped, and the 16x16 inverse-square ***dlight***
 * blob is multiplied under DST_COLOR,ONE with LEQUAL + polygon offset -- the pool
 * is per-pixel (texture) instead of per-vertex, so big walls keep a
 * circular falloff. No per-frame bake, pack or upload.
 *
 * Runs from R_RenderFrame AFTER the opaque entities: brush models draw
 * after R_DrawWorld, so only then is their depth in the buffer for the
 * EQUAL test (world surfaces would pass earlier; doors would not).
 */
void
R_RenderDlightsQ3(void)
{
	int i, lnum;
	float cutoff;
	float gain, alpha, g0, g1, g2;
	int limit;
	int q3blend, bmode;
	dlight_t *dl;
	float dl_radius[MAX_DLIGHTS];
	float dl_scale[MAX_DLIGHTS];
	float dl_color[MAX_DLIGHTS][3];
	int dl_blend[MAX_DLIGHTS];
	byte dl_valid[MAX_DLIGHTS];

	c_q3blob_marked = 0;
	c_q3blob_surfs = 0;
	c_q3blob_tris = 0;

	if (!r_dynamic || r_dynamic->value != 2)
	{
		return;
	}
	if (!r_worldmodel || !r_worldmodel->lightdata)
	{
		return;
	}
	if ((r_fullbright && r_fullbright->value) || !r_dlighttexture)
	{
		return;
	}

	cutoff = R_DlightCutoff();
	(void)cutoff;
	limit = R_DlightWorldLimit();
	gain = (r_dlight_gain) ? r_dlight_gain->value : 1.0f;

	/* Brush entities draw multitextured and leave TMU1 enabled with a
	 * stale lightmap bound: a single-unit draw would MODULATE the pool
	 * with foreign texels (irregular patchy pools, view-dependent).
	 * Force single-texturing like the post-world state (idempotent). */
	R_EnableMultitexture(false);

	/* No dlight marks means no marked surface anywhere (world or brush):
	 * skip the chain walk and all GL state churn (most frames). */
	if (r_newrefdef.num_dlights <= 0 || r_dlight_marked <= 0)
	{
		return;
	}

	/* Per-light invariants hoisted out of the surface/vertex loops:
	 * the reciprocal and the color/gain/blend selection were previously
	 * recomputed for every marked surface and the cvar tested per vertex. */
	q3blend = r_dlight_q3_blend ? (int)r_dlight_q3_blend->value : 0;
	for (lnum = 0; lnum < limit && lnum < r_newrefdef.num_dlights; lnum++)
	{
		dl = &r_newrefdef.dlights[lnum];
		if (dl->intensity < 1.0f)
		{
			dl_valid[lnum] = 0;
			continue;
		}
		dl_valid[lnum] = 1;
		dl_radius[lnum] = dl->intensity;
		dl_scale[lnum] = 1.0f / dl->intensity;
		dl_color[lnum][0] = dl->color[0] * 255.0f;
		dl_color[lnum][1] = dl->color[1] * 255.0f;
		dl_color[lnum][2] = dl->color[2] * 255.0f;
		if (q3blend == 1)
		{
			dl_blend[lnum] = 1;
		}
		else if (q3blend == 2 && dl->additive)
		{
			dl_blend[lnum] = 2;
		}
		else
		{
			dl_blend[lnum] = 0;
		}
	}

	R_Bind(r_dlighttexture->texnum);
	R_TexEnv(GL_MODULATE);

	/* The blob must clamp: with the default REPEAT wrap, UVs outside
	 * [0,1] on partially covered polys tile the blob across the wall
	 * (repeated pools + light past the radius). Q3 uploads it
	 * CLAMPTOEDGE for the same reason. */
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	/* r_dlight_q3_blend (en caliente, se lee por frame):
	 * 0 (default): Q3 fiel DST_COLOR,ONE en todas.
	 * 1: SRC_ALPHA,ONE global (alpha = modulate x r_dlight_gain).
	 * 2: por luz como Q3 (dl->additive: ONE,ONE; resto: DST_COLOR,ONE). */
	if (q3blend == 1)
	{
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
	}
	else
	{
		glBlendFunc(GL_DST_COLOR, GL_ONE);
	}
	/* Decal-style depth: the pool re-emits the base polys, so EQUAL
	 * should hold -- but depth precision varies with angle/distance
	 * and EQUAL is fragile there (pool vanishes at a turn). LEQUAL
	 * with a small negative offset is the robust classic: coplanar
	 * passes, anything truly in front still wins. */
	glDepthFunc(GL_LEQUAL);
	glEnable(GL_POLYGON_OFFSET_FILL);
	glPolygonOffset(-1.0f, -1.0f);

	/* Enable the client arrays once for the whole pass: GLdc resets its
	 * attribute cache (and fast-path state) on every enable/disable, so
	 * toggling per poly was extra work on SH-4. Pointer changes below
	 * only update addresses (same type/stride). */
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);

	for (i = 0; i < MAX_LIGHTMAPS; i++)
	{
		msurface_t *surf;

		for (surf = gl_lms.lightmap_surfaces[i];
			 surf != NULL;
			 surf = surf->lightmapchain)
		{
			glpoly_t *p;
			const struct entity_s *ent;
			entity_t tmpent;
			vec3_t forward, right, up;
			vec3_t planeU, planeV, ref;
			qboolean rotated;
			qboolean drew;

			if (surf->dlightframe != r_framecount)
			{
				continue;
			}
			c_q3blob_marked++;
			if (!surf->polys)
			{
				continue;
			}
			if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
			{
				continue;
			}
			if (surf->texinfo->flags &
				(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
			{
				continue;
			}

			ent = surf->entity;
			rotated = false;
			if (ent && (ent->angles[0] || ent->angles[1] || ent->angles[2]))
			{
				rotated = true;
				AngleVectors(ent->angles, forward, right, up);
			}

			/* Planar projection basis: Q3 projects UVs on the world
			 * X/Y axes, so on walls the vertical falloff is left to
			 * per-vertex modulate -- on Q2's giant single-poly walls
			 * that interpolates linearly and the pool streaks upward.
			 * Project on an orthonormal basis of the plane instead:
			 * circular pool on any orientation, same cost. */
			VectorSet(ref, 0.0f, 0.0f, 1.0f);

			if (surf->plane->normal[2] > 0.9f ||
				surf->plane->normal[2] < -0.9f)
			{
				ref[0] = 1.0f;
				ref[2] = 0.0f;
			}
			CrossProduct(surf->plane->normal, ref, planeU);
			VectorNormalize(planeU);
			CrossProduct(surf->plane->normal, planeU, planeV);

			/* Brush polys are model-local: load the entity MVP or the
			 * pool lands at the unmoved (closed) pose. Copy + negate
			 * pitch/roll like R_DrawBrushModel (original untouched). */
			if (ent)
			{
				tmpent = *ent;
				tmpent.angles[0] = -tmpent.angles[0];
				tmpent.angles[2] = -tmpent.angles[2];
				glPushMatrix();
				R_RotateForEntity(&tmpent);
			}

			for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++)
			{
				vec3_t dlorigin, tmp;
				float radius, scale;
				float *fcolor;

				if (lnum >= limit)
				{
					break;
				}
				if (!dl_valid[lnum])
				{
					continue;
				}
				if (!(surf->dlightbits & (1u << lnum)))
				{
					continue;
				}

				bmode = dl_blend[lnum];
				radius = dl_radius[lnum];
				scale = dl_scale[lnum];
				fcolor = dl_color[lnum];

				/* Modo 2 (por luz, Q3): las aditivas van ONE,ONE. */
				if (q3blend == 2)
				{
					if (bmode == 2)
					{
						glBlendFunc(GL_ONE, GL_ONE);
					}
					else
					{
						glBlendFunc(GL_DST_COLOR, GL_ONE);
					}
				}

				if (ent)
				{
					dl = &r_newrefdef.dlights[lnum];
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
					VectorCopy(r_newrefdef.dlights[lnum].origin, dlorigin);
				}

				drew = false;
				for (p = surf->polys; p != NULL; p = p->chain)
				{
					float *v;
					int n, j, nout;
					/* Fan (0, j-1, j) clipped to blob space, drawn
					 * through an index list. 64-vert cap (PVR
					 * precedent). Float colors keep GLdc on its
					 * attribute fast path. */
					float vuv[64][2];
					float vcol[64][4];
					byte vclip[64];
					GLushort idx[62 * 3];

					n = p->numverts;
					if (n > 64)
					{
						n = 64;
					}
					if (n < 3)
					{
						continue;
					}

					v = p->verts[0];
					for (j = 0; j < n; j++)
					{
						vec3_t dist;
						float modulate = 0.0f;
						float side, perp;
						qboolean backface;
						int clip = 0;

						VectorSubtract(dlorigin, v, dist);

						/* Planar UVs: in-plane coords, circular pool
						 * on walls, floors and ceilings alike. */
						vuv[j][0] = 0.5f + DotProduct(dist, planeU) * scale;
						vuv[j][1] = 0.5f + DotProduct(dist, planeV) * scale;

						/* Backface clip on the visible side: PLANEBACK
						 * surfaces are seen from -normal, so the
						 * sign flips (Q3 has no planeback: its
						 * normals always face the viewer). */
						side = dist[0] * surf->plane->normal[0] +
							dist[1] * surf->plane->normal[1] +
							dist[2] * surf->plane->normal[2];
						backface = (surf->flags & SURF_PLANEBACK) ?
							(side > 0.0f) : (side < 0.0f);

						if (backface)
						{
							clip = 63;
						}
						else
						{
							if (vuv[j][0] < 0.0f)
							{
								clip |= 1;
							}
							else if (vuv[j][0] > 1.0f)
							{
								clip |= 2;
							}
							if (vuv[j][1] < 0.0f)
							{
								clip |= 4;
							}
							else if (vuv[j][1] > 1.0f)
							{
								clip |= 8;
							}

							/* Height falloff from the perpendicular
							 * distance to the plane (uniform across
							 * the wall now that the texture carries
							 * the in-plane circle). */
							perp = (side < 0.0f) ? -side : side;

							if (perp > radius)
							{
								clip |= 16;
								modulate = 0.0f;
							}
							else if (perp < radius * 0.5f)
							{
								modulate = 1.0f;
							}
							else
							{
								modulate = 2.0f * (radius - perp) * scale;
							}
						}
						vclip[j] = (byte)clip;
						/* Modo 1 (SRC_ALPHA,ONE global): el RGB lleva el tinte y el
						 * alpha la intensidad (lineal en modulate x gain).
						 * Modo 2 + luz aditiva (ONE,ONE, ignora A): el gain
						 * va premultiplicado en el RGB (clamp 255).
						 * Resto (0, o 2 no-aditiva): RGB lleva tinte x
						 * modulate. No apagar el RGB en verts clipados evita
						 * cortes en abanicos gruesos; el borde cero del blob
						 * hace el recorte circular. */
						if (bmode == 1)
						{
							alpha = modulate * gain;

							if (alpha > 1.0f)
							{
								alpha = 1.0f;
							}
							vcol[j][0] = R_DlightQ3Color(fcolor[0]);
							vcol[j][1] = R_DlightQ3Color(fcolor[1]);
							vcol[j][2] = R_DlightQ3Color(fcolor[2]);
							vcol[j][3] = R_DlightQ3Color(alpha * 255.0f);
						}
						else if (bmode == 2)
						{
							g0 = fcolor[0] * modulate * gain;
							g1 = fcolor[1] * modulate * gain;
							g2 = fcolor[2] * modulate * gain;

							if (g0 > 255.0f)
							{
								g0 = 255.0f;
							}
							if (g1 > 255.0f)
							{
								g1 = 255.0f;
							}
							if (g2 > 255.0f)
							{
								g2 = 255.0f;
							}
							vcol[j][0] = R_DlightQ3Color(g0);
							vcol[j][1] = R_DlightQ3Color(g1);
							vcol[j][2] = R_DlightQ3Color(g2);
							vcol[j][3] = R_DlightQ3Color(modulate * 255.0f);
						}
						else
						{
							vcol[j][0] = R_DlightQ3Color(fcolor[0] * modulate);
							vcol[j][1] = R_DlightQ3Color(fcolor[1] * modulate);
							vcol[j][2] = R_DlightQ3Color(fcolor[2] * modulate);
							vcol[j][3] = R_DlightQ3Color(modulate * 255.0f);
						}
						v += VERTEXSIZE;
					}

					nout = 0;
					for (j = 2; j < n; j++)
					{
						int a = 0, b = j - 1, c = j;

						if (vclip[a] & vclip[b] & vclip[c])
						{
							continue;
						}

						idx[nout++] = (GLushort)a;
						idx[nout++] = (GLushort)b;
						idx[nout++] = (GLushort)c;
					}

					if (!nout)
					{
						continue;
					}

					glVertexPointer(3, GL_FLOAT,
						VERTEXSIZE * sizeof(GLfloat), p->verts[0]);
					glTexCoordPointer(2, GL_FLOAT, 0, vuv);
					glColorPointer(4, GL_FLOAT, 0, vcol);
					glDrawElements(GL_TRIANGLES, nout,
						GL_UNSIGNED_SHORT, idx);
					c_q3blob_tris += nout / 3;
					drew = true;
				}
				if (drew)
				{
					c_q3blob_surfs++;
				}
			}
			if (ent)
			{
				glPopMatrix();
			}
		}
	}

	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	glDisableClientState(GL_VERTEX_ARRAY);

	glDepthFunc(GL_LEQUAL);
	glDisable(GL_POLYGON_OFFSET_FILL);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
	glColor4f(1, 1, 1, 1);
}

void
R_DrawWorld(void)
{
	if (!r_drawworld->value)
	{
		return;
	}

	if (r_newrefdef.rdflags & RDF_NOWORLDMODEL)
	{
		return;
	}

	/* World freed during a map change, not yet re-registered. */
	if (!r_worldmodel)
	{
		return;
	}

	Metrics_Begin("R_DrawWorld");
	entity_t ent;



	VectorCopy(r_newrefdef.vieworg, modelorg);

	/* auto cycle the world frame for texture animation */
	Mem_Zero(&ent, sizeof(ent));
	ent.frame = (int)(r_newrefdef.time * 2);

	gl_state.currenttextures[0] = gl_state.currenttextures[1] = -1;

	glColor4f(1, 1, 1, 1);
	Mem_Zero(gl_lms.lightmap_surfaces, sizeof(gl_lms.lightmap_surfaces));

	R_ClearSkyBox();
	R_RecursiveWorldNode(&ent, r_worldmodel->nodes);

	/* The shared walk (r_world.c) only builds image->texturechain. Rebuild the
	   per-lightmap-texture surface chains that R_RegenAllLightmaps needs. */
	if (gl_config.multitexture)
	{
		int li;
		for (li = 0; li < numr_images; li++)
		{
			image_t *img = &r_images[li];
			msurface_t *s;
			if (!img->registration_sequence || !img->texturechain)
				continue;
			for (s = img->texturechain; s; s = s->texturechain)
			{
				if (!(s->texinfo->flags & SURF_WARP))
				{
					s->entity = NULL;	// world owner: identity transform
					s->lightmapchain = gl_lms.lightmap_surfaces[s->lightmaptexturenum];
					gl_lms.lightmap_surfaces[s->lightmaptexturenum] = s;
				}
			}
		}
	}

	R_GetBrushesLighting();
	R_RegenAllLightmaps();
	R_DrawTextureChains();
	R_BlendLightmaps(r_worldmodel, NULL);
	R_DrawSkyBox();
	R_DrawTriangleOutlines();
	R_DrawFaceOutlines();
	Metrics_End();
}



