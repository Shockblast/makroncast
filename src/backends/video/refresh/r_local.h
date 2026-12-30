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
 * Local header for the refresher.
 *
 * =======================================================================
 */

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

#define BACKFACE_EPSILON 0.15f
#define NEAR_CLIP		0.01

#include "../../../backends/hal_cpu.h"
#define pref(addr) CPU_Prefetch(addr)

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
/* R_InitParticleTexture lives in r_shared.h (r_particle.c, shared). */

/* Performance & Debug */
void R_PrintAliasStats(void);
void R_PrintTimes(void);
void R_PrintDSpeeds(void);

/* Common stats */
extern int c_brush_polys, c_alias_polys;
extern int r_visframecount;

#endif /* SRC_CLIENT_REFRESH_R_LOCAL_H_ */
