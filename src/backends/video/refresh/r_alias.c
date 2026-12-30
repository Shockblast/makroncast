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

/*
 * Makroncast - r_alias.c
 *
 * Shared alias-model helpers (renderer-agnostic half of MD2 drawing):
 * the vertex normal/dot tables, the frame-lerp fill (R_LerpVerts), and
 * alias bounding-box culling. Both the GL1 renderer (gl_mesh.c
 * R_DrawAliasFrameLerp) and the PVR renderer (pvr_alias.c) consume these
 * so there is one copy to maintain.
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#ifdef WITH_MCMD2
#include "../../../common/header/mcmd.h"
#endif

#define NUMVERTEXNORMALS 162
#define SHADEDOT_QUANT 16

float r_avertexnormals[NUMVERTEXNORMALS][3] = {
#include "constants/anorms.h"
};

/* precalculated dot products for quantized angles */
float r_avertexnormal_dots[SHADEDOT_QUANT][256] = {
#include "constants/anormtab.h"
};

float shadelight[3];
float *shadedots = r_avertexnormal_dots[0];
vec3_t shadevector;

/*
 * Validate an alias model header before drawing. The hunk island that backs
 * model extradata is cleared/reused on map change; a cached model_t can hold
 * garbage extradata. Returns false (caller skips + logs) on corruption.
 */
qboolean
Mod_AliasHeaderValid(const dmdl_t *paliashdr)
{
	if (!paliashdr)
		return false;

	/* Classic MD2, or resident MCMD (classic-compatible header). */
#ifdef WITH_MCMD2
	if (paliashdr->ident != IDALIASHEADER && paliashdr->ident != MCMD_MAGIC)
#else
	if (paliashdr->ident != IDALIASHEADER)
#endif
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

void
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

/*
 * Lerp between two frames and origins into a flat float[4] stream
 * (xyz in lerp[0..2], slot 3 reserved for a per-vertex normal when a
 * power-suit shell inflates the verts).
 */
void
R_LerpVerts(entity_t *currententity, int nverts, dtrivertx_t *v,
	    dtrivertx_t *ov, dtrivertx_t *verts, float *lerp,
	    float move[3], float frontv[3], float backv[3])
{
	int i;
	int lni;
	float *normal;

	/* Single-frame fast path: frame == oldframe (static items, paused
	 * poses) decodes to translate + v*scale with half the loads/mults.
	 * v and ov then point at the same frame verts (PVR remaps MCMD
	 * slots 0/1 apart, so this only triggers for classic MD2 -- the
	 * generic path below stays bit-identical for everything else).
	 * NOTE: frontv/backv are frontlerp/backlerp-weighted, so the scale
	 * is their SUM (frontlerp+backlerp == 1), not frontv alone. */
	if (v == ov)
	{
		float sc0, sc1, sc2;

		sc0 = frontv[0] + backv[0];
		sc1 = frontv[1] + backv[1];
		sc2 = frontv[2] + backv[2];

		if (currententity->flags &
			(RF_SHELL_RED | RF_SHELL_GREEN |
			 RF_SHELL_BLUE | RF_SHELL_DOUBLE |
			 RF_SHELL_HALF_DAM))
		{
			for (i = 0; i < nverts; i++, v++, lerp += 4)
			{
				lni = verts[i].lightnormalindex;
				if (lni >= NUMVERTEXNORMALS)
					lni = 0;
				normal = r_avertexnormals[lni];

				lerp[0] = move[0] + v->v[0] * sc0 +
						normal[0] * POWERSUIT_SCALE;
				lerp[1] = move[1] + v->v[1] * sc1 +
						normal[1] * POWERSUIT_SCALE;
				lerp[2] = move[2] + v->v[2] * sc2 +
						normal[2] * POWERSUIT_SCALE;
			}
		}
		else
		{
			for (i = 0; i < nverts; i++, v++, lerp += 4)
			{
				lerp[0] = move[0] + v->v[0] * sc0;
				lerp[1] = move[1] + v->v[1] * sc1;
				lerp[2] = move[2] + v->v[2] * sc2;
			}
		}

		return;
	}

	if (currententity->flags &
		(RF_SHELL_RED | RF_SHELL_GREEN |
		 RF_SHELL_BLUE | RF_SHELL_DOUBLE |
		 RF_SHELL_HALF_DAM))
	{
		for (i = 0; i < nverts; i++, v++, ov++, lerp += 4)
		{
			lni = verts[i].lightnormalindex;
			if (lni >= NUMVERTEXNORMALS)
				lni = 0;
			normal = r_avertexnormals[lni];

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
 * Frustum-cull an alias model against its entity bbox. Also validates the
 * frame/oldframe indices. Returns true to cull. `bbox` may be NULL when the
 * caller does not need the world-space corners (skips the box transform on
 * the early-out paths); gl_showbbox passes the array to draw it.
 *
 * The model bounds (exact for MD2, grid supersets for MCMD) are first tested
 * as a bounding sphere around the entity origin, which settles almost every
 * entity without AngleVectors (3 sin/cos pairs) or the 8 corner rotations.
 * The radius is padded by POWERSUIT_SCALE for shell vertex inflation.
 */
qboolean
R_CullAliasModel(const model_t *currentmodel, vec3_t bbox[8], entity_t *e)
{
	int i;
	vec3_t mins, maxs;
	vec3_t wmins, wmaxs;
	vec3_t vectors[3];
	vec3_t angles;
	vec3_t tmp, v;
	dmdl_t *paliashdr;
	qboolean need_bbox;
	qboolean cull;
	qboolean inside;
	float radius;
	float r2;
	float ex;
	float d;
	static int warn_count;

	paliashdr = (dmdl_t *)currentmodel->extradata;

	if (!Mod_AliasHeaderValid(paliashdr))
	{
		Mod_LogCorruptAlias(currentmodel->name, paliashdr);
		return true; /* cull the corrupt model */
	}

	/* The clamps below must run every time (a bad index would read past
	   the frame array), but the log must not: one bad entity spams every
	   frame and freezes the game under developer 1. Same policy as
	   Mod_LogCorruptAlias: sample the first few, then stay silent. */
	if ((e->frame >= paliashdr->num_frames) || (e->frame < 0))
	{
		if (warn_count < 8)
		{
			Com_DPrintf("%s %s: no such frame %d\n", __func__,
					currentmodel->name, e->frame);
			if (++warn_count == 8)
			{
				Com_DPrintf("%s: further bad frame/oldframe "
					"warnings suppressed\n", __func__);
			}
		}

		e->frame = 0;
	}

	if ((e->oldframe >= paliashdr->num_frames) || (e->oldframe < 0))
	{
		if (warn_count < 8)
		{
			Com_DPrintf("%s %s: no such oldframe %d\n", __func__,
					currentmodel->name, e->oldframe);
			if (++warn_count == 8)
			{
				Com_DPrintf("%s: further bad frame/oldframe "
					"warnings suppressed\n", __func__);
			}
		}

		e->oldframe = 0;
	}

	/* Use the exact bounds computed at load time instead of the frame
	 * scale*255 byte-range heuristic (which overestimates flat axes). */
	VectorCopy(currentmodel->mins, mins);
	VectorCopy(currentmodel->maxs, maxs);

	need_bbox = (bbox != NULL);
	cull = (r_cull && r_cull->value != 0);

	/* r_cull 0 with no bbox requested (PVR): nothing left to do. */
	if (!need_bbox && !cull)
		return false;

	inside = false;
	if (cull)
	{
		/* Bounding sphere around the entity origin: it contains the
		 * rotated model box for every angle (rotation + Y reflection
		 * preserves length). model->mins/maxs bound all frames. */
		r2 = 0.0f;
		for (i = 0; i < 3; i++)
		{
			ex = fabsf(mins[i]) > fabsf(maxs[i])
				? fabsf(mins[i]) : fabsf(maxs[i]);
			r2 += ex * ex;
		}

		/* Shell vertices inflate along their unit normal by
		 * POWERSUIT_SCALE after the lerp, outside these bounds. */
		radius = sqrtf(r2) + POWERSUIT_SCALE;

		inside = true;
		for (i = 0; i < 4; i++)
		{
			d = DotProduct(e->origin, frustum[i].normal) -
				frustum[i].dist;

			if (d < -radius)
				return true; /* sphere wholly behind this plane */
			if (d < radius)
				inside = false;
		}

		if (inside && !need_bbox)
			return false; /* sphere wholly inside all four planes */
	}

	/* Rotate the 8 corners into world space, accumulating the world AABB
	 * (and filling bbox when the caller asked for it) in the same pass. */
	VectorCopy(e->angles, angles);
	angles[YAW] = -angles[YAW];
	AngleVectors(angles, vectors[0], vectors[1], vectors[2]);

	for (i = 0; i < 8; i++)
	{
		if (i & 1) tmp[0] = mins[0];
		else       tmp[0] = maxs[0];
		if (i & 2) tmp[1] = mins[1];
		else       tmp[1] = maxs[1];
		if (i & 4) tmp[2] = mins[2];
		else       tmp[2] = maxs[2];

		v[0] = DotProduct(vectors[0], tmp) + e->origin[0];
		v[1] = -DotProduct(vectors[1], tmp) + e->origin[1];
		v[2] = DotProduct(vectors[2], tmp) + e->origin[2];

		if (need_bbox)
			VectorCopy(v, bbox[i]);

		if (i == 0)
		{
			VectorCopy(v, wmins);
			VectorCopy(v, wmaxs);
		}
		else
		{
			if (v[0] < wmins[0]) wmins[0] = v[0];
			if (v[1] < wmins[1]) wmins[1] = v[1];
			if (v[2] < wmins[2]) wmins[2] = v[2];
			if (v[0] > wmaxs[0]) wmaxs[0] = v[0];
			if (v[1] > wmaxs[1]) wmaxs[1] = v[1];
			if (v[2] > wmaxs[2]) wmaxs[2] = v[2];
		}
	}

	/* inside was already settled above (and bbox was still filled for
	 * gl_showbbox); only straddling spheres need the corner AABB test. */
	if (cull && !inside && R_CullBox(wmins, wmaxs, frustum))
		return true;

	return false;
}