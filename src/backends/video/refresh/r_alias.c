/*
 * Makroncast - r_alias.c
 *
 * Shared alias-model helpers (renderer-agnostic half of MD2 drawing).
 * Extracted from gl_mesh.c (Fase 1): the vertex normal/dot tables, the
 * frame-lerp fill (R_LerpVerts), and alias bounding-box culling. Both the
 * GL1 renderer (gl_mesh.c R_DrawAliasFrameLerp) and the PVR renderer
 * (pvr_alias.c) consume these -- ONE copy, no fork-drift.
 */

#include "r_shared.h"
#include "../../../common/header/files.h"
#include "../../../common/header/mcmd.h"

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

	/* Classic MD2 or phase-2 resident MCMD (classic-compatible header). */
	if (paliashdr->ident != IDALIASHEADER && paliashdr->ident != MCMD_MAGIC)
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
				float *normal = r_avertexnormals[verts[i].lightnormalindex];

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
 * Frustum-cull an alias model against its entity bbox. Also validates the
 * frame/oldframe indices. Returns true to cull.
 */
qboolean
R_CullAliasModel(const model_t *currentmodel, vec3_t bbox[8], entity_t *e)
{
	int i;
	vec3_t mins, maxs;
	dmdl_t *paliashdr;
	vec3_t vectors[3];
	vec3_t angles;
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

	/* compute a full bounding box */
	for (i = 0; i < 8; i++)
	{
		vec3_t tmp;

		if (i & 1) tmp[0] = mins[0];
		else       tmp[0] = maxs[0];
		if (i & 2) tmp[1] = mins[1];
		else       tmp[1] = maxs[1];
		if (i & 4) tmp[2] = mins[2];
		else       tmp[2] = maxs[2];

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

	{
		int p, f;
		vec3_t v;
		int i2;

		/* compute a full bounding box */
		VectorCopy(bbox[0], mins);
		VectorCopy(bbox[0], maxs);

		for (i2 = 1; i2 < 8; i2++)
		{
			VectorCopy(bbox[i2], v);
			for (p = 0; p < 3; p++)
			{
				if (v[p] < mins[p]) mins[p] = v[p];
				if (v[p] > maxs[p]) maxs[p] = v[p];
			}
		}

		f = r_cull->value && R_CullBox(mins, maxs, frustum);

		return f;
	}
}