#ifndef R_FLARE_H
#define R_FLARE_H

#include <stdint.h>
#include "../ref.h"
#include "r_shared.h"

#define MK_FLARE_MAGIC   "MCFL"
#define MK_FLARE_VERSION 1
#define MAX_FLARES       1024

// Header binario de 16 bytes
typedef struct {
    char     magic[4];       // "MCFL"
    uint32_t version;        // 1
    uint32_t num_flares;     // Número total de coronas
    uint32_t reserved;       // Reservado (0)
} mk_flare_header_t;

// Entrada de corona binaria de 32 bytes (alineada)
typedef struct {
    float    origin[3];      // Posición 3D
    uint8_t  color[3];       // Color RGB (0-255)
    uint8_t  size;           // Tamaño del billboard (10-35)
    float    normal[3];      // Vector normal
    uint16_t cluster;        // Cluster PVS del leaf
    uint16_t flags;          // Flags (reservado)
} mk_flare_entry_t;

extern mk_flare_entry_t *r_flares;
extern int               r_numflares;

void R_InitFlares(void);
void R_ClearFlares(void);
void R_LoadMapFlares(const char *mapname);
qboolean R_IsFlareVisible(const vec3_t vieworg, const mk_flare_entry_t *flare);

#endif // R_FLARE_H
