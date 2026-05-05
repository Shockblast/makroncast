/*
 * Makroncast - r_local.h
 * 
 * [Unified Internal Renderer Interface]
 * 
 * This header contains declarations and definitions shared across all 
 * internal renderer implementations (OpenGL, Software, etc.).
 */

#ifndef SRC_CLIENT_REFRESH_R_LOCAL_H_
#define SRC_CLIENT_REFRESH_R_LOCAL_H_

#include "r_shared.h"

/*
====================================================
  CONSTANTS & MACROS
====================================================
*/

#define PITCH	0
#define YAW		1
#define ROLL	2

#define MAXVERTS		64
#define MAXWORKINGVERTS	(MAXVERTS+4)

#define BACKFACE_EPSILON 0.15
#define NEAR_CLIP		0.01

/* Platform-specific optimizations */
#ifdef PLATFORM_PC
    #define pref(addr) ((void)0)
#else
    /* Dreamcast SH-4 Prefetch */
    #define pref(addr) sh4_prefetch((const void *)(addr))
#endif

/*
====================================================
  SHARED INTERNAL PROTOTYPES
====================================================
*/

/* Frame & Scene setup */
void R_SetupFrame(void);
void Draw_InitLocal(void);
void R_NewMap(void);
void R_ScreenShot(void);

/* World rendering */
void R_DrawWorld(void);

/* Entity rendering */
void R_DrawAliasModel(entity_t *currententity, const model_t *currentmodel);
void R_DrawBrushModel(entity_t *currententity, const model_t *currentmodel);
void R_DrawSpriteModel(entity_t *currententity, const model_t *currentmodel);
void R_DrawBeam(const entity_t *e);

/* Texture & Image utilities */
void R_ImageList_f(void);
void R_InitParticleTexture(void);

/* Performance & Debug */
void R_PrintAliasStats(void);
void R_PrintTimes(void);
void R_PrintDSpeeds(void);

/* Common stats */
extern int c_brush_polys, c_alias_polys;
extern int r_visframecount;

#endif /* SRC_CLIENT_REFRESH_R_LOCAL_H_ */
