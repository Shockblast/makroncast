/*
 * Makroncast - r_lmdyn.c
 *
 * Shared single-write dynamic-lightmap block policy (renderer-agnostic).
 *
 * Deferred renderers (GLdc: geometry is queued in RAM and only rasterized
 * at swap, so every queued poly samples the FINAL texture content) require
 * that a dynamic lightmap texture be written exactly once per frame.
 * Re-uploading a reused block mid-frame -- the historical GL classic-path
 * behavior -- leaves every dynamic surface sampling the last upload
 * (muzzle-flash symptom: whole faces lit) on top of costing one full
 * texture conversion + upload per flush on GLdc.
 *
 * Policy implemented here (mirrors the native-PVR dynamic atlas, which has
 * always worked this way on the same hardware):
 *
 *   - R_LMDynBegin() resets the per-frame block, once per frame.
 *   - R_LMDynPlace() tries to fit one surface; on success it records the
 *     block coordinates in surf->dlight_s/dlight_t and the caller rebuilds
 *     the luxels with R_BuildLightMap. On failure (block full or oversized
 *     surface) it returns false and the caller MUST draw the surface with
 *     its static lightmap instead of flushing and reusing the block.
 *
 * Pure CPU code: no GL, PVR, KOS or platform calls. The actual luxel build
 * (R_BuildLightMap), upload (glTexSubImage2D / PVR VRAM) and draw stay in
 * each renderer. Safe to link into every renderer build (GL/GLdc/PVR,
 * PC/DC).
 */

#include "r_shared.h"

/* One luxel covers 16x16 world units (both renderers historically use
 * extents >> 4 for the lightmap dimensions). */
#define LM_LUXEL_SHIFT 4

void
R_LMDynBegin(int *dyn_alloc, int bw)
{
	R_LMAtlasReset(dyn_alloc, bw);
}

qboolean
R_LMDynPlace(struct msurface_s *surf, int *dyn_alloc, int bw, int bh)
{
	int smax, tmax;
	int x, y;

	if (!surf || !dyn_alloc)
	{
		return false;
	}

	smax = (surf->extents[0] >> LM_LUXEL_SHIFT) + 1;
	tmax = (surf->extents[1] >> LM_LUXEL_SHIFT) + 1;

	if ((smax <= 0) || (tmax <= 0) ||
	    (smax > bw) || (tmax > bh))
	{
		return false;
	}

	if (!R_LMAtlasAlloc(dyn_alloc, bw, bh, smax, tmax, &x, &y))
	{
		return false; /* full: caller falls back to the static lightmap */
	}

	surf->dlight_s = x;
	surf->dlight_t = y;
	return true;
}
