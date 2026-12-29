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
 * The models file format
 *
 * =======================================================================
 */

#include "../refresh/r_shared.h"
#include "../../../common/header/memory.h"
#include "../../../common/header/mcbsp.h"
#include "../../../backends/filesystem/header/filesystem.h"
#ifdef WITH_MCMD2
#include "mcmd2.h"
#endif
#include "model_validate.h"

#include <string.h>

/*
=================
Mod_LoadAliasModel/Mod_LoadMD2
=================
*/

void *
Mod_LoadMD2(const char *mod_name, void *buffer, int modfilelen,
	vec3_t mins, vec3_t maxs, struct image_s **skins, findimage_t find_image,
	modtype_t *type)
{
	dmdl_t *pinmodel, *pheader;
	dtriangle_t *pintri, *pouttri;
	dstvert_t *pinst, *poutst;
	int *pincmd, *poutcmd;
	daliasframe_t *clampframe;
	void *extradata;
	int version;
	int ofs_end;
	int lni_bad;
	int i, j;

	if (modfilelen < (int)sizeof(dmdl_t))
	{
		Com_Printf("%s: model %s: file too small (%d bytes)\n",
			__func__, mod_name, modfilelen);
		return NULL;
	}

	pinmodel = (dmdl_t *)buffer;

	version = LittleLong(pinmodel->version);
	if (version != ALIAS_VERSION)
	{
		Com_Printf("%s: %s has wrong version number (%i should be %i)",
			__func__, mod_name, version, ALIAS_VERSION);
		return NULL;
	}

	ofs_end = LittleLong(pinmodel->ofs_end);
	if (ofs_end < 0 || ofs_end > modfilelen)
	{
		Com_Printf("%s: model %s file size(%d) too small, should be %d",
			__func__, mod_name, modfilelen, ofs_end);
		return NULL;
	}

	if (!Alias_MD2ValidateFile((const byte *)buffer, modfilelen))
	{
		Com_Printf("%s: model %s: invalid MD2 layout or glcmd stream\n",
			__func__, mod_name);
		return NULL;
	}

	/* Parse IN-PLACE into the hunk-resident file buffer (no duplicate copy):
	   the MD2 frames are stored with float scale/translate (framesize ==
	   daliasframe_t layout, see files.h) and every conversion below is a
	   same-size endian swap, so writing back into `buffer` is safe and
	   keeps all ofs_* offsets valid. This halves the hunk footprint of
	   every MD2 model (previously the raw file AND the parsed copy were
	   both resident). Hunk_Begin is kept as a snapshot marker so
	   Hunk_End() in Mod_ForName returns a clean 0 (Mod_ForName then sets
	   mod->extradatasize = modfilelen). */
	Hunk_Begin(modfilelen);
	extradata = (void *)buffer;
	pheader = (dmdl_t *)extradata;

	for (i = 0; i < (int)(sizeof(dmdl_t) / sizeof(int)); i++)
		((int *)pheader)[i] = LittleLong(((int *)buffer)[i]);

	if (pheader->skinheight > MAX_LBM_HEIGHT)
	{
		Com_Printf("%s: model %s has a skin taller than %d",
			__func__, mod_name, MAX_LBM_HEIGHT);
		return NULL;
	}

	if (pheader->num_xyz <= 0)
	{
		Com_Printf("%s: model %s has no vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_xyz > MAX_VERTS)
	{
		Com_Printf("%s: model %s has too many vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_st <= 0)
	{
		Com_Printf("%s: model %s has no st vertices", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_tris <= 0)
	{
		Com_Printf("%s: model %s has no triangles", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_frames <= 0)
	{
		Com_Printf("%s: model %s has no frames", __func__, mod_name);
		return NULL;
	}

	if (pheader->num_skins > MAX_MD2SKINS)
	{
		Com_Printf("%s has too many skins (%i > %i), extra sprites will be ignored\n",
			mod_name, pheader->num_skins, MAX_MD2SKINS);
		pheader->num_skins = MAX_MD2SKINS;
	}

	pinst = (dstvert_t *)((byte *)pinmodel + pheader->ofs_st);
	poutst = (dstvert_t *)((byte *)pheader + pheader->ofs_st);

	for (i = 0; i < pheader->num_st; i++)
	{
		poutst[i].s = LittleShort(pinst[i].s);
		poutst[i].t = LittleShort(pinst[i].t);
	}

	pintri = (dtriangle_t *)((byte *)pinmodel + pheader->ofs_tris);
	pouttri = (dtriangle_t *)((byte *)pheader + pheader->ofs_tris);

	for (i = 0; i < pheader->num_tris; i++)
	{
		for (j = 0; j < 3; j++)
		{
			pouttri[i].index_xyz[j] = LittleShort(pintri[i].index_xyz[j]);
			pouttri[i].index_st[j] = LittleShort(pintri[i].index_st[j]);
		}
	}

	for (i = 0; i < pheader->num_frames; i++)
	{
		daliasframe_t *pinframe, *poutframe;

		pinframe = (daliasframe_t *)((byte *)pinmodel
			+ pheader->ofs_frames + i * pheader->framesize);
		poutframe = (daliasframe_t *)((byte *)pheader
			+ pheader->ofs_frames + i * pheader->framesize);

		CPU_Memcpy32(poutframe->name, pinframe->name, sizeof(poutframe->name));
		for (j = 0; j < 3; j++)
		{
			poutframe->scale[j] = LittleFloat(pinframe->scale[j]);
			poutframe->translate[j] = LittleFloat(pinframe->translate[j]);
		}
		CPU_Memcpy32(poutframe->verts, pinframe->verts,
			pheader->num_xyz * sizeof(dtrivertx_t));
	}

	/* Clamp out-of-range normal indices once at load; corrupt MD2s
	 * otherwise read past r_avertexnormals[162] in the shell path.
	 * MCMD2 frames stay lazy; the draw shell path clamps those. */
	lni_bad = 0;
	for (i = 0; i < pheader->num_frames; i++)
	{
		clampframe = (daliasframe_t *)((byte *)pheader + pheader->ofs_frames
			+ i * pheader->framesize);
		for (j = 0; j < pheader->num_xyz; j++)
		{
			if (clampframe->verts[j].lightnormalindex >= NUMVERTEXNORMALS)
			{
				clampframe->verts[j].lightnormalindex = 0;
				lni_bad++;
			}
		}
	}
	if (lni_bad)
	{
		Com_Printf("%s: model %s: clamped %d lightnormalindex >= %d to 0\n",
			__func__, mod_name, lni_bad, NUMVERTEXNORMALS);
	}

	pincmd = (int *)((byte *)pinmodel + pheader->ofs_glcmds);
	poutcmd = (int *)((byte *)pheader + pheader->ofs_glcmds);
	for (i = 0; i < pheader->num_glcmds; i++)
	{
		poutcmd[i] = LittleLong(pincmd[i]);
	}

	/* Fan -> strip rewrite (r_fanstrip; same triangles, ~1/3 fewer TA
	   verts per fan). Converted bytes live past the in-place buffer and
	   are NOT covered by mod->extradatasize (set to modfilelen below);
	   the gap is a few KB per model, freed with the map hunk. */
	Mod_ConvertFanStrips(pheader, (const byte *)buffer, (const byte *)buffer + modfilelen, mod_name);

	/* Re-resolve: the rewrite repoints ofs_glcmds/num_glcmds at the new
	   stream (the converted one always ends in 0 by construction; the
	   legacy one is checked as before). */
	poutcmd = (int *)((byte *)pheader + pheader->ofs_glcmds);
	if (pheader->num_glcmds > 0 && poutcmd[pheader->num_glcmds - 1] != 0)
	{
		Com_Printf("%s: Entity %s has possible last element issues with %d verts.\n",
			__func__, mod_name, poutcmd[pheader->num_glcmds - 1]);
	}

	CPU_Memcpy32((char *)pheader + pheader->ofs_skins, (char *)pinmodel + pheader->ofs_skins,
		pheader->num_skins * MAX_SKINNAME);
	for (i = 0; i < pheader->num_skins; i++)
	{
		skins[i] = find_image((char *)pheader + pheader->ofs_skins + i * MAX_SKINNAME,
			it_skin);
	}

	*type = mod_alias;

	/* Compute exact axis-aligned bounds from the actual frame vertices.
	   The frame scale*255 byte-range heuristic overestimates any axis that
	   does not fill the full 0-255 range (e.g. the flat blob shadow quad has
	   scale[2]=1.0 but all z vertices are 0, yielding a 255-unit tall bbox).
	   Use the real min/max over all frames and vertices instead. */

	daliasframe_t *pf;
	int f, vi, a;

	for (a = 0; a < 3; a++)
	{
		mins[a] = 1e30f;
		maxs[a] = -1e30f;
	}

	for (f = 0; f < pheader->num_frames; f++)
	{
		pf = (daliasframe_t *)((byte *)pheader + pheader->ofs_frames +
			f * pheader->framesize);
		for (vi = 0; vi < pheader->num_xyz; vi++)
		{
			for (a = 0; a < 3; a++)
			{
				float v = pf->translate[a] +
					pf->verts[vi].v[a] * pf->scale[a];
				if (v < mins[a])
					mins[a] = v;
				if (v > maxs[a])
					maxs[a] = v;
			}
		}
	}

	return extradata;
}

#ifdef WITH_MCMD2
/*
=================
Resident MCMD model.

Extradata starts with a classic-compatible dmdl_t (ident MCMD_MAGIC) so
header readers (validator, cull, reload, stats) keep working untouched.
Frames live in a hunk slot pool, decoded on demand by
MCMD_EnsureFrames; skins/glcmds are referenced in the hunk-resident
file, never copied. Slots 0/1 are the draw pair (fixed layout: the draw
path indexes ofs_frames + {0,1}*framesize); slots 2.. are an LRU cache
so entities sharing a model at different phases don't re-integrate from
the run head on every draw. Sequential playback moves an entity's anchor
forward in place (the slot holding its oldframe is overwritten with the
new frame) instead of evicting another entity's phase. Per-model hunk
cost ~= header + MCMD_POOL_SLOTS slots; the file itself dominates.
=================
*/
#if ENABLE_METRICS
/* Debug-only per-model MCMD decode accounting, emitted by loadreport as
 * MLOAD-MCMD lines next to the existing global MCMD_* counters. */
#define MCMD_DBG_MAX 160

typedef struct
{
	char name[MAX_QPATH];
	unsigned cold;
	unsigned resume;
	unsigned poolhit;
	unsigned hit;
	unsigned evict;
	unsigned steps;
	unsigned step_events;
} mcmd_dbg_stat_t;

static mcmd_dbg_stat_t mcmd_dbg_stats[MCMD_DBG_MAX];
static int mcmd_dbg_count;

static mcmd_dbg_stat_t *
mcmd_dbg_register(const char *name)
{
	int i;
	mcmd_dbg_stat_t *st;

	if (!name || !name[0])
	{
		return NULL;
	}

	for (i = 0; i < mcmd_dbg_count; i++)
	{
		if (!strcmp(mcmd_dbg_stats[i].name, name))
		{
			return &mcmd_dbg_stats[i];
		}
	}

	if (mcmd_dbg_count >= MCMD_DBG_MAX)
	{
		return NULL;
	}

	st = &mcmd_dbg_stats[mcmd_dbg_count++];
	Mem_Zero(st, sizeof(*st));
	Q_strlcpy(st->name, name, sizeof(st->name));
	return st;
}

void
MCMD_DebugReset(void)
{
	int i;

	/* Clear only the per-map counters, keeping the registered names and
	 * count stable: persistent model pools loaded before the first map keep
	 * raw mcmd_dbg_stat_t pointers in their mcmdmodel_t, and map models
	 * reuse their existing entry when reloaded on a later map. */
	for (i = 0; i < mcmd_dbg_count; i++)
	{
		mcmd_dbg_stat_t *st = &mcmd_dbg_stats[i];

		st->cold = 0;
		st->resume = 0;
		st->poolhit = 0;
		st->hit = 0;
		st->evict = 0;
		st->steps = 0;
		st->step_events = 0;
	}
}

void
MCMD_DebugEmit(void (*emit)(const char *))
{
	int i;
	char line[256];

	if (!emit)
	{
		return;
	}

	for (i = 0; i < mcmd_dbg_count; i++)
	{
		mcmd_dbg_stat_t *st = &mcmd_dbg_stats[i];

		if (!(st->hit | st->poolhit | st->cold | st->resume |
			st->evict | st->steps | st->step_events))
		{
			continue;
		}

		Com_sprintf(line, sizeof(line),
			"MLOAD-MCMD model=%s cold=%u resume=%u poolhit=%u hit=%u "
			"evict=%u steps=%u events=%u\n",
			st->name, st->cold, st->resume, st->poolhit, st->hit,
			st->evict, st->steps, st->step_events);
		emit(line);
	}
}

#define MCMD_DBG_INC(mm, field, value) \
	do { if ((mm)->dbg) (mm)->dbg->field += (unsigned)(value); } while (0)
#define MCMD_DBG_STEPS(mm, before) \
	do { \
		if ((mm)->dbg) { \
			(mm)->dbg->steps += \
				(mm)->mcmd.steps_decoded - (before); \
			(mm)->dbg->step_events++; \
		} \
	} while (0)
#else
#define MCMD_DBG_INC(mm, field, value) ((void)0)
#define MCMD_DBG_STEPS(mm, before) ((void)0)
#endif

typedef struct
{
	dmdl_t hdr;		/* must be first: cast-compatible */
	int slot_frame[MCMD_POOL_SLOTS];	/* decoded frame per slot (-1 = empty) */
	unsigned slot_age[MCMD_POOL_SLOTS];	/* LRU stamp per slot */
	unsigned pool_tick;			/* LRU clock */
	mcmd_t mcmd;		/* tables point into the hunk file */
#if ENABLE_METRICS
	mcmd_dbg_stat_t *dbg;
#endif
	/* byte slots[MCMD_POOL_SLOTS][40 + num_xyz*4] follow */
} mcmdmodel_t;

#define MCMD_SLOT_HDR	40

/* Single chain-integration scratch (decodes are sequential). Allocated
   lazily on the first resident MCMD model and sized to the largest
   num_xyz loaded so far (grows on demand up to MCMD_MAX_VERTS): a pure-MD2
   build reserves no bytes for it, and stock MCMD models need ~4 KB instead
   of the old fixed 8 KB StaticPool block. */
static mem_buffer_t mcmd_chain_buf;
static byte *mcmd_chain;
static int mcmd_chain_verts;

uint8_t *
MCMD_ScratchGet(int nverts)
{
	size_t bytes, max_bytes;

	if (nverts < 1)
		nverts = 1;
	if (nverts > MCMD_MAX_VERTS)
		nverts = MCMD_MAX_VERTS;

	if (mcmd_chain && mcmd_chain_verts >= nverts)
		return mcmd_chain;

	bytes = (size_t)nverts * 4;
	max_bytes = (size_t)MCMD_MAX_VERTS * 4;

	if (!mcmd_chain_buf)
	{
		mcmd_chain_buf = Mem_BufferCreateDynamic("mcmd_chain", bytes,
			max_bytes, TAG_MODEL);
		if (!mcmd_chain_buf)
		{
			/* Fallback: old full-size allocation, still usable. */
			mcmd_chain = (byte *)Z_TagMalloc(max_bytes, TAG_MODEL);
			if (mcmd_chain)
				mcmd_chain_verts = MCMD_MAX_VERTS;
			return mcmd_chain;
		}
	}
	else if (Mem_BufferResize(mcmd_chain_buf, bytes) != 0)
	{
		return NULL;
	}

	mcmd_chain = (byte *)Mem_BufferData(mcmd_chain_buf);
	if (!mcmd_chain)
		return NULL;

	mcmd_chain_verts = nverts;
	return mcmd_chain;
}

static byte *
mcmd_slot(mcmdmodel_t *mm, int s)
{
	return (byte *)mm + sizeof(*mm) +
		s * (MCMD_SLOT_HDR + mm->hdr.num_xyz * 4);
}

/* Exact frame cached anywhere, or -1. Search cache slots before the
   draw pair: when a frame is both in slot 1 and in the cache zone, the
   cache slot is the entity's anchor to move forward in place. */
static int
mcmd_pool_find(mcmdmodel_t *mm, int frame)
{
	int s;

	if (frame < 0)
		return -1;

	for (s = 2; s < MCMD_POOL_SLOTS; s++)
	{
		if (mm->slot_frame[s] == frame)
			return s;
	}

	for (s = 0; s < 2; s++)
	{
		if (mm->slot_frame[s] == frame)
			return s;
	}

	return -1;
}

/* First frame of the run (group) containing target, or -1 when the
   frame belongs to no run. DecodeFrom can only resume from a cached
   frame inside the same run: a cross-run hint falls back to the run
   head, so it must neither be picked nor counted as Resume. */
static int
mcmd_run_base(mcmdmodel_t *mm, int target)
{
	uint32_t g;

	if (target < 0)
		return -1;

	for (g = 0; g < mm->mcmd.num_groups; g++)
	{
		if ((uint32_t)target >= mm->mcmd.groups[g].first &&
			(uint32_t)target < mm->mcmd.groups[g].first +
			mm->mcmd.groups[g].count)
			return (int)mm->mcmd.groups[g].first;
	}

	return -1;
}

/* Largest cached frame of the same run at or below target: resume hint
   for MCMD_DecodeFrom. The destination slot is excluded: ref and out
   must not alias across integration steps. */
static int
mcmd_pool_best(mcmdmodel_t *mm, int target, int exclude, int base)
{
	int s, best, bestframe;

	best = -1;
	bestframe = -1;

	for (s = 0; s < MCMD_POOL_SLOTS; s++)
	{
		int sf;

		if (s == exclude)
			continue;

		sf = mm->slot_frame[s];

		if (sf < base || sf > target || sf <= bestframe)
			continue;

		best = s;
		bestframe = sf;
	}

	return best;
}

static void
mcmd_pool_touch(mcmdmodel_t *mm, int s)
{
	mm->pool_tick++;
	mm->slot_age[s] = mm->pool_tick;
}

/* Copy a working slot into the cache zone. When replace is a cache slot
   (>= 2), overwrite it in place: it held the previous anchor of this
   entity/animation phase, so moving forward doesn't evict another
   entity's phase. Otherwise use an empty slot first, else the LRU
   victim. Slots 0/1 are never victims: the draw path addresses them
   directly. No-op when MCMD_POOL_SLOTS == 2. */
static void
mcmd_pool_store(mcmdmodel_t *mm, int src, int replace)
{
	int s, victim, in_place;
	unsigned oldest;
	int slottize;

	in_place = 0;
	if (replace >= 2 && replace < MCMD_POOL_SLOTS)
	{
		victim = replace;
		in_place = 1;
	}
	else
	{
		victim = -1;
		oldest = 0;

		for (s = 2; s < MCMD_POOL_SLOTS; s++)
		{
			if (mm->slot_frame[s] < 0)
			{
				victim = s;
				break;
			}

			if (victim < 0 || mm->slot_age[s] < oldest)
			{
				victim = s;
				oldest = mm->slot_age[s];
			}
		}

		if (victim < 0)
			return;
	}

	if (in_place)
		Metrics_AccumulateCount("MCMD_Anchor", 1);
	else if (mm->slot_frame[victim] >= 0)
	{
		Metrics_AccumulateCount("MCMD_Evict", 1);
		MCMD_DBG_INC(mm, evict, 1);
	}

	slottize = MCMD_SLOT_HDR + mm->hdr.num_xyz * 4;
	CPU_Memcpy32(mcmd_slot(mm, victim), mcmd_slot(mm, src), slottize);
	mm->slot_frame[victim] = mm->slot_frame[src];
	mcmd_pool_touch(mm, victim);
}

/*
=================
MCMD_EnsureFrames

Leave decoded oldframe/frame in slot 0/1 (full daliasframe layout).
Sequential playback costs one integration step per draw; pauses cost
zero; animation switches re-integrate once. Every draw is
self-sufficient: slots may be clobbered between draws freely.
=================
*/
void
MCMD_EnsureFrames(void *hdr, int oldframe, int frame)
{
	mcmdmodel_t *mm;
	byte *s0, *s1;
	float sc[3], tr[3];
	int slottize, hint, found, base_old, base_frame;
	int old_anchor, old_miss;
#if ENABLE_METRICS
	uint32_t steps_before;
#endif

	mm = (mcmdmodel_t *)hdr;
	slottize = MCMD_SLOT_HDR + mm->hdr.num_xyz * 4;
	s0 = mcmd_slot(mm, 0);
	s1 = mcmd_slot(mm, 1);

	/* Fast path: working pair intact (sequential same-entity draws,
	   paused entities, view weapon). No decode, no copies. */
	if (mm->slot_frame[1] == frame && mm->slot_frame[0] == oldframe)
	{
		Metrics_AccumulateCount("MCMD_Hit", 1);
		MCMD_DBG_INC(mm, hit, 1);
		return;
	}

#if ENABLE_METRICS
	steps_before = mm->mcmd.steps_decoded;
#endif

	old_anchor = -1;
	old_miss = 0;

	/* Ensure oldframe in slot 0 (the draw path reads the pair at
	   ofs_frames + {0,1}*framesize, so the pair layout is fixed). */
	if (mm->slot_frame[0] != oldframe)
	{
		found = mcmd_pool_find(mm, oldframe);

		if (found > 0)
		{
			/* Cached by an earlier draw: slot copy only. The frame
			   is already in the cache zone (found slot), so there
			   is no store-back: that copy would only evict another
			   phase to duplicate this one. Remember the cache slot
			   so a new frame can move this anchor forward in place. */
			CPU_Memcpy32(s0, mcmd_slot(mm, found), slottize);
			mm->slot_frame[0] = oldframe;
			mcmd_pool_touch(mm, 0);
			mcmd_pool_touch(mm, found);
			if (found >= 2)
				old_anchor = found;
			Metrics_AccumulateCount("MCMD_PoolHit", 1);
			MCMD_DBG_INC(mm, poolhit, 1);
		}
		else
		{
			/* Pool miss: integrate, resuming from the best cached
			   frame of the SAME run (DecodeFrom falls back to
			   the run head when the hint is unusable). */
			base_old = mcmd_run_base(mm, oldframe);
			hint = (base_old < 0) ? -1 :
				mcmd_pool_best(mm, oldframe, 0, base_old);
			if (hint < 0)
			{
				Metrics_AccumulateCount("MCMD_Cold", 1);
				MCMD_DBG_INC(mm, cold, 1);
			}
			else
			{
				Metrics_AccumulateCount("MCMD_Resume", 1);
				MCMD_DBG_INC(mm, resume, 1);
			}

			if (hint >= 0)
			{
				if (MCMD_DecodeFrom(&mm->mcmd, oldframe,
						mm->slot_frame[hint],
						mcmd_slot(mm, hint) + MCMD_SLOT_HDR,
						sc, tr, s0 + MCMD_SLOT_HDR) != 0)
				{
					Metrics_AccumulateCount("MCMD_Steps",
						mm->mcmd.steps_decoded - steps_before);
					MCMD_DBG_STEPS(mm, steps_before);
					return;
				}
			}
			else if (MCMD_DecodeFrom(&mm->mcmd, oldframe, -1, NULL,
					sc, tr, s0 + MCMD_SLOT_HDR) != 0)
			{
				Metrics_AccumulateCount("MCMD_Steps",
					mm->mcmd.steps_decoded - steps_before);
				MCMD_DBG_STEPS(mm, steps_before);
				return;
			}

			CPU_Memcpy32(s0, sc, 12);
			CPU_Memcpy32(s0 + 12, tr, 12);
			mm->slot_frame[0] = oldframe;
			mcmd_pool_touch(mm, 0);
			/* Defer caching oldframe: when frame also misses, only
			   the new frame is stored (replacing this entity's
			   previous anchor or an LRU slot). Storing both doubled
			   cache pressure and thrashed the 10-slot cache. */
			old_miss = 1;
		}
	}
	else
	{
		mcmd_pool_touch(mm, 0);
	}

	if (frame == oldframe)
	{
		if (old_miss)
			mcmd_pool_store(mm, 0, -1);
		CPU_Memcpy32(s1, s0, slottize);
		mm->slot_frame[1] = frame;
		mcmd_pool_touch(mm, 1);
		Metrics_AccumulateCount("MCMD_Steps",
			mm->mcmd.steps_decoded - steps_before);
		MCMD_DBG_STEPS(mm, steps_before);
		return;
	}

	/* Ensure frame in slot 1. Slot 0 (oldframe) is the natural resume
	   point; pool_best covers animation jumps. */
	if (mm->slot_frame[1] != frame)
	{
		found = mcmd_pool_find(mm, frame);

		if (found >= 0 && found != 1)
		{
			/* Slot copy only: the frame is already cached
			   (see the oldframe path above for why there is
			   no store-back). */
			CPU_Memcpy32(s1, mcmd_slot(mm, found), slottize);
			mm->slot_frame[1] = frame;
			mcmd_pool_touch(mm, 1);
			mcmd_pool_touch(mm, found);
			Metrics_AccumulateCount("MCMD_PoolHit", 1);
			MCMD_DBG_INC(mm, poolhit, 1);
		}
		else
		{
			base_frame = mcmd_run_base(mm, frame);
			hint = (base_frame < 0) ? -1 :
				mcmd_pool_best(mm, frame, 1, base_frame);
			if (hint < 0)
			{
				Metrics_AccumulateCount("MCMD_Cold", 1);
				MCMD_DBG_INC(mm, cold, 1);
			}
			else
			{
				Metrics_AccumulateCount("MCMD_Resume", 1);
				MCMD_DBG_INC(mm, resume, 1);
			}

			if (hint < 0)
			{
				if (MCMD_DecodeFrom(&mm->mcmd, frame, -1, NULL,
						sc, tr, s1 + MCMD_SLOT_HDR) != 0)
				{
					/* Graceful: freeze on oldframe rather
					   than garbage. */
					if (old_miss)
						mcmd_pool_store(mm, 0, -1);
					CPU_Memcpy32(s1, s0, slottize);
					mm->slot_frame[1] = oldframe;
					Metrics_AccumulateCount("MCMD_Steps",
						mm->mcmd.steps_decoded - steps_before);
					MCMD_DBG_STEPS(mm, steps_before);
					return;
				}
			}
			else if (MCMD_DecodeFrom(&mm->mcmd, frame,
					mm->slot_frame[hint],
					mcmd_slot(mm, hint) + MCMD_SLOT_HDR,
					sc, tr, s1 + MCMD_SLOT_HDR) != 0)
			{
				/* Graceful: freeze on oldframe rather
				   than garbage. */
				if (old_miss)
					mcmd_pool_store(mm, 0, -1);
				CPU_Memcpy32(s1, s0, slottize);
				mm->slot_frame[1] = oldframe;
				Metrics_AccumulateCount("MCMD_Steps",
					mm->mcmd.steps_decoded - steps_before);
				MCMD_DBG_STEPS(mm, steps_before);
				return;
			}

			CPU_Memcpy32(s1, sc, 12);
			CPU_Memcpy32(s1 + 12, tr, 12);
			mm->slot_frame[1] = frame;
			mcmd_pool_touch(mm, 1);
			/* Move this entity's anchor forward in place when its
			   oldframe was a cache entry; otherwise admit the new
			   frame through the LRU. */
			mcmd_pool_store(mm, 1, old_anchor);
		}
	}
	else
	{
		mcmd_pool_touch(mm, 1);
	}

	Metrics_AccumulateCount("MCMD_Steps",
		mm->mcmd.steps_decoded - steps_before);
	MCMD_DBG_STEPS(mm, steps_before);
}

/*
=================
Mod_LoadMCMD2

Parse the hunk-resident container in place (no copy, no expand). Only
the fixed header (68 B v1/v2, 72 B v3) + 2 slots stay resident besides
the file itself. Bounds come from the record grids (no vert decode);
the draw cache starts empty.
=================
*/
void *
Mod_LoadMCMD2(const char *mod_name, void *buffer, int modfilelen,
	vec3_t mins, vec3_t maxs, struct image_s **skins, findimage_t find_image,
	modtype_t *type, int *resident_out)
{
	mcmd_t m;
	mcmdmodel_t *mm;
	byte *file;
	uint32_t hdr_bytes, min_rec;
	int slottize, scaf_len, f, a, i;
	int conv;

	if (!Alias_MCMDContainerValid((const byte *)buffer, modfilelen))
	{
		Com_Printf("%s: %s: invalid MCMD layout or glcmd stream\n",
			__func__, mod_name);
		return NULL;
	}

	if (MCMD_OpenBuffer(&m, buffer, modfilelen) != 0)
	{
		Com_Printf("%s: %s: %s\n", __func__, mod_name,
			m.error ? m.error : "bad container");
		return NULL;
	}

	/* Chain scratch shared by all decodes (sequential use). Pre-size it
	 * now for early failure, but don't cache the pointer in the model:
	 * a later larger model can resize/move the buffer. */
	if (!MCMD_ScratchGet((int)m.num_xyz))
	{
		Com_Printf("%s: %s: out of memory (MCMD scratch)\n",
			__func__, mod_name);
		return NULL;
	}

	slottize = MCMD_SLOT_HDR + m.num_xyz * 4;
	scaf_len = sizeof(*mm) + MCMD_POOL_SLOTS * slottize;
	mm = Hunk_Alloc(scaf_len);
	Mem_Zero(mm, scaf_len);
	for (i = 0; i < MCMD_POOL_SLOTS; i++)
		mm->slot_frame[i] = -1;
	mm->mcmd = m;
#if ENABLE_METRICS
	mm->dbg = mcmd_dbg_register(mod_name);
#endif

	conv = 0;

	file = buffer;
	mm->hdr.ident = MCMD_MAGIC;
	mm->hdr.version = ALIAS_VERSION;
	mm->hdr.skinwidth = m.skinwidth;
	mm->hdr.skinheight = m.skinheight;
	mm->hdr.framesize = slottize;
	mm->hdr.num_skins = m.num_skins;
	mm->hdr.num_xyz = m.num_xyz;
	mm->hdr.num_st = m.num_st;
	mm->hdr.num_tris = m.num_tris;
	mm->hdr.num_glcmds = m.num_glcmds;
	mm->hdr.num_frames = m.num_frames;
	mm->hdr.ofs_skins = (int)((file + m.ofs_skins) - (byte *)mm);
	mm->hdr.ofs_st = (int)((file + m.ofs_st) - (byte *)mm);
	mm->hdr.ofs_tris = (int)((file + m.ofs_tris) - (byte *)mm);
	mm->hdr.ofs_frames = sizeof(*mm);
	mm->hdr.ofs_glcmds = (int)((file + m.ofs_glcmds) - (byte *)mm);
	mm->hdr.ofs_end = scaf_len;

	/* Fan -> strip rewrite (r_fanstrip); folded into resident_out below. */
	conv = Mod_ConvertFanStrips(&mm->hdr, file, file + modfilelen, mod_name);

	if (mm->hdr.num_skins > MAX_MD2SKINS)
	{
		Com_Printf("%s has too many skins (%i > %i), extra sprites will be ignored\n",
			mod_name, mm->hdr.num_skins, MAX_MD2SKINS);
		mm->hdr.num_skins = MAX_MD2SKINS;
	}

	for (i = 0; i < mm->hdr.num_skins; i++)
	{
		skins[i] = find_image((char *)mm + mm->hdr.ofs_skins + i * MAX_SKINNAME,
			it_skin);
	}

	/* Bounds from the record grids (no vert decode). Decoded world is
	 * tr + byte*sc with byte in [0,255], so every frame lies inside
	 * its grid by construction: v1 carries the tight MD2 grids per
	 * frame (exact except degenerate tool-quirk frames), v2 carries
	 * the group union boxes (looser but safe: a superset only culls
	 * less, never wrongly). Both platforms are little-endian, so
	 * in-file floats need no swap; memcpy keeps the possibly-unaligned
	 * record reads safe on SH-4. */
	for (a = 0; a < 3; a++)
	{
		mins[a] = 1e30f;
		maxs[a] = -1e30f;
	}

	hdr_bytes = (m.version == MCMD_VERSION_3) ? 2 : 1;
	min_rec = hdr_bytes + 24;

	if (!m.qgrid)
	{
		for (f = 0; (uint32_t)f < m.num_frames; f++)
		{
			const byte *rec;
			float gsc[3], gtr[3];

			/* Structural fail-fast (replaces the old full-decode
			 * validation): kind byte + offset inside the file.
			 * Payload overruns stay bounded by the decoder's
			 * avail-limited bit reader and freeze gracefully
			 * at draw time, same as before. */
			if (m.framedir[f] >= (uint32_t)modfilelen ||
				m.framedir[f] + min_rec > (uint32_t)modfilelen ||
				file[m.framedir[f]] > 1)
			{
				Com_Printf("%s: %s frame %d: bad record\n",
					__func__, mod_name, f);
				return NULL;
			}

			rec = file + m.framedir[f] + hdr_bytes;
			memcpy(gsc, rec, 12);
			memcpy(gtr, rec + 12, 12);
			for (a = 0; a < 3; a++)
			{
				if (gtr[a] < mins[a])
					mins[a] = gtr[a];
				if (gtr[a] + 255.0f * gsc[a] > maxs[a])
					maxs[a] = gtr[a] + 255.0f * gsc[a];
			}
		}
	}
	else
	{
		/* Q grids live in the group table (validated by OpenBuffer);
		 * still fail fast on truncated/garbage frame records. */
		for (f = 0; (uint32_t)f < m.num_frames; f++)
		{
			if (m.framedir[f] >= (uint32_t)modfilelen ||
				m.framedir[f] + hdr_bytes > (uint32_t)modfilelen ||
				file[m.framedir[f]] > 1)
			{
				Com_Printf("%s: %s frame %d: bad record\n",
					__func__, mod_name, f);
				return NULL;
			}
		}

		for (i = 0; (uint32_t)i < m.num_groups; i++)
		{
			for (a = 0; a < 3; a++)
			{
				if (m.gtrans[i * 3 + a] < mins[a])
					mins[a] = m.gtrans[i * 3 + a];
				if (m.gtrans[i * 3 + a] + 255.0f * m.gscale[i * 3 + a] > maxs[a])
					maxs[a] = m.gtrans[i * 3 + a] + 255.0f * m.gscale[i * 3 + a];
			}
		}
	}

	*type = mod_alias;
	if (resident_out)
		*resident_out = scaf_len + conv;
	return mm;
}
#endif /* WITH_MCMD2 */

/*
==============================================================================

SPRITE MODELS

==============================================================================
*/

/*
=================
Mod_LoadSP2

support for .sp2 sprites
=================
*/
void *
Mod_LoadSP2 (const char *mod_name, void *buffer, int modfilelen,
	struct image_s **skins, findimage_t find_image, modtype_t *type)
{
	dsprite_t *sprin, *sprout;
	void	*extradata;
	int i;

	if (modfilelen < 12)
	{
		Com_Printf("%s: model %s too small (%d bytes)\n", __func__,
			mod_name, modfilelen);
		return NULL;
	}
	if (LittleLong(((int *)buffer)[0]) != IDSPRITEHEADER)
	{
		Com_Printf("%s: model %s has wrong ident\n", __func__, mod_name);
		return NULL;
	}
	sprin = (dsprite_t *)buffer;
	/* In-place parse (same rationale as Mod_LoadMD2): the sprite layout is
	   identical in file and runtime, conversions are same-size, and
	   ofs_frame offsets stay valid pointing into `buffer`. */
	Hunk_Begin(modfilelen);	/* snapshot marker only - no allocation */
	extradata = (void *)buffer;
	sprout = (dsprite_t *)extradata;

	sprout->ident = LittleLong(sprin->ident);
	sprout->version = LittleLong(sprin->version);
	sprout->numframes = LittleLong(sprin->numframes);

	if (sprout->version != SPRITE_VERSION)
	{
		Com_Printf("%s has wrong version number (%i should be %i)",
				mod_name, sprout->version, SPRITE_VERSION);
		return NULL;
	}

	if (sprout->numframes <= 0)
	{
		Com_Printf("%s has no frames", mod_name);
		return NULL;
	}

	if (sprout->numframes > MAX_MD2SKINS)
	{
		Com_Printf("%s has too many frames (%i > %i), "
				"extra frames will be ignored\n",
				mod_name, sprout->numframes, MAX_MD2SKINS);
		sprout->numframes = MAX_MD2SKINS;
	}

	if ((size_t)sprout->numframes >
		((size_t)modfilelen - 12) / sizeof(dsprframe_t))
	{
		Com_Printf("%s: model %s has a truncated frame table\n",
			__func__, mod_name);
		return NULL;
	}

	/* byte swap everything */
	for (i = 0; i < sprout->numframes; i++)
	{
		sprout->frames[i].width = LittleLong(sprin->frames[i].width);
		sprout->frames[i].height = LittleLong(sprin->frames[i].height);
		sprout->frames[i].origin_x = LittleLong(sprin->frames[i].origin_x);
		sprout->frames[i].origin_y = LittleLong(sprin->frames[i].origin_y);
		CPU_Memcpy32(sprout->frames[i].name, sprin->frames[i].name, MAX_SKINNAME);
		sprout->frames[i].name[MAX_SKINNAME - 1] = '\0';

		skins[i] = find_image((char *)sprout->frames[i].name, it_sprite);
	}

	*type = mod_sprite;

	return extradata;
}

/*
=================
Mod_ReLoad

Reload images in SP2/MD2 (mark registration_sequence)
=================
*/
int
Mod_ReLoadSkins(struct image_s **skins, findimage_t find_image, void *extradata,
	modtype_t type)
{
	if (!skins || !extradata)
	{
		return 0;
	}

	if (type == mod_sprite)
	{
		dsprite_t	*sprout;
		int	i;

		sprout = (dsprite_t *)extradata;
		for (i=0; i < sprout->numframes; i++)
		{
			skins[i] = find_image(sprout->frames[i].name, it_sprite);
		}
		return sprout->numframes;
	}
	else if (type == mod_alias)
	{
		dmdl_t *pheader;
		int	i;

		pheader = (dmdl_t *)extradata;
		for (i=0; i < pheader->num_skins; i++)
		{
			skins[i] = find_image ((char *)pheader + pheader->ofs_skins + i*MAX_SKINNAME, it_skin);
		}
		return  pheader->num_frames;
	}
	/* Unknow format, no images associated with it */
	return 0;
}

/*
 * Resolves the additive glow overlays for MD2/SP2 skins. Mirrors the skin
 * name iteration of Mod_ReLoadSkins, but loads the "<name>_glow" variant.
 */
void
Mod_ResolveGlowSkins(struct image_s **glowskins, void *extradata,
	findimage_t find_image, modtype_t type)
{
	if (!glowskins || !extradata)
	{
		return;
	}

	if (type == mod_sprite)
	{
		dsprite_t *sprout = (dsprite_t *)extradata;
		for (int i = 0; i < sprout->numframes; i++)
		{
			glowskins[i] = GetGlowImage(sprout->frames[i].name, it_sprite, find_image);
		}
	}
	else if (type == mod_alias)
	{
		dmdl_t *pheader = (dmdl_t *)extradata;
		for (int i = 0; i < pheader->num_skins; i++)
		{
			glowskins[i] = GetGlowImage(
				(char *)pheader + pheader->ofs_skins + i * MAX_SKINNAME,
				it_skin, find_image);
		}
	}
}

/*
 * Second chance for skins/glows that failed during map registration.
 * Called by R_EndRegistration AFTER the previous map's textures have
 * been freed, so a transient VRAM/upload failure that left skins[i]
 * NULL (renderer then falls back to skins[0], e.g. the tank commander
 * drawing with the base tank skin) can recover once the old VRAM is
 * actually available. Bounded to once per registration sequence.
 */
void
Mod_RetryMissingSkins(struct model_s *mod, findimage_t find_image)
{
	if (!mod || !mod->extradata)
	{
		return;
	}

	if ((mod->type == mod_alias || mod->type == mod_sprite) &&
		(!mod->skins || !mod->glowskins || mod->numskins <= 0))
	{
		return;
	}

	if (mod->type == mod_alias)
	{
		dmdl_t *pheader = (dmdl_t *)mod->extradata;
		int i;

		for (i = 0; (i < pheader->num_skins) && (i < MAX_MD2SKINS); i++)
		{
			const char *name = (const char *)pheader + pheader->ofs_skins +
				i * MAX_SKINNAME;

			if (!mod->skins[i])
			{
				mod->skins[i] = find_image(name, it_skin);
				if (!mod->skins[i])
				{
					Com_Printf("WARNING: model %s: skin %d '%s' failed to load\n",
						mod->name, i, name);
				}
			}

			if (!mod->glowskins[i])
			{
				mod->glowskins[i] = GetGlowImage(name, it_skin, find_image);
			}
		}
	}
	else if (mod->type == mod_sprite)
	{
		dsprite_t *sprout = (dsprite_t *)mod->extradata;
		int i;

		for (i = 0; (i < sprout->numframes) && (i < MAX_MD2SKINS); i++)
		{
			if (!mod->skins[i])
			{
				mod->skins[i] = find_image(sprout->frames[i].name, it_sprite);
				if (!mod->skins[i])
				{
					Com_Printf("WARNING: model %s: frame %d '%s' failed to load\n",
						mod->name, i, sprout->frames[i].name);
				}
			}

			if (!mod->glowskins[i])
			{
				mod->glowskins[i] = GetGlowImage(sprout->frames[i].name,
					it_sprite, find_image);
			}
		}
	}
}

void Mod_SetParent(mnode_t *node, mnode_t *parent)
{
	node->parent = parent;
	if (node->contents != CONTENTS_NODE)
		return;
	Mod_SetParent (node->children[0], node);
	Mod_SetParent (node->children[1], node);
}

qboolean
Mod_SharedBspTreeMatches(const char *name, int numnodes, int numleafs)
{
	const char *cmname = CM_GetMapName();
	mnode_t *cnodes = NULL;
	mleaf_t *cleafs = NULL;
	int cnn = 0, cnl = 0;

	if (!name || !cmname || !cmname[0] || (Q_stricmp(cmname, name) != 0))
		return false;

	if (!CM_GetBspTree(&cnodes, &cnn, &cleafs, &cnl))
		return false;

	return (cnn == numnodes) && (cnl == numleafs);
}

/*
 * Baked glow-triangle masks (.glowmask sidecars, generated by
 * glow_coverage.py --bake). Layout, all little-endian: u32 magic 'GLMS',
 * u32 version (1), u32 nskins, nskins * u32 counts, then concatenated
 * soups of ntris * 3 verts of (f32 u, f32 v, u16 xyz, u16 pad) = 36B/tri
 * in glcmd winding order.
 *
 * Loaded hunk-resident next to the model (freed with it per map) and
 * validated against the classic dmdl_t image (both MD2 and MCMD2 expand
 * to it). Missing/stale file = NULL mask: glow keeps the legacy full
 * redraw, so unbaked content always works.
 */
#define GLOWMASK_MAGIC		(('S' << 24) + ('M' << 16) + ('L' << 8) + 'G')
#define GLOWMASK_VERSION	1

void
Mod_LoadGlowMask(model_t *mod)
{
	char sidecar[MAX_QPATH];
	char *dot;
	byte *buf;
	byte *p;
	byte *src;
	int len, i, v, nskins, ntris;
	size_t n, soupbytes, need;
	dmdl_t *hdr;
	glowmask_t *gm;

	if (!mod)
		return;
	mod->glowmask = NULL;
	mod->glowmask_size = 0;
	if (mod->type != mod_alias || !mod->extradata)
		return;

	Q_strlcpy(sidecar, mod->name, sizeof(sidecar));
	dot = strrchr(sidecar, '.');
	if (!dot)
		return;
	Com_sprintf(dot, sizeof(sidecar) - (dot - sidecar), ".glowmask");

	/* Allowlist (cook --glowlist) lists every baked .glowmask on disc:
	 * absent = no sidecar, skip the failed FS open/seek per model.
	 * Without a list (old discs) R_GlowAllowed() returns true and the
	 * legacy probe path below is kept. */
	if (!R_GlowAllowed(sidecar))
		return;

	len = FS_LoadFile(sidecar, (void **)&buf);
	if (len <= 0 || !buf)
		return;		/* unbaked: legacy full redraw */

	hdr = (dmdl_t *)mod->extradata;
	nskins = hdr->num_skins;
	if (len < 12 || memcmp(buf, "GLMS", 4) != 0 ||
	    LittleLong(((int *)buf)[1]) != GLOWMASK_VERSION ||
	    LittleLong(((int *)buf)[2]) != nskins ||
	    nskins <= 0 || nskins > MAX_MD2SKINS)
	{
		FS_FreeFile(buf);
		return;		/* stale or foreign file: ignore */
	}

	if ((size_t)len < 12 + (size_t)nskins * 4)
	{
		FS_FreeFile(buf);
		return;
	}

	p = buf + 12;
	soupbytes = 0;
	for (i = 0; i < nskins; i++)
	{
		ntris = LittleLong(((int *)p)[i]);
		if (ntris < 0 || ntris > hdr->num_tris)
		{
			FS_FreeFile(buf);
			return;
		}
		soupbytes += (size_t)ntris * GLOWMASK_TRI_SIZE;
	}
	if ((size_t)len != 12 + (size_t)nskins * 4 + soupbytes)
	{
		FS_FreeFile(buf);
		return;
	}

	p += nskins * 4;
	for (i = 0; i < nskins; i++)
	{
		ntris = LittleLong(((int *)(buf + 12))[i]);
		for (v = 0; v < ntris * 3; v++)
		{
			int xyz = p[v * 12 + 8] | (p[v * 12 + 9] << 8);
			if (xyz < 0 || xyz >= hdr->num_xyz)
			{
				FS_FreeFile(buf);
				return;
			}
		}
		p += ntris * GLOWMASK_TRI_SIZE;
	}

	need = sizeof(glowmask_t) + (size_t)nskins * (sizeof(int) + sizeof(byte *))
		+ soupbytes;
	gm = Hunk_Alloc(need);
	gm->nskins = nskins;
	gm->ntris = (int *)(gm + 1);
	gm->soup = (byte **)(gm->ntris + nskins);
	p = (byte *)(gm->soup + nskins);
	src = buf + 12 + nskins * 4;
	for (i = 0; i < nskins; i++)
	{
		ntris = LittleLong(((int *)(buf + 12))[i]);
		n = (size_t)ntris * GLOWMASK_TRI_SIZE;
		gm->ntris[i] = ntris;
		gm->soup[i] = p;
		if (n)
			memcpy(p, src, n);
		p += n;
		src += n;
	}
	FS_FreeFile(buf);
	mod->glowmask = gm;
	mod->glowmask_size = (int)need;
}

int
Mod_GlowMaskTris(const model_t *mod, int skinnum, const byte **soupOut)
{
	glowmask_t *gm;

	if (soupOut)
		*soupOut = NULL;
	if (!mod || !(gm = mod->glowmask))
		return -1;	/* unbaked: legacy full redraw */
	if (skinnum < 0 || skinnum >= gm->nskins)
		return -1;
	if (soupOut)
		*soupOut = gm->soup[skinnum];
	return gm->ntris[skinnum];
}




void Mod_NumberLeafs(mleaf_t *leafs, mnode_t *node, int *r_leaftovis, int *r_vistoleaf,
	int *numvisleafs)
{
	if (node->contents != CONTENTS_NODE)
	{
		mleaf_t *leaf;
		int leafnum;

		leaf = (mleaf_t *)node;
		leafnum = leaf - leafs;
		if (leaf->contents & CONTENTS_SOLID)
		{
			return;
		}

		r_leaftovis[leafnum] = *numvisleafs;
		r_vistoleaf[*numvisleafs] = leafnum;
		(*numvisleafs) ++;
		return;
	}

	Mod_NumberLeafs(leafs, node->children[0], r_leaftovis, r_vistoleaf,
		numvisleafs);
	Mod_NumberLeafs(leafs, node->children[1], r_leaftovis, r_vistoleaf,
		numvisleafs);
}




void Mod_LoadNodes(const char *name, cplane_t *planes, int numplanes, mleaf_t *leafs,
	int numleafs, mnode_t **nodes, int *numnodes, const byte *mod_base,
	const lump_t *l, qboolean share_tree)
{
	int	*r_leaftovis, *r_vistoleaf;
	int	i, count, numvisleafs;
	dnode_t	*in;
	mnode_t	*out;
	mnode_t	*shared_nodes = NULL;
	mleaf_t	*shared_leafs = NULL;
	int	shared_nn = 0, shared_nl = 0;

	// DC: Use dynamic memory to avoid stack overflow (MAX_MAP_LEAFS * 4 * 2 = 64KB)
	r_leaftovis = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);
	r_vistoleaf = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);

	if (!r_leaftovis || !r_vistoleaf) {
		Com_Error(ERR_DROP, "Mod_LoadNodes: Failed to allocate temp vis buffers");
	}

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
		Com_Error (ERR_DROP, "MOD_LoadNodes: funny lump size in %s",name);
	count = l->filelen / sizeof(*in);

	if (share_tree)
	{
		if (!CM_GetBspTree(&shared_nodes, &shared_nn, &shared_leafs,
				&shared_nl) || (shared_nn != count) ||
			(shared_nl != numleafs) || (shared_leafs != leafs))
		{
			Com_Error(ERR_DROP, "Mod_LoadNodes: shared BSP tree mismatch");
		}
		out = shared_nodes;
	}
	else
	{
		out = Hunk_Alloc (count*sizeof(mnode_t));
	}

	*nodes = out;
	*numnodes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->minmaxs[0] = in->mins[0];
		out->minmaxs[1] = in->mins[1];
		out->minmaxs[2] = in->mins[2];
		out->minmaxs[3] = in->maxs[0];
		out->minmaxs[4] = in->maxs[1];
		out->minmaxs[5] = in->maxs[2];

		if (in->planenum >= numplanes)
			Com_Error(ERR_DROP, "Mod_LoadNodes: bad planenum in %s", name);
		/* Shared collision nodes already point at map_planes with the same
		 * values; keep that pointer stable (classic render planes are a
		 * private copy). */
		if (!share_tree)
			out->plane = planes + in->planenum;
		out->firstsurface = in->firstface;
		out->numsurfaces = in->numfaces;
		out->contents = CONTENTS_NODE;

		for (int j=0 ; j<2 ; j++)
		{
			int v = in->children[j];
			if (v >= 0)
			{
				if (v >= count)
					Com_Error(ERR_DROP, "Mod_LoadNodes: bad child in %s", name);
				out->children[j] = *nodes + v;
			}
			else
			{
				long leaf = (long)-1 - (long)v;

				if (leaf < 0 || leaf >= numleafs)
					Com_Error(ERR_DROP, "Mod_LoadNodes: bad leaf child in %s", name);
				out->children[j] = (mnode_t *)(leafs + leaf);
			}
		}
	}

	Mod_SetParent (*nodes, NULL);	// [Makroncast Fix: Set parent pointers for R_MarkLeaves]

	numvisleafs = 0;
	Mod_NumberLeafs (leafs, *nodes, r_leaftovis, r_vistoleaf, &numvisleafs);

	Z_Free(r_leaftovis);
	Z_Free(r_vistoleaf);
}


/*
=================
Mod_LoadVisibility
=================
*/
void
Mod_LoadVisibility (dvis_t **vis, const byte *mod_base, const lump_t *l)
{
	dvis_t	*out;
	int	i;

	if (!l->filelen)
	{
		*vis = NULL;
		return;
	}
	if (l->filelen < (int)offsetof(dvis_t, bitofs))
	{
		Com_Error(ERR_DROP, "Mod_LoadVisibility: short vis lump");
	}

	out = Hunk_Alloc(l->filelen);
	*vis = out;
	CPU_Memcpy32(out, mod_base + l->fileofs, l->filelen);

	out->numclusters = LittleLong(out->numclusters);
	if (out->numclusters < 0 || out->numclusters > MAX_MAP_LEAFS ||
		(size_t)offsetof(dvis_t, bitofs) +
		(size_t)out->numclusters * sizeof(out->bitofs[0]) > (size_t)l->filelen)
	{
		*vis = NULL;
		Com_Error(ERR_DROP, "Mod_LoadVisibility: bad cluster count %d",
			out->numclusters);
	}

	for (i = 0; i < out->numclusters; i++)
	{
		out->bitofs[i][0] = LittleLong(out->bitofs[i][0]);
		out->bitofs[i][1] = LittleLong(out->bitofs[i][1]);
	}
}



void Mod_LoadVertexes(const char *name, mvertex_t **vertexes, int *numvertexes,
	const byte *mod_base, const lump_t *l, int extra)
{
	dvertex_t	*in;
	mvertex_t	*out;
	int	count;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadVertexes: funny lump size in %s", name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc((count + extra) * sizeof(*out));

	// DC: Use CPU_Memset/CPU_Memcpy32 to bypass endian loops
	Mem_Zero(out, (count + extra) * sizeof(*out));

	*vertexes = out;
	*numvertexes = count;

	// Since Dreamcast is Little Endian, we can bulk copy the vertex positions
	// dvertex_t and mvertex_t both have float position[3] as their first members.
	// [Makroncast Optimization] Use Store Queues for fast bulk transfer.
	CPU_Memcpy32(out, in, count * sizeof(dvertex_t));
}


/*
=================
Mod_LoadLighting
=================
*/
void
Mod_LoadLighting(byte **lightdata, const byte *mod_base, const lump_t *l)
{
	int	size;

	if (!l->filelen)
	{
		*lightdata = NULL;
		return;
	}

	size = l->filelen;
	*lightdata = Hunk_Alloc(size);
	CPU_Memcpy32(*lightdata, mod_base + l->fileofs, size);
}



void
Mod_LoadTexinfo(const char *name, mtexinfo_t **texinfo, int *numtexinfo,
    const byte *mod_base, const lump_t *l, findimage_t find_image,
    struct image_s *notexture, int extra, char **texnames_out)
{
	texinfo_t *in = (texinfo_t *)(mod_base + l->fileofs);
	int count = l->filelen / sizeof(*in);
	int shared_count = 0;
	const char *shared_names;
	char *names_copy = NULL;

	if (l->filelen % sizeof(*in))
		Com_Error(ERR_DROP, "%s: funny lump size in %s", __func__, name);

	mtexinfo_t *out = Hunk_Alloc((count + extra) * sizeof(*out));
	*texinfo = out;
	*numtexinfo = count;

	if (texnames_out)
	{
		shared_names = CM_GetSurfaceNames(&shared_count);

		if (shared_names && shared_count == count)
		{
			/* Collision owns the contiguous name table; borrow it
			   instead of allocating a second copy. */
			*texnames_out = (char *)shared_names;
		}
		else
		{
			names_copy = Hunk_Alloc(count * MCB_TEXNAME_SIZE);
			*texnames_out = names_copy;
		}
	}

	for (int i = 0; i < count; i++, in++, out++)
	{
		if (names_copy)
		{
			CPU_Memcpy32(names_copy + i * MCB_TEXNAME_SIZE,
				in->texture, MCB_TEXNAME_SIZE);
		}

		for (int j = 0; j < 4; j++)
		{
			out->vecs[0][j] = LittleFloat(in->vecs[0][j]);
			out->vecs[1][j] = LittleFloat(in->vecs[1][j]);
		}

		out->flags = LittleLong(in->flags);

		int next = LittleLong(in->nexttexinfo);
		if (next > 0 && next < count)
			out->next = *texinfo + next;
		else
			out->next = NULL;

		char tname[33];
		memcpy(tname, in->texture, 32);
		tname[32] = '\0';
		struct image_s *image = GetTexImage(tname, find_image);
		if (!image)
		{
			Com_Printf("%s: Couldn't load %s\n", __func__, tname);
			image = notexture;
		}

		out->image = image;
		char glowname[MAX_QPATH];
		Com_sprintf(glowname, sizeof(glowname), "textures/%s.wal", tname);
		out->glow_image = GetGlowImage(glowname, it_wall, find_image);
	}

	mtexinfo_t *base = *texinfo;

	for (int i = 0; i < count; i++)
	{
		base[i].numframes = 1;
		mtexinfo_t *step;
		for (step = base[i].next; step && step != &base[i] &&
			base[i].numframes <= count; step = step->next)
			base[i].numframes++;
	}
}


/*
=================
Mod_LoadEdges

extra is used for skybox, which adds 6 surfaces
=================
*/
void
Mod_LoadEdges(const char *name, medge_t **edges, int *numedges,
	const byte *mod_base, const lump_t *l, int extra)
{
	dedge_t *in;
	medge_t *out;
	int 	i, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc((count + extra) * sizeof(*out));

	*edges = out;
	*numedges = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->v[0] = (unsigned short)LittleShort(in->v[0]);
		out->v[1] = (unsigned short)LittleShort(in->v[1]);
	}
}



void Mod_LoadPlanes(const char *name, cplane_t **planes, int *numplanes,
	const byte *mod_base, const lump_t *l, int extra)
{
	int i;
	cplane_t	*out;
	dplane_t 	*in;
	int			count;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "Mod_LoadPlanes: funny lump size in %s", name);
	}

	count = l->filelen / sizeof(*in);
	
	/* DC: Removed the *2 waste. Only allocate what is strictly needed. */
	out = Hunk_Alloc((count + extra) * sizeof(*out));

	*planes = out;
	*numplanes = count;

	for (i = 0; i < count; i++, in++, out++)
	{
		out->normal[0] = in->normal[0];
		out->normal[1] = in->normal[1];
		out->normal[2] = in->normal[2];
		out->dist = in->dist;
		out->type = in->type;
		out->signbits = (in->normal[0] < 0) | ((in->normal[1] < 0) << 1) | ((in->normal[2] < 0) << 2);
	}
}


/*
=================
Mod_LoadSurfedges
=================
*/
void
Mod_LoadSurfedges(const char *name, int **surfedges, int *numsurfedges,
	const byte *mod_base, const lump_t *l, int extra)
{
	int		i, count;
	int		*in, *out;

	in = (void *)(mod_base + l->fileofs);

	if (l->filelen % sizeof(*in))
	{
		Com_Error(ERR_DROP, "%s: funny lump size in %s",
				__func__, name);
	}

	count = l->filelen / sizeof(*in);
	out = Hunk_Alloc((count + extra)*sizeof(*out));	// extra for skybox

	*surfedges = out;
	*numsurfedges = count;

	for ( i=0 ; i<count ; i++)
		out[i] = LittleLong (in[i]);
}



int Mod_CalcLumpHunkSize(const lump_t *l, int inSize, int outSize, int extra)
{
	if (l->filelen % inSize)
	{
		return 0;
	}

	int count = l->filelen / inSize + extra;
	int size = count * outSize;

	/* Use the project-wide alignment macro for the Dreamcast Hunk */
	return HUNK_ALIGN_SIZE(size);
}




mleaf_t *
Mod_PointInLeaf(const vec3_t p, mnode_t *node)
{
	if (!node)
	{
		Com_Error(ERR_DROP, "Mod_PointInLeaf: bad node.");
		return NULL;
	}

	while (1)
	{
		float d;
		cplane_t *plane;

		if (node->contents != CONTENTS_NODE)
		{
			return (mleaf_t *)node;
		}

		// [Makroncast Optimization]
		// Single prefetch of the child about to be taken (one in flight
		// only: back-to-back prefs stall, the SH-4 has no prefetch queue).
		// Issued after the side test so it warms the taken hop.
		plane = node->plane;
		d = DotProduct(p, plane->normal) - plane->dist;

		if (d > 0)
		{
			CPU_Prefetch(node->children[0]);
			node = node->children[0];
		}
		else
		{
			CPU_Prefetch(node->children[1]);
			node = node->children[1];
		}
	}

	return NULL; /* never reached */
}


