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

typedef enum {
    GFX_TEX_NEAREST,
    GFX_TEX_BILINEAR,
    GFX_TEX_TRILINEAR
} gfx_filter_t;

/* 
 * GFX Handle Types 
 */
typedef uint32_t gfx_tex_handle_t;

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

/* --- Texture Management --- */
gfx_tex_handle_t GFX_Tex_Upload(void *data, int w, int h, int bytes_per_pixel, gfx_filter_t filter);
void             GFX_Tex_Bind(gfx_tex_handle_t tex);
void             GFX_Tex_Free(gfx_tex_handle_t tex);

/* --- Drawing Operations (Hardware & Software) --- */
/* Frame Lifecycle */
void     GFX_BeginFrame(void);
void     GFX_EndFrame(void);

/* Display Metrics */
void     GFX_GetDrawableSize(int *w, int *h);

/* Scene Management (Drawing blocks) */
void     GFX_BeginScene(void);
void     GFX_EndScene(void);

/* Palette Management */
void     GFX_SetPalette(const uint32_t *pal256);

/* Draw a screen-aligned 2D quad (UI/HUD) */
void     GFX_DrawQuad2D(int x, int y, int w, int h, float s1, float t1, float s2, float t2, uint32_t color);

/* Software Renderer Specifics */
void *GFX_InitSoftwareBuffer(int width, int height);
void  GFX_ShutdownSoftwareBuffer(void *buffer);

/* VRAM Pre-Reservation (Dreamcast two-phase init) */
#ifdef PLATFORM_DC
void *GFX_ReserveVRAM(size_t size);
void  GFX_ReleaseVRAM(void);
void *GFX_GetReservedVRAM(void);
#endif

/* Submission of high-level polygon lists (The Quake II way) */
void     GFX_DrawWorld(void *world_data);
void     GFX_DrawEntity(void *ent_data);

#endif /* BACKENDS_BRIDGE_GFX_H */
