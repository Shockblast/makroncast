/*
 * Makroncast - r_flare.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "r_flare.h"
#include "../../../common/header/memory.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

mk_flare_entry_t *r_flares = NULL;
int               r_numflares = 0;

/* Shared flare fade state + occlusion logic (renderer-agnostic). */
#define FLARE_FADE_RATE    0.2f
/* Hide debounce: a grazing ray flips blocked/clear nearly every frame
 * as the view moves, faster than any fade can smooth (visible shimmer).
 * Require this many CONSECUTIVE blocked traces before reporting hidden;
 * a single clear trace resets. Appearing stays immediate. Traces run 1
 * in FLARE_TRACE_EVERY frames, so 2 traced frames ~= 6 real frames. */
#define FLARE_HIDE_GRACE   2
/* Grace applies only to flares that are actually on screen: a hidden
 * flare (fade below this) reports blocked immediately, so a newly
 * revealed section never flashes its lights through walls during the
 * grace window. */
#define FLARE_GRACE_MINFADE 0.5f
float *r_flarefade = NULL;
uint8_t *r_flarehide = NULL;

/* Staggered LOS cache: an SV_Trace per flare per frame dominates
 * the flare pass (~1.8ms for ~30 flares on SH-4). The fade + hide-grace
 * already smooth transitions, so the occlusion target is recomputed 1 in
 * 3 frames per flare (round-robin by index) and reused in between.
 * r_framecount (bumped per R_RenderFrame in both backends) drives the
 * stagger. Reset in R_ClearFlares (per map load). */
static float *s_flare_target = NULL;
static int *s_flare_target_frame = NULL;

/* Per-map dynamic block: entries + fade + target + target_frame + hide,
 * 45 B/entry, freed on map change (no permanent heap or BSS). */
#define FLARE_BLOCK_BYTES(cap) ((size_t)(cap) * (sizeof(mk_flare_entry_t) + \
	2 * sizeof(float) + sizeof(int) + sizeof(uint8_t)))
static byte *s_flare_block = NULL;
static int s_flare_capacity = 0;
#define FLARE_TRACE_EVERY 3
/* Billboard sphere radius factor for frustum culling (below): the
 * camera-facing quad's corners sit at size*sqrt(2) from the origin, so
 * 1.5x always contains it -- a culled flare can never pop at a screen
 * edge, it just skips work. */
#define FLARE_CULL_RADIUS 1.5f

static qboolean R_FlareCulled(const mk_flare_entry_t *fl, float dist);

image_t *r_flaretexs[MAX_FLARE_TEX];
int      r_numflaretex = 0;
image_t *r_lenstexs[MAX_FLARE_TEX];
int      r_numlenstex = 0;
static int r_flaretex_generation = -1;

/* Float/state defaults; Mem_Set32 works on 32-bit element counts. */
#define FLARE_FADE_ONE_BITS     0x3F800000u      /* 1.0f (IEEE 754) */
#define FLARE_TARGET_FRAME_INIT (-1000000)
#define FLARE_TARGET_FRAME_BITS ((uint32_t)FLARE_TARGET_FRAME_INIT)

void R_FlareResetState(void) {
	size_t n;

	if (s_flare_capacity <= 0 || !r_flarefade)
		return;
	n = (size_t)s_flare_capacity;
	/* Fade starts at 0 like the old R_ClearFlares: hidden/distant flares
	 * must not start fully visible and fade out over the first frames. */
	Mem_Zero(r_flarefade, n * sizeof(*r_flarefade));
	Mem_Set32(s_flare_target, FLARE_FADE_ONE_BITS, n);
	Mem_Set32(s_flare_target_frame, FLARE_TARGET_FRAME_BITS, n);
	Mem_Set(r_flarehide, 0, n);
}

qboolean R_FlareReserve(int capacity) {
	byte *block;
	mk_flare_entry_t *entries;
	float *fade, *target;
	int *target_frame;
	uint8_t *hide;
	int old_cap;
	size_t n_new;

	if (capacity < 0)
		capacity = 0;
	if (capacity > MAX_FLARES)
		capacity = MAX_FLARES;
	if (capacity <= s_flare_capacity)
		return true;
	if (capacity == 0)
		return true;

	/* Non-zeroing tagged alloc: every byte is initialised below
	 * (old state copied, new slots zeroed/defaulted). */
	block = (byte *)Mem_AllocTagged(FLARE_BLOCK_BYTES(capacity), TAG_RENDERER);
	if (!block)
		return false;

	entries = (mk_flare_entry_t *)block;
	fade = (float *)(block + (size_t)capacity * sizeof(mk_flare_entry_t));
	target = (float *)(block + (size_t)capacity *
		(sizeof(mk_flare_entry_t) + sizeof(float)));
	target_frame = (int *)(block + (size_t)capacity *
		(sizeof(mk_flare_entry_t) + 2 * sizeof(float)));
	hide = block + (size_t)capacity *
		(sizeof(mk_flare_entry_t) + 2 * sizeof(float) + sizeof(int));

	old_cap = s_flare_capacity;
	if (old_cap > 0 && s_flare_block) {
		Mem_Copy(entries, r_flares, (size_t)old_cap * sizeof(*entries));
		Mem_Copy(fade, r_flarefade, (size_t)old_cap * sizeof(*fade));
		Mem_Copy(target, s_flare_target, (size_t)old_cap * sizeof(*target));
		Mem_Copy(target_frame, s_flare_target_frame,
			(size_t)old_cap * sizeof(*target_frame));
		Mem_Copy(hide, r_flarehide, (size_t)old_cap * sizeof(*hide));
	} else {
		old_cap = 0;
	}

	if (capacity > old_cap) {
		n_new = (size_t)(capacity - old_cap);
		Mem_Zero(entries + old_cap, n_new * sizeof(*entries));
		Mem_Zero(fade + old_cap, n_new * sizeof(*fade));
		Mem_Set32(target + old_cap, FLARE_FADE_ONE_BITS, n_new);
		Mem_Set32(target_frame + old_cap, FLARE_TARGET_FRAME_BITS, n_new);
		Mem_Set(hide + old_cap, 0, n_new);
	}

	if (s_flare_block)
		Mem_Free(s_flare_block);

	s_flare_block = block;
	s_flare_capacity = capacity;
	r_flares = entries;
	r_flarefade = fade;
	s_flare_target = target;
	s_flare_target_frame = target_frame;
	r_flarehide = hide;
	return true;
}

void R_InitFlares(void) {
	R_ClearFlares();
}

void R_ClearFlares(void) {
	if (s_flare_block)
		Mem_Free(s_flare_block);
	s_flare_block = NULL;
	s_flare_capacity = 0;
	r_flares = NULL;
	r_flarefade = NULL;
	r_flarehide = NULL;
	s_flare_target = NULL;
	s_flare_target_frame = NULL;
	r_numflares = 0;
}

void R_LoadMapFlares(const char *mapname) {
	char name[MAX_QPATH];
	byte *buffer = NULL;
	int len;
	mk_flare_header_t hdr;
	const byte *entries;
	int count, i;

	R_ClearFlares();

	if (!mapname || !mapname[0])
		return;

#ifdef FLARE_EDITOR
	ED_NoteMap(mapname);

	/* Editor builds prefer the curated JSON; binary is the fallback. */
	if (ED_LoadFlares(mapname))
		return;
#endif

	Com_sprintf(name, sizeof(name), "maps/%s.flare", mapname);
	len = FS_LoadFile(name, (void **)&buffer);

	if (len < (int)sizeof(mk_flare_header_t) || !buffer) {
		if (buffer)
			FS_FreeFile(buffer);
		return;
	}

	Mem_Copy(&hdr, buffer, sizeof(hdr));

	if (memcmp(hdr.magic, MK_FLARE_MAGIC, 4) != 0 ||
	    hdr.version != MK_FLARE_VERSION || hdr.reserved != 0) {
		Com_DPrintf("[FLARE] Corrupt file or incompatible version: %s\n", name);
		FS_FreeFile(buffer);
		return;
	}

	count = (int)hdr.num_flares;
	if (count > MAX_FLARES ||
	    len != (int)(sizeof(mk_flare_header_t) +
		(size_t)count * sizeof(mk_flare_entry_v2_t))) {
		Com_DPrintf("[FLARE] Inconsistent file size: %s\n", name);
		FS_FreeFile(buffer);
		return;
	}

	if (count <= 0) {
		FS_FreeFile(buffer);
		return;
	}

	if (!R_FlareReserve(count)) {
		Com_DPrintf("[FLARE] Out of memory for %d flares: %s\n", count, name);
		FS_FreeFile(buffer);
		return;
	}

	entries = buffer + sizeof(mk_flare_header_t);
	for (i = 0; i < count; i++) {
		mk_flare_entry_v2_t src;
		mk_flare_entry_t *dst = &r_flares[i];
		float nx, ny, nz, nlen;

		Mem_Copy(&src, entries + (size_t)i * sizeof(src), sizeof(src));
		dst->origin[0] = (float)src.origin[0] * 0.25f;
		dst->origin[1] = (float)src.origin[1] * 0.25f;
		dst->origin[2] = (float)src.origin[2] * 0.25f;
		dst->color[0] = src.color[0];
		dst->color[1] = src.color[1];
		dst->color[2] = src.color[2];
		dst->size = src.size;
		dst->cluster = src.cluster;
		dst->flags = (uint16_t)src.flags;

		nx = (float)src.normal[0] / 127.0f;
		ny = (float)src.normal[1] / 127.0f;
		nz = (float)src.normal[2] / 127.0f;
		nlen = sqrtf(nx * nx + ny * ny + nz * nz);
		if (nlen > 1e-6f) {
			nx /= nlen;
			ny /= nlen;
			nz /= nlen;
		} else {
			nx = 0.0f;
			ny = 0.0f;
			nz = 1.0f;
		}
		dst->normal[0] = nx;
		dst->normal[1] = ny;
		dst->normal[2] = nz;
	}

	r_numflares = count;
	Com_DPrintf("[FLARE] Loaded %d light flares from %s\n", r_numflares, name);

	FS_FreeFile(buffer);
}

qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare) {
	return flare ? true : false;
}

/*
 * Optional cooked texture probe: ask the filesystem before R_FindImage so
 * the next variant's expected miss doesn't emit "FS_LoadFile: open failed"
 * + "LoadPVR: FS_LoadFile failed" on every renderer init. On DC the
 * extensionless R_FindImage resolves to .pvr, so probe that exact name.
 * PC always allows the lookup (its loader has no missing-file spam).
 */
static qboolean
R_FlareVariantExists(const char *name)
{
#ifdef PLATFORM_DC
	char pvr_name[MAX_QPATH];

	Com_sprintf(pvr_name, sizeof(pvr_name), "%s.pvr", name);
	return FS_FileExists(pvr_name);
#else
	(void)name;
	return true;
#endif
}

/*
 * R_LoadFlareTextures
 *
 * Resets the lazy variant cache whenever the image manager is rebuilt
 * (vid_restart bumps R_GetImageGeneration). Variants are loaded on demand
 * by R_FlareTextureFor/R_LensTextureFor (slot N -> sprites/f_flareN /
 * sprites/f_lensN), so only the textures actually selected by the cvar or
 * by per-map .flare flags ever reach VRAM. The variants stay it_pic so
 * R_FreeUnusedImages never purges them between map registrations.
 */
void R_LoadFlareTextures(void)
{
	int i;

	if (r_flaretex_generation == R_GetImageGeneration())
		return;

	r_flaretex_generation = R_GetImageGeneration();
	r_numflaretex = 0;
	r_numlenstex = 0;
	for (i = 0; i < MAX_FLARE_TEX; i++)
	{
		r_flaretexs[i] = NULL;
		r_lenstexs[i] = NULL;
	}
}

/*
 * Load one variant. A missing variant falls back to slot 0 (and slot 0 to
 * r_notexture), stored in the requested slot so the failed probe is not
 * repeated. Callers always get a non-NULL image once loaded (or
 * r_notexture when no sprite exists at all).
 */
static image_t *
R_FlareLoadSlot(int variant)
{
	image_t *img;
	char name[MAX_QPATH];

	if (variant < 0 || variant >= MAX_FLARE_TEX)
		variant = 0;
	if (r_flaretexs[variant])
		return r_flaretexs[variant];

	Com_sprintf(name, sizeof(name), "sprites/f_flare%d", variant);
	img = R_FlareVariantExists(name) ? R_FindImage(name, it_pic) : NULL;
	if (!img)
	{
		if (variant != 0)
		{
			Com_Printf("[FLARE] Missing %s, falling back to variant 0\n",
				name);
			img = R_FlareLoadSlot(0);
		}
		else
		{
			img = r_notexture;
		}
	}
	else
	{
		Com_DPrintf("[FLARE] Loaded %s\n", name);
	}
	r_flaretexs[variant] = img;
	if (img && img != r_notexture)
		r_numflaretex++;
	return img;
}

static image_t *
R_LensLoadSlot(int variant)
{
	image_t *img;
	char name[MAX_QPATH];

	if (variant < 0 || variant >= MAX_FLARE_TEX)
		variant = 0;
	if (r_lenstexs[variant])
		return r_lenstexs[variant];

	Com_sprintf(name, sizeof(name), "sprites/f_lens%d", variant);
	img = R_FlareVariantExists(name) ? R_FindImage(name, it_pic) : NULL;
	if (!img)
	{
		if (variant != 0)
		{
			Com_Printf("[FLARE] Missing %s, falling back to variant 0\n",
				name);
			img = R_LensLoadSlot(0);
		}
		else
		{
			/* No lens variant at all: reuse glow variant 0 (same
			 * fallback as the old probe-all loader). */
			img = R_FlareLoadSlot(0);
		}
	}
	else
	{
		Com_DPrintf("[FLARE] Loaded %s\n", name);
	}
	r_lenstexs[variant] = img;
	if (img && img != r_notexture)
		r_numlenstex++;
	return img;
}

/* cvar selector: -1 = auto (per-flare flags), 0..MAX_FLARE_TEX-1 = variant
 * index (0 = f_flare0, 1 = f_flare1, ...). Clamped here so a hand-edited
 * config can never index out. */
static int
R_FlareForcedVariant(const cvar_t *cv)
{
	int v;

	if (!cv)
		return -1;
	v = (int)cv->value;
	if (v < -1)
		v = -1;
	else if (v >= MAX_FLARE_TEX)
		v = MAX_FLARE_TEX - 1;
	return v;
}

/*
 * Per-entry variant selectors. fl->flags carries the variant index
 * (written by cook_flares.py and the editor, 0 by default); the cvar
 * overrides it when >= 0. Out-of-range flags fall back to variant 0.
 */
image_t *
R_FlareTextureFor(const mk_flare_entry_t *fl)
{
	int forced, idx;

	R_LoadFlareTextures();
	forced = R_FlareForcedVariant(r_flare_variant);
	if (!fl && forced < 0)
		return r_notexture;
	if (forced >= 0)
		idx = forced;
	else if (fl && fl->flags < MAX_FLARE_TEX)
		idx = (int)fl->flags;
	else
		idx = 0;
	return R_FlareLoadSlot(idx);
}

image_t *
R_LensTextureFor(const mk_flare_entry_t *fl)
{
	int forced, idx;

	R_LoadFlareTextures();
	forced = R_FlareForcedVariant(r_lens_variant);
	if (!fl && forced < 0)
		return r_notexture;
	if (forced >= 0)
		idx = forced;
	else if (fl && fl->flags < MAX_FLARE_TEX)
		idx = (int)fl->flags;
	else
		idx = 0;
	return R_LensLoadSlot(idx);
}

/* A ray leaving a brush from inside never registers the exit surface as
 * a hit: CM_ClipBoxToBrush only scores "enter" crossings and flags
 * startsolid. That also covers brush-model liquids (func_water, e.g.
 * base3's acid pool), which CM_PointContents(start, 0) never reports
 * because they live in a submodel, not the world BSP. Trace back from
 * the target to catch the surface crossed; opaque liquids (no
 * SURF_TRANS) hide the flare, translucent ones stay see-through. */
static qboolean
R_FlareTraceSurfaceOpaque(const trace_t *tr)
{
	if (tr->fraction >= 1.0f)
		return false;
	if ((tr->contents & MASK_WATER) && tr->surface &&
	    (tr->surface->flags & (SURF_TRANS33 | SURF_TRANS66)))
		return false;
	return true;
}

/*
 * World-LOS probe for one flare (shared by both backends through
 * R_FlareOcclusionTarget below).
 *
 * Prefers the server collision world (SV_Trace: world + entity hulls,
 * so moving brushes, elevators/doors and entities occlude too). During
 * demo/cinematic/pic playback -- and mid map-change -- there is no
 * server world (SV_SpawnServer loads an empty map for ss_demo and
 * friends), so it falls back to the client's own collision model
 * (loaded from the demo's svc_serverdata for prediction): world hull
 * only, but exact for static geometry. The map-name guard keeps
 * transition frames honest: if the collision map isn't the rendered
 * one (or nothing is loaded), occlusion can't be proven, so the flare
 * stays visible exactly like before this fallback existed.
 */
static qboolean
R_FlareTraceBlocked(const vec3_t start, const vec3_t end)
{
	typedef struct edict_s edict_t;
	extern trace_t SV_Trace(
						const vec3_t start,
						const vec3_t mins,
						const vec3_t maxs,
						const vec3_t end,
						const edict_t *passedict,
						int contentmask
					);
	extern qboolean SV_WorldReady(void);
	trace_t tr;
	const char *cmname;

	if (SV_WorldReady())
	{
		tr = SV_Trace(start, vec3_origin, vec3_origin, end, NULL,
				MASK_VISIBILITY);
		if (tr.fraction < 1.0f)
			return true;
		if (!tr.startsolid)
			return false;
		tr = SV_Trace(end, vec3_origin, vec3_origin, start, NULL,
				MASK_VISIBILITY);
		return R_FlareTraceSurfaceOpaque(&tr);
	}

	/* No server world (demo/cinematic/pic/map change): client
	   fallback, world hull only. */
	if (!r_worldmodel || !r_worldmodel->name[0])
		return false;
	cmname = CM_GetMapName();
	if (!cmname || !cmname[0] || strcmp(cmname, r_worldmodel->name) != 0)
		return false;
	tr = CM_BoxTrace(start, end, vec3_origin, vec3_origin, 0,
			MASK_VISIBILITY);
	if (tr.fraction < 1.0f)
		return true;
	if (!tr.startsolid)
		return false;
	tr = CM_BoxTrace(end, start, vec3_origin, vec3_origin, 0,
			MASK_VISIBILITY);
	return R_FlareTraceSurfaceOpaque(&tr);
}

/*
 * R_FlareOcclusionTarget
 *
 * Returns the desired fade level (0..1) for a flare. Cheap gates first,
 * expensive LOS trace last:
 *   0. Distance (r_flare_dist, 0 = unlimited): past it the target is 0.
 *   1. Frustum (R_FlareCulled): off-screen billboards skip everything;
 *      the per-frame fade decays them out and back in smoothly.
 *   2. PVS: if the flare's leaf cluster is not reachable from the viewer's
 *      cluster the flare is considered hidden and fades out.
 *   3. LOS: traces a ray from the viewer to a point 1 unit in front of the
 *      emitting surface (R_FlareTraceBlocked: server world with entity
 *      hulls when available, client world hull during demo / cinematic /
 *      pic playback). If anything is between the viewer and that point -
 *      a wall when the viewer is on its back side, or any moving brush
 *      (elevator/door) or entity - the flare is hidden. This removes the
 *      through-wall glow that coarse PVS cannot catch and keeps moving
 *      geometry from leaving a glowing halo around itself.
 */
float R_FlareOcclusionTarget(const mk_flare_entry_t *fl, float dist)
{
	int idx = (r_flares && r_numflares > 0 &&
		fl >= r_flares && fl < r_flares + r_numflares)
		? (int)(fl - r_flares) : -1;
	float result;
	vec3_t end;
	qboolean blocked;

	/* Staggered LOS: each flare retraces 1 in FLARE_TRACE_EVERY frames,
	 * round-robin by index so the traces spread evenly (no spike frame).
	 * A fresh target (traced at least once) is reused in between; the
	 * fade smooths the <=3-frame staleness. Skips PVS + trace alike. */
	if (idx >= 0 && s_flare_target_frame[idx] >= 0 &&
	    (r_framecount + idx) % FLARE_TRACE_EVERY != 0)
		return s_flare_target[idx];

	/* r_flare_dist gate first: a flare past the distance fades to 0
	 * anyway, so skip the PVS + LOS work entirely. Mirrors the PVS-gate
	 * path below: direct 0 store, no hide-grace bookkeeping. */
	if (r_flare_dist && r_flare_dist->value > 0.0f &&
	    dist > r_flare_dist->value)
	{
		result = 0;
		goto store;
	}

	/* Frustum cull (shared helper below): off-screen billboards skip
	 * the LOS trace; the per-frame fade below decays them out and back
	 * in smoothly, so culled-then-visible transitions never pop. */
	if (R_FlareCulled(fl, dist))
	{
		Metrics_AccumulateCount("R_FlareCull", 1);
		result = 0;
		goto store;
	}

	/* PVS gate */
	if (r_worldmodel && r_worldmodel->vis && (r_viewcluster >= 0) &&
		(fl->cluster < r_worldmodel->vis->numclusters))
	{
		const byte *pvs = Mod_ClusterPVS(r_viewcluster, r_worldmodel);

		if (!(pvs[fl->cluster >> 3] & (1 << (fl->cluster & 7)))) {
			result = 0;
			goto store;
		}
	}

	/* LOS raycast, 1 unit in front of the emitting surface (fl->origin
	   sits 2 units out). R_FlareTraceBlocked prefers the server world
	   (entity hulls included); without one (demos) it falls back to
	   the client's collision model. */
	VectorMA(fl->origin, -1.0f, fl->normal, end);
	blocked = R_FlareTraceBlocked(r_origin, end);

	if (blocked) {
		/* Debounce: a grazing ray flips blocked/clear nearly
		 * every frame; hide only when it stays blocked. But
		 * only shown flares earn grace -- a hidden one (fade
		 * below threshold, e.g. a just-revealed section)
		 * hides instantly instead of flashing through the
		 * wall for the grace window. Saturates (never wraps
		 * back to visible). */
		if (idx >= 0) {
			if (r_flarefade[idx] < FLARE_GRACE_MINFADE)
				r_flarehide[idx] = FLARE_HIDE_GRACE;
			else if (r_flarehide[idx] < FLARE_HIDE_GRACE)
				r_flarehide[idx]++;
			if (r_flarehide[idx] < FLARE_HIDE_GRACE)
			{
				result = 1;
				goto store;
			}
		}
		result = 0;
		goto store;
	}

	/* Any call that gets here saw a clear ray: end of a blocked streak. */
	if (idx >= 0)
		r_flarehide[idx] = 0;

	result = 1.0f;

store:
	if (idx >= 0)
	{
		s_flare_target[idx] = result;
		s_flare_target_frame[idx] = r_framecount;
	}

	return result;
}

/*
 * Shared lens-ghost table + math (single source of truth for the GL and
 * PVR backends; previously duplicated byte-for-byte in gl_flare.c and
 * pvr_flare.c). All float-only: no double constants/functions, so the
 * SH-4 compiler can never schedule an FPU op inside an FTRV/FIPR PR=1
 * window (see AGENTS.md pitfalls).
 *
 * Per-row columns (see r_lens_ghost_t in r_flare.h):
 *   factor - screen position along the flare->center axis as
 *            flare_ndc * factor (1.0 sits on the flare, <1 pulls toward
 *            screen center, <0 crosses to the opposite side);
 *   scale  - ghost size relative to the main glow billboard
 *            (gsize = size * scale, floored to 1.0);
 *   alpha  - base translucency, multiplied by the occlusion fade and
 *            the r_lens_dist distance fade.
 */
const r_lens_ghost_t r_lens_ghosts[R_LENS_MAX_GHOSTS] = {
	{  1.20f, 0.10f, 0.28f },
	{  0.80f, 0.15f, 0.30f },
	{  0.40f, 0.30f, 0.42f },
	{ -0.25f, 0.20f, 0.42f },
};

float
R_FlareBillboardSize(const mk_flare_entry_t *fl, float dist)
{
	if (!fl)
		return 0.0f;
	return dist * ((float)fl->size * 0.005f);
}

/*
 * Frustum cull for one flare billboard (shared by both backends through
 * R_FlareOcclusionTarget above, which runs before any PVS/LOS work).
 * Gated by r_cull like every other frustum test (r_cull 0 disables all
 * culling). The sphere always contains the camera-facing quad
 * (FLARE_CULL_RADIUS covers the half-diagonal), so a culled flare can
 * never pop at a screen edge -- it just skips the trace. Behind-camera
 * points are culled explicitly: the 4 frustum side planes form an
 * infinite double wedge and never reject them on their own.
 */
static qboolean
R_FlareCulled(const mk_flare_entry_t *fl, float dist)
{
	vec3_t mins, maxs, d;
	float r;

	if (!r_cull || !r_cull->value)
		return false;
	if (!fl)
		return true;
	/* fully behind the camera plane (grazing quads fall through to the
	 * box test; near-plane crossings are clipped at emit, never dropped
	 * mid-strip, so no TA desync is possible either way) */
	VectorSubtract(fl->origin, r_origin, d);
	r = R_FlareBillboardSize(fl, dist) * FLARE_CULL_RADIUS;
	if (DotProduct(d, vpn) < -r)
		return true;
	mins[0] = fl->origin[0] - r;
	mins[1] = fl->origin[1] - r;
	mins[2] = fl->origin[2] - r;
	maxs[0] = fl->origin[0] + r;
	maxs[1] = fl->origin[1] + r;
	maxs[2] = fl->origin[2] + r;
	return R_CullBox(mins, maxs, frustum);
}

float
R_FlareUpdateFade(int idx, float target)
{
	float fade;

	if (idx < 0 || idx >= r_numflares || !r_flarefade)
		return target;
	fade = r_flarefade[idx];
	fade += (target - fade) * FLARE_FADE_RATE;
	r_flarefade[idx] = fade;
	return fade;
}

float
R_LensDistFade(float dist)
{
	float dmax = r_lens_dist ? r_lens_dist->value : 512.0f;

	/* Smooth fade over the last quarter of the range so lenses don't
	   pop in and out at the r_lens_dist boundary. */
	if (dmax <= 0.0f)
		return 1.0f;
	return Q_max(0.0f, Q_min(1.0f, (dmax - dist) / (dmax * 0.25f)));
}

float
R_LensIntensity(void)
{
	return r_lens_intens ? r_lens_intens->value : 1.0f;
}

void
R_LensGhostParams(int k, float size, float fade, float dist,
		float *gsize_out, float *alpha_out)
{
	float gsize = 1.0f, alpha = 0.0f;

	if (k >= 0 && k < R_LENS_MAX_GHOSTS)
	{
		gsize = size * r_lens_ghosts[k].scale;
		/* Minimum-size floor so the smallest lenses don't vanish when
		   the viewer gets close and the dist-proportional size
		   collapses. */
		if (gsize < 1.0f)
			gsize = 1.0f;
		alpha = fade * r_lens_ghosts[k].alpha * R_LensDistFade(dist);
	}

	if (gsize_out)
		*gsize_out = gsize;
	if (alpha_out)
		*alpha_out = alpha;
}

qboolean
R_ComputeLensGhostPos(const vec3_t origin, float factor, vec3_t gp_out)
{
	vec3_t view;
	float z, halfx, halfy, nx, ny;

	VectorSubtract(origin, r_origin, view);
	z = DotProduct(view, vpn);
	if (z <= 0.0f)
		return false;

	halfx = tanf(r_newrefdef.fov_x * (float)M_PI / 360.0f);
	halfy = tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f);
	nx = DotProduct(view, vright) / (z * halfx);
	ny = DotProduct(view, vup) / (z * halfy);

	gp_out[0] = r_origin[0] + vpn[0] * z
		+ vright[0] * (nx * factor * z * halfx)
		+ vup[0] * (ny * factor * z * halfy);
	gp_out[1] = r_origin[1] + vpn[1] * z
		+ vright[1] * (nx * factor * z * halfx)
		+ vup[1] * (ny * factor * z * halfy);
	gp_out[2] = r_origin[2] + vpn[2] * z
		+ vright[2] * (nx * factor * z * halfx)
		+ vup[2] * (ny * factor * z * halfy);
	return true;
}