/*
 * Makroncast - pvr_lightmap.c
 *
 * Static lightmap atlases for the native PVR renderer.
 *
 * The PVR has no multitexture, so lightmaps are a second multiply pass
 * (PVR_DrawWorldLightmaps in pvr_surf.c, DST_COLOR/ZERO in the TR list --
 * commuted from GL's (ZERO, SRC_COLOR): KOS has no SRC_COLOR factor). This
 * module bakes the atlases at load: LM_CreateSurfaceLightmap assigns the
 * 128x128 block (same skyline allocator as GL, same UV convention, so the
 * shared LM_BuildPolygonFromSurface output in verts[5],[6] is valid) and
 * runs the shared R_BuildLightMap (r_light.c) into a RAM buffer; End
 * uploads every used atlas to VRAM twiddled RGB565 (128x128 POT, 32KB
 * each). Dynamic lights in lightmap mode go to a per-frame dynamic atlas
 * (below); in vertex mode they stay per-vertex (PVR_AddDynamicLightsVertex).
 * Static atlases are baked once per map, plus once per bake-scale change
 * (overbrightbits, same single-shot path).
 *
 * OOM policy: if any atlas fails to upload, everything is freed and the
 * renderer silently stays in vertex-lighting mode (white-vertex pass is
 * skipped, lit vertex colors are emitted as before). Heavy maps (power2)
 * are expected to take this path; light maps get lightmaps.
 */

#include "pvr_local.h"
#ifdef PLATFORM_DC
#ifdef RENDERER_PVR
#include <dc/sq.h>

static byte *pvr_lm_ram[PVR_LM_MAX_ATLAS];
/* Baked atlases live in real image_t slots ("***lmN***") so the stock bind,
 * header-cache and imagelist-VRAM paths work untouched; the slots are pinned
 * in R_RendererFreeUnusedImages and released on the next bake / shutdown. */
static image_t *pvr_lm_image[PVR_LM_MAX_ATLAS];
static int pvr_lm_used;            /* atlases baked this registration */
static int pvr_lm_resident;        /* atlases actually in VRAM */
static int pvr_lm_allocated[PVR_LM_BLOCK];

/* Per-frame dynamic atlas state (declared up here: FreeAll/Pin below reuse
 * it, the functions live further down). */
static byte *pvr_lm_dyn_ram;
static image_t *pvr_lm_dyn_img;
static int pvr_lm_dyn_n;
static qboolean pvr_lm_dyn_dead;
/* Linear (NONTWIDDLED) VRAM layout: rows are contiguous, so the upload
 * copies only dirty rows via pvr_txr_load instead of twiddling the full
 * 128x128 (see UploadDynamic). The packed scratch is 32B-aligned for
 * the SQ copy (src wants 8B+; 32B takes the fast path). */
static byte *pvr_lm_dyn_packed_raw;
static uint16_t *pvr_lm_dyn_packed;
/* Static-atlas pack scratch: same prewarm rationale as the dynamic
 * pack above. The per-seal Z_TagMalloc(32KB) failed under precache
 * zone pressure on every map whose bake landed after the texture
 * churn, dropping all lightmaps to vertex mode. */
static byte *pvr_lm_pack_raw;
static uint16_t *pvr_lm_pack;
/* Upload generation guard: UploadDynamic runs twice per frame (world
 * multiply, then entity multiply) but dynamic blocks are only allocated
 * in the OP passes and the world loop, strictly before the first upload.
 * Identical n at the second call means identical atlas content, so it
 * skips the pack + row copy. Reset in BeginDynamic. */
static int pvr_lm_dyn_uploaded_n;
/* Cross-frame content skip: the pack loop checksums the packed dirty
 * rows (FNV-1a, inline, no extra pass). If range and checksum match the
 * last upload, VRAM is already current and the DMA is skipped. Animated
 * styles only change at 10Hz (CL_RunLightStyles) while frames run at
 * 30-60Hz, so most frames skip with zero visual difference; any real
 * change (dlight, style step) mismatches and uploads. Sentinel on
 * image (re)creation forces the first upload. */
static int pvr_lm_dyn_up_tmin;
static int pvr_lm_dyn_up_tmax;
static uint32_t pvr_lm_dyn_up_sum;
/* Dirty row range for partial packing: only rows covered by this frame's
 * placements are sampled by the deferred emit, so clean rows keep last
 * frame's values and are never packed. */
static int pvr_lm_dyn_tmin;
static int pvr_lm_dyn_tmax;

/* Rebuild budget (r_dlights_surfsmax): caps fresh R_BuildLightMap bakes per
 * frame. Over budget (or OOM/full atlas) the caller falls back to the static
 * block (correct light, no dlight) instead of black -- the historical safe
 * behavior. NOTE: reusing last frame's bake was tried and reverted: the
 * skyline allocator repacks from offset 0 every frame, so a moving light
 * changes the dirty set and fresh bakes overwrite the blocks stale surfaces
 * still point at -> wrong-surface lighting (visible glitches). */

static int
PVR_LMDynSurfLimit(void)
{
	int v;
	if (!r_dlights_surfsmax)
		return 32;
	v = (int)r_dlights_surfsmax->value;
	if (v < 0)
		v = 0;
	if (v > PVR_LM_DYN_MAX)
		v = PVR_LM_DYN_MAX;
	return v;
}

qboolean PVR_LightmapsResident(void)
{
	return pvr_lm_resident > 0;
}

int PVR_LightmapAtlasCount(void)
{
	return pvr_lm_resident;
}

image_t *PVR_LightmapImage(int atlas)
{
	if (atlas < 0 || atlas >= pvr_lm_resident)
		return NULL;
	return pvr_lm_image[atlas];
}

size_t PVR_LightmapsVRAMBytes(void)
{
	size_t n = 0;
	int i;

	for (i = 0; i < pvr_lm_resident; i++)
		n += (size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_BPP;
	return n;
}

/* Skyline block allocator inside one 128x128 atlas (shared implementation:
 * refresh/r_lmatlas.c, same algorithm as GL LM_AllocBlock). */
static qboolean PVR_LM_AllocBlock(int w, int h, int *x, int *y)
{
	return R_LMAtlasAlloc(pvr_lm_allocated, PVR_LM_BLOCK, PVR_LM_BLOCK,
		w, h, x, y);
}

/* Cached load-time scratch (one block each, allocated once by
 * PVR_LM_PrewarmScratch at backend init while the zone is empty and
 * reused forever): per-map alloc/free of these 64 KB blocks failed on
 * DC under precache zone pressure ("out of memory for atlas 0"). */
static byte *pvr_lm_ram_cache;

static void PVR_LM_FreeAll(void)
{
	int i;

	for (i = 0; i < PVR_LM_MAX_ATLAS; i++)
	{
		if (pvr_lm_ram[i] && pvr_lm_ram[i] != pvr_lm_ram_cache)
			Z_Free(pvr_lm_ram[i]);
		pvr_lm_ram[i] = NULL;
		if (pvr_lm_image[i])
		{
			PVR_FreeTexture(pvr_lm_image[i]);
			Mem_Zero(pvr_lm_image[i], sizeof(*pvr_lm_image[i]));
			pvr_lm_image[i] = NULL;
		}
	}
	pvr_lm_used = 0;
	pvr_lm_resident = 0;

	/* dyn RAM/pack scratch stay cached across maps (same rationale as
	 * the atlas cache above): pointers kept, counters reset below. */
	if (pvr_lm_dyn_img)
	{
		PVR_FreeTexture(pvr_lm_dyn_img);
		Mem_Zero(pvr_lm_dyn_img, sizeof(*pvr_lm_dyn_img));
		pvr_lm_dyn_img = NULL;
	}

	pvr_lm_dyn_n = 0;
	pvr_lm_dyn_tmin = PVR_LM_BLOCK;
	pvr_lm_dyn_tmax = 0;
	pvr_lm_dyn_dead = false;
}

/* Pin the atlas slots across R_EndRegistration (same as r_notexture /
 * r_particletexture): they are baked once per map, not per sequence. */
void PVR_LM_PinImages(void)
{
	int i;

	for (i = 0; i < PVR_LM_MAX_ATLAS; i++)
	{
		if (pvr_lm_image[i])
			pvr_lm_image[i]->registration_sequence = registration_sequence;
	}
	if (pvr_lm_dyn_img)
		pvr_lm_dyn_img->registration_sequence = registration_sequence;
}

static qboolean PVR_LM_AllocAtlas(void)
{
	if (pvr_lm_used >= PVR_LM_MAX_ATLAS)
		return false;
	if (!pvr_lm_ram_cache)
	{
		/* TAG_TEMP, NOT TAG_RENDER_TEMP: R_BeginRegistration sweeps
		 * TAG_RENDER_TEMP every map load, which would free this cache
		 * and let the allocator hand the block to e.g. sorted[] —
		 * bake writes then overwrite live pointers. */
		pvr_lm_ram_cache = (byte *)Z_TagMalloc(
			(size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_RAM_BPP,
			TAG_TEMP);
		if (!pvr_lm_ram_cache)
			return false;
	}
	pvr_lm_ram[pvr_lm_used] = pvr_lm_ram_cache;
	/* Gaps to white (modulate-neutral), not black: LINEAR sampling bleeds
	 * block edges into the unpacked texels between blocks. */
	Mem_Set(pvr_lm_ram[pvr_lm_used],
		0xFF, (size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_RAM_BPP);
	pvr_lm_used++;
	return true;
}

/* Pre-allocate the cached load scratch at backend init (zone empty):
 * MCBSP ring (shared with collision), atlas RAM, dyn RAM + pack. */
void PVR_LM_PrewarmScratch(void)
{
	size_t pixels = (size_t)PVR_LM_BLOCK * PVR_LM_BLOCK;

	(void)Mem_GetMCBScratch(64 * 1024);

	if (!pvr_lm_ram_cache)
		pvr_lm_ram_cache = (byte *)Z_TagMalloc(
			pixels * PVR_LM_RAM_BPP, TAG_TEMP);   /* see AllocAtlas */

	if (!pvr_lm_pack_raw)
	{
		pvr_lm_pack_raw = (byte *)Z_TagMalloc(
			pixels * PVR_LM_BPP + PVR_VRAM_ALIGN, TAG_RENDERER);
		if (pvr_lm_pack_raw)
			pvr_lm_pack = (uint16_t *)(((uintptr_t)pvr_lm_pack_raw +
				PVR_VRAM_ALIGN) & ~(uintptr_t)PVR_VRAM_ALIGN);
	}

	/* The dynamic atlas only runs in render frames after the static
	 * bake has uploaded/sealed its atlases, so its RAM and pack
	 * scratches can share the static ones (never concurrently
	 * active). Saves 64+32 KiB of managed heap on DC. */
	if (pvr_lm_ram_cache)
	{
		if (pvr_lm_dyn_ram && pvr_lm_dyn_ram != pvr_lm_ram_cache)
			Z_Free(pvr_lm_dyn_ram);
		pvr_lm_dyn_ram = pvr_lm_ram_cache;
	}
	if (pvr_lm_pack_raw)
	{
		if (pvr_lm_dyn_packed_raw && pvr_lm_dyn_packed_raw != pvr_lm_pack_raw)
			Z_Free(pvr_lm_dyn_packed_raw);
		pvr_lm_dyn_packed_raw = pvr_lm_pack_raw;
		pvr_lm_dyn_packed = pvr_lm_pack;
	}
}

void
LM_BeginBuildingLightmaps(model_t *m)
{
	static lightstyle_t lightstyles[MAX_LIGHTSTYLES];
	int i;

	(void)m;

	PVR_LM_FreeAll();
	R_LMAtlasReset(pvr_lm_allocated, PVR_LM_BLOCK);

	r_framecount = 1; /* no dlightcache: static-only bake */

	/* Neutral styles so the bake doesn't depend on the live lighting
	 * state (mirrors the GL Begin). */
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		lightstyles[i].rgb[0] = 1;
		lightstyles[i].rgb[1] = 1;
		lightstyles[i].rgb[2] = 1;
		lightstyles[i].white = 3;
	}

	r_newrefdef.lightstyles = lightstyles;

	/* pvr_lightmaps 0 (vertex mode): no static bake at all -- no RAM,
	 * no VRAM. The multiply pass stays off (resident == 0) and the
	 * vertex path owns all lighting. Reload with pvr_lightmaps 1 +
	 * vid_restart (or a fresh map load). */
	if (pvr_lightmaps && pvr_lightmaps->value)
	{
		if (!PVR_LM_AllocAtlas())
		{
			/* Degrade like the seal-fail path: stay in vertex mode
			 * for this map instead of dropping the game. */
			Com_DPrintf("%s: atlas 0 OOM, staying in vertex mode\n", __func__);
		}
	}
}

/* Forward: defined after PVR_LM_UploadAtlas below. */
static qboolean PVR_LM_SealAtlas(int idx);

/*
 * Bake scale (r_overbrightbits): GL scales the world at draw via GL_COMBINE
 * + GL_RGB_SCALE, but neither GLdc (MODULATE/DECAL/REPLACE only) nor the
 * native PVR (MODULATE/MODULATEALPHA only) has such a stage, so the scale
 * goes into the baked texels (hard clamp = GL parity, which saturates
 * highlights to white). Identity when <= 1. r_intensity is ignored here:
 * it lives only in the vertex-light path (PVR_LightVertex). Called on the
 * RGBA block right after R_BuildLightMap, before the RGB565 pack.
 */
static void PVR_LM_ApplyBakeScale(byte *base, int smax, int tmax)
{
	float scale = 1.0f;
	int x, y;

	if (r_overbrightbits && r_overbrightbits->value > 1)
	{
		float obb = r_overbrightbits->value;
		if (obb > 4.0f)
			obb = 4.0f;
		scale *= obb;
	}
	if (scale <= 1.0f)
		return;

	for (y = 0; y < tmax; y++)
	{
		byte *row = base + (size_t)y * PVR_LM_BLOCK * PVR_LM_RAM_BPP;
		for (x = 0; x < smax; x++)
		{
			int r = (int)(row[x * 4 + 0] * scale);
			int g = (int)(row[x * 4 + 1] * scale);
			int b = (int)(row[x * 4 + 2] * scale);
			if (r > PVR_CHANNEL_MAX) r = PVR_CHANNEL_MAX;
			if (g > PVR_CHANNEL_MAX) g = PVR_CHANNEL_MAX;
			if (b > PVR_CHANNEL_MAX) b = PVR_CHANNEL_MAX;
			row[x * 4 + 0] = (byte)r;
			row[x * 4 + 1] = (byte)g;
			row[x * 4 + 2] = (byte)b;
		}
	}
}

void
LM_CreateSurfaceLightmap(msurface_t *surf)
{
	int smax, tmax;
	byte *base;
	if (surf->flags & (SURF_DRAWSKY | SURF_DRAWTURB))
		return;
	if (pvr_lm_used <= 0)
		return;	/* vertex mode: no bake (see Begin) */

	/* DIAG: flagged texinfo reaching the static bake (sort should have
	 * excluded it) — print identity instead of dying inside R_BuildLightMap. */
	if (!surf->texinfo)
		Com_DPrintf("PVR bake: NULL texinfo surf %p\n", (void *)surf);
	if (surf->texinfo && (surf->texinfo->flags &
		(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP)))
	{
		Com_DPrintf("PVR bake: flagged surf %p idx %ld texinfo %p flags 0x%x extents %d %d surfFlags 0x%x\n",
			(void *)surf,
			(r_worldmodel && surf >= r_worldmodel->surfaces &&
			 surf < r_worldmodel->surfaces + r_worldmodel->numsurfaces) ?
				(long)(surf - r_worldmodel->surfaces) : -1L,
			(void *)surf->texinfo, surf->texinfo->flags,
			surf->extents[0], surf->extents[1], surf->flags);
	}

	smax = (surf->extents[0] >> PVR_LUXEL_SHIFT) + 1;
	tmax = (surf->extents[1] >> PVR_LUXEL_SHIFT) + 1;

	if ((smax <= 0) || (tmax <= 0) ||
	    (smax > PVR_LM_BLOCK) || (tmax > PVR_LM_BLOCK))
	{
		Com_Error(ERR_DROP, "%s: bad surface extents %dx%d",
				__func__, smax, tmax);
	}

	if (!PVR_LM_AllocBlock(smax, tmax, &surf->light_s, &surf->light_t))
	{
		/* Atlas full: upload it now (single-shot, frees its 64 KB RAM)
		 * and continue on a fresh one, mirroring the GL Upload/Init
		 * cycle. At most one atlas lives in zone RAM at a time. */
		if (!PVR_LM_SealAtlas(pvr_lm_used - 1))
		{
			Com_DPrintf("%s: atlas seal failed, staying in vertex mode\n",
				__func__);
			PVR_LM_FreeAll();
			return;
		}

		R_LMAtlasReset(pvr_lm_allocated, PVR_LM_BLOCK);

		if (!PVR_LM_AllocAtlas() ||
		    !PVR_LM_AllocBlock(smax, tmax, &surf->light_s, &surf->light_t))
		{
			/* Too many atlases (or OOM): drop the whole bake and stay
			 * in vertex mode instead of ERR_DROP (graceful on DC). The
			 * already-sealed atlases are released by FreeAll too. */
			Com_DPrintf("%s: atlas overflow, staying in vertex mode\n",
				__func__);
			PVR_LM_FreeAll();
			return;
		}
	}

	surf->lightmaptexturenum = pvr_lm_used - 1;
	surf->entity = NULL; /* static bake: no entity context */

	base = pvr_lm_ram[surf->lightmaptexturenum];
	base += (surf->light_t * PVR_LM_BLOCK + surf->light_s) * PVR_LM_RAM_BPP;

	R_SetCacheState(surf);
	R_BuildLightMap(surf, base, PVR_LM_BLOCK * PVR_LM_RAM_BPP, PVR_LM_RAM_BPP);
	PVR_LM_ApplyBakeScale(base, smax, tmax);
}

/* Pack one RGBA atlas to twiddled RGB565 VRAM (128x128 POT: twiddle-safe). */
static void *PVR_LM_UploadAtlas(const byte *rgba)
{
	size_t pixels = (size_t)PVR_LM_BLOCK * PVR_LM_BLOCK;
	uint16_t *packed;
	void *vram;
	size_t k;

	/* Prewarmed pack scratch preferred (see PVR_LM_PrewarmScratch);
	 * transient zone alloc only as fallback. */
	if (pvr_lm_pack)
	{
		packed = pvr_lm_pack;
	}
	else
	{
		packed = (uint16_t *)Z_TagMalloc(pixels * PVR_LM_BPP, TAG_RENDER_TEMP);
		if (!packed)
		{
			Com_Printf("PVR_LM_UploadAtlas: pack temp %u B alloc failed\n",
				(unsigned)(pixels * PVR_LM_BPP));
			return NULL;
		}
	}

	for (k = 0; k < pixels; k++)
	{
		packed[k] = PVR_PackRGB565Pixel(rgba[k * 4 + 0], rgba[k * 4 + 1], rgba[k * 4 + 2]);
	}

	vram = PVR_VramAllocStalePurge((unsigned)(pixels * PVR_LM_BPP));
	if (!vram)
	{
		Com_Printf("PVR_LM_UploadAtlas: VRAM alloc %u B failed (tracked %zu)\n",
			(unsigned)(pixels * PVR_LM_BPP), PVR_VramTrackedBytes());
		if (packed != pvr_lm_pack)
			Z_Free(packed);
		return NULL;
	}

	pvr_txr_load_ex(packed, (pvr_ptr_t)vram,
		PVR_LM_BLOCK, PVR_LM_BLOCK, PVR_TXRLOAD_16BPP);
	if (packed != pvr_lm_pack)
		Z_Free(packed);
	return vram;
}

/*
 * Seal one baked atlas: upload to VRAM, own its image slot, free the RAM
 * copy. Single-shot discipline: at most one atlas lives in zone RAM at a
 * time (plus the 64 KB pack temp, transient inside the upload), instead of
 * accumulating one 64 KB copy per atlas for the whole bake - on 16 MB
 * machines the accumulation OOMs mid-bake and drops everything baked so
 * far. Indices stay dense (seal order == bake order), so the
 * surf->lightmaptexturenum values assigned during the bake keep matching
 * the image slots.
 */
static qboolean
PVR_LM_SealAtlas(int idx)
{
	image_t *slot;
	void *vram = PVR_LM_UploadAtlas(pvr_lm_ram[idx]);

	if (!vram)
	{
		return false;
	}

	slot = R_FindFreeImage();
	if (!slot)
	{
		Com_Printf("PVR_LM_SealAtlas: no free image slot (numr_images=%i)\n",
			numr_images);
		PVR_VramFree(vram);
		return false;
	}

	Com_sprintf(slot->name, sizeof(slot->name), "***lm%d***", idx);
	slot->type = it_wall;
	slot->width = slot->height = PVR_LM_BLOCK;
	slot->upload_width = slot->upload_height = PVR_LM_BLOCK;
	slot->asset_width = slot->asset_height = PVR_LM_BLOCK;
	slot->scale_u = slot->scale_v = 1.0f;
	slot->sl = slot->tl = 0.0f;
	slot->sh = slot->th = 1.0f;
	slot->pvr_vram = vram;
	slot->pvr_fmt = PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_RGB565;
	slot->vram_bytes = PVR_VRAM_ROUND((size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_BPP);
	slot->registration_sequence = registration_sequence;
	pvr_lm_image[idx] = slot;

	if (pvr_lm_ram[idx] != pvr_lm_ram_cache)
		Z_Free(pvr_lm_ram[idx]);
	pvr_lm_ram[idx] = NULL;

	pvr_lm_resident++;

	return true;
}

void
LM_EndBuildingLightmaps(void)
{
	if (pvr_lm_used <= 0)
		return;

	/* Seal the last (possibly partial) atlas. Earlier ones were sealed
	 * eagerly as they filled, so zone RAM never held more than one at a
	 * time (plus the transient 64 KB pack buffer inside the upload). */
	if (!PVR_LM_SealAtlas(pvr_lm_used - 1))
	{
		Com_DPrintf("%s: atlas upload failed, staying in vertex mode\n",
			__func__);
		PVR_LM_FreeAll();
		return;
	}

	Com_DPrintf("PVR lightmaps: %d atlas(es) resident (%zu KB VRAM)\n",
		pvr_lm_resident, PVR_LightmapsVRAMBytes() / 1024);
}

/*
 * R_RebuildWorldLightmaps
 *
 * vid_restart tore down VRAM (and the RAM bake buffers were freed at
 * upload). Re-run the atlas construction from the preserved hunk data,
 * mirroring the GL rebuild. Self-guards on resident atlases (fresh load).
 */
void
R_RebuildWorldLightmaps(model_t *mod)
{
	int i, nsorted;
	msurface_t **sorted;

	if (!mod || mod->type != mod_brush)
		return;

	/* pvr_lightmaps 0: purge VRAM/RAM and stay vertex-lit (covers the
	 * 1->0 + vid_restart toggle; without a restart the stale VRAM from
	 * the previous bake persists). */
	if (!pvr_lightmaps || !pvr_lightmaps->value)
	{
		PVR_LM_FreeAll();
		return;
	}

	if (pvr_lm_resident > 0)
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

/* Called from the PVR R_Shutdown (vid_restart): VRAM died with the backend;
 * drop the RAM state too so the next registration bakes fresh. */
void PVR_LM_Shutdown(void)
{
	PVR_LM_FreeAll();
}

/*--------------------------------------------------------------------------
 * Per-frame dynamic lightmap atlas (lightmap mode only).
 *
 * Static atlases can't carry dlights (nothing is re-uploaded per frame),
 * and white vertex colors can't add light through a multiply blend. So
 * dirty surfaces (dlightframe == frame, r_dynamic on) get a block in a
 * dedicated 128x128 atlas rebuilt + re-uploaded every frame they are lit --
 * the GL dynamic-lightmap path (buffer 0), minus multitexture: dirty polys
 * are emitted in a second walk bound to this atlas, with UVs remapped from
 * the static block to the dynamic one (same 128-space, pure offset). Static
 * walk skips them (no double-apply). Past the r_dlights_surfsmax rebuild
 * budget (or OOM/full atlas) the extras fall back to the static block
 * (correct light, no dlight) instead of black.
 *------------------------------------------------------------------------*/

static int pvr_lm_dyn_alloc[PVR_LM_BLOCK];

/* Q3 dynamic mode (r_dynamic == 2): dlights skip the dynamic atlas
 * (blob + vertex paths own them); animated styles still bake here so
 * flicker keeps animating. The bake below suppresses dlights in this
 * mode (stashed dlightframe, GL regen parity). */
static qboolean
PVR_LM_Q3Dynamics(void)
{
	return r_dynamic && r_dynamic->value == 2;
}

void PVR_LM_BeginDynamic(void)
{
	/* Vertex mode owns dlights/styles per-vertex: drop any leftover
	 * dynamic copy (e.g. after toggling pvr_lightmaps 1->0); the gated
	 * AllocDynamic below won't reallocate it. */
	if (!PVR_StaticMultiplyActive())
	{
		/* Dynamic scratch normally aliases the static scratch; only
		 * free it if it was a separate fallback allocation. */
		if (pvr_lm_dyn_ram)
		{
			if (pvr_lm_dyn_ram != pvr_lm_ram_cache)
				Z_Free(pvr_lm_dyn_ram);
			pvr_lm_dyn_ram = NULL;
		}
		if (pvr_lm_dyn_packed_raw)
		{
			if (pvr_lm_dyn_packed_raw != pvr_lm_pack_raw)
				Z_Free(pvr_lm_dyn_packed_raw);
			pvr_lm_dyn_packed_raw = NULL;
			pvr_lm_dyn_packed = NULL;
		}
		if (pvr_lm_dyn_img)
		{
			PVR_FreeTexture(pvr_lm_dyn_img);
			Mem_Zero(pvr_lm_dyn_img, sizeof(*pvr_lm_dyn_img));
			pvr_lm_dyn_img = NULL;
		}
		pvr_lm_dyn_n = 0;
		pvr_lm_dyn_tmin = PVR_LM_BLOCK;
		pvr_lm_dyn_tmax = 0;
		pvr_lm_dyn_dead = false;
		pvr_lm_dyn_uploaded_n = -1;
		return;
	}
	R_LMDynBegin(pvr_lm_dyn_alloc, PVR_LM_BLOCK);
	pvr_lm_dyn_n = 0;
	pvr_lm_dyn_tmin = PVR_LM_BLOCK;
	pvr_lm_dyn_tmax = 0;
	pvr_lm_dyn_uploaded_n = -1;
}

qboolean PVR_LM_AllocDynamic(msurface_t *surf)
{
	byte *base;
	int smax, tmax;
	int limit;
	int df;

	/* Multiply-only: in vertex mode the base already carries dlights
	 * and styles per-vertex; baking here would draw them twice. The
	 * callers fall back to static emit (skipped without s_lightmap_pass,
	 * where the vertex base is already complete). */
	if (!PVR_StaticMultiplyActive())
		return false;

	if (pvr_lm_dyn_dead)
		return false;

	if (!surf)
		return false;

	/* Non-lit surfaces must never reach R_BuildLightMap (it ERR_DROPs
	 * on them): the static bake list excludes them, but the dyn
	 * callers (world/entity gates) only filtered TRANS33/66, letting
	 * WARP (and SKY by texinfo) brush surfaces through. */
	if (surf->texinfo && (surf->texinfo->flags &
		(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP)))
	{
		Com_DPrintf("%s: rejecting non-lit surface texinfo flags 0x%x image %s\n",
			__func__, surf->texinfo->flags,
			surf->texinfo->image ? surf->texinfo->image->name : "(null)");
		return false;
	}

	/* Rebuild budget (r_dlights_surfsmax): past the cap the caller falls
	 * back to the static block (safe, historical). */
	limit = PVR_LMDynSurfLimit();
	if (pvr_lm_dyn_n >= limit)
		return false;

	if (!pvr_lm_dyn_ram)
	{
		if (pvr_lm_ram_cache)
		{
			pvr_lm_dyn_ram = pvr_lm_ram_cache;
		}
		else
		{
			pvr_lm_dyn_ram = (byte *)Z_Malloc(
				(size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_RAM_BPP);
		}
		if (!pvr_lm_dyn_ram)
		{
			pvr_lm_dyn_dead = true;
			return false;
		}
	}

	/* First block of the frame owns a fresh atlas: clear gaps to white
	 * (modulate-neutral), not black. Same lesson as the static-atlas
	 * commit (gaps bleed into block edges under bilinear filtering);
	 * the dynamic atlas repacks from offset 0 every frame, so stale
	 * texels from the previous frame would bleed too. */
	if (pvr_lm_dyn_n == 0)
	{
		Mem_Set(pvr_lm_dyn_ram, 0xFF,
			(size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_RAM_BPP);
	}

	/* Skyline alloc against the dynamic atlas (shared single-write
	 * policy: refresh/r_lmdyn.c, records dlight_s/dlight_t). */
	if (!R_LMDynPlace(surf, pvr_lm_dyn_alloc, PVR_LM_BLOCK, PVR_LM_BLOCK))
		return false;          /* full: caller uses static */

	base = pvr_lm_dyn_ram +
		(surf->dlight_t * PVR_LM_BLOCK + surf->dlight_s) * PVR_LM_RAM_BPP;

	/* dlightframe == frame here, so the shared baker folds the dynamic
	 * lights in (same content GL uploads to its dynamic atlas). Q3 mode
	 * owns dlights in the blob pass: stash the marker for a style-only
	 * bake (GL regen parity), restore it right away for blob/vertex.
	 * NOTE: no R_SetCacheState here on purpose (mirrors the GLdc dynamic
	 * path): the style gate (LM_StyleMoved) compares against the BAKED
	 * values, and the static atlas IS the bake - so fallback-to-static is
	 * exactly correct whenever the gate is closed. Updating the cache
	 * would freeze dark phases after a single rebuilt frame. */
	df = surf->dlightframe;
	if (PVR_LM_Q3Dynamics())
		surf->dlightframe = 0;
	R_BuildLightMap(surf, base, PVR_LM_BLOCK * PVR_LM_RAM_BPP, PVR_LM_RAM_BPP);
	surf->dlightframe = df;
	smax = (surf->extents[0] >> PVR_LUXEL_SHIFT) + 1;
	tmax = (surf->extents[1] >> PVR_LUXEL_SHIFT) + 1;
	PVR_LM_ApplyBakeScale(base, smax, tmax);
	/* Dirty row range for the partial pack in UploadDynamic:
	 * rows [dlight_t, dlight_t + tmax) were just baked. */
	if (surf->dlight_t < pvr_lm_dyn_tmin)
		pvr_lm_dyn_tmin = surf->dlight_t;
	if (surf->dlight_t + tmax > pvr_lm_dyn_tmax)
		pvr_lm_dyn_tmax = surf->dlight_t + tmax;
	pvr_lm_dyn_n++;
	return true;
}

void PVR_LM_UploadDynamic(void)
{
	size_t pixels;
	int y, x;
	uint32_t sum;
	int umin, umax;

	if (pvr_lm_dyn_n <= 0 || pvr_lm_dyn_dead || !pvr_lm_dyn_ram)
	{
		/* Invalidate any previous-frame upload marker: a coincidental
		 * dyn_n equality must never make DynamicImage vouch for VRAM
		 * that this frame did not upload. */
		pvr_lm_dyn_uploaded_n = -1;
		return;
	}

	/* Same-frame duplicate upload: the entity multiply runs strictly
	 * after the world multiply with no allocation in between (see the
	 * declaration note), so the atlas on VRAM is already current. */
	if (pvr_lm_dyn_n == pvr_lm_dyn_uploaded_n)
		return;

	/* First lit frame: own the slot + VRAM (reused, re-uploaded in place
	 * every later lit frame -- no per-frame alloc). */
	if (!pvr_lm_dyn_img)
	{
		void *vram;
		pvr_lm_dyn_img = R_FindFreeImage();
		if (!pvr_lm_dyn_img)
		{
			pvr_lm_dyn_dead = true;
			return;
		}
		vram = PVR_VramAllocStalePurge(
			(unsigned)(PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_BPP));
		if (!vram)
		{
			Com_DPrintf("PVR lightmaps: dynamic atlas OOM, dlights stay vertex-less\n");
			Mem_Zero(pvr_lm_dyn_img, sizeof(*pvr_lm_dyn_img));
			pvr_lm_dyn_img = NULL;
			pvr_lm_dyn_dead = true;
			return;
		}
		Com_sprintf(pvr_lm_dyn_img->name, sizeof(pvr_lm_dyn_img->name),
			"***lmdyn***");
		pvr_lm_dyn_img->type = it_wall;
		pvr_lm_dyn_img->width = pvr_lm_dyn_img->height = PVR_LM_BLOCK;
		pvr_lm_dyn_img->upload_width = pvr_lm_dyn_img->upload_height = PVR_LM_BLOCK;
		pvr_lm_dyn_img->asset_width = pvr_lm_dyn_img->asset_height = PVR_LM_BLOCK;
		pvr_lm_dyn_img->scale_u = pvr_lm_dyn_img->scale_v = 1.0f;
		pvr_lm_dyn_img->sl = pvr_lm_dyn_img->tl = 0.0f;
		pvr_lm_dyn_img->sh = pvr_lm_dyn_img->th = 1.0f;
		pvr_lm_dyn_img->pvr_vram = vram;
		/* Linear VRAM layout (same convention as PVR_UploadTexture):
		 * 128x128 POT needs no stride register, UV 0..1 maps the
		 * full block, and the pass already samples with CLAMP. */
		pvr_lm_dyn_img->pvr_fmt = PVR_TXRFMT_NONTWIDDLED | PVR_TXRFMT_RGB565;
		pvr_lm_dyn_img->vram_bytes =
			PVR_VRAM_ROUND((size_t)PVR_LM_BLOCK * PVR_LM_BLOCK * PVR_LM_BPP);
		pvr_lm_dyn_img->registration_sequence = registration_sequence;
		/* Fresh VRAM: force the upload below (stale range/sum must
		 * never match). */
		pvr_lm_dyn_up_tmin = -1;
		pvr_lm_dyn_up_tmax = -1;
		pvr_lm_dyn_up_sum = 0;
	}

	pixels = (size_t)PVR_LM_BLOCK * PVR_LM_BLOCK;

	/* Persistent pack scratch, 32B-aligned for the SQ copy below
	 * (was Z_TagMalloc + Z_Free every lit frame: allocator churn
	 * on the managed heap). */
	if (!pvr_lm_dyn_packed)
	{
		if (pvr_lm_pack_raw && pvr_lm_pack)
		{
			pvr_lm_dyn_packed_raw = pvr_lm_pack_raw;
			pvr_lm_dyn_packed = pvr_lm_pack;
		}
		else
		{
			pvr_lm_dyn_packed_raw = (byte *)Z_TagMalloc(
				pixels * PVR_LM_BPP + PVR_VRAM_ALIGN, TAG_RENDERER);
			if (pvr_lm_dyn_packed_raw)
				pvr_lm_dyn_packed = (uint16_t *)(((uintptr_t)pvr_lm_dyn_packed_raw +
					PVR_VRAM_ALIGN) & ~(uintptr_t)PVR_VRAM_ALIGN);
		}
		if (!pvr_lm_dyn_packed_raw || !pvr_lm_dyn_packed)
		{
			/* Same latch as the other OOM exits: without it every
			 * frame retries the alloc while DynamicImage hands
			 * out never-uploaded VRAM as if it were current. */
			pvr_lm_dyn_dead = true;
			return;
		}
	}

	/* Pack only the rows baked this frame, plus a 1-row margin each
	 * side so bilinear border bleed samples fresh texels. The deferred
	 * emit samples exactly the placements recorded above, so untouched
	 * rows are never read this frame and keep their previous upload.
	 * Linear VRAM layout: the dirty rows are one contiguous chunk,
	 * copied below with a single SQ memcpy (no twiddle scatter).
	 * Empty range cannot happen with dyn_n > 0, but fall back to
	 * full pack if it ever does. */
	if (pvr_lm_dyn_tmax <= pvr_lm_dyn_tmin)
	{
		pvr_lm_dyn_tmin = 0;
		pvr_lm_dyn_tmax = PVR_LM_BLOCK;
	}
	umin = pvr_lm_dyn_tmin > 0 ? pvr_lm_dyn_tmin - 1 : 0;
	umax = pvr_lm_dyn_tmax < PVR_LM_BLOCK ? pvr_lm_dyn_tmax + 1 : PVR_LM_BLOCK;
	/* FNV-1a over the packed upload rows, accumulated inline (no
	 * extra pass). Static content between style steps (10Hz data
	 * at 30-60fps) checksums identical and skips the copy below. */
	sum = 2166136261u;
	for (y = umin; y < umax; y++)
	{
		byte *row = pvr_lm_dyn_ram + (size_t)y * PVR_LM_BLOCK * PVR_LM_RAM_BPP;
		uint16_t *dst = pvr_lm_dyn_packed + (size_t)y * PVR_LM_BLOCK;
		uint16_t px;

		for (x = 0; x < PVR_LM_BLOCK; x++)
		{
			px = PVR_PackRGB565Pixel(row[x * 4 + 0], row[x * 4 + 1], row[x * 4 + 2]);
			dst[x] = px;
			sum ^= px;
			sum *= 16777619u;
		}
	}
	if (umin == pvr_lm_dyn_up_tmin &&
	    umax == pvr_lm_dyn_up_tmax &&
	    sum == pvr_lm_dyn_up_sum)
	{
		/* VRAM already holds this exact content: skip the copy,
		 * mark current for the same-frame generation guard. Emits
		 * sample this frame's placements against identical texels. */
		pvr_lm_dyn_uploaded_n = pvr_lm_dyn_n;
		return;
	}
	pvr_lm_dyn_up_tmin = umin;
	pvr_lm_dyn_up_tmax = umax;
	pvr_lm_dyn_up_sum = sum;

	pvr_txr_load(pvr_lm_dyn_packed + (size_t)umin * PVR_LM_BLOCK,
		(pvr_ptr_t)((byte *)pvr_lm_dyn_img->pvr_vram +
			(size_t)umin * PVR_LM_BLOCK * PVR_LM_BPP),
		(size_t)(umax - umin) * PVR_LM_BLOCK * PVR_LM_BPP);
	/* Drain SQ posted writes before the TA samples these texels this
	   same frame (partial-upload flicker on HW; Flycast copies
	   instantly). Same guard as the ROQ texture upload. */
	sq_wait();
	pvr_lm_dyn_uploaded_n = pvr_lm_dyn_n;
}

image_t *PVR_LM_DynamicImage(void)
{
	/* Only vouch for VRAM this frame actually uploaded (or checksum-
	 * matched): a created-but-never-uploaded atlas (pack OOM) or a
	 * previous frame's texels would otherwise be sampled as current. */
	if (pvr_lm_dyn_n <= 0 || pvr_lm_dyn_uploaded_n != pvr_lm_dyn_n ||
	    !pvr_lm_dyn_img || !pvr_lm_dyn_img->pvr_vram)
		return NULL;
	return pvr_lm_dyn_img;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */
