/*
 * Makroncast - pvr_alias.c
 *
 * Alias (MD2) model rendering for the native PVR renderer.
 *
 * Shared helpers (r_alias.c): R_LerpVerts fills the lerped float stream,
 * R_CullAliasModel culls + validates. Per entity the world MVP is restored and
 * the object transform post-multiplied (PVR_SetupEntityMatrices), so the lerped
 * model-space verts map straight to the screen via a single FTRV. The MD2
 * glcommand list drives the emit (triangle strips/fans) with per-vertex
 * directional lighting (shadedots * shadelight) -- same shading as gl_mesh.c.
 *
 * Near-plane: any primitive with a vertex behind the near plane is dropped
 * (entities pop when the camera is inside them, but the TA never hangs). The
 * view weapon (RF_WEAPONMODEL) is not handled.
 */

#include "pvr_local.h"
#ifdef WITH_MCMD2
#include "../../../common/header/mcmd.h"
#endif
#include "../../../common/header/memory.h"
#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <math.h>
#include <string.h>

#define PVR_NUM_BEAM_SEGS 6

typedef struct {
	float x, y, z;
	uint32_t argb;
} pvr_alias_scr_t;

static mem_buffer_t s_lerp_buf = NULL;
static mem_buffer_t s_clip_buf = NULL;
static mem_buffer_t s_scr_buf = NULL;
static float *s_lerp = NULL;
static shz_vec4_t *s_clip = NULL; /* per-unique-vert clip coords (hoisted:
				     * glcmd index stream repeats shared
				     * verts ~2x, so per-index FTRV here
				     * recomputes the same transform) */
static pvr_alias_scr_t *s_scr = NULL; /* per-unique-vert screen x/y/z + ARGB */
static byte *s_vis = NULL;            /* per-unique-vert near-plane bit */
static byte *s_maskseen = NULL;       /* masked-glow visited bits */
static int s_scratch_verts = 0;       /* capacity of the scratch buffers */

/* Stock models top out at 936 vertices; start at 1024 so the common case
 * allocates half the old MAX_VERTS=2048 scratch. Larger mods grow on demand
 * up to MAX_VERTS. */
#define PVR_ALIAS_SCRATCH_STEP 256

/* Light LUT breakeven threshold. The full LUT costs a fixed 256 packs per
 * entity + 1 lookup per vert; the direct path costs ~1 pack per vert.
 * Below this nverts the lazy per-normal cache wins (or ties) and avoids
 * filling all 256 entries for nothing: items and small/medium models use
 * it; only the largest models build the full LUT. */
#define PVR_ALIAS_LUT_MIN	384

#if ENABLE_METRICS
/* Hot-counter ids (per-prim/per-vert callsites): resolved once, counted
 * by id. A registry scan per prim cost more than the prim itself. */
static int mid_prims = -1;
static int mid_idx = -1;
static int mid_drop = -1;
static int mid_clip = -1;
static int mid_fanfast = -1;
static int mid_glowfan = -1;
static int mid_glowverts = -1;
static int mid_distcull = -1;

static void
PVR_MetricCount(int *id, const char *name, uint64_t n)
{
	if (*id < 0)
		*id = Metrics_CounterId(name);
	Metrics_CountById(*id, n);
}
#else
#define PVR_MetricCount(id, name, n) ((void)(n))
#endif

/* Alias scratch in the managed heap (named buffers, renderer lifetime,
 * OOM path below skips draw). Sized to the largest num_xyz actually drawn
 * instead of always MAX_VERTS (2048): stock max is 936, so the initial
 * 1024-vert allocation halves the old ~96 KB scratch; higher mods grow on
 * demand via Mem_BufferResize up to MAX_VERTS. s_vis/s_maskseen ride in
 * the tail of the s_scr buffer (no permanent BSS arrays). */
qboolean
PVR_AliasScratch(int nverts)
{
	int cap;
	size_t lerp_sz, clip_sz, scr_sz;
	size_t lerp_max, clip_max, scr_max;
	byte *base;
	uintptr_t aligned;

	if (nverts <= 0 || nverts > MAX_VERTS)
		return false;

	if (s_lerp && s_clip && s_scr && s_vis && s_maskseen &&
		(s_scratch_verts >= nverts))
		return true;

	cap = s_scratch_verts ? s_scratch_verts : PVR_ALIAS_SCRATCH_INIT;
	if (cap > MAX_VERTS)
		cap = MAX_VERTS;
	if (cap < nverts)
	{
		cap = (nverts + PVR_ALIAS_SCRATCH_STEP - 1) &
			~(PVR_ALIAS_SCRATCH_STEP - 1);
		if (cap > MAX_VERTS)
			cap = MAX_VERTS;
	}
	if (cap < nverts)
		return false;

	lerp_sz = sizeof(float) * 4 * (size_t)cap;
	clip_sz = sizeof(shz_vec4_t) * (size_t)cap + 16;
	scr_sz = sizeof(pvr_alias_scr_t) * (size_t)cap + 16 +
		(size_t)cap * 2;
	lerp_max = sizeof(float) * 4 * (size_t)MAX_VERTS;
	clip_max = sizeof(shz_vec4_t) * (size_t)MAX_VERTS + 16;
	scr_max = sizeof(pvr_alias_scr_t) * (size_t)MAX_VERTS + 16 +
		(size_t)MAX_VERTS * 2;

	if (!s_lerp_buf)
	{
		s_lerp_buf = Mem_BufferCreateDynamic("pvr_alias_lerp", lerp_sz,
			lerp_max, TAG_RENDERER);
	}
	else if (Mem_BufferSize(s_lerp_buf) < lerp_sz &&
		Mem_BufferResize(s_lerp_buf, lerp_sz) != 0)
	{
		return false;
	}
	if (s_lerp_buf)
		s_lerp = Mem_BufferData(s_lerp_buf);

	if (!s_clip_buf)
	{
		s_clip_buf = Mem_BufferCreateDynamic("pvr_alias_clip", clip_sz,
			clip_max, TAG_RENDERER);
	}
	else if (Mem_BufferSize(s_clip_buf) < clip_sz &&
		Mem_BufferResize(s_clip_buf, clip_sz) != 0)
	{
		return false;
	}
	if (s_clip_buf)
	{
		base = (byte *)Mem_BufferData(s_clip_buf);
		s_clip = (shz_vec4_t *)(((uintptr_t)base + 15u) &
			~(uintptr_t)15u);
	}

	if (!s_scr_buf)
	{
		s_scr_buf = Mem_BufferCreateDynamic("pvr_alias_scr", scr_sz,
			scr_max, TAG_RENDERER);
	}
	else if (Mem_BufferSize(s_scr_buf) < scr_sz &&
		Mem_BufferResize(s_scr_buf, scr_sz) != 0)
	{
		return false;
	}
	if (s_scr_buf)
	{
		base = (byte *)Mem_BufferData(s_scr_buf);
		aligned = ((uintptr_t)base + 15u) & ~(uintptr_t)15u;
		s_scr = (pvr_alias_scr_t *)aligned;
		s_vis = (byte *)(s_scr + cap);
		s_maskseen = s_vis + cap;
		if (!s_scratch_verts)
			Com_DPrintf("PVR_AliasScr: screen-hoist + LUT>%d on (cap %d)\n",
				PVR_ALIAS_LUT_MIN, cap);
	}

	if (!s_lerp || !s_clip || !s_scr || !s_vis || !s_maskseen)
	{
		static qboolean scratch_warned;

		if (!scratch_warned)
		{
			scratch_warned = true;
			Com_Printf("PVR_AliasScr: scratch alloc failed (lerp=%p clip=%p scr=%p) -- alias models will be skipped\n",
				(void *)s_lerp, (void *)s_clip, (void *)s_scr);
		}
		return false;
	}

	if (cap > s_scratch_verts)
		s_scratch_verts = cap;
	return true;
}

#define PVR_ALIAS_MAX_PRIM 64

/* Deferred additive glow overlays (opaque entities only).
 *
 * TA ORDERING: the opaque entity pass must never open TR. The base skin
 * submits in OP, so the ONE/ONE glow overlay cannot submit inline --
 * the first glowing entity would close OP and every later opaque entity
 * would be dropped into TR (no depth write: entities turn black, clear
 * or semitransparent, blob shadows go opaque-black, flares show their
 * quad). Instead the opaque pass records (entity copy + model) and
 * PVR_DrawAliasGlows submits them later, after every OP draw, in one TR
 * sequence (called from R_RenderFrame after the world/entity lightmaps).
 * Bounded: overflow extras keep their base and skip the overlay (same
 * policy as the deferred entity lightmap table). */
#define PVR_ALIAS_GLOW_MAX 256
/* Frame-local snapshot pool: replaces one Z_TagMalloc + Z_Free per
 * glowing entity per frame with a bump pointer into a HunkPool named
 * buffer, reset every frame in PVR_AliasGlowsReset. Map change wipes
 * the island, so recreation is keyed on registration_sequence.
 *
 * Pool size tracks r_glow_maxents (capped at the menu maximum, 0 keeps
 * the default); overflow records still fall back to Z_TagMalloc, so
 * correctness never depends on the pool. Creation failure degrades to
 * the malloc path for the whole map. */
#define GLOW_POOL_SLOTS_DEFAULT 16
#define GLOW_POOL_SLOTS_MAX	65
static mem_buffer_t s_glowpool_buf = NULL;static byte *s_glowpool = NULL;
static size_t s_glowpool_size = 0;
static size_t s_glowpool_used = 0;
static int s_glowpool_reg = -1;
static int s_glowpool_slots = 0;
#if ENABLE_METRICS
static int mid_poolhit = -1;
static int mid_poolmiss = -1;
#endif

static void PVR_GlowPoolEnsure(void);
typedef struct {
	entity_t ent;
	const model_t *model;
	/* Per-unique-vert snapshot (num_xyz * 4 floats) taken in the OP
	 * pass after the base walk. Masked models store post-transform
	 * clip-space coords from s_clip (TR skips the FTRV); legacy models
	 * store the lerped model-space verts from s_lerp. The TR glow pass
	 * re-emits from the snapshot instead of re-running MCMD_EnsureFrames
	 * + R_LerpVerts (slots 0/1 are clobbered by later entities and the
	 * pool evicts). Pooled snapshots live in s_glowpool (no free needed);
	 * fallback ones use TAG_RENDER_TEMP, freed after the glow flush (or
	 * at the next reset). NULL = OOM: legacy re-decode path. */
	float *lerp_snap;
	int nverts;
	qboolean pooled;
	qboolean active;	/* false = displaced by the nearest-N cap */
	qboolean preclip;	/* snapshot holds clip-space, not lerp verts */
	float depth_bias;	/* glow depth bias computed in the OP pass */
	float dist2;		/* view distance^2 (non-weapon cap selection) */
	vec3_t move;		/* lerp move folded into the entity MVP */
	vec3_t delta_move;	/* projected origin delta inside move (not in bounds) */
} pvr_alias_glow_t;
static pvr_alias_glow_t s_glow_queue[PVR_ALIAS_GLOW_MAX];
static int s_glow_n;
static int s_glow_peak;	/* max queue depth in any frame since boot (cap sizing) */

void PVR_AliasGlowsReset(void)
{
	int i;

	PVR_GlowPoolEnsure();

	/* Free fallback snapshots orphaned by a frame that recorded but
	 * never flushed (e.g. r_glow toggled mid-frame). Pooled snapshots
	 * need no free: the bump pointer rewinds below. The normal path
	 * frees fallback snaps in PVR_DrawAliasGlows right after submit. */
	for (i = 0; i < s_glow_n; i++)
	{
		if (s_glow_queue[i].lerp_snap && !s_glow_queue[i].pooled)
		{
			Z_Free(s_glow_queue[i].lerp_snap);
			s_glow_queue[i].lerp_snap = NULL;
		}
	}
	s_glow_n = 0;
	s_glowpool_used = 0;
}

static int
PVR_GlowPoolSlotCount(void)
{
	int slots;

	if (!r_glow_maxents || r_glow_maxents->value <= 0.0f)
		return GLOW_POOL_SLOTS_DEFAULT;
	slots = (int)r_glow_maxents->value + 1;	/* exempt view weapon */
	if (slots < 1)
		slots = 1;
	if (slots > GLOW_POOL_SLOTS_MAX)
		slots = GLOW_POOL_SLOTS_MAX;
	return slots;
}

/* Per-map worst-case snapshot: max num_xyz over loaded alias models able
 * to glow (mask present or any glow twin). Runs once per map (first Reset
 * after a registration change) or when the configured slot count changes
 * (r_glow_maxents edited mid-map); O(hundreds), negligible. */
static void
PVR_GlowPoolEnsure(void)
{
	int i, k, smax, nverts, slots;
	model_t *mod;
	dmdl_t *hdr;
	mem_island_t st;

	slots = PVR_GlowPoolSlotCount();
	if (s_glowpool_reg == registration_sequence &&
	    s_glowpool_slots == slots)
		return;
	s_glowpool_reg = registration_sequence;
	s_glowpool_slots = slots;

	/* Hunk island is transient (wiped per map): never destroy a handle
	 * across a registration change, it may already be dead. Find first:
	 * wipe => NULL (just recreate); still alive => destroy properly. */
	st = Mem_FindIsland("HunkPool");
	if (st)
	{
		mem_buffer_t old;
		old = Mem_BufferFind(st, "pvr_glow_pool");
		if (old)
			Mem_BufferDestroy(old);
	}
	s_glowpool_buf = NULL;
	s_glowpool = NULL;
	s_glowpool_size = 0;
	s_glowpool_used = 0;

	smax = 0;
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		int glows;

		if (mod->type != mod_alias || !mod->extradata)
			continue;
		if (mod->glowmask)
			glows = 1;
		else
		{
			glows = 0;
			for (k = 0; (mod->glowskins && k < mod->numskins); k++)
			{
				if (mod->glowskins[k])
				{
					glows = 1;
					break;
				}
			}
		}
		if (!glows)
			continue;
		hdr = (dmdl_t *)mod->extradata;
		nverts = hdr->num_xyz;
		if (nverts > 0 && nverts <= MAX_VERTS && nverts > smax)
			smax = nverts;
	}
	if (smax <= 0)
	{
		Com_DPrintf("PVR_GlowPool: no glowing models (reg %d)\n",
			registration_sequence);
		return;		/* no glowing models: pool stays NULL (malloc path) */
	}

	st = Mem_FindIsland("HunkPool");
	if (!st)
	{
		Com_DPrintf("PVR_GlowPool: no HunkPool island\n");
		return;
	}
	s_glowpool_buf = Mem_BufferCreate(st, "pvr_glow_pool",
		(size_t)slots * (size_t)smax * 4 * sizeof(float),
		TAG_RENDERER);
	if (!s_glowpool_buf)
	{
		Com_DPrintf("PVR_GlowPool: create failed (%d slots x %d verts)\n",
			slots, smax);
		return;		/* tight hunk: malloc fallback for this map */
	}
	Com_DPrintf("PVR_GlowPool: %d slots x %d verts (%d KB, reg %d)\n",
		slots, smax,
		(int)(slots * smax * 4 * sizeof(float) / 1024),
		registration_sequence);
	s_glowpool = Mem_BufferData(s_glowpool_buf);
	s_glowpool_size = Mem_BufferSize(s_glowpool_buf);
	if (s_glowpool)
	{
		/* 16B bump alignment (cache line / SQ friendly). */
		uintptr_t base = (uintptr_t)s_glowpool;
		uintptr_t aligned = (base + 15) & ~(uintptr_t)15;
		s_glowpool_used = aligned - base;
		s_glowpool_size -= s_glowpool_used;
	}
	else
	{
		s_glowpool_buf = NULL;
		s_glowpool_size = 0;
	}
}

/*
 * Adaptive depth bias for a non-weapon alias glow. Must be called while
 * the entity's matrix is loaded in XMTRX (OP base pass, right before the
 * record call): the current matrix is world * entity, so model origin
 * (0,0,0) maps to the entity's world origin, whose clip w gives the
 * local 1/w depth scale.
 */
static float
PVR_EntityGlowDepthBias(void)
{
	shz_vec4_t c;
	float invw, bias;

	c = shz_xmtrx_transform_vec4(shz_vec4_init(0.0f, 0.0f, 0.0f, 1.0f));
	if (c.w <= PVR_NEAR_CLIP_EPSILON)
		return PVR_ENTITY_GLOW_DEPTH_MAX;
#ifdef PLATFORM_DC
	invw = shz_invf_fsrra(c.w);
	invw = invw * (2.0f - c.w * invw);
#else
	invw = 1.0f / c.w;
#endif
	bias = invw * PVR_ENTITY_GLOW_DEPTH_REL;
	if (bias < PVR_ENTITY_GLOW_DEPTH_MIN)
		bias = PVR_ENTITY_GLOW_DEPTH_MIN;
	else if (bias > PVR_ENTITY_GLOW_DEPTH_MAX)
		bias = PVR_ENTITY_GLOW_DEPTH_MAX;
	return bias;
}

static void PVR_RecordAliasGlow(const entity_t *ent, const model_t *model,
				 int frame, int oldframe, int nverts,
				 qboolean preclip, const vec3_t move,
				 const vec3_t delta_move)
{
	float *snap;
	float *reuse_snap;
	size_t need;
	qboolean pooled;
	qboolean is_weapon;
	const void *src;
	vec3_t d;
	float dist2;
	float far_d2;
	int i, far, maxn, count;
	int target_slot = -1;
	pvr_alias_glow_t *q;

	is_weapon = (ent->flags & RF_WEAPONMODEL) != 0;
	dist2 = 0.0f;
	if (!is_weapon)
	{
		VectorSubtract(ent->origin, r_newrefdef.vieworg, d);
		dist2 = DotProduct(d, d);
	}

	/* Cap non-weapon glows to the nearest N candidates. The view weapon
	 * is always kept and never counts toward r_glow_maxents. Candidates
	 * farther than every kept entry are rejected before any snapshot
	 * copy; a closer one displaces the farthest kept entry. */
	reuse_snap = NULL;
	if (!is_weapon && r_glow_maxents && r_glow_maxents->value > 0.0f)
	{
		maxn = (int)r_glow_maxents->value;
		far = -1;
		far_d2 = -1.0f;
		count = 0;
		for (i = 0; i < s_glow_n; i++)
		{
			q = &s_glow_queue[i];
			if (!q->active ||
			    (q->ent.flags & RF_WEAPONMODEL))
				continue;
			count++;
			if (q->dist2 > far_d2)
			{
				far_d2 = q->dist2;
				far = i;
			}
		}
		if (count >= maxn && far >= 0)
		{
			if (dist2 >= far_d2)
				return;	/* farther than every kept glow */
			q = &s_glow_queue[far];
			if (q->lerp_snap)
			{
				if (!q->pooled)
					Z_Free(q->lerp_snap);
				else if (q->nverts >= nverts)
					reuse_snap = q->lerp_snap;
			}
			q->lerp_snap = NULL;
			q->nverts = 0;
			q->active = false;
			target_slot = far;
		}
	}

	if (target_slot < 0 && s_glow_n >= PVR_ALIAS_GLOW_MAX)
		return;

	need = (size_t)nverts * 4 * sizeof(float);
	need = (need + 15) & ~(size_t)15;
	pooled = false;
	snap = reuse_snap;
	if (snap)
	{
		pooled = true;
		PVR_MetricCount(&mid_poolhit, "R_GlowPool", 1);
	}
	else if (s_glowpool && s_glowpool_used + need <= s_glowpool_size)
	{
		snap = (float *)(s_glowpool + s_glowpool_used);
		s_glowpool_used += need;
		pooled = true;
		PVR_MetricCount(&mid_poolhit, "R_GlowPool", 1);
	}
	else
	{
		snap = Z_TagMalloc(nverts * 4 * sizeof(float), TAG_RENDER_TEMP);
		PVR_MetricCount(&mid_poolmiss, "R_GlowPoolMiss", 1);
	}
	if (snap)
	{
		src = preclip ? (const void *)s_clip : (const void *)s_lerp;
		CPU_Memcpy32(snap, src, nverts * 4 * sizeof(float));
	}
	if (target_slot >= 0)
	{
		q = &s_glow_queue[target_slot];
	}
	else
	{
		q = &s_glow_queue[s_glow_n];
		s_glow_n++;
		if (s_glow_n > s_glow_peak)
			s_glow_peak = s_glow_n;
	}
	q->ent = *ent;
	q->ent.frame = frame;
	q->ent.oldframe = oldframe;
	q->model = model;
	q->lerp_snap = snap;
	q->nverts = nverts;
	q->pooled = pooled;
	q->active = true;
	q->preclip = preclip;
	q->move[0] = move[0];
	q->move[1] = move[1];
	q->move[2] = move[2];
	q->delta_move[0] = delta_move[0];
	q->delta_move[1] = delta_move[1];
	q->delta_move[2] = delta_move[2];
	q->depth_bias = is_weapon
		? (PVR_WEAPON_DEPTH_BIAS + PVR_WEAPON_GLOW_DEPTH_BIAS)
		: PVR_EntityGlowDepthBias();
	q->dist2 = dist2;
}

int PVR_AliasGlowPeak(void)
{
	return s_glow_peak;
}

/* Emit one glcommand primitive (count<0 = fan, else strip). Every path
 * submits only complete, EOL-terminated geometry: fully-visible strips
 * go out as one strip, anything touching the near plane is clipped
 * per-triangle through PVR_ClipAndSubmitTriangle. Abandoning a strip
 * mid-way (committed verts without EOL) desyncs the TA stream and
 * corrupts every primitive submitted after it. Returns the intended verts
 * submitted to the TA (pre-clip: triangles fully behind the near plane
 * submit nothing and quads submit 4, both rare near-plane-only cases).
 *
 * Screen data (scrx/scry/scrz) arrives precomputed per UNIQUE
 * vert (clip*invw + bias in the Xform), so the allvis fast paths only
 * gather -- no per-index FSRRA. The clip path uses clip-space with the
 * divide in SubmitVert.
 * glow = 1: masked-glow overlay tri (own counter: these 3-vert "fans"
 * are baked tris, not model fans -- keeps R_AliasFanFast meaningful
 * for the fan-vs-strip diagnostic). */
static int PVR_EmitAliasPrim(int count, int is_fan, const shz_vec4_t *clip,
			     const pvr_alias_scr_t *scr,
			     const byte *vis,
			     const int *idx, const float *tex, const uint32_t *col,
			     qboolean glow, qboolean all_front)
{
	shz_vec4_t prim[PVR_ALIAS_MAX_PRIM];
	int anyvis = 0, allvis = 1;
	int i, a, b, c, k, k2;
	int tri_idx[3];
	pvr_vertex_t *vp;

	if (count < PVR_MIN_POLY_VERTS || count > PVR_ALIAS_MAX_PRIM)
		return 0;

	/* visibility from the hoisted per-vert bits (no clip gather yet) */
	if (all_front)
	{
		anyvis = 1;
		allvis = 1;
	}
	else
	{
		for (i = 0; i < count; i++) {
			int v = vis[idx[i]];
			anyvis |= v;
			allvis &= v;
		}
	}

	if (!anyvis)
	{
		PVR_MetricCount(&mid_drop, "R_AliasDrop", 1);
		return 0;                    /* whole primitive behind near */
	}

	/* Lazy header flush (see PVR_ClipAndSubmitTriangle): callers must
	 * not flush before the walk, or a fully-behind model leaves a
	 * header followed by zero vertices. */
	PVR_FlushState();

	if (allvis && is_fan)
	{
		/* Fully-visible fan: same triangles the slow path would emit
		 * (0,i,i+1 in fan order, winding kept: no parity swap), minus
		 * the per-triangle clip math -- visibility is already proven
		 * above. The TA has no fan primitive, so each triangle goes
		 * out EOL-terminated on its own.
		 * (r_fanstrip converts fans at load, so this path now only
		 * runs with r_fanstrip 0 or unconverted streams.)
		 * NOTE: a zig-zag strip here (like the world fast path) was
		 * tried and reverted: MD2 fans are non-planar 3D patches, not
		 * BSP boundary rings, and several models (incl. the view
		 * weapon) rendered eaten triangles. */
		PVR_MetricCount(glow ? &mid_glowfan : &mid_fanfast,
			glow ? "R_GlowFan" : "R_AliasFanFast", 1);
		for (i = 0; i < count - 2; i++)
		{
			tri_idx[0] = 0;
			tri_idx[1] = i + 1;
			tri_idx[2] = i + 2;
			for (k2 = 0; k2 < 3; k2++)
			{
				k = tri_idx[k2];
				vp = pvr_dr_target(NULL);
				vp->flags = (k2 == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				vp->x = scr[idx[k]].x;
				vp->y = scr[idx[k]].y;
				vp->z = scr[idx[k]].z;
				vp->u = tex[k * 2];
				vp->v = tex[k * 2 + 1];
				vp->argb = col[k];
				vp->oargb = 0;
				pvr_dr_commit(vp);
			}
		}
		return 3 * (count - 2);
	}

	if (allvis && !is_fan) {		/* triangle strip: emit all verts, last with EOL */
		for (i = 0; i < count; i++) {
			vp = pvr_dr_target(NULL);
			vp->flags = (i == count - 1) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = scr[idx[i]].x;
			vp->y = scr[idx[i]].y;
			vp->z = scr[idx[i]].z;
			vp->u = tex[i * 2];
			vp->v = tex[i * 2 + 1];
			vp->argb = col[i];
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
		return count;
	}

	/* straddling: gather clip-space and clip per-triangle (rare:
	 * R_AliasClip ~= 3/frame). Fan -> triangles (0, i, i+1); strip ->
	 * consecutive triples (i, i+1, i+2): each clipped independently,
	 * always terminated. Strip parity: odd strip triangles wind
	 * backwards (GL flips them internally), so swap b/c there --
	 * otherwise HW culling eats every other triangle of the strip. */
	for (i = 0; i < count; i++)
		prim[i] = clip[idx[i]];
	PVR_MetricCount(&mid_clip, "R_AliasClip", 1);
	for (i = 0; i < count - 2; i++) {
		if (is_fan) {
			a = 0; b = i + 1; c = i + 2;
		} else if (i & 1) {
			a = i; b = i + 2; c = i + 1;
		} else {
			a = i; b = i + 1; c = i + 2;
		}
		PVR_ClipAndSubmitTriangle(prim[a], prim[b], prim[c],
					  tex[a * 2], tex[a * 2 + 1],
					  tex[b * 2], tex[b * 2 + 1],
					  tex[c * 2], tex[c * 2 + 1],
					  col[a], col[b], col[c]);
	}
	return 3 * (count - 2);
}

/* Walk the glcommand list emitting each primitive. white=0 uses directional
 * lighting (base skin); white=1 forces full-bright white vertex colors for
 * the additive glow overlay (same lerped verts in s_lerp, same UVs).
 * Lighting is hoisted out of the strip walk: one 256-entry
 * packed LUT per entity (shadedots[yaw] * shadelight + gamma), then one
 * table lookup per UNIQUE model vert into s_scr.argb. Strip indices repeat
 * shared verts across prims, so per-index lighting recomputes ~2x. */

/* Lazy per-normal shade cache for the direct (<= PVR_ALIAS_LUT_MIN)
 * path: generation stamps avoid clearing a 256-byte table per entity.
 * Only 256 B BSS; the packed colors live in PVR_WalkAliasGlcmds's
 * existing 1 KiB stack light_lut[]. */
static byte s_light_seen[256];
static byte s_light_gen;

/* Conservative "whole model is in front of the near plane" test using the
 * current entity MVP in XMTRX and the model's load-time bounds. clip.w -
 * clip.z is linear in model-space x/y/z, so its minimum over the bbox is
 * obtained with interval arithmetic (no FTRV). If the minimum is safely
 * above the near-plane epsilon every vertex of the model is guaranteed to
 * pass the per-vertex vis test; otherwise the caller keeps the exact
 * per-vertex path. The extra margin absorbs float rounding in the
 * interval evaluation. */
static qboolean
PVR_AliasModelAllFront(const model_t *model, const vec3_t delta_move,
		       float backlerp)
{
	shz_mat4x4_t m YQ2_ALIGNAS_SIZE(8);
	float ax, ay, az, c, minwz;

	if (!model || !delta_move)
		return false;
	if (!(model->mins[0] <= model->maxs[0]) ||
	    !(model->mins[1] <= model->maxs[1]) ||
	    !(model->mins[2] <= model->maxs[2]))
		return false;

	shz_xmtrx_store_4x4(&m);

	/* transform(v) = col0*v.x + col1*v.y + col2*v.z + col3*v.w;
	 * matrix layout is column-major elem2D[col][row]. */
	ax = m.elem2D[0][3] - m.elem2D[0][2];
	ay = m.elem2D[1][3] - m.elem2D[1][2];
	az = m.elem2D[2][3] - m.elem2D[2][2];
	c = m.elem2D[3][3] - m.elem2D[3][2];

	/* Pad the box by POWERSUIT_SCALE (shell vertices are inflated along
	 * their normals after lerp, outside the model's load-time bounds). */
	minwz = c;
	minwz += (ax >= 0.0f) ? ax * (model->mins[0] - POWERSUIT_SCALE)
			      : ax * (model->maxs[0] + POWERSUIT_SCALE);
	minwz += (ay >= 0.0f) ? ay * (model->mins[1] - POWERSUIT_SCALE)
			      : ay * (model->maxs[1] + POWERSUIT_SCALE);
	minwz += (az >= 0.0f) ? az * (model->mins[2] - POWERSUIT_SCALE)
			      : az * (model->maxs[2] + POWERSUIT_SCALE);

	/* Model bounds already cover the convex frame::translate + scale*byte
	 * lerp, so only the folded origin delta needs adding. move() weights
	 * that delta by backlerp: adding it unweighted is optimistic whenever
	 * A*delta_move > 0 and backlerp < 1. */
	minwz += (ax * delta_move[0] + ay * delta_move[1] +
		az * delta_move[2]) * backlerp;

	return minwz >= PVR_NEAR_CLIP_EPSILON + 1e-2f;
}

/*
 * Same as R_LerpVerts but without the model-space move translation, which
 * the PVR caller folds into the entity MVP (shz_xmtrx_translate) instead.
 * Saves one add/load per component per vertex in the lerp loop. On
 * little-endian hosts with 4-byte-aligned keyframe arrays (all standard
 * MD2/MCMD frames) it also reads each dtrivertx_t as one 32-bit word.
 */
static void
PVR_LerpVertsNoMove(entity_t *currententity, int nverts, dtrivertx_t *v,
		    dtrivertx_t *ov, dtrivertx_t *verts, float *lerp,
		    float frontv[3], float backv[3])
{
	int i;
	uint32_t lni;

#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
	if ((((uintptr_t)v | (uintptr_t)ov | (uintptr_t)verts) & 3u) == 0)
	{
		const uint32_t *wv = (const uint32_t *)(const void *)v;
		const uint32_t *wov = (const uint32_t *)(const void *)ov;
		const uint32_t *wverts = (const uint32_t *)(const void *)verts;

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
				for (i = 0; i < nverts; i++, lerp += 4)
				{
					uint32_t w = wv[i];
					float *normal;

					lni = wverts[i] >> 24;
					if (lni >= NUMVERTEXNORMALS)
						lni = 0;
					normal = r_avertexnormals[lni];

					lerp[0] = (float)(w & 0xffu) * sc0 +
							normal[0] * POWERSUIT_SCALE;
					lerp[1] = (float)((w >> 8) & 0xffu) * sc1 +
							normal[1] * POWERSUIT_SCALE;
					lerp[2] = (float)((w >> 16) & 0xffu) * sc2 +
							normal[2] * POWERSUIT_SCALE;
				}
			}
			else
			{
				for (i = 0; i < nverts; i++, lerp += 4)
				{
					uint32_t w = wv[i];

					lerp[0] = (float)(w & 0xffu) * sc0;
					lerp[1] = (float)((w >> 8) & 0xffu) * sc1;
					lerp[2] = (float)((w >> 16) & 0xffu) * sc2;
				}
			}
			return;
		}

		if (currententity->flags &
			(RF_SHELL_RED | RF_SHELL_GREEN |
			 RF_SHELL_BLUE | RF_SHELL_DOUBLE |
			 RF_SHELL_HALF_DAM))
		{
			for (i = 0; i < nverts; i++, lerp += 4)
			{
				uint32_t wc = wv[i];
				uint32_t wo = wov[i];
				float *normal;

				lni = wverts[i] >> 24;
				if (lni >= NUMVERTEXNORMALS)
					lni = 0;
				normal = r_avertexnormals[lni];

				lerp[0] = (float)(wo & 0xffu) * backv[0] +
						(float)(wc & 0xffu) * frontv[0] +
						normal[0] * POWERSUIT_SCALE;
				lerp[1] = (float)((wo >> 8) & 0xffu) * backv[1] +
						(float)((wc >> 8) & 0xffu) * frontv[1] +
						normal[1] * POWERSUIT_SCALE;
				lerp[2] = (float)((wo >> 16) & 0xffu) * backv[2] +
						(float)((wc >> 16) & 0xffu) * frontv[2] +
						normal[2] * POWERSUIT_SCALE;
			}
		}
		else
		{
			for (i = 0; i < nverts; i++, lerp += 4)
			{
				uint32_t wc = wv[i];
				uint32_t wo = wov[i];

				lerp[0] = (float)(wo & 0xffu) * backv[0] +
						(float)(wc & 0xffu) * frontv[0];
				lerp[1] = (float)((wo >> 8) & 0xffu) * backv[1] +
						(float)((wc >> 8) & 0xffu) * frontv[1];
				lerp[2] = (float)((wo >> 16) & 0xffu) * backv[2] +
						(float)((wc >> 16) & 0xffu) * frontv[2];
			}
		}
		return;
	}
#endif

	{
		vec3_t zero;

		zero[0] = 0.0f;
		zero[1] = 0.0f;
		zero[2] = 0.0f;
		R_LerpVerts(currententity, nverts, v, ov, verts, lerp,
			zero, frontv, backv);
	}
}

/* Slow path for primitives that cannot use the direct all-visible strip
 * emitter (fans, near-plane straddlers). Keeps the gather arrays and the
 * generic emitter out of PVR_WalkAliasGlcmds so the hot strip loop has a
 * small stack frame and no per-prim function call. */
static int __attribute__((noinline))
PVR_EmitAliasPrimGather(int count, int is_fan, const int *order,
			qboolean white, qboolean all_front)
{
	int idx[PVR_ALIAS_MAX_PRIM];
	float tex[PVR_ALIAS_MAX_PRIM * 2];
	uint32_t col[PVR_ALIAS_MAX_PRIM];
	int n;

	for (n = 0; n < count; n++)
	{
		tex[n * 2] = ((const float *)order)[0];
		tex[n * 2 + 1] = ((const float *)order)[1];
		idx[n] = order[2];
		order += 3;
		col[n] = white ? PVR_WHITE_ARGB : s_scr[idx[n]].argb;
	}

	return PVR_EmitAliasPrim(count, is_fan, s_clip,
		s_scr, s_vis, idx, tex, col, false, all_front);
}

/* Walk the glcmd stream and emit. Kept separate from the shading/xform
 * setup so this loop gets its own register allocation (the x4 transform
 * spills a lot of FP state) and caches the per-vertex scratch pointers in
 * locals across pvr_dr_commit's memory clobber. */
static void __attribute__((noinline))
PVR_EmitAliasGlcmdsWalk(const int *order, int white, qboolean all_front)
{
	const pvr_alias_scr_t *scr = s_scr;
	const byte *vis = s_vis;
	const int *prim_order;
	pvr_vertex_t *vp;
	uint32_t dr = pvr_dr_addr;
	int count, is_fan, i, vi, anyvis, allvis, ev;
	qboolean flushed = false;

	while (1)
	{
		count = *order++;
		if (!count)
			break;

		if (count < 0) { count = -count; is_fan = 1; }
		else { is_fan = 0; }

		/* Over-long primitive: skip it but keep the stream in sync
		 * (GL emits arbitrary counts via the buffer). Breaking out
		 * here would drop the REST of the model this frame. */
		if (count > PVR_ALIAS_MAX_PRIM)
		{
			Com_DPrintf("%s: prim count %d exceeds %d, skipping\n",
					__func__, count, PVR_ALIAS_MAX_PRIM);
			order += count * 3;
			continue;
		}

		if (count < PVR_MIN_POLY_VERTS)
		{
			order += count * 3;
			ev = 0;
		}
		else
		{
			prim_order = order;
			if (all_front)
			{
				anyvis = 1;
				allvis = 1;
			}
			else
			{
				anyvis = 0;
				allvis = 1;
				for (i = 0; i < count; i++)
				{
					vi = vis[prim_order[i * 3 + 2]];
					anyvis |= vi;
					allvis &= vi;
				}
			}

			if (!anyvis)
			{
				PVR_MetricCount(&mid_drop, "R_AliasDrop", 1);
				ev = 0;
				order += count * 3;
			}
			else if (allvis && !is_fan)
			{
				/* Direct all-visible strip: emit straight from the
				 * glcmd stream (no stack gather, no call). State is
				 * constant for the whole entity walk, so the pending
				 * poly header is flushed once, lazily, on the first
				 * visible primitive (preserves the empty-header rule
				 * for fully-behind models). */
				if (!flushed)
				{
					pvr_dr_addr = dr;
					PVR_FlushState();
					dr = pvr_dr_addr;
					flushed = true;
				}
				if (white)
				{
					for (i = 0; i < count - 1; i++)
					{
						vi = prim_order[i * 3 + 2];
						dr ^= 32;
						vp = (pvr_vertex_t *)(uintptr_t)dr;
						vp->flags = PVR_CMD_VERTEX;
						vp->x = scr[vi].x;
						vp->y = scr[vi].y;
						vp->z = scr[vi].z;
						vp->u = ((const float *)prim_order)[i * 3];
						vp->v = ((const float *)prim_order)[i * 3 + 1];
						vp->argb = PVR_WHITE_ARGB;
						vp->oargb = 0;
						pvr_dr_commit(vp);
					}
					vi = prim_order[(count - 1) * 3 + 2];
					dr ^= 32;
					vp = (pvr_vertex_t *)(uintptr_t)dr;
					vp->flags = PVR_CMD_VERTEX_EOL;
					vp->x = scr[vi].x;
					vp->y = scr[vi].y;
					vp->z = scr[vi].z;
					vp->u = ((const float *)prim_order)[(count - 1) * 3];
					vp->v = ((const float *)prim_order)[(count - 1) * 3 + 1];
					vp->argb = PVR_WHITE_ARGB;
					vp->oargb = 0;
					pvr_dr_commit(vp);
				}
				else
				{
					for (i = 0; i < count - 1; i++)
					{
						vi = prim_order[i * 3 + 2];
						dr ^= 32;
						vp = (pvr_vertex_t *)(uintptr_t)dr;
						vp->flags = PVR_CMD_VERTEX;
						vp->x = scr[vi].x;
						vp->y = scr[vi].y;
						vp->z = scr[vi].z;
						vp->u = ((const float *)prim_order)[i * 3];
						vp->v = ((const float *)prim_order)[i * 3 + 1];
						vp->argb = scr[vi].argb;
						vp->oargb = 0;
						pvr_dr_commit(vp);
					}
					vi = prim_order[(count - 1) * 3 + 2];
					dr ^= 32;
					vp = (pvr_vertex_t *)(uintptr_t)dr;
					vp->flags = PVR_CMD_VERTEX_EOL;
					vp->x = scr[vi].x;
					vp->y = scr[vi].y;
					vp->z = scr[vi].z;
					vp->u = ((const float *)prim_order)[(count - 1) * 3];
					vp->v = ((const float *)prim_order)[(count - 1) * 3 + 1];
					vp->argb = scr[vi].argb;
					vp->oargb = 0;
					pvr_dr_commit(vp);
				}
				ev = count;
				order += count * 3;
			}
			else
			{
				pvr_dr_addr = dr;
				ev = PVR_EmitAliasPrimGather(count, is_fan,
					prim_order, white, all_front);
				dr = pvr_dr_addr;
				order += count * 3;
				flushed = true;	/* slow path flushed too */
			}
		}

		pvr_dr_addr = dr;
		if (white)
			PVR_MetricCount(&mid_glowverts, "R_GlowVertsA", ev);
		PVR_MetricCount(&mid_prims, "R_AliasPrims", 1);
		PVR_MetricCount(&mid_idx, "R_AliasIdx", count);
	}
	pvr_dr_addr = dr;
}

static void PVR_WalkAliasGlcmds(dmdl_t *paliashdr, dtrivertx_t *verts,
				uint32_t vtx_alpha, int white,
				const model_t *model, qboolean all_front)
{
	int *order = (int *)((byte *)paliashdr + paliashdr->ofs_glcmds);
	int j, nverts;
	int n4;
	int r, g, b;
	unsigned alpha8;
	unsigned lni;
	byte gen;
	float bias;
	float l;
	float lr, lg, lb;
	qboolean need_clip;
	uint32_t light_lut[256];

	nverts = paliashdr->num_xyz;

	if (!white)
	{
		alpha8 = vtx_alpha >> PVR_ALPHA_SHIFT;

		if (nverts > PVR_ALIAS_LUT_MIN)
		{
			/* Directional shade + minlight floor + gamma as a
			 * per-entity LUT over the 256 normal indices (mirrors the GL
			 * entity path: combined r_lightpacktable[]). No intensity
			 * boost: GL only boosts textures, never entity vertex colors. */
			lr = shadelight[0] * PVR_CHANNEL_MAXF;
			lg = shadelight[1] * PVR_CHANNEL_MAXF;
			lb = shadelight[2] * PVR_CHANNEL_MAXF;

			for (j = 0; j < 256; j++)
			{
				l = shadedots[j];
				light_lut[j] = PVR_PackLightGamma((int)(l * lr),
					(int)(l * lg), (int)(l * lb), alpha8);
			}
			for (j = 0; j < nverts; j++)
				s_scr[j].argb = light_lut[verts[j].lightnormalindex & 255];
		}
		else
		{
			/* Small models: lazy per-normal cache, bit-identical to the
			 * legacy direct path. Normals repeat across a frame (monsters
			 * ~0.35 unique ratio, items ~0.66), so only the first vertex
			 * with each lni pays the 3-channel pack. Generation stamps
			 * avoid clearing the 256-byte seen table every entity. */
			gen = ++s_light_gen;
			if (gen == 0)
			{
				memset(s_light_seen, 0, sizeof(s_light_seen));
				gen = ++s_light_gen;
			}
			for (j = 0; j < nverts; j++)
			{
				lni = verts[j].lightnormalindex;
				if (s_light_seen[lni] != gen)
				{
					l = shadedots[lni];
					r = (int)(l * shadelight[0] * PVR_CHANNEL_MAXF);
					g = (int)(l * shadelight[1] * PVR_CHANNEL_MAXF);
					b = (int)(l * shadelight[2] * PVR_CHANNEL_MAXF);
					light_lut[lni] = PVR_PackLightGamma(r, g, b, alpha8);
					s_light_seen[lni] = gen;
				}
				s_scr[j].argb = light_lut[lni];
			}
		}
	}

	/* Hoisted model->clip->screen transform (2+4): one FTRV +
	 * one FSRRA+Newton per UNIQUE vert. The glcmd index stream repeats
	 * shared verts across prims, so the old per-index transform +
	 * divide recomputed ~2x. Unrolled x4 to keep the FTRV pipe fed
	 * (no bare blocks: straight-line sequence per AGENTS.md). */
	Metrics_Begin("R_AliasXform");
	/* Clip-space is only needed by the straddle path (!all_front) or by
	 * the masked-glow preclip snapshot (baked glowmask, base pass). */
	need_clip = !all_front || (!white && model && model->glowmask);
	n4 = nverts & ~3;
	bias = pvr_depth_bias;

	for (j = 0; j < n4; j += 4)
	{
		const float *p0 = &s_lerp[j * 4];
		const float *p1 = &s_lerp[(j + 1) * 4];
		const float *p2 = &s_lerp[(j + 2) * 4];
		const float *p3 = &s_lerp[(j + 3) * 4];
		shz_vec4_t c0 = shz_xmtrx_transform_vec4(shz_vec4_init(p0[0], p0[1], p0[2], 1.0f));
		shz_vec4_t c1 = shz_xmtrx_transform_vec4(shz_vec4_init(p1[0], p1[1], p1[2], 1.0f));
		shz_vec4_t c2 = shz_xmtrx_transform_vec4(shz_vec4_init(p2[0], p2[1], p2[2], 1.0f));
		shz_vec4_t c3 = shz_xmtrx_transform_vec4(shz_vec4_init(p3[0], p3[1], p3[2], 1.0f));
		float i0, i1, i2, i3;

		if (need_clip)
		{
			s_clip[j] = c0;
			s_clip[j + 1] = c1;
			s_clip[j + 2] = c2;
			s_clip[j + 3] = c3;
		}
#ifdef PLATFORM_DC
		i0 = shz_invf_fsrra(c0.w);
		i1 = shz_invf_fsrra(c1.w);
		i2 = shz_invf_fsrra(c2.w);
		i3 = shz_invf_fsrra(c3.w);
		i0 = i0 * (2.0f - c0.w * i0);
		i1 = i1 * (2.0f - c1.w * i1);
		i2 = i2 * (2.0f - c2.w * i2);
		i3 = i3 * (2.0f - c3.w * i3);
#else
		i0 = 1.0f / c0.w;
		i1 = 1.0f / c1.w;
		i2 = 1.0f / c2.w;
		i3 = 1.0f / c3.w;
#endif
		s_scr[j].x = c0.x * i0;
		s_scr[j].y = c0.y * i0;
		s_scr[j].z = i0 + bias;
		s_scr[j + 1].x = c1.x * i1;
		s_scr[j + 1].y = c1.y * i1;
		s_scr[j + 1].z = i1 + bias;
		s_scr[j + 2].x = c2.x * i2;
		s_scr[j + 2].y = c2.y * i2;
		s_scr[j + 2].z = i2 + bias;
		s_scr[j + 3].x = c3.x * i3;
		s_scr[j + 3].y = c3.y * i3;
		s_scr[j + 3].z = i3 + bias;
		if (!all_front)
		{
			s_vis[j] = (c0.w >= c0.z + PVR_NEAR_CLIP_EPSILON);
			s_vis[j + 1] = (c1.w >= c1.z + PVR_NEAR_CLIP_EPSILON);
			s_vis[j + 2] = (c2.w >= c2.z + PVR_NEAR_CLIP_EPSILON);
			s_vis[j + 3] = (c3.w >= c3.z + PVR_NEAR_CLIP_EPSILON);
		}
	}
	for (j = n4; j < nverts; j++)
	{
		const float *p = &s_lerp[j * 4];
		shz_vec4_t c = shz_xmtrx_transform_vec4(shz_vec4_init(p[0], p[1], p[2], 1.0f));
		float invw;

		if (need_clip)
			s_clip[j] = c;
#ifdef PLATFORM_DC
		invw = shz_invf_fsrra(c.w);
		invw = invw * (2.0f - c.w * invw);
#else
		invw = 1.0f / c.w;
#endif
		s_scr[j].x = c.x * invw;
		s_scr[j].y = c.y * invw;
		s_scr[j].z = invw + bias;
		if (!all_front)
			s_vis[j] = (c.w >= c.z + PVR_NEAR_CLIP_EPSILON);
	}
	Metrics_End();   /* R_AliasXform */

	PVR_EmitAliasGlcmdsWalk(order, white, all_front);
}

/* HW backface sense for one alias entity. Mirrors GL's
 * glCullFace(GL_FRONT): Quake MD2 front faces are CW on screen, so the
 * default culls CCW. The view weapon mirrors X when r_lefthand == 1,
 * which flips screen winding, so it uses the opposite sense. */
static int PVR_AliasCullMode(qboolean is_weapon)
{
	int v = pvr_cullalias ? (int)pvr_cullalias->value : 1;
	int cull;

	if (v == 2)
		cull = PVR_CULLING_CW;
	else if (v == 0)
		cull = PVR_CULLING_NONE;
	else
		cull = PVR_CULLING_CCW;

	if (cull != PVR_CULLING_NONE && is_weapon &&
	    r_lefthand && r_lefthand->value == PVR_LEFTHAND_VALUE)
		cull = (cull == PVR_CULLING_CW) ? PVR_CULLING_CCW : PVR_CULLING_CW;

	return cull;
}

/*
 * Draw one alias entity. Mirrors R_DrawAliasModel (gl_mesh.c): cull, lighting
 * (R_LightPoint + shell/fullbright), skin select, entity MVP, lerp, glcmds.
 * When translucent, emits into the TR list with SRC_ALPHA blend and the
 * entity alpha folded into each vertex color.
 */
void PVR_DrawAliasModel(entity_t *currententity, const model_t *currentmodel,
		       qboolean translucent)
{
	int i;
	dmdl_t *paliashdr;
	image_t *skin;
	float frontlerp;
	vec3_t move, delta, delta_move, vectors[3];
	vec3_t frontv, backv;
	daliasframe_t *frame, *oldframe;
	dtrivertx_t *v, *ov, *verts;
	float backlerp = currententity->backlerp;
	uint32_t vtx_alpha = PVR_OPAQUE_BLACK_ARGB;
#ifdef WITH_MCMD2
	int save_frame, save_oldframe;
#endif
	int masktris;
#ifdef WITH_MCMD2
	qboolean is_mcmd;
#endif
	qboolean all_front;
	static int warn_count;
	vec3_t shedd;
	float shedd2, shedmax2;
	float minlight, scale, minv;

	Metrics_Begin("R_AliasCull");

	if (!(currententity->flags & RF_WEAPONMODEL) &&
		R_CullAliasModel(currentmodel, NULL, currententity))
	{
		Metrics_End();   /* R_AliasCull (culled) */
		return;
	}

	paliashdr = (dmdl_t *)currentmodel->extradata;
	if (!Mod_AliasHeaderValid(paliashdr))
	{
		Mod_LogCorruptAlias(currentmodel->name, paliashdr);
		Metrics_End();   /* R_AliasCull (corrupt) */
		return;
	}

	Metrics_End();   /* R_AliasCull */

	if (!PVR_AliasScratch(paliashdr->num_xyz))
		return;	/* OOM: skip draw (same policy as blob shadows) */

	/* TA-overload shed: while the vertex buffer is hot, skip far alias
	 * models outright (few pixels on screen; near ones stay). Only
	 * engages under extreme pressure, so normal scenes render
	 * pixel-identical. Placed before MCMD decode: skipped entities
	 * save their decode + lerp + emit. */
	if (PVR_TAHot() && r_alias_maxdist && r_alias_maxdist->value > 0.0f)
	{
		VectorSubtract(currententity->origin, r_origin, shedd);
		shedd2 = DotProduct(shedd, shedd);
		shedmax2 = r_alias_maxdist->value * r_alias_maxdist->value;
		if (shedd2 > shedmax2)
		{
			PVR_MetricCount(&mid_distcull, "R_AliasDistCull", 1);
			return;
		}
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

	/* lighting (timed under R_AliasSetup: per-entity fixed cost) */
	Metrics_Begin("R_AliasSetup");
	if (currententity->flags &
		(RF_SHELL_HALF_DAM | RF_SHELL_GREEN | RF_SHELL_RED |
		 RF_SHELL_BLUE | RF_SHELL_DOUBLE))
	{
		VectorClear(shadelight);
		if (currententity->flags & RF_SHELL_HALF_DAM)
			shadelight[0] = PVR_SHELL_HALF_R, shadelight[1] = PVR_SHELL_HALF_G, shadelight[2] = PVR_SHELL_HALF_B;
		if (currententity->flags & RF_SHELL_DOUBLE)
			shadelight[0] = PVR_SHELL_DBL_R, shadelight[1] = PVR_SHELL_DBL_G;
		if (currententity->flags & RF_SHELL_RED)    shadelight[0] = PVR_SHELL_FULL;
		if (currententity->flags & RF_SHELL_GREEN)  shadelight[1] = PVR_SHELL_FULL;
		if (currententity->flags & RF_SHELL_BLUE)   shadelight[2] = PVR_SHELL_FULL;
	}
	else if (currententity->flags & RF_FULLBRIGHT)
	{
		shadelight[0] = shadelight[1] = shadelight[2] = PVR_SHELL_FULL;
	}
	else
	{
		R_LightPoint(currententity, currententity->origin, shadelight);
	}

	/* RF_MINLIGHT floor (r_weaponlight) and RF_GLOW pulse
	 * (r_item_lightpulse): GL parity with gl_mesh.c, applied before
	 * overbrightbits. Uses sinf only (float) to stay FPSCR.PR=0. */
	if (currententity->flags & RF_MINLIGHT)
	{
		minlight = Q_clamp(r_weaponlight ? r_weaponlight->value : 0.0f,
			0.0f, 1.0f);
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
	if ((currententity->flags & RF_GLOW) &&
		r_item_lightpulse && r_item_lightpulse->value)
	{
		scale = 0.1f * sinf(r_newrefdef.time * 7.0f);
		for (i = 0; i < 3; i++)
		{
			minv = shadelight[i] * 0.8f;
			shadelight[i] += scale;
			if (shadelight[i] < minv)
			{
				shadelight[i] = minv;
			}
		}
	}

	/* GL parity (gl_mesh.c): scale entity lighting by overbrightbits so
	 * entities don't render dimmer relative to overbright walls.
	 * PVR_PackLightGamma clamps, so 2/4 saturate toward white like GL. */
	if (r_overbrightbits && r_overbrightbits->value)
	{
		shadelight[0] *= r_overbrightbits->value;
		shadelight[1] *= r_overbrightbits->value;
		shadelight[2] *= r_overbrightbits->value;
	}

	shadedots = r_avertexnormal_dots[((int)(currententity->angles[1] *
				(SHADEDOT_QUANT / 360.0f))) & (SHADEDOT_QUANT - 1)];

	/* entity MVP (world * translate * rotate * scale) */
	currententity->angles[PITCH] = -currententity->angles[PITCH];
	if (currententity->flags & RF_WEAPONMODEL)
	{
		/* first-person weapon: gun FOV projection + depth lift, on the
		 * gun base (own slot -- the world base is never touched) */
		PVR_SetupGunMatrices();
		pvr_depth_bias = PVR_WEAPON_DEPTH_BIAS;
		PVR_SetupWeaponMatrices(currententity);
	}
	else
		PVR_SetupEntityMatrices(currententity);
	currententity->angles[PITCH] = -currententity->angles[PITCH];

	/* select skin */
	if (currententity->skin)
		skin = currententity->skin;
	else
	{
		skin = NULL;
		if (currentmodel->skins)
		{
			if ((currententity->skinnum >= 0) &&
				(currententity->skinnum < currentmodel->numskins))
				skin = currentmodel->skins[currententity->skinnum];
			if (!skin)
				skin = currentmodel->skins[0];
		}
	}
	if (!skin)
		skin = r_notexture;

	if (!skin->pvr_vram)
	{
		/* OOM fallback: restore before leaving, the entity MVP is
		 * already loaded (same leak as the fixed end-of-function
		 * case, only hits when VRAM is exhausted). The MCMD frame
		 * remap and any weapon depth bias must go too, or the entity
		 * keeps slot indices 1/0 and the bias leaks into later draws. */
		Metrics_End();   /* R_AliasSetup */
		PVR_RestoreWorldMatrix();
#ifdef WITH_MCMD2
		if (is_mcmd)
		{
			currententity->frame = save_frame;
			currententity->oldframe = save_oldframe;
		}
#endif
		pvr_depth_bias = 0.0f;
		return;
	}

	PVR_BindTexture(skin);
	if (translucent) {
		float a = currententity->alpha;
		if (a < 0.0f) a = 0.0f;
		if (a > PVR_ALPHA_OPAQUE) a = PVR_ALPHA_OPAQUE;
		vtx_alpha = PVR_Alpha8(a) << PVR_ALPHA_SHIFT;
		PVR_ListBegin(PVR_LIST_TR_POLY);
		PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
		PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA); /* vertex alpha drives the fade */
	} else {
		PVR_ListBegin(PVR_LIST_OP_POLY);
		PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);  /* opaque */
		PVR_SetTexEnv(PVR_GL_MODULATE);
	}
	PVR_SetWrap(PVR_WRAP_REPEAT);                     /* REPEAT (GL leaves skins wrapping;
					     * never inherit a CLAMP pass) */
	/* HW backface cull, scoped to this entity (sprites/beams/particles
	 * stay double-sided: the reset at the end restores NONE). */
	PVR_SetCulling(PVR_AliasCullMode((currententity->flags & RF_WEAPONMODEL) != 0));
	/* No flush: PVR_EmitAliasPrim flushes lazily on the first visible
	 * primitive (a fully-behind model must not strand a header). */

	/* frame lerp setup (same math as gl_mesh.c R_DrawAliasFrameLerp).
	 * R_CullAliasModel already validated frame/oldframe, except for
	 * RF_WEAPONMODEL which skips the cull: validate here so the
	 * indexing below can never read past the frame array (garbage
	 * verts flying off the model). */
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
			Com_DPrintf("%s %s: no such oldframe %d\n", __func__,
					currentmodel->name, currententity->oldframe);
			if (++warn_count == 8)
			{
				Com_DPrintf("%s: further bad frame/oldframe "
					"warnings suppressed\n", __func__);
			}
		}

		currententity->frame = 0;
		currententity->oldframe = 0;
	}

	frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
				  + currententity->frame * paliashdr->framesize);
	verts = v = frame->verts;
	oldframe = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
				     + currententity->oldframe * paliashdr->framesize);
	ov = oldframe->verts;

	frontlerp = 1.0f - backlerp;

	VectorSubtract(currententity->oldorigin, currententity->origin, delta);
	AngleVectors(currententity->angles, vectors[0], vectors[1], vectors[2]);

	delta_move[0] = DotProduct(delta, vectors[0]);
	delta_move[1] = -DotProduct(delta, vectors[1]);
	delta_move[2] = DotProduct(delta, vectors[2]);

	move[0] = delta_move[0];
	move[1] = delta_move[1];
	move[2] = delta_move[2];

	VectorAdd(move, oldframe->translate, move);

	for (i = 0; i < 3; i++)
		move[i] = backlerp * move[i] + frontlerp * frame->translate[i];
	for (i = 0; i < 3; i++)
	{
		frontv[i] = frontlerp * frame->scale[i];
		backv[i] = backlerp * oldframe->scale[i];
	}

	/* move is folded into the entity MVP (post-multiply by T(move)),
	 * so the lerp loop only does scale*byte (PVR_LerpVertsNoMove).
	 * all_front is evaluated on the pre-move MVP against model bounds
	 * (which already include the frame translate) plus the projected
	 * origin delta that was added into move. */
	all_front = PVR_AliasModelAllFront(currentmodel, delta_move,
		backlerp);
	shz_xmtrx_translate(move[0], move[1], move[2]);

	Metrics_End();   /* R_AliasSetup (lighting, matrices, bind, frames) */
	Metrics_Begin("R_AliasLerp");
	PVR_LerpVertsNoMove(currententity, paliashdr->num_xyz, v, ov, verts, s_lerp,
		    frontv, backv);
	Metrics_End();

	/* base skin pass (directional lighting) */
	Metrics_Begin("R_AliasEmit");

	Metrics_Begin("R_AliasEmit1");
	PVR_WalkAliasGlcmds(paliashdr, verts, vtx_alpha, 0, currentmodel,
		all_front);
	Metrics_End();
	
	/* Additive glow overlay (mirrors gl_mesh.c): deferred to
	 * PVR_DrawAliasGlows (TR, post-OP). Submitting ONE/ONE inline here
	 * would open TR mid-OP-pass and poison every later opaque entity
	 * (see above). Translucent entities never glow (GL parity). */
	Metrics_Begin("R_AliasEmit2");
	if (PVR_GlowAllowed() && !(currententity->flags & RF_TRANSLUCENT))
	{
		image_t *glow_skin = NULL;
		qboolean glow_far = false;

		/* Glow distance cull: r_glow_dist > 0 skips the snapshot
		 * + TR re-emit past that distance (squared compare, no sqrt).
		 * Default 0 = always record. */
		if (r_glow_dist && r_glow_dist->value > 0.0f)
		{
			vec3_t d;
			float dist2, max2;

			VectorSubtract(currententity->origin,
				r_newrefdef.vieworg, d);
			dist2 = DotProduct(d, d);
			max2 = r_glow_dist->value * r_glow_dist->value;
			glow_far = (dist2 > max2);
		}

		if (!glow_far)
		{
			if (!currententity->skin && currentmodel->glowskins)
			{
				if ((currententity->skinnum >= 0) &&
					(currententity->skinnum < currentmodel->numskins))
					glow_skin = currentmodel->glowskins[currententity->skinnum];
				else
					glow_skin = currentmodel->glowskins[0];
			}
			if (glow_skin && glow_skin->pvr_vram)
			{
				masktris = Mod_GlowMaskTris(currentmodel,
					currententity->skinnum, NULL);
				if (masktris != 0)
#ifdef WITH_MCMD2
					PVR_RecordAliasGlow(currententity,
						currentmodel, save_frame,
						save_oldframe,
						paliashdr->num_xyz,
						masktris > 0, move,
						delta_move);
#else
					PVR_RecordAliasGlow(currententity,
						currentmodel, currententity->frame,
						currententity->oldframe,
						paliashdr->num_xyz,
						masktris > 0, move,
						delta_move);
#endif
			}
		}
	}
	Metrics_End();  /* R_AliasEmit2 (base pass; glow deferred) */


	/* The entity MVP was loaded above: restore the world MVP so later
	 * world-space passes (glow, water) never inherit it. A stale entity
	 * matrix here displaces world geometry around the entity origin
	 * (e.g. a glow piece visibly orbiting a spinning item). The cull
	 * sense is per-entity state too: back to NONE for the quad passes. */
	Metrics_End();   /* R_AliasEmit (base pass; glow deferred) */
	PVR_SetCulling(PVR_CULLING_NONE);
	PVR_RestoreWorldMatrix();

#ifdef WITH_MCMD2
	if (is_mcmd)
	{
		currententity->frame = save_frame;
		currententity->oldframe = save_oldframe;
	}
#endif
}

/* Masked glow walk: emit only the baked glowing tris instead of the
 * full glcmd list. The soup holds (u,v float + xyz) triples in glcmd
 * winding order, so culling and UVs match the legacy redraw exactly;
 * only the non-glowing prims are skipped. With preclip (normal OP
 * snapshot) the transform is skipped entirely (clip-space came from the
 * base pass); legacy/OOM snapshots still FTRV once per unique masked
 * vert. Floats/shorts are copied out with memcpy: the hunk soup has no
 * alignment guarantee and the file is little-endian (native order here).
 */
static void
PVR_WalkAliasGlowMasked(dmdl_t *paliashdr, const byte *soup, int ntris,
			const float *preclip)
{
	const pvr_alias_scr_t *scr = s_scr;
	const shz_vec4_t *clip = s_clip;
	const byte *vis = s_vis;
	const byte *p;
	pvr_vertex_t *vp;
	uint32_t dr = pvr_dr_addr;
	int t, k;
	int idx[3];
	float tex[6];
	uint16_t x;
	int ev, v;
	int anyvis, allvis;
	int bad;
	qboolean flushed = false;

	if (!soup || ntris <= 0)
		return;
	if (paliashdr->num_xyz <= 0 || paliashdr->num_xyz > MAX_VERTS)
		return;

	memset(s_maskseen, 0, (size_t)paliashdr->num_xyz);

	Metrics_Begin("R_AliasXform");
	p = soup;
	for (t = 0; t < ntris; t++)
	{
		for (k = 0; k < 3; k++)
		{
			const float *lp;
			shz_vec4_t c;
			float invw;
			memcpy(&x, p + k * 12 + 8, sizeof(x));
			if (x < (uint16_t)paliashdr->num_xyz && !s_maskseen[x])
			{
				s_maskseen[x] = 1;
				if (preclip)
				{
					lp = &preclip[x * 4];
					c = shz_vec4_init(lp[0], lp[1],
						lp[2], lp[3]);
				}
				else
				{
					lp = &s_lerp[x * 4];
					c = shz_xmtrx_transform_vec4(
						shz_vec4_init(lp[0], lp[1],
							lp[2], 1.0f));
				}
				s_clip[x] = c;
#ifdef PLATFORM_DC
				invw = shz_invf_fsrra(c.w);
				invw = invw * (2.0f - c.w * invw);
#else
				invw = 1.0f / c.w;
#endif
				s_scr[x].x = c.x * invw;
				s_scr[x].y = c.y * invw;
				s_scr[x].z = invw + pvr_depth_bias;
				s_scr[x].argb = PVR_WHITE_ARGB;
				s_vis[x] = (c.w >= c.z + PVR_NEAR_CLIP_EPSILON);
			}
		}
		p += GLOWMASK_TRI_SIZE;
	}
	Metrics_End();   /* R_AliasXform */

	p = soup;
	for (t = 0; t < ntris; t++)
	{
		bad = 0;
		for (k = 0; k < 3; k++)
		{
			memcpy(&x, p + k * 12 + 8, sizeof(x));
			memcpy(&tex[k * 2], p + k * 12, sizeof(float) * 2);
			if (x >= (uint16_t)paliashdr->num_xyz)
			{
				bad = 1;
				idx[k] = 0;
			}
			else
			{
				idx[k] = x;
			}
		}
		if (bad)
		{
			p += GLOWMASK_TRI_SIZE;
			continue;
		}

		anyvis = 0;
		allvis = 1;
		for (k = 0; k < 3; k++)
		{
			v = vis[idx[k]];
			anyvis |= v;
			allvis &= v;
		}

		if (!anyvis)
		{
			PVR_MetricCount(&mid_drop, "R_AliasDrop", 1);
			ev = 0;
		}
		else if (allvis)
		{
			/* All-visible baked glow triangle: emit directly from
			 * the soup (same 3 verts/EOL as the generic fan path)
			 * and flush the pending header once per entity. */
			if (!flushed)
			{
				pvr_dr_addr = dr;
				PVR_FlushState();
				dr = pvr_dr_addr;
				flushed = true;
			}
			PVR_MetricCount(&mid_glowfan, "R_GlowFan", 1);
			for (k = 0; k < 3; k++)
			{
				dr ^= 32;
				vp = (pvr_vertex_t *)(uintptr_t)dr;
				vp->flags = (k == 2) ?
					PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				vp->x = scr[idx[k]].x;
				vp->y = scr[idx[k]].y;
				vp->z = scr[idx[k]].z;
				vp->u = tex[k * 2];
				vp->v = tex[k * 2 + 1];
				vp->argb = PVR_WHITE_ARGB;
				vp->oargb = 0;
				pvr_dr_commit(vp);
			}
			ev = 3;
		}
		else
		{
			if (!flushed)
			{
				pvr_dr_addr = dr;
				PVR_FlushState();
				dr = pvr_dr_addr;
				flushed = true;
			}
			PVR_MetricCount(&mid_clip, "R_AliasClip", 1);
			pvr_dr_addr = dr;
			PVR_ClipAndSubmitTriangle(clip[idx[0]], clip[idx[1]],
				clip[idx[2]],
				tex[0], tex[1], tex[2], tex[3], tex[4], tex[5],
				PVR_WHITE_ARGB, PVR_WHITE_ARGB, PVR_WHITE_ARGB);
			dr = pvr_dr_addr;
			ev = 3;
		}

		pvr_dr_addr = dr;
		PVR_MetricCount(&mid_glowverts, "R_GlowVertsA", ev);
		PVR_MetricCount(&mid_prims, "R_AliasPrims", 1);
		PVR_MetricCount(&mid_idx, "R_AliasIdx", 3);
		p += GLOWMASK_TRI_SIZE;
	}
	pvr_dr_addr = dr;
}

/*
 * Glow-only submit for one deferred opaque entity. Fast path: re-emits
 * the OP-pass snapshot (same geometry, so it depth-tests GEQUAL against
 * the base). Masked models carry clip-space coords and skip the matrix
 * setup + FTRV entirely. Fallback (snapshot OOM): re-runs the entity
 * setup (MVP incl. weapon path, frame validation, MCMD slots, lerp)
 * like the base pass. Either way emits the matching *_glow skin
 * unlit-white in TR (ONE/ONE).
 */
static void
PVR_DrawAliasGlowOne(pvr_alias_glow_t *g)
{
	entity_t *e;
	const model_t *model;
	int i;
	dmdl_t *paliashdr;
	image_t *glow_skin = NULL;
	const byte *soup;
	int ntris;
	vec3_t move, delta, delta_move, vectors[3];
	vec3_t frontv, backv;
	daliasframe_t *frame, *oldframe;
	dtrivertx_t *v, *ov, *verts;
	float backlerp;
#ifdef WITH_MCMD2
	int save_frame, save_oldframe;
#endif
#ifdef WITH_MCMD2
	qboolean is_mcmd;
#endif
	qboolean use_snap;
	qboolean preclip_ok;
	qboolean all_front = false;
	float *saved_lerp;
	float frontlerp;

	e = &g->ent;
	model = g->model;

	paliashdr = (dmdl_t *)model->extradata;
	if (!Mod_AliasHeaderValid(paliashdr))
		return;

	if (!PVR_AliasScratch(paliashdr->num_xyz))
		return;

	if (e->skin)
		return;  /* custom player skin: no glow twin (GL parity) */
	if (!model->glowskins)
		return;
	if ((e->skinnum >= 0) && (e->skinnum < model->numskins))
		glow_skin = model->glowskins[e->skinnum];
	else
		glow_skin = model->glowskins[0];
	if (!glow_skin || !glow_skin->pvr_vram)
		return;

	backlerp = e->backlerp;

	ntris = Mod_GlowMaskTris(model, e->skinnum, &soup);
	use_snap = (g->lerp_snap && g->nverts == paliashdr->num_xyz &&
		(!g->preclip || ntris > 0));
	preclip_ok = (use_snap && g->preclip);
	if (!preclip_ok)
	{
		e->angles[PITCH] = -e->angles[PITCH];
		if (e->flags & RF_WEAPONMODEL)
		{
			PVR_SetupGunMatrices();
			PVR_SetupWeaponMatrices(e);
		}
		else
			PVR_SetupEntityMatrices(e);
		e->angles[PITCH] = -e->angles[PITCH];
		if (use_snap)
		{
			all_front = PVR_AliasModelAllFront(model, g->delta_move,
				backlerp);
			shz_xmtrx_translate(g->move[0], g->move[1], g->move[2]);
		}
	}
	pvr_depth_bias = g->depth_bias;

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);  /* additive */
	PVR_SetTexEnv(PVR_GL_MODULATE);
	PVR_SetWrap(PVR_WRAP_REPEAT);
	PVR_SetCulling(PVR_AliasCullMode((e->flags & RF_WEAPONMODEL) != 0));
	PVR_BindTexture(glow_skin);
	/* No flush: PVR_EmitAliasPrim flushes lazily (the masked glow subset can be wholly behind even when the base emitted). */

	Metrics_AccumulateCount("R_GlowDraw", 1);

	if (use_snap)
	{
		/* Fast path: OP-pass snapshot. No Ensure (slots were
		 * clobbered by later entities), no frame validation (same
		 * header the base pass validated), no re-lerp. Masked
		 * models reuse the base pass clip-space verts (no FTRV);
		 * legacy models ride model-space s_lerp. */
		saved_lerp = s_lerp;
		if (ntris > 0)
		{
			if (preclip_ok)
				PVR_WalkAliasGlowMasked(paliashdr, soup, ntris,
					g->lerp_snap);
			else
			{
				s_lerp = g->lerp_snap;
				PVR_WalkAliasGlowMasked(paliashdr, soup, ntris,
					NULL);
				s_lerp = saved_lerp;
			}
		}
		else
		{
			s_lerp = g->lerp_snap;
			PVR_WalkAliasGlcmds(paliashdr, NULL, 0, 1, model,
				all_front);
			s_lerp = saved_lerp;
		}
	}
	else
	{
		/* Fallback (snapshot OOM at record time): legacy re-decode. */
#ifdef WITH_MCMD2
		is_mcmd = (paliashdr->ident == MCMD_MAGIC);
		save_frame = e->frame;
		save_oldframe = e->oldframe;
		if (is_mcmd)
		{
			MCMD_EnsureFrames(paliashdr, e->oldframe, e->frame);
			/* Equal frames: alias both draw slots onto slot 0 so
			 * the lerp takes the single-frame fast path. */
			if (save_frame == save_oldframe)
			{
				e->frame = 0;
				e->oldframe = 0;
			}
			else
			{
				e->frame = 1;
				e->oldframe = 0;
			}
		}
#endif

		if ((e->frame >= paliashdr->num_frames) || (e->frame < 0))
		{
			e->frame = 0;
			e->oldframe = 0;
		}
		if ((e->oldframe >= paliashdr->num_frames) || (e->oldframe < 0))
		{
			e->frame = 0;
			e->oldframe = 0;
		}

		frame = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
					  + e->frame * paliashdr->framesize);
		verts = v = frame->verts;
		oldframe = (daliasframe_t *)((byte *)paliashdr + paliashdr->ofs_frames
					     + e->oldframe * paliashdr->framesize);
		ov = oldframe->verts;

		frontlerp = 1.0f - backlerp;

		VectorSubtract(e->oldorigin, e->origin, delta);
		AngleVectors(e->angles, vectors[0], vectors[1], vectors[2]);

		delta_move[0] = DotProduct(delta, vectors[0]);
		delta_move[1] = -DotProduct(delta, vectors[1]);
		delta_move[2] = DotProduct(delta, vectors[2]);

		move[0] = delta_move[0];
		move[1] = delta_move[1];
		move[2] = delta_move[2];

		VectorAdd(move, oldframe->translate, move);

		for (i = 0; i < 3; i++)
			move[i] = backlerp * move[i] + frontlerp * frame->translate[i];
		for (i = 0; i < 3; i++)
		{
			frontv[i] = frontlerp * frame->scale[i];
			backv[i] = backlerp * oldframe->scale[i];
		}

		all_front = PVR_AliasModelAllFront(model, delta_move, backlerp);
		shz_xmtrx_translate(move[0], move[1], move[2]);
		PVR_LerpVertsNoMove(e, paliashdr->num_xyz, v, ov, verts, s_lerp,
			    frontv, backv);
		PVR_WalkAliasGlcmds(paliashdr, verts, 0, 1, model,
			all_front);

#ifdef WITH_MCMD2
		if (is_mcmd)
		{
			e->frame = save_frame;
			e->oldframe = save_oldframe;
		}
#endif
	}

	PVR_SetCulling(PVR_CULLING_NONE);
	PVR_RestoreWorldMatrix();
	pvr_depth_bias = 0.0f;
}

/* TR-phase submit of all opaque-entity glow overlays recorded during the
 * OP pass. Called from R_RenderFrame after every OP draw is finished. */
void
PVR_DrawAliasGlows(void)
{
	int i;

	if (!PVR_GlowAllowed())
	{
		PVR_AliasGlowsReset();   /* gated off: drop this frame's overlays
					  * (Reset frees the orphans) */
		return;
	}
	if (s_glow_n <= 0)
		return;

	PVR_RestoreWorldMatrix();

	for (i = 0; i < s_glow_n; i++)
	{
		if (s_glow_queue[i].active)
			PVR_DrawAliasGlowOne(&s_glow_queue[i]);
	}

	/* Snapshots are single-frame TEMP: free fallback ones at flush
	 * (Reset covers a frame that recorded but never flushed). Pooled
	 * snapshots need no free: the bump pointer rewinds in Reset. */
	for (i = 0; i < s_glow_n; i++)
	{
		if (s_glow_queue[i].lerp_snap && !s_glow_queue[i].pooled)
		{
			Z_Free(s_glow_queue[i].lerp_snap);
			s_glow_queue[i].lerp_snap = NULL;
		}
	}

	s_glow_n = 0;
	PVR_RestoreWorldMatrix();
}

/*
 * PVR_DrawBeam -- railgun/lightning beam (RF_BEAM).
 *
 * Mirrors gl_main.c R_DrawBeam. Path r_laser_2d (default): a flat quad from
 * the entity origin to oldorigin, oriented perpendicular to the view (right =
 * cross(to_camera, direction)), drawn untextured in the TR list with normal
 * alpha blend. Path r_laser_2d == 0: a 6-sided tube around the beam axis.
 * Color = pal_gammatable[pal_base[skinnum]] (GL runs beam colors through
 * the gamma table), alpha = entity alpha clamped to 0..1.
 */
static void PVR_DrawBeam(const entity_t *e)
{
	vec3_t oldorigin, origin, direction, normalized_direction;
	vec3_t right, to_camera, perpvec;
	vec3_t start_points[PVR_NUM_BEAM_SEGS], end_points[PVR_NUM_BEAM_SEGS];
	vec3_t quad[4];
	shz_vec4_t clip[4];
	shz_vec4_t sclip[PVR_NUM_BEAM_SEGS], eclip[PVR_NUM_BEAM_SEGS];
	uint32_t argb;
	int raw[3];
	float alpha;
	int i, pointb;

	VectorCopy(e->oldorigin, oldorigin);
	VectorCopy(e->origin, origin);

	VectorSubtract(oldorigin, origin, direction);
	VectorCopy(direction, normalized_direction);
	if (VectorNormalize(normalized_direction) == 0)
		return;

	/* GL parity: R_DrawBeam indexes pal_base by skinnum and runs each
	 * channel through pal_gammatable. The old PVR path uploaded the raw
	 * palette bytes with ONE/ONE additive blend, which blew out to white
	 * over bright surfaces where GL alpha-blends the gamma color. */
	raw[0] = (LittleLong(pal_base[e->skinnum & PVR_PAL_IDX_MASK])) & PVR_PAL_IDX_MASK;
	raw[1] = (LittleLong(pal_base[e->skinnum & PVR_PAL_IDX_MASK]) >> PVR_GREEN_SHIFT) & PVR_PAL_IDX_MASK;
	raw[2] = (LittleLong(pal_base[e->skinnum & PVR_PAL_IDX_MASK]) >> PVR_RED_SHIFT) & PVR_PAL_IDX_MASK;
	alpha = e->alpha;
	if (alpha < 0.0f)
		alpha = 0.0f;
	if (alpha > 1.0f)
		alpha = 1.0f;
	argb = PVR_PackARGB((unsigned)(alpha * PVR_CHANNEL_MAXF),
			(unsigned)pal_gammatable[raw[0]],
			(unsigned)pal_gammatable[raw[1]],
			(unsigned)pal_gammatable[raw[2]]);

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_GL_MODULATE); /* untextured: ignored, never inherit CLAMP */
	PVR_SetCulling(PVR_CULLING_NONE); /* beams stay double-sided, like sprites */
	PVR_BindTexture(NULL);             /* untextured; clipper flushes lazily */

	Metrics_AccumulateCount("R_BeamDraw", 1);

	PVR_RestoreWorldMatrix();

	if (r_laser_2d->value)
	{
		VectorSubtract(r_origin, origin, to_camera);
		CrossProduct(to_camera, normalized_direction, right);
		if (VectorNormalize(right) < PVR_BEAM_PARALLEL_EPS)
			PerpendicularVector(right, normalized_direction);
		VectorScale(right, e->frame / PVR_BEAM_HALF, right);

		VectorSubtract(origin, right, quad[0]);
		VectorAdd(origin, right, quad[1]);
		VectorSubtract(oldorigin, right, quad[2]);
		VectorAdd(oldorigin, right, quad[3]);

		for (i = 0; i < 4; i++)
		{
			clip[i] = shz_xmtrx_transform_vec4(
				shz_vec4_init(quad[i][0], quad[i][1], quad[i][2], 1.0f));
		}

		/* Quad as one 4-vertex strip when fully visible; rotated
		 * corners keep the original (0,1,2)+(1,3,2) triangles and
		 * winding in both the strip and clipped fallback. */
		PVR_ClipAndSubmitQuad(clip[0], clip[1], clip[3], clip[2],
				      0.0f, 0.0f, 0.0f, 0.0f,
				      0.0f, 0.0f, 0.0f, 0.0f,
				      argb, argb, argb, argb);
		return;
	}

	/* 3D tube: same construction as the GL path (PerpendicularVector +
	 * PVR_NUM_BEAM_SEGS rotated ring verts at each end). Float step:
	 * no doubles in a render path (FPSCR.PR=1 + FTRV/FIPR hangs real
	 * HW). Each side is 2 independent triangles: culling is NONE so no
	 * strip-parity fixup is needed, and every triangle the clipper
	 * emits is EOL-terminated. */
	PerpendicularVector(perpvec, normalized_direction);
	VectorScale(perpvec, e->frame / PVR_BEAM_HALF, perpvec);

	/* Build all ring vertices BEFORE restoring the MVP: on DC
	 * RotatePointAroundVector (CPU_RotatePointAroundVector) clobbers
	 * XMTRX with its rotation matrix, so transforming inside this loop
	 * would project with the rotation instead of the world MVP and
	 * leave XMTRX dirty for the next draw. */
	for (i = 0; i < PVR_NUM_BEAM_SEGS; i++)
	{
		RotatePointAroundVector(start_points[i], normalized_direction,
				perpvec, 60.0f * (float)i);
		VectorAdd(start_points[i], origin, start_points[i]);
		VectorAdd(start_points[i], direction, end_points[i]);
	}

	PVR_RestoreWorldMatrix();

	for (i = 0; i < PVR_NUM_BEAM_SEGS; i++)
	{
		sclip[i] = shz_xmtrx_transform_vec4(
			shz_vec4_init(start_points[i][0], start_points[i][1],
				start_points[i][2], 1.0f));
		eclip[i] = shz_xmtrx_transform_vec4(
			shz_vec4_init(end_points[i][0], end_points[i][1],
				end_points[i][2], 1.0f));
	}

	for (i = 0; i < PVR_NUM_BEAM_SEGS; i++)
	{
		pointb = (i + 1) % PVR_NUM_BEAM_SEGS;
		PVR_ClipAndSubmitTriangle(sclip[i], eclip[i], sclip[pointb],
				0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
				argb, argb, argb);
		PVR_ClipAndSubmitTriangle(eclip[i], eclip[pointb], sclip[pointb],
				0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
				argb, argb, argb);
	}
}

/*
 * Entity passes: opaque first, translucent second (mirrors GL's
 * R_DrawEntitiesOnList(false/true)). The TA opens each list at most once
 * per scene in HW order OP->TR->PT: interleaving OP/TR per entity would
 * reopen finished lists, which PVR_ListBegin drops -- opaque geometry
 * would then be submitted into TR with no depth write. In combat scenes
 * (beams, explosions, translucent shells mixed with opaque enemies) that
 * corrupts everything submitted after, including flares/lens.
 *
 * Skin sort: the opaque alias pass groups entities by skin so
 * consecutive draws share the compiled poly header (PVR_FlushState only
 * submits on change). Insertion sort over <=128 entities; the TR pass
 * keeps entity order (blend order matters there, and OP is depth-tested
 * so reorder is invisible).
 */
static const image_t *PVR_AliasSortSkin(entity_t *e, const model_t *m)
{
	if (e->skin)
		return e->skin;
	if (!m->skins)
		return r_notexture;
	if ((e->skinnum >= 0) && (e->skinnum < m->numskins) &&
		m->skins[e->skinnum])
		return m->skins[e->skinnum];
	return m->skins[0];
}

static void PVR_DrawEntitiesPass(qboolean translucent)
{
	int i;
	int alias_idx[MAX_ENTITIES];
	uintptr_t alias_key[MAX_ENTITIES];
	int alias_n = 0;

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];
		const model_t *currentmodel;

		if (currententity->flags & RF_VIEWERMODEL)
			continue;              /* shadow only, never drawn */
		if (currententity->flags & RF_WEAPONMODEL)
			continue;              /* view weapon not drawn (needs depthhack) */

		currentmodel = currententity->model;

		if (currententity->flags & RF_BEAM)
		{
			/* beams are alpha-blended TR: translucent pass only */
			if (translucent)
				PVR_DrawBeam(currententity);
			continue;
		}

		if (!currentmodel)
			continue;

		switch (currentmodel->type)
		{
			case mod_alias:
				if (((currententity->flags & RF_TRANSLUCENT) != 0)
				    == translucent)
				{
					if (!translucent && alias_n < MAX_ENTITIES)
					{
						alias_idx[alias_n] = i;
						alias_key[alias_n] =
							(uintptr_t)PVR_AliasSortSkin(
								currententity,
								currentmodel);
						alias_n++;
					}
					else
						PVR_DrawAliasModel(currententity,
							currentmodel,
							translucent);
				}
				break;
			case mod_sprite:
				/* Sprites pick their pass internally: RF_TRANSLUCENT by
				 * flag, others by skin alpha (alpha skins blend in TR
				 * even with entity alpha opaque -- the OP list ignores
				 * texel alpha). Gate by the same rule so each pass opens
				 * a single list. */
				if (PVR_SpriteNeedsBlend(currententity, currentmodel)
				    == translucent)
					PVR_DrawSpriteModel(currententity, currentmodel);
				break;
			case mod_brush:
				/* brush entities (doors/platforms/buttons) */
				PVR_DrawBrushModel(currententity, currentmodel,
						   translucent);
				break;
			default:
				break;
		}
	}

	if (!translucent && alias_n > 1)
	{
		int a, b, key_idx;
		uintptr_t key_val;

		/* insertion sort by skin (alias_n <= 128: trivial cost) */
		for (a = 1; a < alias_n; a++)
		{
			key_idx = alias_idx[a];
			key_val = alias_key[a];
			b = a - 1;
			while (b >= 0 && alias_key[b] > key_val)
			{
				alias_idx[b + 1] = alias_idx[b];
				alias_key[b + 1] = alias_key[b];
				b--;
			}
			alias_idx[b + 1] = key_idx;
			alias_key[b + 1] = key_val;
		}
	}

	if (!translucent)
	{
		for (i = 0; i < alias_n; i++)
		{
			entity_t *currententity =
				&r_newrefdef.entities[alias_idx[i]];

			if (currententity->model)
				PVR_DrawAliasModel(currententity,
					currententity->model, false);
		}
	}
}

void PVR_DrawEntitiesOnList(void)
{
	Metrics_Begin("R_DrawEntities");

	PVR_EntityLightmapsReset();
	/* NOTE: glow queue reset lives in R_RenderFrame (before the
	 * viewmodel): the viewmodel records first, entities append. */
	if (!r_drawentities->value)
	{
		Metrics_End();
		return;
	}

	PVR_DrawEntitiesPass(false);   /* opaque: stays in OP (glows deferred) */
	PVR_DrawEntitiesPass(true);    /* translucent: OP done, TR opens once */

	Metrics_End();
}

/*
 * First-person weapon pass (RF_WEAPONMODEL), drawn last so the gun renders on
 * top. Uses the gun-FOV projection + PVR_WEAPON_DEPTH_BIAS (lifts it above the
 * world depth). The depth bias resets next frame in PVR_BeginFrame.
 */
void PVR_DrawViewModel(void)
{
	int i;

	Metrics_Begin("R_DrawViewModel");

	if (!r_drawentities->value)
	{
		Metrics_End();
		return;
	}

	/* hand 2 hides the view weapon (mirrors GL's r_lefthand == 2 early
	 * out in R_DrawAliasModel). */
	if (r_lefthand && r_lefthand->value == 2.0f)
	{
		Metrics_End();
		return;
	}

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];
		const model_t *currentmodel;

		if (currententity->flags & RF_VIEWERMODEL)
			continue;
		if (currententity->flags & RF_TRANSLUCENT)
			continue;
		if (!(currententity->flags & RF_WEAPONMODEL))
			continue;

		currentmodel = currententity->model;
		if (!currentmodel || currentmodel->type != mod_alias)
			continue;

		PVR_DrawAliasModel(currententity, currentmodel, false);
	}

	Metrics_End();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */