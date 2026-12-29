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
 * Mesh handling
 *
 * =======================================================================
 */

#include "header/local.h"
#ifdef WITH_MCMD2
#include "../../../common/header/mcmd.h"
#endif

/* (r_avertexnormals / r_avertexnormal_dots / shadelight / shadedots /
   shadevector moved to refresh/r_alias.c -- shared with the PVR renderer) */

typedef float vec4_t[4];
static vec4_t *s_lerped;
static mem_buffer_t s_lerped_buf = NULL;
extern vec3_t lightspot;
/* combined minlight/gamma LUT lives in refresh/r_light.c */

/*
 * Interpolates between two frames and origins
 */
static void
R_DrawAliasFrameLerp(entity_t *currententity, dmdl_t *paliashdr, float backlerp,
	qboolean reuse_lerped)
{
	daliasframe_t *frame, *oldframe;
	dtrivertx_t *v, *ov, *verts;
	int *order;
	int count, i, index_xyz;
	float tex[2], frontlerp, l, alpha;
	vec3_t move, delta, vectors[3];
	vec3_t frontv, backv;
	float *lerp;

	frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
							  + currententity->frame * paliashdr->framesize);
	verts = v = frame->verts;

	oldframe = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
				+ currententity->oldframe * paliashdr->framesize);
	ov = oldframe->verts;

	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);

	if (currententity->flags & RF_TRANSLUCENT)
	{
		alpha = currententity->alpha;
	}
	else
	{
		alpha = 1.0f;
	}

	frontlerp = 1.0f - backlerp;

	/* move should be the delta back to the previous frame * backlerp */
	VectorSubtract(currententity->oldorigin, currententity->origin, delta);
	AngleVectors(currententity->angles, vectors[0], vectors[1], vectors[2]);

	move[0] = DotProduct(delta, vectors[0]); /* forward */
	move[1] = -DotProduct(delta, vectors[1]); /* left */
	move[2] = DotProduct(delta, vectors[2]); /* up */

	VectorAdd(move, oldframe->translate, move);

	for (i = 0; i < 3; i++)
	{
		move[i] = backlerp * move[i] + frontlerp * frame->translate[i];
	}

	for (i = 0; i < 3; i++)
	{
		frontv[i] = frontlerp * frame->scale[i];
		backv[i] = backlerp * oldframe->scale[i];
	}

	if (!s_lerped_buf) {
		s_lerped_buf = Mem_BufferCreateDynamic("gl_s_lerped",
			(size_t)MAX_VERTS * sizeof(vec4_t), (size_t)MAX_VERTS * sizeof(vec4_t), TAG_RENDERER);
		s_lerped = Mem_BufferData(s_lerped_buf);
		if (s_lerped)
			Mem_Zero(s_lerped, (size_t)MAX_VERTS * sizeof(vec4_t));
	}
	if (!s_lerped)
		return;
	lerp = s_lerped[0];

	if (!reuse_lerped)
		R_LerpVerts(currententity, paliashdr->num_xyz, v, ov, verts, lerp, move, frontv, backv);

	while (1)
	{
		int idx[3];

		/* get the vertex count and primitive type */
		count = *order++;

		if (!count)
		{
			break; /* done */
		}

		if (count < 0)
		{
			count = -count;
			R_SetBufferIndices(GL_TRIANGLE_FAN, count);
		}
		else
		{
			R_SetBufferIndices(GL_TRIANGLE_STRIP, count);
		}

		if (currententity->flags &
			(RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE))
		{
			do
			{
				index_xyz = order[2];
				order += 3;

				GLBUFFER_VERTEX(s_lerped[index_xyz][0],
					s_lerped[index_xyz][1], s_lerped[index_xyz][2])

				for (i = 0; i < 3; i++)
				{
					idx[i] = shadelight[i] * 255;
					idx[i] = Q_clamp(idx[i], 0, 255);
				}

				for (i = 0; i < 3; i++)
				{
					idx[i] = r_lightpacktable[idx[i]];
				}

				GLBUFFER_COLOR_RAW(idx[0], idx[1], idx[2], alpha * 255)
			}
			while (--count);
		}
		else
		{
			do
			{
				/* texture coordinates come from the draw list */
				tex[0] = ((float *)order)[0];
				tex[1] = ((float *)order)[1];

				index_xyz = order[2];
				order += 3;

				/* normals and vertexes come from the frame list */
				l = shadedots[verts[index_xyz].lightnormalindex];

				GLBUFFER_VERTEX(s_lerped[index_xyz][0],
					s_lerped[index_xyz][1], s_lerped[index_xyz][2])

				GLBUFFER_SINGLETEX(tex[0], tex[1])

				for (i = 0; i < 3; i++)
				{
					idx[i] = l * shadelight[i] * 255;
					idx[i] = Q_clamp(idx[i], 0, 255);
				}

				for (i = 0; i < 3; i++)
				{
					idx[i] = r_lightpacktable[idx[i]];
				}

				GLBUFFER_COLOR_RAW(idx[0], idx[1], idx[2], alpha * 255)
			}
			while (--count);
		}
	}
}

static void
R_DrawAliasShadow(entity_t *currententity, dmdl_t *paliashdr, int posenum)
{
	// Don't do stencil test on unsupported stereo modes
	const qboolean stencilt = ( gl_state.stencil && gl_stencilshadow->value &&
		( gl_state.stereo_mode < STEREO_MODE_ROW_INTERLEAVED
		|| gl_state.stereo_mode > STEREO_MODE_PIXEL_INTERLEAVED ) );

	int *order;
	vec3_t point;
	float height = 0, lheight;
	int count;

	lheight = currententity->origin[2] - lightspot[2];
	order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);
	height = -lheight + 0.1f;

	R_UpdateGLBuffer(buf_shadow, 0, 0, 0, 1);

	/* stencilbuffer shadows */
	if (stencilt)
	{
		glEnable(GL_STENCIL_TEST);
		glStencilFunc(GL_EQUAL, 1, 2);
		glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
	}

	while (1)
	{
		/* get the vertex count and primitive type */
		count = *order++;

		if (!count)
		{
			break; /* done */
		}

		if (count < 0)
		{
			count = -count;
			R_SetBufferIndices(GL_TRIANGLE_FAN, count);
		}
		else
		{
			R_SetBufferIndices(GL_TRIANGLE_STRIP, count);
		}

		do
		{
			/* normals and vertexes come from the frame list */
			Mem_Copy(point, s_lerped[order[2]], sizeof(point));

			point[0] -= shadevector[0] * (point[2] + lheight);
			point[1] -= shadevector[1] * (point[2] + lheight);
			point[2] = height;

			GLBUFFER_VERTEX( point[0], point[1], point[2] )

			order += 3;
		}
		while (--count);
	}

	R_ApplyGLBuffer();

	/* stencilbuffer shadows */
	if (stencilt)
	{
		glDisable(GL_STENCIL_TEST);
	}
}


void
R_DrawAliasModel(entity_t *currententity, const model_t *currentmodel)
{
	int i;
	dmdl_t *paliashdr;
	float an;
	vec3_t bbox[8];
	image_t *skin;
#ifdef WITH_MCMD2
	int save_frame, save_oldframe;
	qboolean is_mcmd;
#endif
	float minlight;
	static int warn_count;

	if (!(currententity->flags & RF_WEAPONMODEL))
	{
		if (R_CullAliasModel(currentmodel,
				gl_showbbox->value ? bbox : NULL, currententity))
		{
			return;
		}
	}

	if (currententity->flags & RF_WEAPONMODEL)
	{
		if (r_lefthand->value == 2)
		{
			return;
		}
	}

	paliashdr = (dmdl_t *)currentmodel->extradata;

	/* extradata can be corrupt during map transitions (island reused
	   before cl.model_draw is refreshed); skip instead of crashing */
	if (!Mod_AliasHeaderValid(paliashdr))
	{
		Mod_LogCorruptAlias(currentmodel->name, paliashdr);
		return;
	}

#ifdef WITH_MCMD2
	/* Resident MCMD: decode oldframe/frame into the model slots
	   and draw through remapped 0/1 indices (restored at the end). */
	is_mcmd = (paliashdr->ident == MCMD_MAGIC);
	save_frame = currententity->frame;
	save_oldframe = currententity->oldframe;
	if (is_mcmd)
	{
		Metrics_Begin("R_MCMDDecode");
		MCMD_EnsureFrames(paliashdr, currententity->oldframe,
			currententity->frame);
		Metrics_End();   /* R_MCMDDecode */
		/* Equal frames: map both draw slots to slot 0 so the lerp
		 * sees v == ov and takes the single-frame fast path. */
		if (save_frame == save_oldframe)
		{
			currententity->frame = 0;
			currententity->oldframe = 0;
		}
		else
		{
			currententity->frame = 1;
			currententity->oldframe = 0;
		}
	}
#endif

	/* get lighting information */
	if (currententity->flags &
		(RF_SHELL_HALF_DAM | RF_SHELL_GREEN | RF_SHELL_RED |
		 RF_SHELL_BLUE | RF_SHELL_DOUBLE))
	{
		VectorClear(shadelight);

		if (currententity->flags & RF_SHELL_HALF_DAM)
		{
			shadelight[0] = 0.56;
			shadelight[1] = 0.59;
			shadelight[2] = 0.45;
		}

		if (currententity->flags & RF_SHELL_DOUBLE)
		{
			shadelight[0] = 0.9;
			shadelight[1] = 0.7;
		}

		if (currententity->flags & RF_SHELL_RED)
		{
			shadelight[0] = 1.0;
		}

		if (currententity->flags & RF_SHELL_GREEN)
		{
			shadelight[1] = 1.0;
		}

		if (currententity->flags & RF_SHELL_BLUE)
		{
			shadelight[2] = 1.0;
		}
	}
	else if (currententity->flags & RF_FULLBRIGHT)
	{
		for (i = 0; i < 3; i++)
		{
			shadelight[i] = 1.0;
		}
	}
	else
	{
		R_LightPoint(currententity, currententity->origin, shadelight);

		/* player lighting hack for communication back to server */
		if (currententity->flags & RF_WEAPONMODEL)
		{
			/* pick the greatest component, which should be
			   the same as the mono value returned by software */
			if (shadelight[0] > shadelight[1])
			{
				if (shadelight[0] > shadelight[2])
				{
					r_lightlevel->value = 150 * shadelight[0];
				}
				else
				{
					r_lightlevel->value = 150 * shadelight[2];
				}
			}
			else
			{
				if (shadelight[1] > shadelight[2])
				{
					r_lightlevel->value = 150 * shadelight[1];
				}
				else
				{
					r_lightlevel->value = 150 * shadelight[2];
				}
			}
		}
	}

	if (currententity->flags & RF_MINLIGHT)
	{
		minlight = Q_clamp(r_weaponlight->value, 0.0f, 1.0f);

		if (minlight > 0.0f)
		{
			for (i = 0; i < 3; i++)
			{
				if (shadelight[i] > minlight)
				{
					break;
				}
			}

			if (i == 3)
			{
				shadelight[0] = minlight;
				shadelight[1] = minlight;
				shadelight[2] = minlight;
			}
		}
	}

	if (currententity->flags & RF_GLOW && r_item_lightpulse->value)
	{
		/* bonus items will pulse with time (float-only: doubles toggle FPSCR.PR=1 on SH-4) */
		float scale;
		float min;

		scale = 0.1f * sinf(r_newrefdef.time * 7.0f);

		for (i = 0; i < 3; i++)
		{
			min = shadelight[i] * 0.8f;
			shadelight[i] += scale;

			if (shadelight[i] < min)
			{
				shadelight[i] = min;
			}
		}
	}


    // Apply r_overbrightbits to the mesh. If we don't do this they will appear slightly dimmer relative to walls.
    if (r_overbrightbits->value)
    {
        for (i = 0; i < 3; ++i)
        {
            shadelight[i] *= r_overbrightbits->value;
        }
    }


	/* ir goggles color override */
	if (r_newrefdef.rdflags & RDF_IRGOGGLES && currententity->flags &
		RF_IR_VISIBLE)
	{
		shadelight[0] = 1.0;
		shadelight[1] = 0.0;
		shadelight[2] = 0.0;
	}

	shadedots = r_avertexnormal_dots[((int)(currententity->angles[1] *
				(SHADEDOT_QUANT / 360.0f))) & (SHADEDOT_QUANT - 1)];

	an = currententity->angles[1] / 180.0f * (float)M_PI;
	shadevector[0] = cosf(-an);
	shadevector[1] = sinf(-an);
	shadevector[2] = 1;
	VectorNormalize(shadevector);

	/* locate the proper data */
	c_alias_polys += paliashdr->num_tris;

	glPushMatrix();
	currententity->angles[PITCH] = -currententity->angles[PITCH];
	R_RotateForEntity(currententity);
	currententity->angles[PITCH] = -currententity->angles[PITCH];

	if (currententity->scale != 0.0f)
	{
		glScalef(currententity->scale, currententity->scale,
			currententity->scale);
	}

	/* select skin */
	if (currententity->skin)
	{
		skin = currententity->skin; /* custom player skin */
	}
	else
	{
		if (!currentmodel->skins)
		{
			skin = NULL;
		}
		else if ((currententity->skinnum < 0) ||
			(currententity->skinnum >= currentmodel->numskins))
		{
			skin = currentmodel->skins[0];
		}
		else
		{
			skin = currentmodel->skins[currententity->skinnum];

			if (!skin)
			{
				skin = currentmodel->skins[0];
			}
		}
	}

	if (!skin)
	{
		skin = r_notexture; /* fallback... */
	}

	// Dreamcast: UV Trick for NPOT Padded Skins
	if (skin->scale_u != 1.0f || skin->scale_v != 1.0f)
	{
		glMatrixMode(GL_TEXTURE);
		glLoadIdentity();
		glScalef(skin->scale_u, skin->scale_v, 1.0f);
		glMatrixMode(GL_MODELVIEW);
	}

	if ((currententity->frame >= paliashdr->num_frames) ||
		(currententity->frame < 0))
	{
		if (warn_count < 8)
		{
			Com_DPrintf("%s %s: no such frame %d (old %d, nframes %d, "
				"flags 0x%x, weapon %d)\n", __func__,
				currentmodel->name, currententity->frame,
				currententity->oldframe, paliashdr->num_frames,
				currententity->flags,
				(currententity->flags & RF_WEAPONMODEL) != 0);
			if (++warn_count == 8)
			{
				Com_DPrintf("%s: further bad frame/oldframe "
					"warnings suppressed\n", __func__);
			}
		}

		currententity->frame = 0;
		currententity->oldframe = 0;
	}

	if ((currententity->oldframe >= paliashdr->num_frames) ||
		(currententity->oldframe < 0))
	{
		if (warn_count < 8)
		{
			Com_DPrintf("%s %s: no such oldframe %d (frame %d, nframes %d, "
				"flags 0x%x)\n", __func__,
				currentmodel->name, currententity->oldframe,
				currententity->frame, paliashdr->num_frames,
				currententity->flags);
			if (++warn_count == 8)
			{
				Com_DPrintf("%s: further bad frame/oldframe "
					"warnings suppressed\n", __func__);
			}
		}

		currententity->frame = 0;
		currententity->oldframe = 0;
	}

	if (!r_lerpmodels->value)
	{
		currententity->backlerp = 0;
	}

	R_UpdateGLBuffer(buf_alias, skin->texnum, 0, currententity->flags, 1);
	R_DrawAliasFrameLerp(currententity, paliashdr, currententity->backlerp, false);
	R_ApplyGLBuffer();

	// Dreamcast: Reset Texture Matrix if it was modified
	if (skin->scale_u != 1.0f || skin->scale_v != 1.0f)
	{
		glMatrixMode(GL_TEXTURE);
		glLoadIdentity();
		glMatrixMode(GL_MODELVIEW);
	}

	if (r_glow->value && !(currententity->flags & RF_TRANSLUCENT))
	{
		/* Additive glow overlay: redraw the mesh with the matching *_glow skin.
		   Drawn as a single texture (no per-vertex lighting color array, no
		   lightmap) so the glow is independent of the scene lighting. For the
		   view weapon we replicate the RF_WEAPONMODEL projection hack and the
		   RF_DEPTHHACK range manually so the unlit glow stays aligned with the
		   weapon and depth-tests against it. Only the bright pixels are summed. */
		image_t *glow_skin = NULL;

		if (!currententity->skin && currentmodel->glowskins)
		{
			if ((currententity->skinnum >= 0) &&
				(currententity->skinnum < currentmodel->numskins))
			{
				glow_skin = currentmodel->glowskins[currententity->skinnum];
			}
			else
			{
				glow_skin = currentmodel->glowskins[0];
			}
		}

		if (glow_skin)
		{
			const qboolean is_weapon = (currententity->flags & RF_WEAPONMODEL) != 0;

			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			glColor4f(1, 1, 1, 1);
			R_TexEnv(GL_MODULATE);

			// Dreamcast: UV Trick for NPOT Padded Glow Skins
			if (glow_skin->scale_u != 1.0f || glow_skin->scale_v != 1.0f)
			{
				glMatrixMode(GL_TEXTURE);
				glLoadIdentity();
				glScalef(glow_skin->scale_u, glow_skin->scale_v, 1.0f);
				glMatrixMode(GL_MODELVIEW);
			}

			if (currententity->flags & RF_DEPTHHACK)
			{
				glDepthRange(gldepthmin, gldepthmin + 0.3f * (gldepthmax - gldepthmin));
			}

			if (is_weapon)
			{
				glMatrixMode(GL_PROJECTION);
				glPushMatrix();
				glLoadIdentity();
				if (r_lefthand->value == 1.0f)
				{
					glScalef(-1, 1, 1);
				}
				R_SetPerspective((r_gunfov->value < 0) ? r_newrefdef.fov_y : r_gunfov->value);
				glMatrixMode(GL_MODELVIEW);
				if (r_lefthand->value == 1.0f)
				{
					glCullFace(GL_BACK);
				}
			}

			R_UpdateGLBuffer(buf_singletex, glow_skin->texnum, 0, currententity->flags, 1);
			R_DrawAliasFrameLerp(currententity, paliashdr, currententity->backlerp, true);
			R_ApplyGLBuffer();

			if (is_weapon)
			{
				glMatrixMode(GL_PROJECTION);
				glPopMatrix();
				glMatrixMode(GL_MODELVIEW);
				if (r_lefthand->value == 1.0f)
				{
					glCullFace(GL_FRONT);
				}
			}

			if (currententity->flags & RF_DEPTHHACK)
			{
				glDepthRange(gldepthmin, gldepthmax);
			}

			if (glow_skin->scale_u != 1.0f || glow_skin->scale_v != 1.0f)
			{
				glMatrixMode(GL_TEXTURE);
				glLoadIdentity();
				glMatrixMode(GL_MODELVIEW);
			}

			R_TexEnv(GL_REPLACE);
			glDisable(GL_BLEND);
		}
	}

	R_TexEnv(GL_REPLACE);
	glShadeModel(GL_FLAT);

	glPopMatrix();

	if (gl_showbbox->value)
	{
		glDisable(GL_CULL_FACE);
		glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
		glDisable(GL_TEXTURE_2D);

		glEnableClientState(GL_VERTEX_ARRAY);
		glVertexPointer(3, GL_FLOAT, 0, bbox);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 8);
		glDisableClientState(GL_VERTEX_ARRAY);

		glEnable(GL_TEXTURE_2D);
		glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
		glEnable(GL_CULL_FACE);
	}

	if (r_shadows->value == 1.0f && !(currententity->flags & (RF_TRANSLUCENT | RF_WEAPONMODEL | RF_NOSHADOW)))
	{
		glPushMatrix();

		/* don't rotate shadows on ungodly axes */
		glTranslatef(currententity->origin[0], currententity->origin[1], currententity->origin[2]);
		glRotatef(currententity->angles[1], 0, 0, 1);

		glDisable(GL_TEXTURE_2D);
		glEnable(GL_BLEND);
		glColor4f(0, 0, 0, 0.5f);
		R_DrawAliasShadow(currententity, paliashdr, currententity->frame);
		glEnable(GL_TEXTURE_2D);
		glDisable(GL_BLEND);
		glPopMatrix();
	}

#ifdef WITH_MCMD2
	if (is_mcmd)
	{
		currententity->frame = save_frame;
		currententity->oldframe = save_oldframe;
	}
#endif

	glColor4f(1, 1, 1, 1);
}

