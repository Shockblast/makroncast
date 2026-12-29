/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2024      Jaime Moreira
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
 * Drawing buffer: sort of a "Q3A shader" handler, allows to join multiple
 * draw calls into one, by grouping those which share the same
 * characteristics (mostly the same texture).
 *
 * =======================================================================
 */

#include "header/local.h"

#define GLBUFFER_RESET	vtx_ptr = idx_ptr = 0; gl_buf.vt = gl_buf.tx = gl_buf.cl = 0;

glbuffer_t gl_buf;	// our drawing buffer, used globally
static mem_buffer_t gl_buf_vtx_handle = NULL;
static mem_buffer_t gl_buf_tex0_handle = NULL;
static mem_buffer_t gl_buf_tex1_handle = NULL;
static mem_buffer_t gl_buf_clr_handle = NULL;
static mem_buffer_t gl_buf_idx_handle = NULL;
int cur_lm_copy;	// which lightmap copy to use (when tilerendering=on)

static GLushort vtx_ptr, idx_ptr;	// pointers for array positions in gl_buf
static GLushort vtx_peak, idx_peak;	// peak usage tracking
static size_t   peak_count;			// frames tracked

static const size_t GLBUF_CAPACITY = 8192;

void
R_InitGLBuffer(void)
{
	gl_buf.vtx_capacity = GLBUF_CAPACITY;
	gl_buf.idx_capacity = GLBUF_CAPACITY * 3;
	/* Vertex buffers live in the managed heap (Mem_BufferCreateDynamic),
	   not globals_island: they are created once, never freed, and rebuilt
	   on vid_restart by these guards, so keeping them out of the StaticPool
	   frees ~300 KB for the hunk without any fragmentation cost. */
	if (!gl_buf_vtx_handle) {
		gl_buf_vtx_handle = Mem_BufferCreateDynamic("gl_vtx",
			gl_buf.vtx_capacity * 3 * sizeof(GLfloat), gl_buf.vtx_capacity * 3 * sizeof(GLfloat), TAG_RENDERER);
		gl_buf.vtx = Mem_BufferData(gl_buf_vtx_handle);
		Mem_Zero(gl_buf.vtx, gl_buf.vtx_capacity * 3 * sizeof(GLfloat));
	}
	if (!gl_buf_tex0_handle) {
		gl_buf_tex0_handle = Mem_BufferCreateDynamic("gl_tex0",
			gl_buf.vtx_capacity * 2 * sizeof(GLfloat), gl_buf.vtx_capacity * 2 * sizeof(GLfloat), TAG_RENDERER);
		gl_buf.tex[0] = Mem_BufferData(gl_buf_tex0_handle);
		Mem_Zero(gl_buf.tex[0], gl_buf.vtx_capacity * 2 * sizeof(GLfloat));
	}
	if (!gl_buf_tex1_handle) {
		gl_buf_tex1_handle = Mem_BufferCreateDynamic("gl_tex1",
			gl_buf.vtx_capacity * 2 * sizeof(GLfloat), gl_buf.vtx_capacity * 2 * sizeof(GLfloat), TAG_RENDERER);
		gl_buf.tex[1] = Mem_BufferData(gl_buf_tex1_handle);
		Mem_Zero(gl_buf.tex[1], gl_buf.vtx_capacity * 2 * sizeof(GLfloat));
	}
	if (!gl_buf_clr_handle) {
		gl_buf_clr_handle = Mem_BufferCreateDynamic("gl_clr",
			gl_buf.vtx_capacity * 4 * sizeof(GLubyte), gl_buf.vtx_capacity * 4 * sizeof(GLubyte), TAG_RENDERER);
		gl_buf.clr = Mem_BufferData(gl_buf_clr_handle);
		Mem_Zero(gl_buf.clr, gl_buf.vtx_capacity * 4 * sizeof(GLubyte));
	}
	if (!gl_buf_idx_handle) {
		gl_buf_idx_handle = Mem_BufferCreateDynamic("gl_idx",
			gl_buf.idx_capacity * sizeof(GLushort), gl_buf.idx_capacity * sizeof(GLushort), TAG_RENDERER);
		gl_buf.idx = Mem_BufferData(gl_buf_idx_handle);
		Mem_Zero(gl_buf.idx, gl_buf.idx_capacity * sizeof(GLushort));
	}
	GLBUFFER_RESET
}

void
R_FreeGLBuffer(void)
{
	/* Managed-heap dynamic buffers, never freed on purpose; they persist
	   across vid_restart (reused by R_InitGLBuffer via the handle guards). */
}

void
R_ResetGLBuffer(void)
{
	GLBUFFER_RESET
}

/*
 * Draws what's stored in the buffer and clears it up
 */
void
R_ApplyGLBuffer(void)
{
	// Properties of batched draws here
	enum
	{
		bat_texture = 1 << 0,
		bat_mtex    = 1 << 1,
		bat_alpha   = 1 << 2,
		bat_color   = 1 << 3,
		bat_alias   = 1 << 4,
		bat_texenv  = 1 << 5
	};

	GLint vtx_size;
	int batch_flags;

	if (vtx_ptr == 0 || idx_ptr == 0)
	{
		return;
	}

	// defaults for drawing (mostly buf_singletex features)
	vtx_size = 3;
	batch_flags = bat_texture;

	// choosing features by type
	switch (gl_buf.type)
	{
		case buf_2d:
			vtx_size = 2;
			glDisable(GL_DEPTH_TEST);
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		case buf_mtex:
			batch_flags |= bat_mtex;
			break;
		case buf_alpha:
			batch_flags |= bat_alpha;
			break;
		case buf_alias:
			batch_flags |= bat_alias | bat_color;
			break;
		case buf_flare:
			batch_flags |= bat_color;
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE);
			break;
		case buf_flash:
			batch_flags |= bat_color;
			/* fall through */
		case buf_shadow:
			batch_flags &= ~bat_texture;
			break;
		default:
			break;
	}

	R_EnableMultitexture(batch_flags & bat_mtex);

	if (batch_flags & bat_alias)
	{
		if (gl_buf.flags & RF_DEPTHHACK)
		{
			// hack the depth range to prevent view model from poking into walls
			glDepthRange(gldepthmin, gldepthmin + 0.3f * (gldepthmax - gldepthmin));
		}

		if (gl_buf.flags & RF_WEAPONMODEL)
		{
			glMatrixMode(GL_PROJECTION);
			glPushMatrix();
			glLoadIdentity();

			if (r_lefthand->value == 1.0f)
			{
				glScalef(-1, 1, 1);
			}

			R_SetPerspective( (r_gunfov->value < 0) ? r_newrefdef.fov_y : r_gunfov->value );

			glMatrixMode(GL_MODELVIEW);

			if (r_lefthand->value == 1.0f)
			{
				glCullFace(GL_BACK);
			}
		}

		glShadeModel(GL_SMOOTH);
		R_TexEnv(GL_MODULATE);

		if (gl_buf.flags & RF_TRANSLUCENT)
		{
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}

		if (gl_buf.flags & (RF_SHELL_RED | RF_SHELL_GREEN |
			RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM))
		{
			batch_flags &= ~bat_texture;
			glDisable(GL_TEXTURE_2D);
		}
	}

	if (batch_flags & bat_alpha)
	{
		// Translucent pass (water/windows): warp polys carry no lightmap,
		// so liquids render as texture * the shared unlit water gray
		// (R_WaterBrightness, same curve as the PVR renderer) instead of
		// fullbright white, otherwise they outshine half-lit world
		// geometry. Non-liquid translucents keep the historic intensity
		// negation (textures are prescaled up for a better lighting
		// range, so scale it back down).
		float b = (gl_buf.flags & SURF_DRAWTURB) ?
			R_WaterBrightness() : gl_state.inverse_intensity;
		glColor4f(b, b, b, gl_buf.alpha);

	}
	else if (gl_buf.flags & SURF_DRAWTURB)
	{
		batch_flags |= bat_texenv;

		// Warping surfaces like those generated by R_EmitWaterPolys()
		// don't have a lightmap. Render them as texture * the shared
		// unlit water gray (same curve as the PVR renderer) instead of
		// fullbright white; r_overbrightbits is ignored here, like PVR,
		// so liquids never oversaturate when the world does.
		{
			float b = R_WaterBrightness();
			R_TexEnv(GL_MODULATE);
			glColor4f(b, b, b, 1.0f);
		}
	}

	glEnableClientState( GL_VERTEX_ARRAY );
	glVertexPointer (vtx_size, GL_FLOAT, 0, gl_buf.vtx);

	if (batch_flags & bat_texture)
	{
		if (batch_flags & bat_mtex)
		{
			// TMU 1: Lightmap texture
			int lmtexture = gl_state.lightmap_textures + gl_buf.texture[1];
			if (gl_config.tilerendering)
			{
				// Bind appropiate lightmap copy for this frame
				lmtexture += MAX_LIGHTMAPS * cur_lm_copy;
			}
			R_MBind(GL_TEXTURE1, lmtexture);

			R_TexEnv(r_lightmap->value ? GL_REPLACE : GL_MODULATE);

			/* Overbright uses GL_COMBINE + GL_RGB_SCALE, which GLdc does not
			 * implement (it throws GL_INVALID_ENUM and breaks the texture env,
			 * rendering world surfaces white). Only use it when the driver
			 * advertises GL_ARB_texture_env_combine. */
			if (r_overbrightbits->value && gl_config.env_combine)
			{
				R_TexEnv(GL_COMBINE);
				glTexEnvi(GL_TEXTURE_ENV, GL_RGB_SCALE, r_overbrightbits->value);
			}

			glEnableClientState(GL_TEXTURE_COORD_ARRAY);
			glTexCoordPointer(2, GL_FLOAT, 0, gl_buf.tex[1]);

			// TMU 0: Color texture
			R_MBind(GL_TEXTURE0, gl_buf.texture[0]);
		}
		else
		{
			R_Bind(gl_buf.texture[0]);
		}

		glEnableClientState(GL_TEXTURE_COORD_ARRAY);
		glTexCoordPointer(2, GL_FLOAT, 0, gl_buf.tex[0]);
	}

	if (batch_flags & bat_color)
	{
		glEnableClientState(GL_COLOR_ARRAY);
		glColorPointer(4, GL_UNSIGNED_BYTE, 0, gl_buf.clr);
	}

	// All set, we can finally draw
	glDrawElements(GL_TRIANGLES, idx_ptr, GL_UNSIGNED_SHORT, gl_buf.idx);
	// ... and now, turn back everything as it was

	if (batch_flags & bat_color)
	{
		glDisableClientState(GL_COLOR_ARRAY);
	}

	if (batch_flags & bat_texture)
	{
		glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	}

	glDisableClientState( GL_VERTEX_ARRAY );

	if (gl_buf.type == buf_2d)
	{
		glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST);
	}
	else if (gl_buf.type == buf_flare)
	{
		glDisable(GL_BLEND);
	}

	if (batch_flags & bat_texenv)
	{
		R_TexEnv(GL_REPLACE);
	}

	if (batch_flags & bat_alias)
	{
		if (gl_buf.flags & (RF_SHELL_RED | RF_SHELL_GREEN |
			RF_SHELL_BLUE | RF_SHELL_DOUBLE | RF_SHELL_HALF_DAM))
		{
			glEnable(GL_TEXTURE_2D);
		}

		if (gl_buf.flags & RF_TRANSLUCENT)
		{
			glDisable(GL_BLEND);
		}

		R_TexEnv(GL_REPLACE);
		glShadeModel(GL_SMOOTH);

		if (gl_buf.flags & RF_WEAPONMODEL)
		{
			glMatrixMode(GL_PROJECTION);
			glPopMatrix();
			glMatrixMode(GL_MODELVIEW);
			if (r_lefthand->value == 1.0F)
			{
				glCullFace(GL_FRONT);
			}
		}

		if (gl_buf.flags & RF_DEPTHHACK)
		{
			glDepthRange(gldepthmin, gldepthmax);
		}
	}

	/* track peak buffer usage */
	peak_count++;
	if (vtx_ptr > vtx_peak) vtx_peak = vtx_ptr;
	if (idx_ptr > idx_peak) idx_peak = idx_ptr;

	GLBUFFER_RESET
}

void R_ReportGLBufferUsage(void) {
	if (peak_count == 0) return;
	Com_Printf("[GL_BUF] Frames: %zu | Vtx peak: %u/%zu (%d%%) | Idx peak: %u/%zu (%d%%)\n",
		peak_count,
		vtx_peak, gl_buf.vtx_capacity, (int)(vtx_peak * 100 / gl_buf.vtx_capacity),
		idx_peak, gl_buf.idx_capacity, (int)(idx_peak * 100 / gl_buf.idx_capacity));
}

/*
 * Sets current state of the buffer. Any change means "draw its contents now".
 */
void
R_UpdateGLBuffer(buffered_draw_t type, int colortex, int lighttex, int flags, float alpha)
{
	if ( gl_buf.type != type || gl_buf.texture[0] != colortex ||
		(gl_config.multitexture && type == buf_mtex && gl_buf.texture[1] != lighttex) ||
		((type == buf_singletex || type == buf_alias || type == buf_alpha) && gl_buf.flags != flags) ||
		(type == buf_alpha && gl_buf.alpha != alpha))
	{
		R_ApplyGLBuffer();

		gl_buf.type = type;
		gl_buf.texture[0] = colortex;
		gl_buf.texture[1] = lighttex;
		gl_buf.flags = flags;
		gl_buf.alpha = alpha;
	}
}

/*
 * Stores a 2D drawing in the buffer.
 * ul = up-left corner, dr = down-right corner
 * v = vertex, t = texture, x/y = coordinates
 */
void
R_Buffer2DQuad(GLfloat ul_vx, GLfloat ul_vy, GLfloat dr_vx, GLfloat dr_vy,
	GLfloat ul_tx, GLfloat ul_ty, GLfloat dr_tx, GLfloat dr_ty)
{
	if (idx_ptr + 6 >= gl_buf.idx_capacity || vtx_ptr + 4 >= gl_buf.vtx_capacity)
	{
		R_ApplyGLBuffer();
	}

	// "Quad" = 2-triangle GL_TRIANGLE_FAN
	gl_buf.idx[idx_ptr]   = vtx_ptr;
	gl_buf.idx[idx_ptr+1] = vtx_ptr+1;
	gl_buf.idx[idx_ptr+2] = vtx_ptr+2;
	gl_buf.idx[idx_ptr+3] = vtx_ptr;
	gl_buf.idx[idx_ptr+4] = vtx_ptr+2;
	gl_buf.idx[idx_ptr+5] = vtx_ptr+3;
	idx_ptr += 6;

	// up left corner coords
	gl_buf.vtx[gl_buf.vt]   = ul_vx;
	gl_buf.vtx[gl_buf.vt+1] = ul_vy;
	// up right
	gl_buf.vtx[gl_buf.vt+2] = dr_vx;
	gl_buf.vtx[gl_buf.vt+3] = ul_vy;
	// down right
	gl_buf.vtx[gl_buf.vt+4] = dr_vx;
	gl_buf.vtx[gl_buf.vt+5] = dr_vy;
	// and finally, down left
	gl_buf.vtx[gl_buf.vt+6] = ul_vx;
	gl_buf.vtx[gl_buf.vt+7] = dr_vy;

	gl_buf.tex[0][gl_buf.tx]   = ul_tx;
	gl_buf.tex[0][gl_buf.tx+1] = ul_ty;
	gl_buf.tex[0][gl_buf.tx+2] = dr_tx;
	gl_buf.tex[0][gl_buf.tx+3] = ul_ty;
	gl_buf.tex[0][gl_buf.tx+4] = dr_tx;
	gl_buf.tex[0][gl_buf.tx+5] = dr_ty;
	gl_buf.tex[0][gl_buf.tx+6] = ul_tx;
	gl_buf.tex[0][gl_buf.tx+7] = dr_ty;

	vtx_ptr += 4;
	gl_buf.vt += 8;
	gl_buf.tx += 8;
}

/*
 * Set up indices with the proper shape for the next buffered vertices.
 * After calling this, GLBUFFER_VERTEX() must be called 'vertices_num' times.
 */
void
R_SetBufferIndices(GLenum primitive, GLuint vertices_num)
{
	int i;

	if (vertices_num < 3)
	{
		return;
	}
	if (vertices_num > gl_buf.vtx_capacity)
	{
		return;
	}

	if ( vtx_ptr + vertices_num >= gl_buf.vtx_capacity ||
		idx_ptr + ( (vertices_num - 2) * 3 ) >= gl_buf.idx_capacity )
	{
		R_ApplyGLBuffer();
	}

	switch (primitive)
	{
		case GL_TRIANGLE_FAN:
			for (i = 0; i < vertices_num - 2; ++i)
			{
				gl_buf.idx[idx_ptr    ] = vtx_ptr;
				gl_buf.idx[idx_ptr + 1] = vtx_ptr + i + 1;
				gl_buf.idx[idx_ptr + 2] = vtx_ptr + i + 2;
				idx_ptr += 3;
			}
			break;

		case GL_TRIANGLE_STRIP:
			// add two triangles at once, because the vertex order is different
			// for odd vs even triangles
			for (i = 0; i < vertices_num - 3; i += 2)
			{
				gl_buf.idx[idx_ptr    ] = vtx_ptr + i;
				gl_buf.idx[idx_ptr + 1] = vtx_ptr + i + 1;
				gl_buf.idx[idx_ptr + 2] = vtx_ptr + i + 2;

				gl_buf.idx[idx_ptr + 3] = vtx_ptr + i + 1;
				gl_buf.idx[idx_ptr + 4] = vtx_ptr + i + 3;
				gl_buf.idx[idx_ptr + 5] = vtx_ptr + i + 2;
				idx_ptr += 6;
			}
			// add remaining triangle, if any
			if (i < vertices_num - 2)
			{
				gl_buf.idx[idx_ptr    ] = vtx_ptr + i;
				gl_buf.idx[idx_ptr + 1] = vtx_ptr + i + 1;
				gl_buf.idx[idx_ptr + 2] = vtx_ptr + i + 2;
				idx_ptr += 3;
			}
			break;

		default:
			Com_Printf("%s: no such primitive 0x%x\n", __func__, primitive);
			return;
	}

	// GLBUFFER_VERTEX() must be called as many times as vertices_num
	vtx_ptr += vertices_num;
}
