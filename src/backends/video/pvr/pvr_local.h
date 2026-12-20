/*
 * Makroncast - pvr_local.h
 *
 * Sega Dreamcast PVR renderer (RENDERER_PVR).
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
#include <sh4zam/shz_trig.h>

#include "../refresh/r_shared.h"
#include "../ref.h"

/*============================================================================
 * Named constants (magic-number sweep) -- every unnamed literal in the PVR
 * backend had a meaning; it lives here now so callsites read as intent.
 * Values are identical to the old literals (no behavior change).
 *==========================================================================*/

/* GL-style blend factors (standard OpenGL enum values; kept numeric to stay
 * free of GLdc headers -- see PVR_MapBlend in pvr_context.c). */
#define PVR_GL_ZERO                0x0000
#define PVR_GL_ONE                 0x0001
#define PVR_GL_SRC_ALPHA           0x0302
#define PVR_GL_ONE_MINUS_SRC_ALPHA 0x0303
#define PVR_GL_DST_ALPHA           0x0304
#define PVR_GL_ONE_MINUS_DST_ALPHA 0x0305
#define PVR_GL_DST_COLOR           0x0306
#define PVR_GL_ONE_MINUS_DST_COLOR 0x0307
/* GL-style texture envs. */
#define PVR_GL_REPLACE             0x1E01
#define PVR_GL_MODULATE            0x2100
/* PVR_TEXENV_MODULATEALPHA (0x2A01) is defined below with the context API. */

/* Header-cache state booleans (PVR_SetWrap/Filter/DepthTest args). */
#define PVR_WRAP_REPEAT   0
#define PVR_WRAP_CLAMP    1
#define PVR_FILTER_NEAREST  0
#define PVR_FILTER_BILINEAR 1
#define PVR_DEPTH_OFF     0
#define PVR_DEPTH_ON      1
#define PVR_LIST_NONE     (-1)

/* DIAG build fingerprint: bump every time the diag/emitter patch set
 * changes, so a serial boot line proves which experiments are in the
 * running binary (stale-disc confusion already cost one round). */
#define PVR_DIAG_ROUND 7

/* ARGB packing. */
#define PVR_WHITE_ARGB         0xffffffffu
#define PVR_OPAQUE_BLACK_ARGB  0xff000000u
#define PVR_RGB_MASK           0x00ffffffu
#define PVR_ALPHA_SHIFT        24
#define PVR_RED_SHIFT          16
#define PVR_GREEN_SHIFT        8
#define PVR_RB_MASK            0x00FF00FFu
#define PVR_G_MASK             0x0000FF00u
#define PVR_CHANNEL_MAX        255
#define PVR_CHANNEL_MAXF       255.0f
#define PVR_PAL_IDX_MASK       0xff

/* Translucency alphas (TRANS33/TRANS66/opaque, GL parity). */
#define PVR_ALPHA_OPAQUE   1.0f
#define PVR_ALPHA_TRANS33  0.33f
#define PVR_ALPHA_TRANS66  0.66f
#define PVR_ALPHA_FADE_EPS 0.02f

/* World lighting / luxels (16 world units per luxel, RGB triplets). */
#define PVR_LUXEL_SHIFT        4
#define PVR_LUXEL_INV          (1.0f / 16.0f)
#define PVR_LUXEL_BYTES        3
#define PVR_STYLE_NONE         255
#define PVR_INTENSITY_FLOOR    1.0f
#define PVR_DLIGHT_GAIN        2.0f
#define PVR_DLIGHT_RADIUS_SCALE 0.35f
#define PVR_DLIGHT_CENTER_SCALE 51.0f
#define PVR_TEX_ANIM_RATE      2

/* Lightmap atlases (shared by pvr_surf.c UV remap + pvr_lightmap.c baker). */
#define PVR_LM_BLOCK           128
#define PVR_LM_BLOCK_UV_INV    (1.0f / 128.0f)
#define PVR_LM_MAX_ATLAS       64
#define PVR_LM_BPP             2
#define PVR_LM_RAM_BPP         4
#define PVR_LM_DYN_MAX         256

/* VRAM 32-byte alignment (pvr_txr_load aligns to 4; 32B blocks never
 * overrun into the next KOS heap block). */
#define PVR_VRAM_ALIGN         31u
#define PVR_VRAM_ROUND(b)      (((b) + 31u) & ~31u)

/* Palette RAM (4x256 entries, one global format: ARGB1555 for full-speed
 * filtering). Bank 0 holds the standard Quake palette; banks 1..3 are a
 * small exact-match cache for custom 8-bit palettes (SP2/local PCX), so
 * POT custom-paletted textures stay indexed (1 B/px, live gamma) instead
 * of expanding to 16bpp. More than 3 distinct customs fall back to
 * expansion (correctness first). */
#define PVR_PAL_ENTRIES        256
#define PVR_PAL_BANK_STD       0
#define PVR_PAL_BANK_CUSTOM_BASE 1
#define PVR_PAL_BANK_COUNT     4
#define PVR_PAL_BANK_CUSTOM_MAX (PVR_PAL_BANK_COUNT - PVR_PAL_BANK_CUSTOM_BASE)
#define PVR_PAL_ALPHA_THRESH   128
#define PVR_PAL_R_SHIFT        10
#define PVR_PAL_G_SHIFT        5
#define PVR_PAL_A_SHIFT        15
#define PVR_PAL_CHAN_SHIFT     3

/* RGB565 / ARGB4444 pack shifts. */
#define PVR_R5_SHIFT           11
#define PVR_G6_SHIFT           5
#define PVR_R5_LOSS            3
#define PVR_G6_LOSS            2
#define PVR_NIBBLE_SHIFT       4
#define PVR_A4_SHIFT           12
#define PVR_R4_SHIFT           8
#define PVR_G4_SHIFT           4

/* Projection / matrices. */
#define PVR_DEG2RAD_DIV        180.0f
#define PVR_ZUP_ANGLE          90.0f
#define PVR_LEFTHAND_VALUE     1.0f
#define PVR_MIRROR_X           (-1.0f)
#define PVR_IDENTITY_SCALE     1.0f
#define PVR_ZERO_SCALE         0.0f
#define PVR_HOMOG_W            1.0f

/* TA / framebuffer sizing. Vertex buffer is 1 MB (upped from 640 KB after
 * the bench_enemies MKFRZ showed vtx/max pegged at 640 KB on 26 entities:
 * 6409 alias prims / 34k idx alone are ~1 MB; VRAM had 3.3 MB free). */
#define PVR_VERTBUF_W          2048
#define PVR_VERTBUF_H          512
#define PVR_FB_W               640
#define PVR_FB_H               480
#define PVR_FB_BPP             2

/* FPSCR.PR bit (FTRV/XMTRX require PR=0). */
#define PVR_FPSCR_PR_BIT       19

/* 2D / UI. */
#define PVR_2D_Z               1.0f
#define PVR_BLEND_Z            2.0f
#define PVR_DITHER_SIZE        8
#define PVR_GLYPH_PX           8
#define PVR_GLYPH_GRID         16
#define PVR_GLYPH_UV           0.0625f
#define PVR_GAMMA_FLOOR        0.1f
#define PVR_ATLAS_BORDER       2

/* Warp / flowing water. */
#define PVR_WARP_TABLE_MASK    255
#define PVR_WARP_SPATIAL_FREQ  0.125f
#define PVR_WARP_AMPLITUDE     4.0f
#define PVR_FLOW_RATE          0.5f
#define PVR_FLOW_DIST          (-64.0f)

/* Sky cube. */
#define PVR_SKY_DIST           1000.0f
#define PVR_SKY_FACES          6
#define PVR_SKY_CORNERS        4
#define PVR_SKY_TRIS           2

/* Near-plane clip vis bits (bit i = vert i in front). */
#define PVR_VIS_NONE           0
#define PVR_VIS_V0             1
#define PVR_VIS_V1             2
#define PVR_VIS_V2             4
#define PVR_VIS_V3             8
#define PVR_VIS_ALL            7
#define PVR_CLIP_PARALLEL_EPS  1e-8f
#define PVR_MIN_POLY_VERTS     3

/* Depth biases (added to submitted 1/w). The UI 2D plane sits at
 * PVR_2D_Z (1.0): keep flares below it so a depth-sorted presenter
 * composites them behind menus/HUD/console, while staying above all
 * legit world depth (1/w tops out at 1/near = 0.25). */
#define PVR_WEAPON_DEPTH_BIAS  0.1f
/* Extra bias for the deferred glow overlay of the view weapon. The base
 * is drawn in OP as strips, the masked glow in TR as standalone tris;
 * exact-equal depth is fragile in the PVR fixed-point rasterizer, so the
 * glow sits a hair nearer and passes GEQUAL cleanly (no z-fighting). */
#define PVR_WEAPON_GLOW_DEPTH_BIAS 0.001f
/* Same idea for non-weapon alias glow, scaled with the entity's 1/w so
 * far models do not get a large absolute depth offset (which would make
 * their glow bleed through close occluders). MIN keeps a few depth LSBs
 * of separation at long range; MAX caps the relative shift near camera. */
#define PVR_ENTITY_GLOW_DEPTH_REL 0.004f
#define PVR_ENTITY_GLOW_DEPTH_MIN 0.00003f
#define PVR_ENTITY_GLOW_DEPTH_MAX 0.0005f
#define PVR_FLARE_DEPTH_BIAS   0.5f

/* Dlight fan + beam + shadow tuning. */
#define PVR_DLIGHT_FAN_SEGS    16
#define PVR_BEAM_PARALLEL_EPS  0.01f
#define PVR_BEAM_HALF          2
#define PVR_SHADOW_LIFT        0.5f
#define PVR_SHADOW_BASE_RADIUS 20.0f
#define PVR_SHADOW_FLAT_PITCH  90

/* Shell tints (GL parity). */
#define PVR_SHELL_HALF_R 0.56f
#define PVR_SHELL_HALF_G 0.59f
#define PVR_SHELL_HALF_B 0.45f
#define PVR_SHELL_DBL_R  0.9f
#define PVR_SHELL_DBL_G  0.7f
#define PVR_SHELL_FULL   1.0f

/* Flare / lens defaults. */
#define PVR_FLARE_INTENS_DEF 1.5f
#define PVR_LENS_DIST_DEF    512.0f

/* Viewport / video. */
#define PVR_NATIVE_W 640
#define PVR_NATIVE_H 480

/* Smoke-test triangle colors (opaque primary ARGB). */
#define PVR_PACK_TEST_RED   0xffff0000u
#define PVR_PACK_TEST_GREEN 0xff00ff00u
#define PVR_PACK_TEST_BLUE  0xff0000ffu

/* Inline pack helpers (single place for the shift/mask idiom). */
static inline uint32_t PVR_PackARGB(unsigned a, unsigned r,
				    unsigned g, unsigned b)
{
	return ((a << PVR_ALPHA_SHIFT) | (r << PVR_RED_SHIFT) |
		(g << PVR_GREEN_SHIFT) | b);
}

static inline uint32_t PVR_Alpha8(float alpha)
{
	return ((uint32_t)(alpha * PVR_CHANNEL_MAXF) & PVR_PAL_IDX_MASK);
}

static inline uint16_t PVR_PackRGB565Pixel(unsigned r, unsigned g, unsigned b)
{
	return (uint16_t)(((r >> PVR_R5_LOSS) << PVR_R5_SHIFT) |
			  ((g >> PVR_G6_LOSS) << PVR_G6_SHIFT) |
			  (b >> PVR_R5_LOSS));
}

/* Poly convexity cache (PVR_EmitPoly fast-path gate). Stored in the
 * otherwise-unused high bits of glpoly_t.flags: surface writers (classic
 * loader, MCBSP baker + DRAWSKY fixup) only ever set the low byte
 * (PLANEBACK/DRAWSKY/DRAWTURB/...), and nothing reads poly->flags at all,
 * so VALID/CONVEX here cost zero bytes. Set lazily on first emit;
 * geometry is static, so the result never changes. */
#define POLY_CVX_VALID  0x100
#define POLY_CVX_CONVEX 0x200

/* Hot-path light pack: clamp + combined minlight/gamma LUT + ARGB pack.
 * r_lightpacktable is a single lookup per channel (no double table walk);
 * it is rebuilt when vid_gamma or r_minlight changes. */
static inline uint32_t PVR_PackLightGamma(int r, int g, int b, unsigned a)
{
	if (r < 0) r = 0; else if (r > PVR_CHANNEL_MAX) r = PVR_CHANNEL_MAX;
	if (g < 0) g = 0; else if (g > PVR_CHANNEL_MAX) g = PVR_CHANNEL_MAX;
	if (b < 0) b = 0; else if (b > PVR_CHANNEL_MAX) b = PVR_CHANNEL_MAX;
	return ((a << PVR_ALPHA_SHIFT) |
		((uint32_t)r_lightpacktable[r] << PVR_RED_SHIFT) |
		((uint32_t)r_lightpacktable[g] << PVR_GREEN_SHIFT) |
		(uint32_t)r_lightpacktable[b]);
}

/*============================================================================
 * cvar  (pvr_cvar.c)  -- PVR-equivalent cvars of the GL renderer
 *==========================================================================*/
void     R_RegisterPVR(void);
extern cvar_t *pvr_lightmaps;   /* 1 = lightmap multiply pass (default), 0 = vertex lighting */
extern cvar_t *pvr_vertexlight_bilineal; /* 1 = bilinear luxel sample at vertex-light vertices */
extern cvar_t *pvr_cullalias;   /* MD2 HW backface cull: 0 = off, 1 = CCW (default), 2 = CW */
extern cvar_t *pvr_cullworld;   /* world/brush HW backface cull: same encoding */
extern cvar_t *pvr_strip_fast;  /* convex zig-zag strip fast-path: 1 = on (default), 0 = fan path */
extern cvar_t *pvr_showlightmap; /* 1 = multiply-only debug view (no opaque base) */
extern cvar_t *r_dither;        /* menu backdrop: 0 = off (transparent), 1 = multiply stipple, 2 = alpha stipple */
/* Renderer-shared cvars are declared in r_shared.h (r_cvar.c registers them
 * as r_*) and read directly by both the GL and PVR builds. */

/*============================================================================
 * backend  (pvr_backend.c)
 *==========================================================================*/
void     PVR_Backend_Init(void);          /* vid_init + pvr_init + palette */
void     PVR_Backend_Shutdown(void);
void     PVR_BeginFrame(void);            /* pvr_scene_begin */
void     PVR_EndFrame(void);              /* pvr_scene_finish (submit + swap) */
qboolean PVR_TAHot(void);                 /* last frame >= 80% vertex buffer */
unsigned PVR_ErrCount(unsigned bitmask);  /* TA fault occurrences (1..16) */
qboolean PVR_GlowAllowed(void);            /* entity gate + TA guard for glow */
void     PVR_ListBegin(int list);         /* lazy open, enforce OP->TR->PT */
void     PVR_SetClearColor(float r, float g, float b);
void     PVR_DrawTestTriangle(void);      /* pipeline smoke test */

extern int      pvr_frame_list;           /* currently open list, -1 = none */
extern float    pvr_depth_bias;           /* added to submitted 1/w (weapon) */

/*============================================================================
 * rmath  (pvr_rmath.c)
 *==========================================================================*/
void     PVR_SetupGLMatrices(int scale);  /* world MVP from r_refdef -> XMTRX */
void     PVR_StoreWorldMatrix(void);
void     PVR_RestoreWorldMatrix(void);
void     PVR_SetupEntityMatrices(entity_t *e);
void     PVR_SetupBrushMatrices(entity_t *e); /* brush entities: +pitch/+roll (GL R_DrawBrushModel parity) */
void     PVR_SetupWeaponMatrices(entity_t *e); /* entity on the gun base */
void     PVR_SetupGunMatrices(void);

/*============================================================================
 * alias  (pvr_alias.c)  -- MD2 entity models
 *==========================================================================*/
void     PVR_DrawAliasModel(entity_t *currententity, const model_t *currentmodel,
			     qboolean translucent);
qboolean PVR_AliasScratch(void);   /* eager-alloc at R_Init (see pvr_alias.c) */
void     PVR_DrawEntitiesOnList(void);
void     PVR_DrawViewModel(void);
void     PVR_AliasGlowsReset(void);
void     PVR_DrawAliasGlows(void);
int      PVR_AliasGlowPeak(void);         /* max glow queue depth/frame since boot (cap sizing) */

/*============================================================================
 * sprite  (pvr_sprite.c)  -- SP2 billboards
 *==========================================================================*/
void     PVR_DrawSpriteModel(entity_t *e, const model_t *m);
/* True when this sprite must go to the TR list even with entity alpha
 * opaque (alpha-carrying skin: the OP list ignores texel alpha). Used
 * by the entity pass gate so each pass still opens a single list. */
qboolean   PVR_SpriteNeedsBlend(const entity_t *e, const model_t *m);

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
void     PVR_PolyBlend(void);        /* fullscreen blend (damage/water/suit) */
int      PVR_2DStatQuads(void);      /* diagnostic 2D submit volume */
int      PVR_2DStatVerts(void);
void     PVR_2DStatReset(void);

/*============================================================================
 * context  (pvr_context.c)  -- poly-header cache
 *==========================================================================*/
#define PVR_TEXENV_MODULATEALPHA 0x2A01
void     PVR_SetBlend(int src, int dst);  /* GL-style blend factors */
void     PVR_SetTexEnv(int env);         /* GL_REPLACE / GL_MODULATE / MODULATEALPHA */
void     PVR_SetWrap(int clamp_1_repeat_0); /* UV wrap for the compiled header */
void     PVR_SetFilter(int linear_1_nearest_0); /* magnification: BILINEAR default, NONE for dither */
void     PVR_ApplyTextureMode(void); /* map shared r_texturemode (magnify part only) */
void     PVR_SetDepthTest(int enable_1_disable_0); /* per-poly depth test (GL parity) */
void     PVR_SetDepthWrite(int mode); /* depth-write override, -1 = auto */
void     PVR_SetCulling(int cull);         /* PVR_CULLING_* (alias MD2s only) */
void     PVR_FlushState(void);            /* compile+submit poly header if dirty */
void     PVR_FlushSpriteState(void);      /* compile+submit 32B sprite header if dirty */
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
int      PVR_VramAllocCount(void);        /* table slots (high-water incl. holes) */
int      PVR_VramAllocPeak(void);         /* max slots since TexAlloc_Init (cap sizing) */
void    *PVR_VramAllocStalePurge(unsigned bytes); /* OOM: purge stale + retry (pvr_image.c) */

/*============================================================================
 * image  (pvr_image.c)  -- texture upload
 *==========================================================================*/
void     PVR_PaletteInit(void);
void     PVR_PaletteSetBank(int bank, const uint32_t *rgba256);
/* Custom-palette bank cache (PVR-only, pvr_image.c): exact-match lookup
 * over banks 1..3. Returns the bank or -1 when full (caller expands).
 * Refresh reprograms occupied banks after a gamma change; Reset drops
 * them (palette RAM dies with the backend on vid_restart). */
int      PVR_PaletteFindOrAllocCustom(const uint32_t *table256);
void     PVR_PaletteRefreshCustom(void);
void     PVR_PaletteResetCustom(void);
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
/* 1/w for perspective divide: FSRRA + 1 Newton step on SH-4 (same
 * pattern as PVR_EmitAliasPrim / SubmitVert), plain FDIV on PC.
 * w > 0 required (all call sites are near-clipped). */
#ifdef PLATFORM_DC
#define PVR_EMITV_INVW(w, invw) do { (invw) = shz_invf_fsrra(w); (invw) = (invw) * (2.0f - (w) * (invw)); } while (0)
#else
#define PVR_EMITV_INVW(w, invw) ((invw) = 1.0f / (w))
#endif
void     PVR_ClipAndSubmitTriangle(shz_vec4_t p0, shz_vec4_t p1, shz_vec4_t p2,
                                   float u0, float v0, float u1, float v1,
                                   float u2, float v2,
                                   uint32_t c0, uint32_t c1, uint32_t c2);
/* Camera-facing quad as ONE 4-vertex strip (2 triangles) when fully in
 * front of the near plane: 4 verts + 1 sorter object instead of the 6
 * verts + 2 objects the two-triangle path costs. Falls back to the
 * triangle clipper when any corner straddles the near plane. */
void     PVR_ClipAndSubmitQuad(shz_vec4_t p0, shz_vec4_t p1,
                               shz_vec4_t p2, shz_vec4_t p3,
                               float u0, float v0, float u1, float v1,
                               float u2, float v2, float u3, float v3,
                               uint32_t c0, uint32_t c1,
                               uint32_t c2, uint32_t c3);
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
void     PVR_LM_PrewarmScratch(void);
void     PVR_LM_BeginDynamic(void);
qboolean PVR_LM_AllocDynamic(struct msurface_s *surf);
void     PVR_LM_UploadDynamic(void);
struct image_s *PVR_LM_DynamicImage(void);
qboolean PVR_LightmapsResident(void);
int      PVR_LightmapAtlasCount(void);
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
void     PVR_WorldLightmapsBegin(void);
void     PVR_DrawWorldLightmaps(void);
void     PVR_DrawDlightsQ3(void);
qboolean PVR_StaticMultiplyActive(void);
void     PVR_DrawWorldGlow(void);
void     PVR_DrawEntityLightmaps(void);
void     PVR_EntityLightmapsReset(void);
void     PVR_DrawAlphaSurfaces(void);
void     PVR_DrawBrushModel(entity_t *currententity, const model_t *currentmodel, qboolean translucent);

/*============================================================================
 * warp  (pvr_warp.c)  -- warped liquid (SURF_DRAWTURB) surfaces
 *==========================================================================*/
void     PVR_DrawWaterSurface(msurface_t *s);
void     PVR_DrawWaterSurfaceAlpha(msurface_t *s, float alpha);

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */

#endif /* PVR_LOCAL_H */