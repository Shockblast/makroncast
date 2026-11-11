/*
 * Makroncast - gfx_pvr_dc.c
 *
 * Dreamcast GFX HAL for the native PVR renderer. Replaces gfx_gl_dc.c when
 * BUILD_TYPE=pvr. All state lives in pvr_context (per-poly header), so the
 * state setters are no-ops; the frame lifecycle drives the PVR scene.
 */

#include "header/hal_gfx.h"
#include "header/hal_video.h"
#include "../pvr/pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

extern viddef_t viddef;

static qboolean pvr_gfx_inited = false;

qboolean GFX_Init(void)
{
	/* Display init (vid_init + pvr_init) happens in R_Init via PVR_Backend_Init.
	 * GFX_Init is only called from GLimp_Init on the GL path; on PVR the
	 * renderer owns the init, so this is a pass-through guard. */
	if (!pvr_gfx_inited) {
		PVR_Backend_Init();
		pvr_gfx_inited = true;
	}
	return true;
}

void GFX_Shutdown(void)
{
	if (pvr_gfx_inited) {
		PVR_Backend_Shutdown();
		pvr_gfx_inited = false;
	}
}

void GFX_BeginFrame(void) { PVR_BeginFrame(); }
void GFX_EndFrame(void)   { PVR_EndFrame(); }   /* UNICO swap por frame */

void GFX_GetDrawableSize(int *w, int *h)
{
	*w = viddef.width;
	*h = viddef.height;
}

/* State lives per-poly in pvr_context; nothing global to set. */
void GFX_SetBlend(gfx_blend_t mode) { (void)mode; }
void GFX_SetCull(gfx_cull_t mode)   { (void)mode; }
void GFX_SetDepth(qboolean test, qboolean write) { (void)test; (void)write; }
void GFX_SetScissor(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }

/* Palette RAM bank 0 (shared palette) + custom banks 1..3 (exact-match
 * cache in pvr_image.c, reprogrammed here so gamma follows for them too). */
void GFX_SetPalette(const uint32_t *pal256)
{
	PVR_PaletteSetBank(PVR_PAL_BANK_STD, pal256);
	PVR_PaletteRefreshCustom();
}

/* Not used by the native renderer (world/entities draw via pvr_surf/pvr_*). */
void GFX_DrawWorld(void *world_data)  { (void)world_data; }
void GFX_DrawEntity(void *ent_data)   { (void)ent_data; }

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */