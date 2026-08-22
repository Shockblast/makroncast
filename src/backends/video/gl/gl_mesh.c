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

#define NUMVERTEXNORMALS 162
#define SHADEDOT_QUANT 16

float r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "../refresh/constants/anorms.h"
};

/* precalculated dot products for quantized angles */
float r_avertexnormal_dots[SHADEDOT_QUANT][256] = {
#include "../refresh/constants/anormtab.h"
};

typedef float vec4_t[4];
static vec4_t *s_lerped;
static mem_buffer_t s_lerped_buf = NULL;
vec3_t shadevector;
float shadelight[3];
float *shadedots = r_avertexnormal_dots[0];
extern vec3_t lightspot;

extern unsigned char minlight[256];

/*
 * Validate an alias model header before drawing.
 *
 * Mod_LoadMD2 validates the header at load time, but the hunk island that
 * backs model extradata is cleared and reused when the server loads a new
 * level. During the transition a model_t can still be intact (type
 * mod_alias, cached in cl.model_draw) while its extradata holds unrelated
 * data, producing garbage ofs_frames/framesize and out-of-range frame
 * pointers. Re-validate the fields R_DrawAliasFrameLerp trusts so a
 * corrupt model is skipped and logged instead of crashing.
 */
static qboolean
Mod_AliasHeaderValid(const dmdl_t *paliashdr)
{
	if (!paliashdr)
		return false;

	if (paliashdr->ident != IDALIASHEADER)
		return false;

	if (paliashdr->num_frames <= 0 || paliashdr->num_frames > 1024)
		return false;

	if (paliashdr->framesize <= 0 || paliashdr->framesize > (1 << 24))
		return false;

	if (paliashdr->ofs_frames < (int)sizeof(dmdl_t)
		|| paliashdr->ofs_frames > (1 << 24))
		return false;

	if (paliashdr->num_xyz <= 0 || paliashdr->num_xyz > MAX_VERTS)
		return false;

	if (paliashdr->num_glcmds <= 0 || paliashdr->num_glcmds > (1 << 20))
		return false;

	return true;
}

static void
Mod_LogCorruptAlias(const char *name, const dmdl_t *paliashdr)
{
	static int warn_count;

	if (warn_count++ < 5)
	{
		Com_Printf("WARNING: corrupt alias model '%s' extradata=%p "
			"ident=0x%x num_frames=%d framesize=%d ofs_frames=%d "
			"num_xyz=%d num_glcmds=%d - skipping draw\n",
			name ? name : "?",
			(const void *)paliashdr,
			paliashdr ? paliashdr->ident : 0,
			paliashdr ? paliashdr->num_frames : 0,
			paliashdr ? paliashdr->framesize : 0,
			paliashdr ? paliashdr->ofs_frames : 0,
			paliashdr ? paliashdr->num_xyz : 0,
			paliashdr ? paliashdr->num_glcmds : 0);
	}
}

static void
R_LerpVerts(entity_t *currententity, int nverts, dtrivertx_t *v, dtrivertx_t *ov,
		dtrivertx_t *verts, float *lerp, float move[3],
		float frontv[3], float backv[3])
{
	int i;

	if (currententity->flags &
		(RF_SHELL_RED | RF_SHELL_GREEN |
		 RF_SHELL_BLUE | RF_SHELL_DOUBLE |
		 RF_SHELL_HALF_DAM))
	{
		for (i = 0; i < nverts; i++, v++, ov++, lerp += 4)
		{
			float *normal = r_avertexnormals[verts[i].lightnormalindex];

			lerp[0] = move[0] +
					ov->v[0] * backv[0] +
					v->v[0] * frontv[0] +
					normal[0] * POWERSUIT_SCALE;
			lerp[1] = move[1] +
					ov->v[1] * backv[1] +
					v->v[1] * frontv[1] +
					normal[1] * POWERSUIT_SCALE;
			lerp[2] = move[2] +
					ov->v[2] * backv[2] +
					v->v[2] * frontv[2] +
					normal[2] * POWERSUIT_SCALE;
		}
	}
	else
	{
		for (i = 0; i < nverts; i++, v++, ov++, lerp += 4)
		{
			lerp[0] = move[0] + ov->v[0] * backv[0] + v->v[0] * frontv[0];
			lerp[1] = move[1] + ov->v[1] * backv[1] + v->v[1] * frontv[1];
			lerp[2] = move[2] + ov->v[2] * backv[2] + v->v[2] * frontv[2];
		}
	}
}

/*
 * Interpolates between two frames and origins
 */
static void
R_DrawAliasFrameLerp(entity_t *currententity, dmdl_t *paliashdr, float backlerp)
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
		alpha = 1.0;
	}

	frontlerp = 1.0 - backlerp;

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
		Mem_Zero(s_lerped, (size_t)MAX_VERTS * sizeof(vec4_t));
	}
	lerp = s_lerped[0];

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

				if (gl_state.minlight_set)
				{
					for (i = 0; i < 3; i++)
					{
						idx[i] = minlight[idx[i]];
					}
				}

				GLBUFFER_COLOR(idx[0], idx[1], idx[2], alpha * 255)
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

				if (gl_state.minlight_set)
				{
					for (i = 0; i < 3; i++)
					{
						idx[i] = minlight[idx[i]];
					}
				}

				GLBUFFER_COLOR(idx[0], idx[1], idx[2], alpha * 255)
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

static qboolean
R_CullAliasModel(const model_t *currentmodel, vec3_t bbox[8], entity_t *e)
{
	int i;
	vec3_t mins, maxs;
	dmdl_t *paliashdr;
	vec3_t vectors[3];
	vec3_t angles;

	paliashdr = (dmdl_t *)currentmodel->extradata;

	if (!Mod_AliasHeaderValid(paliashdr))
	{
		Mod_LogCorruptAlias(currentmodel->name, paliashdr);
		return true; /* cull the corrupt model */
	}

	if ((e->frame >= paliashdr->num_frames) || (e->frame < 0))
	{
		Com_DPrintf("%s %s: no such frame %d\n", __func__,
				currentmodel->name, e->frame);
		e->frame = 0;
	}

	if ((e->oldframe >= paliashdr->num_frames) || (e->oldframe < 0))
	{
		Com_DPrintf("%s %s: no such oldframe %d\n", __func__,
				currentmodel->name, e->oldframe);
		e->oldframe = 0;
	}

	/* Use the exact bounds computed at load time (Mod_LoadAliasModel) instead
	   of the frame scale*255 byte-range heuristic, which overestimates any
	   axis that does not fill the full 0-255 range (e.g. the flat blob shadow
	   quad produced a 255-unit tall bbox). */
	VectorCopy(currentmodel->mins, mins);
	VectorCopy(currentmodel->maxs, maxs);


	/* compute a full bounding box */
	for (i = 0; i < 8; i++)
	{
		vec3_t tmp;

		if (i & 1)
		{
			tmp[0] = mins[0];
		}
		else
		{
			tmp[0] = maxs[0];
		}

		if (i & 2)
		{
			tmp[1] = mins[1];
		}
		else
		{
			tmp[1] = maxs[1];
		}

		if (i & 4)
		{
			tmp[2] = mins[2];
		}
		else
		{
			tmp[2] = maxs[2];
		}

		VectorCopy(tmp, bbox[i]);
	}

	/* rotate the bounding box */
	VectorCopy(e->angles, angles);
	angles[YAW] = -angles[YAW];
	AngleVectors(angles, vectors[0], vectors[1], vectors[2]);

	for (i = 0; i < 8; i++)
	{
		vec3_t tmp;

		VectorCopy(bbox[i], tmp);

		bbox[i][0] = DotProduct(vectors[0], tmp);
		bbox[i][1] = -DotProduct(vectors[1], tmp);
		bbox[i][2] = DotProduct(vectors[2], tmp);

		VectorAdd(e->origin, bbox[i], bbox[i]);
	}

	int p, f, aggregatemask = ~0;

	for (p = 0; p < 8; p++)
	{
		int mask = 0;

		for (f = 0; f < 4; f++)
		{
			float dp = DotProduct(frustum[f].normal, bbox[p]);

			if ((dp - frustum[f].dist) < 0)
			{
				mask |= (1 << f);
			}
		}

		aggregatemask &= mask;
	}

	if (aggregatemask)
	{
		return true;
	}

	return false;
}

void
R_DrawAliasModel(entity_t *currententity, const model_t *currentmodel)
{
	int i;
	dmdl_t *paliashdr;
	float an;
	vec3_t bbox[8];
	image_t *skin;

	if (!(currententity->flags & RF_WEAPONMODEL))
	{
		if (R_CullAliasModel(currentmodel, bbox, currententity))
		{
			return;
		}
	}

	if (currententity->flags & RF_WEAPONMODEL)
	{
		if (gl_lefthand->value == 2)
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

	if (currententity->flags & RF_MINLIGHT && r_weaponlight->value)
	{
		for (i = 0; i < 3; i++)
		{
			if (shadelight[i] > 0.1)
			{
				break;
			}
		}

		if (i == 3)
		{
			shadelight[0] = 0.1;
			shadelight[1] = 0.1;
			shadelight[2] = 0.1;
		}
	}

	if (currententity->flags & RF_GLOW && r_item_lightpulse->value)
	{
		/* bonus items will pulse with time */
		float scale;
		float min;

		scale = 0.1 * sin(r_newrefdef.time * 7);

		for (i = 0; i < 3; i++)
		{
			min = shadelight[i] * 0.8;
			shadelight[i] += scale;

			if (shadelight[i] < min)
			{
				shadelight[i] = min;
			}
		}
	}


    // Apply gl_overbrightbits to the mesh. If we don't do this they will appear slightly dimmer relative to walls.
    if (gl_overbrightbits->value)
    {
        for (i = 0; i < 3; ++i)
        {
            shadelight[i] *= gl_overbrightbits->value;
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
				(SHADEDOT_QUANT / 360.0))) & (SHADEDOT_QUANT - 1)];

	an = currententity->angles[1] / 180 * M_PI;
	shadevector[0] = cos(-an);
	shadevector[1] = sin(-an);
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
		if (currententity->skinnum >= MAX_MD2SKINS)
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
		Com_DPrintf("%s %s: no such frame %d\n", __func__,
				currentmodel->name, currententity->frame);
		currententity->frame = 0;
		currententity->oldframe = 0;
	}

	if ((currententity->oldframe >= paliashdr->num_frames) ||
		(currententity->oldframe < 0))
	{
		Com_DPrintf("%s %s: no such oldframe %d\n", __func__,
				currentmodel->name, currententity->oldframe);
		currententity->frame = 0;
		currententity->oldframe = 0;
	}

	if (!r_lerpmodels->value)
	{
		currententity->backlerp = 0;
	}

	R_UpdateGLBuffer(buf_alias, skin->texnum, 0, currententity->flags, 1);
	R_DrawAliasFrameLerp(currententity, paliashdr, currententity->backlerp);
	R_ApplyGLBuffer();

	// Dreamcast: Reset Texture Matrix if it was modified
	if (skin->scale_u != 1.0f || skin->scale_v != 1.0f)
	{
		glMatrixMode(GL_TEXTURE);
		glLoadIdentity();
		glMatrixMode(GL_MODELVIEW);
	}

	if (gl_glow->value && !(currententity->flags & RF_TRANSLUCENT))
	{
		/* Additive glow overlay: redraw the mesh with the matching *_glow skin.
		   Drawn as a single texture (no per-vertex lighting color array, no
		   lightmap) so the glow is independent of the scene lighting. For the
		   view weapon we replicate the RF_WEAPONMODEL projection hack and the
		   RF_DEPTHHACK range manually so the unlit glow stays aligned with the
		   weapon and depth-tests against it. Only the bright pixels are summed. */
		image_t *glow_skin = NULL;

		if (!currententity->skin)
		{
			if (currententity->skinnum < MAX_MD2SKINS)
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
				glDepthRange(gldepthmin, gldepthmin + 0.3 * (gldepthmax - gldepthmin));
			}

			if (is_weapon)
			{
				glMatrixMode(GL_PROJECTION);
				glPushMatrix();
				glLoadIdentity();
				if (gl_lefthand->value == 1.0f)
				{
					glScalef(-1, 1, 1);
				}
				R_SetPerspective((r_gunfov->value < 0) ? r_newrefdef.fov_y : r_gunfov->value);
				glMatrixMode(GL_MODELVIEW);
				if (gl_lefthand->value == 1.0f)
				{
					glCullFace(GL_BACK);
				}
			}

			R_UpdateGLBuffer(buf_singletex, glow_skin->texnum, 0, currententity->flags, 1);
			R_DrawAliasFrameLerp(currententity, paliashdr, currententity->backlerp);
			R_ApplyGLBuffer();

			if (is_weapon)
			{
				glMatrixMode(GL_PROJECTION);
				glPopMatrix();
				glMatrixMode(GL_MODELVIEW);
				if (gl_lefthand->value == 1.0f)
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

	if (gl_shadows->value == 1.0f && !(currententity->flags & (RF_TRANSLUCENT | RF_WEAPONMODEL | RF_NOSHADOW)))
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

	glColor4f(1, 1, 1, 1);
}

