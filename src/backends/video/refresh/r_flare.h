#ifndef R_FLARE_H
#define R_FLARE_H

#include <stdint.h>
#include "../ref.h"
#include "r_shared.h"

#define MK_FLARE_MAGIC   "MCFL"
#define MK_FLARE_VERSION 1
#define MAX_FLARES       1024

// 16-byte binary header
typedef struct {
    char     magic[4];       // "MCFL"
    uint32_t version;        // 1
    uint32_t num_flares;     // Total number of flares
    uint32_t reserved;       // Reserved (0)
} mk_flare_header_t;

// 32-byte binary flare entry (aligned)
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
void R_LoadMapFlares(const char *mapname);
qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare);

/* Renderer-agnostic flare state (shared between gl/ and pvr/):
 * per-frame occlusion fade, the glow/lens textures, and the occlusion test. */
#define FLARE_FADE_RATE 0.2f
extern float r_flarefade[MAX_FLARES];
extern image_t *r_flaretex;
extern image_t *r_lenstex;
void R_LoadFlareTextures(void);
float R_FlareOcclusionTarget(const mk_flare_entry_t *fl, float dist);

#endif // R_FLARE_H
