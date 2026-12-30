/*
 * Makroncast - hal_gfx.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BACKENDS_BRIDGE_GFX_H
#define BACKENDS_BRIDGE_GFX_H

#include <stdint.h>
#include <stddef.h>
#include "../../../../common/header/common.h"

/* 
 * GFX State Enums 
 */
typedef enum {
    GFX_BLEND_NONE,         /* Solid */
    GFX_BLEND_ALPHA,        /* Standard Transparency */
    GFX_BLEND_ADD,          /* Additive (FX) */
    GFX_BLEND_FILTER,       /* Modulate/Filter */
    GFX_BLEND_PUNCHTHROUGH  /* 1-bit alpha (Dreamcast optimization) */
} gfx_blend_t;

typedef enum {
    GFX_CULL_NONE,
    GFX_CULL_FRONT,
    GFX_CULL_BACK
} gfx_cull_t;

/* 
 * GFX Bridge Interface
 * Implemented by backends/video/gfx_*.c
 */

/* --- Lifecycle --- */
qboolean GFX_Init(void);
void     GFX_Shutdown(void);

/* --- State Management (HAL) --- */
void     GFX_SetBlend(gfx_blend_t mode);
void     GFX_SetCull(gfx_cull_t mode);
void     GFX_SetDepth(qboolean test, qboolean write);
void     GFX_SetScissor(int x, int y, int w, int h);

/* --- Drawing Operations --- */
/* Frame Lifecycle */
void     GFX_BeginFrame(void);
void     GFX_EndFrame(void);

/* Display Metrics */
void     GFX_GetDrawableSize(int *w, int *h);

/* Palette Management */
void     GFX_SetPalette(const uint32_t *pal256);

/* Submission of high-level polygon lists (The Quake II way) */
void     GFX_DrawWorld(void *world_data);
void     GFX_DrawEntity(void *ent_data);

#endif /* BACKENDS_BRIDGE_GFX_H */
