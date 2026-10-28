/* mcbsplab - visor/marcador de superficies fusionables (formato MCB1).
 *
 * Lee SOLO geometria render (secciones R*): vertexes, edges, surfedges,
 * planes, texinfos + nombres, faces. Sin colision, sin entidades, sin luz
 * (fullbright): lo necesario para juzgar fusiones, como el lab mcmd2.
 */
#ifndef MCBSLAB_LOAD_H
#define MCBSLAB_LOAD_H

#include <stdint.h>

typedef struct {
    float pos[3];
} ml_vert_t;

typedef struct {
    uint16_t v[2];
} ml_edge_t;

typedef struct {
    float normal[3];
    float dist;
} ml_plane_t;

typedef struct {
    float vecs[2][4];
    int flags;
} ml_texinfo_t;

typedef struct {
    int firstedge, numedges;
    int plane, texinfo;
    /* indices a vertex (resueltos de surfedge/edge) en orden del loop */
    int *loop;
    int nloop;
    int node; /* indice de nodo dueno (-1 si la particion falla) */
} ml_face_t;

typedef struct {
    ml_vert_t *verts;
    int nverts;
    ml_edge_t *edges;
    int nedges;
    int32_t *surfedges;
    int nsurfedges;
    ml_plane_t *planes;
    int nplanes;
    ml_texinfo_t *texinfos;
    int ntexinfos;
    char (*texnames)[32]; /* un slot por texinfo */
    ml_face_t *faces;
    int nfaces;
    int *fused_of; /* nº de caras origen por cara (sidecar), -1 = se ignora */
    char *entstring; /* lump crudo (puede ser NULL) */
    char mapname[64];  /* base del fichero cargado */
} ml_map_t;

/* Devuelve 0 ok, -1 error (msg en errbuf si no NULL). */
int ml_load_mcbsp(const char *path, ml_map_t *m, char *errbuf, int errlen);
void ml_free(ml_map_t *m);

/* crc32 zlib-compat de un fichero (para el checksum del JSON review). */
uint32_t ml_file_crc32(const char *path);

#endif
