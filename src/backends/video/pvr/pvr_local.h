/*
 * Makroncast - pvr_local.h
 *
 * Native Dreamcast PVR renderer (RENDERER_PVR).
 *
 * Replaces GLdc on the Dreamcast. Geometry is submitted straight to the PVR
 * Tile Accelerator through the store queues (pvr_dr_*), transforming one small
 * batch at a time with the SH-4 XMTRX (FTRV via sh4zam). The high-level render
 * logic (world walk, culling, glpoly_t build -- see "Frontera base compartida"
 * in the plan) is shared with the gl/ renderer; only the low-level submission
 * is PVR-specific.
 *
 * Frame model:
 *   PVR_BeginFrame()                      // pvr_scene_begin()
 *     PVR_ListBegin(PVR_LIST_OP_POLY)     //   opaque: world
 *       ... submit surfaces ...           //   pvr_dr_target/commit per vertex
 *     PVR_ListBegin(PVR_LIST_TR_POLY)     //   translucent (water, later)
 *   PVR_EndFrame()                        // pvr_scene_finish()
 *
 * Lists open lazily in hardware order OP -> TR -> PT; reopening a finished
 * list is dropped (bitmask) instead of tripping KOS.
 */

#ifndef PVR_LOCAL_H
#define PVR_LOCAL_H

#define REF_VERSION "Makroncast PVR Refresher"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <dc/pvr.h>
#include <dc/video.h>
#include <dc/pvr/pvr_mem.h>
#include <dc/pvr/pvr_txr.h>
#include <dc/pvr/pvr_pal.h>
#include <sh4zam/shz_matrix.h>
#include <sh4zam/shz_vector.h>

#include "../refresh/r_shared.h"
#include "../ref.h"

/*============================================================================
 * cvar  (pvr_cvar.c)  -- PVR-equivalent cvars of the GL renderer
 *==========================================================================*/
void     R_RegisterPVR(void);
extern cvar_t *r_pvr_lightmaps;   /* 0 = vertex lighting (default), 1 = lightmap multiply pass */
/* Renderer-shared cvars are declared in r_shared.h (r_cvar.c registers them
 * as r_*); the GL build reads the same values via #define aliases in
 * gl/header/local.h (gl_dynamic -> r_dynamic, etc.). */

/*============================================================================
 * backend  (pvr_backend.c)
 *==========================================================================*/
void     PVR_Backend_Init(void);          /* vid_init + pvr_init + palette */
void     PVR_Backend_Shutdown(void);
void     PVR_BeginFrame(void);            /* pvr_scene_begin */
void     PVR_EndFrame(void);              /* pvr_scene_finish (submit + swap) */
void     PVR_ListBegin(int list);         /* lazy open, enforce OP->TR->PT */
void     PVR_SetClearColor(float r, float g, float b);
void     PVR_DrawTestTriangle(void);      /* pipeline smoke test */

extern int      pvr_frame_list;           /* currently open list, -1 = none */
extern float    pvr_depth_bias;           /* added to submitted 1/w (weapon) */

/*============================================================================
 * rmath  (pvr_rmath.c)
 *==========================================================================*/
void     PVR_SetupGLMatrices(int scale);  /* world MVP from r_refdef -> XMTRX */
void     PVR_TransformVertex(pvr_vertex_t *out, const float pos[3]);
void     PVR_StoreWorldMatrix(void);
void     PVR_RestoreWorldMatrix(void);
void     PVR_SetupEntityMatrices(entity_t *e);
void     PVR_SetupGunMatrices(void);

/*============================================================================
 * alias  (pvr_alias.c)  -- MD2 entity models
 *==========================================================================*/
void     PVR_DrawEntitiesOnList(void);
void     PVR_DrawViewModel(void);

/*============================================================================
 * sprite  (pvr_sprite.c)  -- SP2 billboards
 *==========================================================================*/
void     PVR_DrawSpriteModel(entity_t *e, const model_t *m);

/*============================================================================
 * particle  (pvr_particle.c)  -- colored quads (TR list)
 *==========================================================================*/
void     PVR_DrawParticles(void);

/*============================================================================
 * sky  (pvr_sky.c)  -- env-face cube around the camera
 *==========================================================================*/
void     PVR_DrawSky(void);

/*============================================================================
 * draw  (pvr_draw.c)  -- 2D/UI (R_Draw* + Draw_InitLocal)
 *==========================================================================*/
void     Draw_InitLocal(void);

/*============================================================================
 * context  (pvr_context.c)  -- poly-header cache
 *==========================================================================*/
#define PVR_TEXENV_MODULATEALPHA 0x2A01
void     PVR_SetBlend(int src, int dst);  /* GL-style blend factors */
void     PVR_SetTexEnv(int env);         /* GL_REPLACE / GL_MODULATE / MODULATEALPHA */
void     PVR_SetWrap(int clamp_1_repeat_0); /* UV wrap for the compiled header */
void     PVR_SetDepthTest(int enable_1_disable_0); /* per-poly depth test (GL parity) */
void     PVR_FlushState(void);            /* compile+submit header if dirty */
void     PVR_ResetState(void);            /* invalidate header cache (frame start) */

/*============================================================================
 * alloc  (pvr_alloc.c)  -- VRAM texture pool
 *==========================================================================*/
void     PVR_TexAlloc_Init(void);
void     PVR_TexAlloc_Shutdown(void);
void    *PVR_VramAlloc(unsigned bytes);   /* pvr_ptr_t; NULL on OOM */
void     PVR_VramFree(void *ptr);
size_t   PVR_VramFreeBytes(void);
size_t   PVR_VramTrackedBytes(void);      /* exact live bytes (estimator cross-check) */
void    *PVR_VramAllocStalePurge(unsigned bytes); /* OOM: purge stale + retry (pvr_image.c) */

/*============================================================================
 * image  (pvr_image.c)  -- texture upload
 *==========================================================================*/
void     PVR_PaletteInit(void);
void     PVR_PaletteSetBank(int bank, const uint32_t *rgba256);
void     PVR_InitRendererImages(void);
void     PVR_UploadTextureVQ(image_t *img, const void *vq_data, size_t vq_size,
                             uint32_t fmt_16bpp, int w, int h);
void     PVR_UploadTextureRawStride(image_t *img, const void *raw_data,
                                     size_t raw_size, uint32_t fmt_16bpp,
                                     int w, int h);
void     PVR_UploadTextureIndexed(image_t *img, const byte *indices, int w, int h,
                                  int palbank);
void     PVR_UploadTexture(image_t *img, const void *rgba, int w, int h,
                           int has_alpha);
void     PVR_FreeTexture(image_t *img);
void     PVR_BindTexture(image_t *img);   /* records the bound texture */
extern image_t *pvr_bound_texture;

/*============================================================================
 * clip  (pvr_clip.c)  -- near-plane clipping (MANDATORY)
 *==========================================================================*/
#define PVR_NEAR_CLIP_EPSILON 1e-4f
#define PVR_MAX_POLY_VERTS 64
void     PVR_ClipAndSubmitTriangle(shz_vec4_t p0, shz_vec4_t p1, shz_vec4_t p2,
                                   float u0, float v0, float u1, float v1,
                                   float u2, float v2,
                                   uint32_t c0, uint32_t c1, uint32_t c2);
void     PVR_EmitPoly(glpoly_t *p, const float *uu, const float *vv,
                      const uint32_t *col);

/*============================================================================
 * light  (pvr_light.c)  -- dynamic lights: flashblend discs
 *==========================================================================*/
void     PVR_RenderDlights(void);

/*============================================================================
 * lightmap  (pvr_lightmap.c)  -- static lightmap atlases (optional pass)
 *==========================================================================*/
void     PVR_LM_Shutdown(void);
void     PVR_LM_PinImages(void);
void     PVR_LM_BeginDynamic(void);
qboolean PVR_LM_AllocDynamic(struct msurface_s *surf);
void     PVR_LM_UploadDynamic(void);
struct image_s *PVR_LM_DynamicImage(void);
qboolean PVR_LightmapsResident(void);
struct image_s *PVR_LightmapImage(int atlas);
size_t   PVR_LightmapsVRAMBytes(void);

/*============================================================================
 * shadow  (pvr_shadow.c)  -- blob shadows (r_shadows == 2)
 *==========================================================================*/
void     PVR_DrawBlobShadowQuad(const blobshadow_t *shadow);

/*============================================================================
 * flare  (pvr_flare.c)  -- light flares + lens ghosts (occlusion shared)
 *==========================================================================*/
void     PVR_RenderFlares(void);
void     PVR_RenderLensFlares(void);

/*============================================================================
 * surf  (pvr_surf.c)  -- world brush rendering (uses shared r_world.c walk)
 *==========================================================================*/
void     R_DrawWorld_PVR(void);
void     PVR_DrawWorldGlow(void);
void     PVR_DrawAlphaSurfaces(void);
void     PVR_DrawBrushModel(entity_t *currententity, const model_t *currentmodel);

/*============================================================================
 * warp  (pvr_warp.c)  -- warped liquid (SURF_DRAWTURB) surfaces
 *==========================================================================*/
void     PVR_DrawWaterSurface(msurface_t *s);
void     PVR_DrawWaterSurfaceAlpha(msurface_t *s, float alpha);

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */

#endif /* PVR_LOCAL_H */