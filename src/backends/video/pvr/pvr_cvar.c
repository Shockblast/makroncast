/*
 * Makroncast - pvr_cvar.c
 *
 * Native PVR renderer CVAR and command registration.
 *
 * All cvars the PVR renderer consumes are renderer-shared and are registered
 * once by R_RegisterShared() (refresh/r_cvar.c) under their r_* names --
 * the same names the GL build reads through the #define aliases in
 * gl/header/local.h. PVR-only cvars (no GL equivalent) live here.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

cvar_t *pvr_lightmaps;
cvar_t *pvr_vertexlight_bilineal;
cvar_t *pvr_cullalias;
cvar_t *pvr_cullworld;
cvar_t *pvr_strip_fast;
cvar_t *pvr_showlightmap;
cvar_t *pvr_particle_fast;
cvar_t *r_dither;

void R_RegisterPVR(void)
{
	/* Register shared cvars + commands first */
	R_RegisterShared();

	/* 1 = static lightmap multiply pass (needs atlas VRAM; falls back to
	 * vertex mode automatically when the atlases don't fit),
	 * 0 = per-vertex lighting (cheapest VRAM). */
	pvr_lightmaps = Cvar_Get("pvr_lightmaps", "1", CVAR_ARCHIVE);

	/* Vertex-light sampling (pvr_lightmaps 0 / atlas-OOM fallback):
	 * 1 = bilinear blend of the 4 surrounding luxels at each vertex,
	 * 0 = legacy nearest-texel sample (cheaper on SH-4). */
	pvr_vertexlight_bilineal = Cvar_Get("pvr_vertexlight_bilineal", "0", CVAR_ARCHIVE);

	/* MD2 HW backface cull (mirrors GL's glCullFace(GL_FRONT)): 0 = off
	 * (legacy double-sided), 1 = cull CCW (default), 2 = cull CW.
	 * If models show holes, the sense is backwards: flip it at runtime
	 * (dev menu) instead of rebuilding. */
	pvr_cullalias = Cvar_Get("pvr_cullalias", "1", CVAR_ARCHIVE);

	/* World/brush HW backface cull (same GL_FRONT parity as above).
	 * Redundant with the software sidebit filter by design: every
	 * submitted poly is already front-facing, so this only guards
	 * future emitters. Separate cvar to bisect winding issues. */
	pvr_cullworld = Cvar_Get("pvr_cullworld", "1", CVAR_ARCHIVE);

	/* Convex zig-zag strip fast-path in PVR_EmitPoly (pvr_surf.c): 1 = on
	 * (n verts per convex poly), 0 = force the fan-triangle path for every
	 * poly (3*(n-2) verts, exactly what GL draws as GL_TRIANGLE_FAN).
	 * Diagnostic + safety gate: if fused concave polys ever slip past the
	 * convexity test, 0 renders them correctly at a vertex cost. */
	pvr_strip_fast = Cvar_Get("pvr_strip_fast", "1", CVAR_ARCHIVE);

	/* Lightmap-only debug view: 1 = skip the opaque white base (and warp
	 * water), leaving just the multiply + glow over clear. A displaced
	 * multiply (MVP leak) or shifted UVs show as moved light blobs on
	 * black instead of hiding inside the textured world. Default 0. */
	pvr_showlightmap = Cvar_Get("pvr_showlightmap", "0", CVAR_ARCHIVE);

	/* Particle pass fast path: 1 = precompute clip-space camera axes and
	 * transform only each particle origin (1 FTRV, shared z/w, single
	 * near test, direct DR emit); 0 = legacy per-corner 4-FTRV path.
	 * HW A/B validated: default 1 (dev menu toggle kept for fallback). */
	pvr_particle_fast = Cvar_Get("pvr_particle_fast", "1", CVAR_ARCHIVE);

	/* 0 = no menu backdrop (transparent, diagnostic), 1 = classic
	 * DST_COLOR/ZERO multiply stipple, 2 = alpha-blended stipple
	 * (same look, no exotic blend factors). Default 2: the multiply
	 * version drops the whole TR list on some TA implementations. */
	r_dither = Cvar_Get("r_dither", "2", CVAR_ARCHIVE);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */