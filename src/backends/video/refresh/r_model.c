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
 * Model loading and caching. Includes the .bsp file format
 *
 * =======================================================================
 */

/*
 * Makroncast - r_model.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "r_shared.h"
#include "../../metrics/metrics_load.h"
#include "../display/metrics_vram.h"
#include "../../../common/header/mcbsp.h"
#ifdef WITH_MCMD2
#include "../../../common/header/mcmd.h"
#endif

/* MAX_MODELS is 256 (configstrings); inline *N submodels live in the
 * world hunk and never occupy registry slots. 256 slots leave room for
 * the persistent pool plus map/UI models without reserving 512 entries
 * (the registry lives in the 512 KB DC StaticPool). */
#define MAX_MOD_KNOWN 256

model_t *mod_known = NULL;
static mem_buffer_t mod_known_buf = NULL;
int mod_numknown = 0;
model_t *r_worldmodel = NULL;
static int mod_max = 0;

static byte *mod_novis;
static mem_buffer_t mod_novis_buf = NULL;

/* Persistent low-hunk model pools. Loaded once before the first map and
 * preserved across map resets (Hunk_ResetMap rewinds to pool mark). */
#define MODEL_POOL_MAX 32
static const char *const model_pool_monster_paths[] = {
	"models/monsters/soldier/tris.md2",
	"models/monsters/gunner/tris.md2",
	"models/monsters/berserk/tris.md2",
	"models/monsters/flyer/tris.md2",
	"models/monsters/infantry/tris.md2",
};
static const char *const model_pool_weapon_paths[] = {
	"models/weapons/v_blast/tris.md2",
	"models/weapons/v_shotg/tris.md2",
	"models/weapons/v_shotg2/tris.md2",
	"models/weapons/v_machn/tris.md2",
	"models/weapons/v_chain/tris.md2",
	"models/weapons/v_handgr/tris.md2",
	"models/weapons/v_launch/tris.md2",
	"models/weapons/v_rocket/tris.md2",
	"models/weapons/v_hyperb/tris.md2",
	"models/weapons/v_rail/tris.md2",
	"models/weapons/v_bfg/tris.md2",
};
static model_t *model_pool_models[MODEL_POOL_MAX];
static int model_pool_count;
static int model_pool_monster_count;
static int model_pool_weapon_count;
static size_t model_pool_mark;
static int model_pool_image_gen = -1;
static qboolean model_pool_inited;

extern void R_LoadMapFlares(const char *mapname);

/* Internal loaders implemented in renderers */
extern void Mod_LoadBrushModelImplementation(model_t *mod, void *buffer, int modfilelen);
extern void Mod_BeginRegistrationImplementation(const char *model);
extern qboolean Mod_LoadBrushModelMCBSP(model_t *mod, const char *name);

qboolean Mod_HasFreeSpace(void)
{
	return mod_numknown < MAX_MOD_KNOWN;
}

static qboolean mod_inited = false;

void Mod_Init(void)
{
	/* The registry and its models live in globals_island, which survives a
	   vid_restart. On re-init we must NOT wipe mod_known: the world model is
	   still resident (its geometry + lightdata sit in the hunk), and clearing
	   the registry forces Mod_ForName to re-parse the BSP into fresh hunk
	   memory every vid_restart without freeing the old copy - the memory leak
	   this subsystem is known for. */
	if (mod_inited)
		return;

	mod_inited = true;

	if (!mod_known_buf)
	{
		mod_known_buf = Mem_BufferCreate(globals_island, "model_registry", MAX_MOD_KNOWN * sizeof(model_t), TAG_MODEL);
		if (!mod_known_buf)
			Sys_Error("Mod_Init: Failed to allocate mod_known");
		mod_known = Mem_BufferData(mod_known_buf);
	}

	Mem_Zero(mod_known, sizeof(model_t) * MAX_MOD_KNOWN);

	/* mod_novis stays in globals_island (StaticPool) on purpose - it cannot
	   live in the hunk. This block runs once: Mod_Init is called only from
	   R_Init (engine/vid init, gl_main.c) and is guarded by mod_inited, so
	   it never re-runs on a map change. The hunk island is Mem_ClearIsland'd
	   every map load (sv_main.c / collision.c); if mod_novis lived there the
	   first map change would wipe it, the handle would stay non-NULL, and
	   Mod_ClusterPVS (r_model.c:288) would return a pointer into reclaimed
	   hunk memory filled by the next map's model data -> broken PVS/culling.
	   Moving it would need invalidation on hunk clear AND re-creation at the
	   point of use, for 8 KB - not worth it. */
	if (!mod_novis_buf) {
		mod_novis_buf = Mem_BufferCreate(globals_island, "mod_novis", MAX_MAP_LEAFS / 8, TAG_MODEL);
		mod_novis = Mem_BufferData(mod_novis_buf);
	}

	Mem_Set(mod_novis, 0xff, MAX_MAP_LEAFS / 8);
	
	mod_numknown = 0;
	mod_max = 0;
}

void Mod_Free(model_t *mod)
{
	if (!mod || mod->persistent)
		return;
	if (mod->extradata)
		Hunk_Free(mod->extradata);
	/* lightdata is in hunk - freed on map change via Hunk_ResetMap */
	Mem_Zero(mod, sizeof(*mod));
}

void Mod_FreeAll(void)
{
	int i;
	if (!mod_known) return;

	for (i = 0; i < mod_numknown; i++)
	{
		if (mod_known[i].name[0] && !mod_known[i].persistent)
		{
			Mod_Free(&mod_known[i]);
		}
	}
	/* Keep registry high-water covering surviving persistent models;
	   trim empty transient slots at the tail so reused holes do not
	   grow the table across maps. */
	while (mod_numknown > 0 && !mod_known[mod_numknown - 1].name[0])
	{
		mod_numknown--;
	}
	if (mod_numknown == 0)
	{
		mod_max = 0;
	}

	/* The world model (and all its hunk-backed surfaces/nodes/planes) has
	   just been freed. r_worldmodel must be invalidated or the renderer
	   keeps a dangling pointer across a map change: SCR_UpdateScreen during
	   the loading plaque would then walk freed world surfaces (R_DrawWorld)
	   or issue traces against a half-cleared collision world (R_RenderFlares),
	   crashing after the map switch. */
	r_worldmodel = NULL;
}

/* Touch persistent model resources with the current registration sequence
 * before a map's renderer purge: keeps model entries and their skins/glow
 * images alive, and re-resolves them after a vid_restart image rebuild. */
static void
Mod_TouchPersistentModels(void)
{
	int i, j;

	if (!model_pool_count)
		return;

	if (model_pool_image_gen != R_GetImageGeneration())
	{
		for (i = 0; i < model_pool_count; i++)
		{
			model_t *mod = model_pool_models[i];

			if (!mod || !mod->extradata)
				continue;

			if (!mod->skins || !mod->glowskins || (mod->numskins <= 0))
				continue;

			Mem_Zero(mod->skins,
				(size_t)mod->numskins * sizeof(*mod->skins));
			Mem_Zero(mod->glowskins,
				(size_t)mod->numskins * sizeof(*mod->glowskins));
			if (mod->type == mod_alias || mod->type == mod_sprite)
			{
				Mod_ReLoadSkins(mod->skins,
					(findimage_t)R_FindImage, mod->extradata, mod->type);
				Mod_ResolveGlowSkins(mod->glowskins,
					mod->extradata, (findimage_t)R_FindImage, mod->type);
			}
		}
		model_pool_image_gen = R_GetImageGeneration();
	}

	for (i = 0; i < model_pool_count; i++)
	{
		model_t *mod = model_pool_models[i];

		if (!mod)
			continue;

		mod->registration_sequence = registration_sequence;
		if (!mod->skins || !mod->glowskins)
			continue;

		for (j = 0; j < mod->numskins; j++)
		{
			if (mod->skins[j])
				mod->skins[j]->registration_sequence = registration_sequence;
			if (mod->glowskins[j])
				mod->glowskins[j]->registration_sequence = registration_sequence;
		}
	}
}

static void
Mod_PoolAdd(const char *path, qboolean monster, int *monster_loaded,
	int *weapon_loaded, int *failed)
{
	model_t *mod = Mod_ForName(path, NULL, false);

	if (!mod || !mod->name[0])
	{
		Com_Printf("Model pool: failed to load %s\n", path);
		(*failed)++;
		return;
	}
	if (model_pool_count >= MODEL_POOL_MAX)
	{
		Com_Printf("Model pool: registry full, dropping %s\n", path);
		(*failed)++;
		return;
	}
	mod->persistent = true;
	model_pool_models[model_pool_count++] = mod;
	if (monster)
		(*monster_loaded)++;
	else
		(*weapon_loaded)++;
}

void Mod_InitPools(void)
{
	int i, t0, failed = 0;
	size_t start_mark, end_mark;
	int monsters_loaded = 0, weapons_loaded = 0;

	if (model_pool_inited)
		return;
	if (!r_model_pool || r_model_pool->value == 0.0f)
		return;
	if (!hunk_island)
	{
		Com_Printf("Model pool: skipped (hunk not initialized)\n");
		return;
	}
	if (mod_numknown > 0)
	{
		Com_Printf("Model pool: skipped (models already resident before init)\n");
		model_pool_inited = true;
		return;
	}

	model_pool_inited = true;
	t0 = Sys_Milliseconds();
	start_mark = MEM_IslandMark(hunk_island);

	for (i = 0; i < (int)(sizeof(model_pool_monster_paths) /
			sizeof(model_pool_monster_paths[0])); i++)
	{
		Mod_PoolAdd(model_pool_monster_paths[i], true,
			&monsters_loaded, &weapons_loaded, &failed);
	}
	for (i = 0; i < (int)(sizeof(model_pool_weapon_paths) /
			sizeof(model_pool_weapon_paths[0])); i++)
	{
		Mod_PoolAdd(model_pool_weapon_paths[i], false,
			&monsters_loaded, &weapons_loaded, &failed);
	}

	model_pool_monster_count = monsters_loaded;
	model_pool_weapon_count = weapons_loaded;
	model_pool_image_gen = R_GetImageGeneration();
	end_mark = MEM_IslandMark(hunk_island);
	model_pool_mark = model_pool_count ? end_mark : 0;
	Hunk_SetPreserveMark(model_pool_mark);

	Com_Printf("Model pools: %d monsters + %d weapons = %d/%d loaded, "
		"hunk +%zu KB (mark %zu KB), %d ms%s\n",
		monsters_loaded, weapons_loaded, model_pool_count,
		monsters_loaded + weapons_loaded + failed,
		(model_pool_mark > start_mark) ?
			(model_pool_mark - start_mark) / 1024 : 0,
		model_pool_mark / 1024,
		Sys_Milliseconds() - t0,
		failed ? " [with failures]" : "");
}

void Mod_ModelPool_f(void)
{
	int i;
	size_t used = hunk_island ? MEM_GetIslandUsed(TAG_MAP) : 0;
	size_t cap = hunk_island ? MEM_GetIslandCapacity(TAG_MAP) : 0;

	Com_Printf("Model pools: %s, loaded=%d (%d monsters, %d weapons), "
		"mark=%zu KB, hunk=%zu/%zu KB\n",
		(r_model_pool && r_model_pool->value != 0.0f) ? "enabled" : "disabled",
		model_pool_count, model_pool_monster_count,
		model_pool_weapon_count, Hunk_GetPreserveMark() / 1024,
		used / 1024, cap / 1024);
	for (i = 0; i < mod_numknown; i++)
	{
		if (mod_known[i].name[0] && mod_known[i].persistent)
		{
			Com_Printf("  P %7d B  %s\n", mod_known[i].extradatasize,
				mod_known[i].name);
		}
	}
}

/*
 * Invalidate the renderer's world-model pointer without touching the model
 * list. Called by the server (SV_Shutdown) at the exact moment the hunk
 * island is cleared on a map change - which can happen BEFORE Mod_FreeAll
 * runs on the client - so the loading plaque must not walk the freed world.
 */
void R_InvalidateWorldModel(void)
{
	r_worldmodel = NULL;
}

/*
 * Opens a brush map for a magic peek. Pre-cooked .mcbsp siblings take
 * precedence over raw .bsp files (mirroring CM_LoadMap's own resolution);
 * the classic IBSP path is only reached for raw .bsp files (bench/dev maps
 * or a missing container).
 */
static int
Mod_OpenBrushFile(const char *name, fileHandle_t *f)
{
	size_t nl = strlen(name);
	int len;

	if ((nl >= 5) && (nl - 4 + sizeof(".mcbsp") <= (size_t)MAX_QPATH) &&
		(strcmp(name + nl - 4, ".bsp") == 0))
	{
		char dcname[MAX_QPATH];

		memcpy(dcname, name, nl - 4);
		memcpy(dcname + nl - 4, ".mcbsp", sizeof(".mcbsp"));

		len = FS_FOpenFile(dcname, f, false);

		if (len > 0)
		{
			return len;
		}
	}

	return FS_FOpenFile(name, f, false);
}

/* Allocate the per-model skins block only for alias/sprite models.
 * Layout: numskins pointers for skins followed by numskins for glowskins.
 * At least one slot exists so skins[0] is always safe for the renderers. */
static qboolean
Mod_AllocSkins(model_t *mod, struct image_s **loaded)
{
	int count;
	size_t bytes;
	struct image_s **block;

	if (!mod || !mod->extradata)
		return false;

	if (mod->type == mod_alias)
	{
		count = ((const dmdl_t *)mod->extradata)->num_skins;
	}
	else if (mod->type == mod_sprite)
	{
		count = ((const dsprite_t *)mod->extradata)->numframes;
	}
	else
	{
		return true;
	}

	if (count < 1)
		count = 1;
	if (count > MAX_MD2SKINS)
		count = MAX_MD2SKINS;

	bytes = (size_t)count * 2 * sizeof(*block);
	block = (struct image_s **)Hunk_Alloc(bytes);
	if (!block)
		return false;

	mod->skins = block;
	mod->glowskins = block + count;
	mod->numskins = count;

	if (loaded)
		Mem_Copy(mod->skins, loaded, (size_t)count * sizeof(*loaded));

	return true;
}

static int
Mod_SkinBytes(const model_t *mod)
{
	size_t bytes;

	if (!mod || (mod->numskins <= 0))
		return 0;

	bytes = (size_t)mod->numskins * 2 * sizeof(*mod->skins);
	return (int)HUNK_ALIGN_SIZE(bytes);
}

model_t *Mod_ForName(const char *name, model_t *parent_model, qboolean crash)
{
	model_t *mod;
	void *buf;
	struct image_s *loaded_skins[MAX_MD2SKINS];
	int i;
	int modfilelen;
	int skin_bytes;
	size_t nl;

	Mem_Zero(loaded_skins, sizeof(loaded_skins));

	if (!name || !name[0])
		Com_Error(ERR_DROP, "Mod_ForName: NULL name");

	/* inline models are grabbed only from worldmodel */
	if (name[0] == '*' && parent_model)
	{
		i = atoi(name + 1);
		if (i < 1 || i >= parent_model->numsubmodels)
			Com_Error(ERR_DROP, "Mod_ForName: bad inline model number %i", i);
		return &parent_model->submodels[i];
	}

	/* search the currently loaded models */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0]) continue;
		if (!strcmp(mod->name, name))
			return mod;
	}

	/* find a free model slot spot */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0]) break;
	}

	if (i == mod_numknown)
	{
		if (mod_numknown == MAX_MOD_KNOWN)
			Com_Error(ERR_DROP, "Mod_ForName: MAX_MOD_KNOWN exceeded");
		mod_numknown++;
	}

	Q_strlcpy(mod->name, name, sizeof(mod->name));

	/* Pre-cooked brush maps stream their render sections straight off
	   disk into the hunk; the classic IBSP path is only reached for raw
	   .bsp files (bench/dev maps). MD2/SP2 keep the hunk load below. */
	nl = strlen(mod->name);

	if ((nl >= 5) && (strcmp(mod->name + nl - 4, ".bsp") == 0))
	{
		fileHandle_t f;
		uint32_t magic;

		if (Mod_OpenBrushFile(mod->name, &f) > 0)
		{
			qboolean ok = (FS_Read(&magic, sizeof(magic), f) ==
					sizeof(magic));

			FS_FCloseFile(f);

			if (ok && (memcmp(&magic, "MCB1", 4) == 0))
			{
				mod->type = mod_brush;

				if (!Mod_LoadBrushModelMCBSP(mod, mod->name))
				{
					Com_Error(ERR_DROP,
							"Mod_ForName: %s has an unusable "
							"MCBSP container; re-bake with "
							"`./mkdc cook --mcbsp --force`",
							mod->name);
				}

				mod->extradatasize = Hunk_End();

#ifdef PLATFORM_PC
				/* Named region for the world brush model's lightdata on
				   the hunk island. Debug-only; cleared on the
				   next map's Mem_ClearIsland. */
				if (mod->lightdata && mod->lightdata_filelen > 0)
				{
					mem_region_t lr = Mem_RegionCreate(hunk_island, "lightmap",
						mod->lightdata,
						(size_t)mod->lightdata_filelen,
						TAG_MAP);
					if (lr)
						Mem_RegionCommit(mod->lightdata,
							(size_t)mod->lightdata_filelen);
				}
#endif

				return mod;
			}
		}
	}

#ifdef WITH_MCMD2
	/* MCMD models: prefer the cooked x.mcmd2 over x.md2 (cook-kept,
	   staleness-audited by sync). The container stays hunk-resident and
	   frames decode on demand; residency ~= the cook ratio.
	   r_mcmd2 0 disables the probe/load entirely (MD2-only runtime: no
	   MCMD scratch/pools allocated; loaded models need a map reload). */
	if ((nl >= 4) && (!r_mcmd2 || r_mcmd2->value != 0.0f) &&
		((strcmp(mod->name + nl - 4, ".md2") == 0) ||
		((nl >= 6) && (strcmp(mod->name + nl - 6, ".mcmd2") == 0))))
	{
		fileHandle_t mf;
		uint32_t mmagic;
		char mpath[128];
		const char *mpathp;
		qboolean is_mcmd;

		is_mcmd = false;
		mpathp = mod->name;

		if (strcmp(mod->name + nl - 4, ".md2") == 0 &&
			nl + 8 < (int)sizeof(mpath))
		{
			Q_strlcpy(mpath, mod->name, nl - 3);
			CPU_Memcpy32(mpath + nl - 4, ".mcmd2", 7);
			if (FS_FOpenFile(mpath, &mf, false) > 0)
			{
				FS_FCloseFile(mf);
				mpathp = mpath;
			}
		}

		if (FS_FOpenFile(mpathp, &mf, false) > 0)
		{
			is_mcmd = (FS_Read(&mmagic, sizeof(mmagic), mf) ==
				sizeof(mmagic)) &&
				(memcmp(&mmagic, "MCMD", 4) == 0);
			FS_FCloseFile(mf);
		}

		if (is_mcmd)
		{
			int resident_len;

			buf = NULL;
			modfilelen = FS_LoadFileHunk(mpathp, &buf);

			if (!buf)
			{
				if (crash)
					Com_Error(ERR_DROP, "Mod_ForName: %s not found",
						mod->name);
				Com_Printf("Mod_ForName: failed to load '%s'\n",
					mod->name);
				Mem_Zero(mod->name, sizeof(mod->name));
				return NULL;
			}

			mod->type = mod_alias;
			resident_len = 0;
			Mem_Zero(loaded_skins, sizeof(loaded_skins));
			mod->extradata = Mod_LoadMCMD2(mod->name, buf, modfilelen,
				mod->mins, mod->maxs, loaded_skins,
				(findimage_t)R_FindImage, &(mod->type), &resident_len);

			if (!mod->extradata)
			{
				if (crash)
					Com_Error(ERR_DROP, "Mod_ForName: %s has an unusable "
						"MCMD container; re-bake with "
						"`./mkdc cook --mcmd2 --force`",
						mod->name);
				Com_Printf("Mod_ForName: unusable MCMD for '%s'\n",
					mod->name);
				Mem_Zero(mod->name, sizeof(mod->name));
				return NULL;
			}

			if (!Mod_AllocSkins(mod, loaded_skins))
			{
				Com_Error(ERR_DROP, "Mod_ForName: out of hunk for %s skins",
					mod->name);
			}
			Mod_ResolveGlowSkins(mod->glowskins,
				mod->extradata, (findimage_t)R_FindImage, mod->type);

			/* Baked glow-triangle masks (hunk-resident with the model). */
			Mod_LoadGlowMask(mod);

			/* File plus scaffolding (header + 2 draw slots). */
			skin_bytes = Mod_SkinBytes(mod);
			mod->extradatasize = modfilelen + resident_len + skin_bytes;

#ifdef PLATFORM_PC
			/* Name the resident file so the mem-tree shows per-model
			   residency (same as the MD2 path below). */
			if (buf && modfilelen > 0)
			{
				mem_region_t mr = Mem_RegionCreate(hunk_island, mod->name,
					buf, (size_t)modfilelen, TAG_MAP);
				if (mr)
					Mem_RegionCommit(buf, (size_t)modfilelen);
			}
#endif

			return mod;
		}
	}
#endif /* WITH_MCMD2 */

	buf = NULL;
	modfilelen = FS_LoadFileHunk(mod->name, (void **)&buf);

	if (!buf)
	{
		if (crash)
			Com_Error(ERR_DROP, "Mod_ForName: %s not found", mod->name);
		Com_Printf("Mod_ForName: failed to load '%s'\n", mod->name);
		Mem_Zero(mod->name, sizeof(mod->name));
		return NULL;
	}

	/* call the appropriate loader */
	mod->type = mod_brush;
	Mem_Zero(loaded_skins, sizeof(loaded_skins));
	switch (LittleLong(*(unsigned *)buf))
	{
	case IDALIASHEADER:
		mod->extradata = Mod_LoadMD2(mod->name, buf, modfilelen,
			mod->mins, mod->maxs, loaded_skins,
			(findimage_t)R_FindImage, &(mod->type));
		break;
	case IDSPRITEHEADER:
		mod->extradata = Mod_LoadSP2(mod->name, buf, modfilelen,
			loaded_skins, (findimage_t)R_FindImage,
			&(mod->type));
		break;
	case IDBSPHEADER:
		Mod_LoadBrushModelImplementation(mod, buf, modfilelen);
		break;
	case MCB1_MAGIC: /* explicit .mcbsp request */
		if (!Mod_LoadBrushModelMCBSP(mod, mod->name))
			Com_Error(ERR_DROP, "Mod_ForName: %s has an unusable "
					"MCBSP container", mod->name);
		break;
	default:
		Com_Error(ERR_DROP, "Mod_ForName: unknown fileid for %s", mod->name);
		break;
	}

	if (!mod->extradata)
	{
		if (crash)
			Com_Error(ERR_DROP, "Mod_ForName: %s failed to load", mod->name);
		Com_Printf("Mod_ForName: failed to load '%s'\n", mod->name);
		Mem_Zero(mod->name, sizeof(mod->name));
		return NULL;
	}

	/* Alias/sprite models get their skin/glow pointer block here, sized
	   to the actual skin count instead of reserving MAX_MD2SKINS in
	   every model_t (including brush submodels). */
	if (mod->extradata &&
		(mod->type == mod_alias || mod->type == mod_sprite))
	{
		if (!Mod_AllocSkins(mod, loaded_skins))
		{
			Com_Error(ERR_DROP, "Mod_ForName: out of hunk for %s skins",
				mod->name);
		}

		/* Resolve optional glow overlays alongside their skins. */
		Mod_ResolveGlowSkins(mod->glowskins, mod->extradata,
			(findimage_t)R_FindImage, mod->type);
	}

	/* Baked glow-triangle masks (hunk-resident with the model). */
	Mod_LoadGlowMask(mod);

	mod->extradatasize = Hunk_End();
	skin_bytes = Mod_SkinBytes(mod);

	/* MD2/SP2 are parsed in-place into the hunk-resident file buffer (no
	   fresh Hunk_Alloc), so Hunk_End() above returns 0 for them; report the
	   real resident size (the file buffer + skin pointer block) for
	   modellist/memory stats. */
	if (mod->type == mod_alias || mod->type == mod_sprite)
		mod->extradatasize = modfilelen + skin_bytes;

#ifdef PLATFORM_PC
	/* Named region for the world brush model's lightdata on the hunk island.
	   Debug-only; cleared on the next map's Mem_ClearIsland. */
	if (mod->type == mod_brush && mod->lightdata && mod->lightdata_filelen > 0)
	{
		mem_region_t lr = Mem_RegionCreate(hunk_island, "lightmap",
			mod->lightdata, (size_t)mod->lightdata_filelen, TAG_MAP);
		if (lr)
			Mem_RegionCommit(mod->lightdata,
				(size_t)mod->lightdata_filelen);
	}
	/* MD2/SP2 are parsed in-place on the hunk file buffer: name the buffer
	   with the model name so the mem-tree shows per-model residency
	   (extradatasize == file length for these types, set above). */
	if ((mod->type == mod_alias || mod->type == mod_sprite) &&
	    buf && modfilelen > 0)
	{
		mem_region_t mr = Mem_RegionCreate(hunk_island, mod->name,
			buf, (size_t)modfilelen, TAG_MAP);
		if (mr)
			Mem_RegionCommit(buf, (size_t)modfilelen);
	}
#endif

	/* buf was allocated from the hunk (FS_LoadFileHunk) and is reclaimed
	   on the next map clear - do not FS_FreeFile it. This legacy path is
	   only hit for MD2/SP2 models and raw IBSP brush maps (bench/dev);
	   pre-cooked .mcbsp maps stream their sections straight off disk. */

	return mod;
}

const byte *Mod_ClusterPVS(int cluster, const model_t *model)
{
	if ((cluster == -1) || !model->vis)
		return mod_novis;

	return Mod_DecompressVis((byte *)model->vis +
			model->vis->bitofs[cluster][DVIS_PVS],
			(model->vis->numclusters + 7) >> 3);
}

void Mod_Modellist_f(void)
{
	int i, total, used;
	int brush_total = 0, alias_total = 0, sprite_total = 0;
	int brush_count = 0, alias_count = 0, sprite_count = 0;
#ifdef WITH_MCMD2
	int mcmd_total = 0, mcmd_count = 0;
	dmdl_t *hdr;
#endif
	int mask_total = 0, mask_count = 0;
	char maskbuf[32];
	model_t *mod;

	total = 0;
	used = 0;
	maskbuf[0] = 0;
	Com_Printf("Loaded models:\n");

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		char *in_use = "";
		int size = mod->extradatasize;
		const char *tag = "";

		if (mod->registration_sequence == registration_sequence)
		{
			in_use = "*";
			used++;
		}

		if (!mod->name[0]) continue;

		maskbuf[0] = 0;
		if (mod->type == mod_alias && mod->glowmask_size > 0)
		{
			Com_sprintf(maskbuf, sizeof(maskbuf), " +%dB mask",
				mod->glowmask_size);
			mask_total += mod->glowmask_size;
			mask_count++;
		}

		switch (mod->type) {
		case mod_brush:
		{
			/* extradatasize (Hunk_End delta) already includes the
			   lightdata blob (Hunk_Alloc in Mod_LoadLighting /
			   MCBSP_LoadLightdata): adding lightdata_filelen again
			   would double-count ~1 MB on lit maps like power2. */
			brush_total += size;
			brush_count++;
			if (size > 0)
			{
				Com_Printf("  B %4dK : %s %s\n",
					size / 1024,
					mod->name,
					in_use);
			}
			continue;
		}
		case mod_alias:
#ifdef WITH_MCMD2
			/* Resident MCMD vs classic MD2. */
			hdr = (dmdl_t *)mod->extradata;
			if (hdr && hdr->ident == MCMD_MAGIC)
			{
				tag = "C";
				mcmd_total += size;
				mcmd_count++;
			}
			else
#endif
			{
				tag = "M";
				alias_total += size;
				alias_count++;
			}
			break;
		case mod_sprite: tag = "S"; sprite_total += size; sprite_count++; break;
		default:         tag = "?"; break;
		}

		if (size < 1024)
			Com_Printf("  %s %4dB : %s %s%s\n", tag, size,                 mod->name, in_use, maskbuf);
		else if (size < 1024 * 1024)
			Com_Printf("  %s %4dK : %s %s%s\n", tag, size / 1024,          mod->name, in_use, maskbuf);
		else
			Com_Printf("  %s %4dM : %s %s%s\n", tag, size / (1024 * 1024), mod->name, in_use, maskbuf);

		total += size;
	}

	if (brush_count)
	{
		Com_Printf("  BSP: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			brush_count, brush_total,
			(float)brush_total / 1024,
			(float)brush_total / (1024 * 1024));


	}
	if (alias_count)
		Com_Printf("  MD2: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			alias_count, alias_total,
			(float)alias_total / 1024,
			(float)alias_total / (1024 * 1024));
#ifdef WITH_MCMD2
	if (mcmd_count)
		Com_Printf("  MCMD: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			mcmd_count, mcmd_total,
			(float)mcmd_total / 1024,
			(float)mcmd_total / (1024 * 1024));
#endif
	if (mask_count)
		Com_Printf("  MASK: %d model(s), %d bytes (%.2f KB)\n",
			mask_count, mask_total,
			(float)mask_total / 1024);
	total += mask_total;
#ifdef WITH_MCMD2
	if (alias_count + mcmd_count)
		Com_Printf("  Models (no map/sprites): %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			alias_count + mcmd_count, alias_total + mcmd_total,
			(float)(alias_total + mcmd_total) / 1024,
			(float)(alias_total + mcmd_total) / (1024 * 1024));
#else
	if (alias_count)
		Com_Printf("  Models (no map/sprites): %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			alias_count, alias_total,
			(float)alias_total / 1024,
			(float)alias_total / (1024 * 1024));
#endif
	if (sprite_count)
		Com_Printf("  SPR: %d model(s), %d bytes (%.2f KB, %.2f MB)\n",
			sprite_count, sprite_total,
			(float)sprite_total / 1024,
			(float)sprite_total / (1024 * 1024));

	Com_Printf("Total resident: %d bytes (%.2f KB, %.2f MB)\n",
		total,
		(float)total / 1024,
		(float)total / (1024 * 1024));
	Com_Printf("Used %d models.\n", used);
}

extern cvar_t *flushmap;

/*
 * R_ResolveBrushTextures
 *
 * The parsed mtexinfo_t entries only keep an image pointer, not the texture
 * name. After a vid_restart the image array is rebuilt, so those pointers are
 * stale. Re-resolve each texinfo from the model's texture name table and
 * rebuild the image via the same GetTexImage path used at load time. Runs at
 * most once per image generation (i.e. once per vid_restart).
 */
static void
R_ResolveBrushTextures(model_t *mod)
{
	int i;

	/* Inline submodels (*1..*N) are Mem_Copy clones of their parent: same
	 * texnames pointer, same texinfo array, but their own texgen_resolved
	 * flag. After a vid_restart every clone re-resolves the SAME 637
	 * texinfos (~7s each on GD-ROM -> minutes of freeze). Resolve once per
	 * unique table per (generation, registration sequence): same pointer +
	 * same gen + same seq is provably the same data (a new map bumps the
	 * sequence, a restart bumps the generation, either re-arms). */
	static const char *last_texnames = NULL;
	static int last_texgen = -1;
	static int last_seq = -1;

	if (mod->texgen_resolved == R_GetImageGeneration())
		return;

	mod->texgen_resolved = R_GetImageGeneration();

	if (!mod->texnames || mod->numtexinfo < 1)
		return;

	if (mod->texnames == last_texnames &&
	    last_texgen == R_GetImageGeneration() &&
	    last_seq == registration_sequence)
		return;

	for (i = 0; i < mod->numtexinfo; i++)
	{
		const char *name = mod->texnames + i * MCB_TEXNAME_SIZE;
		image_t *image = NULL;
		if (name[0])
		{
			image = GetTexImage(name, (findimage_t)R_FindImage);
		}
		if (!image)
		{
			Com_DPrintf("%s: Couldn't reload %s\n", __func__, name);
			image = r_notexture;
		}
		image->registration_sequence = registration_sequence;
		mod->texinfo[i].image = image;
		if (name[0])
		{
			char glowname[MAX_QPATH];
			Com_sprintf(glowname, sizeof(glowname), "textures/%s.wal", name);
			mod->texinfo[i].glow_image = GetGlowImage(glowname, it_wall,
				(findimage_t)R_FindImage);
		}
		else
		{
			mod->texinfo[i].glow_image = NULL;
		}
	}

	last_texnames = mod->texnames;
	last_texgen = R_GetImageGeneration();
	last_seq = registration_sequence;
}

void R_BeginRegistration(const char *model)
{
	char fullname[MAX_QPATH];
#if ENABLE_METRICS
	int mload_t0;
#endif

	registration_sequence++;
	r_oldviewcluster = -1; /* force markleafs */

	/* Keep persistent pool models + their skins alive across this map's
	 * renderer purge (and re-resolve their skins after vid_restart). */
	Mod_TouchPersistentModels();

	/* Call renderer specific prep (e.g. defrag VRAM) */
	Mod_BeginRegistrationImplementation(model);

	/* Reclaim load-scoped scratch stranded by a dropped previous load
	 * (ERR_DROP longjmps past every cleanup: temp vis buffers, decode
	 * scratch, screenshot/scale buffers). TAG_RENDER_TEMP is scratch
	 * by contract -- every user frees it in the same call -- so nothing
	 * legitimately survives into a new registration. Without this, a
	 * failed big-map load wedges the next one (e.g. 2x32KB vis temps). */
	Z_FreeTags((unsigned short)TAG_RENDER_TEMP);

	Com_sprintf(fullname, sizeof(fullname), "maps/%s.bsp", model);

	/* Only free the world model if the name changed or flushmap is requested.
	 * Do not assume mod_known[0]: persistent pool models occupy low slots. */
	if (r_worldmodel && r_worldmodel->name[0] &&
		(strcmp(r_worldmodel->name, fullname) || flushmap->value))
	{
		Mod_Free(r_worldmodel);
	}

#if ENABLE_METRICS
	/* Window opened earlier at the precache sites (before CL_RegisterSounds)
	 * so SND rows survive; do NOT reset here (would wipe them). */
	mload_t0 = Sys_Milliseconds();
#endif
#ifndef DEDICATED_ONLY
	Frz_StatusReport("brush_start", model);
#endif
	r_worldmodel = Mod_ForName(fullname, NULL, true);
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_MODEL, fullname,
		(unsigned)r_worldmodel->extradatasize,
		(unsigned)(Sys_Milliseconds() - mload_t0));
#endif
	r_viewcluster = -1;

	R_LoadMapFlares(model);

	/* If the world was preserved across a vid_restart, the renderer must
	   rebuild anything tied to GL context state that was torn down (lightmap
	   atlas). The hook self-guards: it is a no-op for fresh loads. */
	R_RebuildWorldLightmaps(r_worldmodel);

#ifndef DEDICATED_ONLY
	Frz_StatusReport("brush_end", model);
#endif
}

struct model_s *R_RegisterModel(const char *name)
{
	model_t *mod;
#if ENABLE_METRICS
	int mload_t0;
#endif

#if ENABLE_METRICS
	mload_t0 = Sys_Milliseconds();
#endif
	mod = Mod_ForName(name, r_worldmodel, false);
#if ENABLE_METRICS
	if (mod)
		MLOAD_Record(MLOAD_MODEL, name,
			(unsigned)mod->extradatasize,
			(unsigned)(Sys_Milliseconds() - mload_t0));
#endif
	if (mod)
	{
		mod->registration_sequence = registration_sequence;

		if (mod->type == mod_brush)
		{
			R_ResolveBrushTextures(mod);
		}
		else if (mod->extradata && mod->skins && mod->glowskins)
		{
			/* numframes is unused for SP2 but lets set it also  */
			mod->numframes = Mod_ReLoadSkins(mod->skins,
				(findimage_t)R_FindImage, mod->extradata, mod->type);
			Mod_ResolveGlowSkins(mod->glowskins,
				mod->extradata, (findimage_t)R_FindImage, mod->type);
		}
	}
	return mod;
}

void R_EndRegistration(void)
{
	int i;
	model_t *mod;

	/* Free any models that weren't touched this registration sequence.
	 * Persistent pool models are kept alive explicitly by
	 * Mod_TouchPersistentModels() and are never freed here. */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0] || mod->persistent)
			continue;
		
		if (mod->registration_sequence != registration_sequence)
		{
			Mod_Free(mod);
		}
	}

	R_FreeUnusedImages();

	/* Old-map textures are gone now; give NULL skins/glows one bounded
	 * retry (transient upload/VRAM failure no longer sticks as the
	 * renderer's base-skin fallback for the whole map). */
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->name[0] || (mod->registration_sequence != registration_sequence))
		{
			continue;
		}

		if ((mod->type == mod_alias) || (mod->type == mod_sprite))
		{
			Mod_RetryMissingSkins(mod, (findimage_t)R_FindImage);
		}
	}

#if ENABLE_METRICS
	VRAM_Recompute();   /* Safety hook: detects counter drift */
	MLOAD_FinishMap();  /* close the load-timing registration window */
#endif
}

void Mod_GetModelMemory(size_t *brush, size_t *alias, size_t *sprite)
{
	*brush = *alias = *sprite = 0;
	for (int i = 0; i < mod_numknown; i++)
	{
		if (!mod_known[i].name[0]) continue;
		switch (mod_known[i].type)
		{
		case mod_brush:  *brush  += mod_known[i].extradatasize; break;
		case mod_alias:  *alias  += mod_known[i].extradatasize; break;
		case mod_sprite: *sprite += mod_known[i].extradatasize; break;
		default: break;
		}
	}
}
