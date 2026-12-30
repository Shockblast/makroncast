/*
 * Makroncast - r_flare.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef R_FLARE_H
#define R_FLARE_H

#include <stdint.h>
#include "../ref.h"
#include "r_shared.h"

#define MK_FLARE_MAGIC   "MCFL"
#define MK_FLARE_VERSION 2

// 8-byte binary header (v2, little-endian)
typedef struct {
    char     magic[4];       // "MCFL"
    uint8_t  version;        // 2
    uint8_t  reserved;       // 0
    uint16_t num_flares;     // Total number of flares (0..MAX_FLARES)
} mk_flare_header_t;

// 16-byte on-disk flare entry (v2, little-endian, quantized)
typedef struct {
    int16_t  origin[3];      // 3D position, fixed point 1/4 unit
    uint16_t cluster;        // PVS cluster of the leaf
    uint8_t  color[3];       // RGB color (0-255)
    uint8_t  size;           // Billboard size (10-35)
    int8_t   normal[3];      // Normal vector, quantized x127
    uint8_t  flags;          // Flags (glow/lens variant index)
} mk_flare_entry_v2_t;

// 32-byte runtime flare entry (floats decoded on map load)
#define MAX_FLARES       1024
typedef struct {
    float    origin[3];      // 3D position
    uint8_t  color[3];       // RGB color (0-255)
    uint8_t  size;           // Billboard size (10-35)
    float    normal[3];      // Normal vector
    uint16_t cluster;        // PVS cluster of the leaf
    uint16_t flags;          // Flags (reserved)
} mk_flare_entry_t;

extern mk_flare_entry_t *r_flares;
extern int               r_numflares;

void R_InitFlares(void);
void R_ClearFlares(void);
void R_FlareResetState(void);
qboolean R_FlareReserve(int capacity);
void R_LoadMapFlares(const char *mapname);
qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare);

#ifdef FLARE_EDITOR
/* In-game flare editor (PC-only, src/editor/). JSON-first load with
 * binary fallback lives in R_LoadMapFlares. */
qboolean ED_LoadFlares(const char *mapname);
void ED_Register(void);

/* Authoritative map name from the last R_LoadMapFlares call (save and
 * reload use this, never a re-parsed model name). */
void ED_NoteMap(const char *mapname);
#endif

/* Renderer-agnostic flare state (shared between gl/ and pvr/):
 * per-frame occlusion fade, the glow/lens textures, and the occlusion test.
 * Glow and lens sprites come in indexed variants (sprites/f_flareN,
 * sprites/f_lensN, all ARGB4444); each .flare entry selects its variant
 * through the flags field (variant index, old files with flags == 0 keep
 * working). Variants are lazy-loaded on first use, slot N = f_*N.
 * r_flare_variant / r_lens_variant: -1 = auto (flags), 0..9 = variant N
 * (f_flareN/f_lensN); an absent variant falls back to variant 0. */
#define FLARE_FADE_RATE 0.2f
#define MAX_FLARE_TEX 10
extern float *r_flarefade;
/* Consecutive LOS-blocked frames per flare (hide debounce). Reset with
 * the fades on map load. */
extern uint8_t *r_flarehide;
extern image_t *r_flaretexs[MAX_FLARE_TEX];
extern int r_numflaretex;
extern image_t *r_lenstexs[MAX_FLARE_TEX];
extern int r_numlenstex;
void R_LoadFlareTextures(void);
image_t *R_FlareTextureFor(const mk_flare_entry_t *fl);
image_t *R_LensTextureFor(const mk_flare_entry_t *fl);
float R_FlareOcclusionTarget(const mk_flare_entry_t *fl, float dist);

/* Shared lens-ghost configuration (single source of truth for gl/ and pvr/).
 * Each entry: factor = screen position along the flare->center axis
 * (1.0 sits on the flare, <1 pulls toward screen center, <0 crosses to the
 * opposite side), scale = ghost size relative to the main glow, alpha =
 * base translucency (multiplied by the occlusion fade and the distance
 * fade). Screen pos of ghost k = flare_ndc * factor[k]. */
#define R_LENS_MAX_GHOSTS 4
typedef struct {
	float factor;
	float scale;
	float alpha;
} r_lens_ghost_t;
extern const r_lens_ghost_t r_lens_ghosts[R_LENS_MAX_GHOSTS];

/* Shared lens/flare math (renderer-agnostic, float-only for SH-4): */
float R_FlareBillboardSize(const mk_flare_entry_t *fl, float dist);
float R_FlareUpdateFade(int idx, float target);
float R_LensDistFade(float dist);
float R_LensIntensity(void);
void R_LensGhostParams(int k, float size, float fade, float dist,
		float *gsize_out, float *alpha_out);
qboolean R_ComputeLensGhostPos(const vec3_t origin, float factor,
		vec3_t gp_out);

#endif // R_FLARE_H
