/*
 * MCMD2 decoder v1 (ver SPEC.md).
 *
 * Sin dependencias del engine: solo libc. Este fichero es el que un día
 * entrará en makroncast (src/...); el visor y el verificador lo usan tal cual.
 *
 * Modelo de uso:
 *   mcmd_t m; mcmd_load("x.mcmd2", &m);
 *   mcmd_decode(&m, frame, scale, trans, verts); // verts: num_xyz*4 bytes
 *   mcmd_free(&m);
 *
 * mcmd_decode integra desde la cabeza del grupo (DPCM secuencial).
 * No es thread-safe (usa scratch interno); documentado, no accidental.
 */
#ifndef MCMD2_H
#define MCMD2_H

#include <stdint.h>

#define MCMD_MAGIC 0x444D434DU /* 'MCMD' */
#define MCMD_VERSION_1 1 /* rejilla propia por frame (lossless) */
#define MCMD_VERSION_2 2 /* perfil Q: rejilla unificada por grupo */
#define MCMD_VERSION_3 3 /* layout alineado a 16 bits (flags bit0=QGRID) */
#define MCMD_V3_FLAG_QGRID 1U

#define MCMD_MAXSKINNAME 64

typedef struct {
    char name[16];
    uint32_t first; /* índice del primer frame (orden original) */
    uint32_t count;
} mcmd_group_t;

typedef struct {
    uint8_t *file;
    long size;
    uint32_t version; /* 1, 2 o 3 */
    uint32_t flags;   /* v3 flags */
    uint32_t qgrid;   /* 1 = rejilla unificada por grupo */

    uint32_t num_xyz, num_st, num_tris, num_glcmds;
    uint32_t num_frames, num_groups;
    uint32_t num_skins, skinwidth, skinheight;
    uint32_t ofs_skins, ofs_groups, ofs_framedir;
    uint32_t ofs_st, ofs_tris, ofs_glcmds, ofs_end;

    mcmd_group_t *groups;   /* num_groups */
    uint32_t *framedir;     /* num_frames (offsets absolutos) */
    /* v2: rejilla unificada por grupo (num_groups*3 floats c/u). */
    float *gscale, *gtrans;

    /* scratch de integración (byte verts + lni del último decodificado) */
    uint8_t *scratch;       /* num_xyz * 4 */

    const char *error;      /* último error, NULL si ok */
} mcmd_t;

/* 0 ok, -1 error (ver m->error). */
int mcmd_load(const char *path, mcmd_t *m);

/*
 * Decodifica el frame `frame` (0..num_frames-1).
 * scale/trans: float[3] de salida. verts: buffer num_xyz*4 de salida
 * (v0,v1,v2,lni por vértice, igual que MD2).
 * 0 ok, -1 error.
 */
int mcmd_decode(mcmd_t *m, int frame, float scale[3], float trans[3],
                uint8_t *verts);

/* Decode resumiendo desde un frame cacheado (caché de draw fase 2).
 * Si startverts trae startframe de la misma racha con base <= startframe
 * <= target, solo integra ese tramo; si no, desde la cabeza.
 * startverts y out no deben aliarse. 0 ok, -1 error.
 */
int mcmd_decode_from(mcmd_t *m, int target, int startframe,
                     const uint8_t *startverts, float scale[3], float trans[3],
                     uint8_t *out);

void mcmd_free(mcmd_t *m);

#endif
