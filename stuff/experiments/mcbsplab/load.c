/* mcbsplab/load.c - parse minimo del contenedor MCB1 (.mcbsp).
 *
 * Lee cabecera 32B + directorio (id, offset, size) y las secciones de
 * geometria render. Todo little-endian (x86/arm LE: memcpy directo).
 * Ids de seccion y layouts segun stuff/tools/python/cook/mcbsp.py.
 */
#include "load.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEC_RVERTEX   13 /* {3f position}                                        12B */
#define SEC_REDGE     14 /* {H v0, H v1, I cachededgeoffset(=0)}                 8B */
#define SEC_RSURFEDGE 15 /* i[]                                                  4B */
#define SEC_RPLANE    16 /* {3f normal, f dist, B type, B signbits, 2x pad}      20B */
#define SEC_RTEXINFO  17 /* {8f vecs, i flags, i numframes, i next_idx}         44B */
#define SEC_RTEXNAME  18 /* char[32] slots                                      32B */
#define SEC_RFACE     19 /* {i firstedge, H numedges, H flags(render), I plane_idx,
                            i texinfo_idx, h texmin_s, h texmin_t,
                            h ext_s, h ext_t, 4B styles, i lightofs}            32B */
#define SEC_RNODE     23 /* {6f minmaxs, i contents, I plane_idx, i child[2],
                           H firstsurface, H numsurfaces}                       44B */
#define SEC_ENTSTRING 12 /* raw entity string (origen spawn, debug) */

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t
rd16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static float
rdf32(const uint8_t *p)
{
    uint32_t u = rd32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

int
ml_load_mcbsp(const char *path, ml_map_t *m, char *errbuf, int errlen)
{
    FILE *f;
    long n;
    uint8_t *d;
    uint32_t nsec, i;
    const uint8_t *dir;
    /* (offset,size) por id de seccion; ids < 32 */
    long soff[32], ssize[32];

#define FAIL(fmt, ...) do { \
        if (errbuf) snprintf(errbuf, errlen, fmt, ##__VA_ARGS__); \
        goto fail; \
    } while (0)

    memset(m, 0, sizeof(*m));
    memset(soff, 0, sizeof(soff));
    memset(ssize, 0, sizeof(ssize));

    f = fopen(path, "rb");
    if (!f)
        FAIL("no se abre %s", path);
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = malloc(n);
    if (!d || fread(d, 1, n, f) != (size_t)n)
    {
        fclose(f);
        FAIL("lectura corta %s", path);
    }
    fclose(f);

    if (n < 32 || memcmp(d, "MCB1", 4) != 0)
    {
        free(d);
        FAIL("no es MCB1: %s", path);
    }
    if (rd32(d + 4) != 2)
    {
        free(d);
        FAIL("version MCB no soportada: %s", path);
    }
    nsec = rd32(d + 20);
    if (nsec > 64 || 32 + nsec * 12 > (uint32_t)n)
    {
        free(d);
        FAIL("directorio corrupto: %s", path);
    }
    dir = d + 32;
    for (i = 0; i < nsec; i++, dir += 12)
    {
        uint32_t id = rd32(dir), ofs = rd32(dir + 4), sz = rd32(dir + 8);
        if (id >= 32 || ofs + sz > (uint32_t)n)
        {
            free(d);
            FAIL("seccion %u fuera de rango: %s", id, path);
        }
        soff[id] = ofs;
        ssize[id] = sz;
    }

#define NEED(id) do { if (!ssize[id]) { free(d); FAIL("falta seccion %d", id); } } while (0)
    NEED(SEC_RVERTEX);
    NEED(SEC_REDGE);
    NEED(SEC_RSURFEDGE);
    NEED(SEC_RPLANE);
    NEED(SEC_RTEXINFO);
    NEED(SEC_RTEXNAME);
    NEED(SEC_RFACE);
#undef NEED

    /* entity string (opcional, para el spawn inicial) */
    if (ssize[SEC_ENTSTRING] > 0)
    {
        m->entstring = malloc(ssize[SEC_ENTSTRING] + 1);
        memcpy(m->entstring, d + soff[SEC_ENTSTRING], ssize[SEC_ENTSTRING]);
        m->entstring[ssize[SEC_ENTSTRING]] = '\0';
    }

    /* vierte cada seccion a arrays planos */
    m->nverts = ssize[SEC_RVERTEX] / 12;
    m->verts = malloc(sizeof(ml_vert_t) * (m->nverts ? m->nverts : 1));
    for (i = 0; i < (uint32_t)m->nverts; i++)
    {
        const uint8_t *p = d + soff[SEC_RVERTEX] + i * 12;
        m->verts[i].pos[0] = rdf32(p);
        m->verts[i].pos[1] = rdf32(p + 4);
        m->verts[i].pos[2] = rdf32(p + 8);
    }

    m->nedges = ssize[SEC_REDGE] / 8;
    m->edges = malloc(sizeof(ml_edge_t) * (m->nedges ? m->nedges : 1));
    for (i = 0; i < (uint32_t)m->nedges; i++)
    {
        const uint8_t *p = d + soff[SEC_REDGE] + i * 8;
        m->edges[i].v[0] = rd16(p);
        m->edges[i].v[1] = rd16(p + 2);
    }

    m->nsurfedges = ssize[SEC_RSURFEDGE] / 4;
    m->surfedges = malloc(sizeof(int32_t) * (m->nsurfedges ? m->nsurfedges : 1));
    for (i = 0; i < (uint32_t)m->nsurfedges; i++)
        m->surfedges[i] = (int32_t)rd32(d + soff[SEC_RSURFEDGE] + i * 4);

    m->nplanes = ssize[SEC_RPLANE] / 20;
    m->planes = malloc(sizeof(ml_plane_t) * (m->nplanes ? m->nplanes : 1));
    for (i = 0; i < (uint32_t)m->nplanes; i++)
    {
        const uint8_t *p = d + soff[SEC_RPLANE] + i * 20;
        m->planes[i].normal[0] = rdf32(p);
        m->planes[i].normal[1] = rdf32(p + 4);
        m->planes[i].normal[2] = rdf32(p + 8);
        m->planes[i].dist = rdf32(p + 12);
    }

    m->ntexinfos = ssize[SEC_RTEXINFO] / 44;
    m->texinfos = malloc(sizeof(ml_texinfo_t) * (m->ntexinfos ? m->ntexinfos : 1));
    for (i = 0; i < (uint32_t)m->ntexinfos; i++)
    {
        const uint8_t *p = d + soff[SEC_RTEXINFO] + i * 44;
        int j;
        for (j = 0; j < 8; j++)
            m->texinfos[i].vecs[j / 4][j % 4] = rdf32(p + j * 4);
        m->texinfos[i].flags = (int)rd32(p + 32);
    }

    {
        int nnames = ssize[SEC_RTEXNAME] / 32, j;
        m->texnames = malloc(32 * (m->ntexinfos ? m->ntexinfos : 1));
        memset(m->texnames, 0, 32 * (m->ntexinfos ? m->ntexinfos : 1));
        for (j = 0; j < nnames && j < m->ntexinfos; j++)
            memcpy(m->texnames[j],
                   d + soff[SEC_RTEXNAME] + j * 32, 32);
    }

    m->nfaces = ssize[SEC_RFACE] / 32;
    m->faces = calloc(m->nfaces ? m->nfaces : 1, sizeof(ml_face_t));
    for (i = 0; i < (uint32_t)m->nfaces; i++)
    {
        const uint8_t *p = d + soff[SEC_RFACE] + i * 32;
        ml_face_t *f = &m->faces[i];
        int e, nv, vi;
        int32_t firstedge = (int32_t)rd32(p);
        uint16_t ne = rd16(p + 4);
        f->firstedge = firstedge;
        f->numedges = ne;
        f->plane = (int)rd32(p + 8);
        f->texinfo = (int)rd32(p + 12);
        /* resuelve el loop a indices de vertice (como LM_BuildPolygon) */
        nv = 0;
        f->loop = malloc(sizeof(int) * (ne ? ne : 1));
        for (e = 0; e < ne; e++)
        {
            int32_t se = 0;
            int ei, v0, v1;
            if (firstedge + e < 0 || firstedge + e >= m->nsurfedges)
                break;
            se = m->surfedges[firstedge + e];
            ei = se >= 0 ? se : -se;
            if (ei < 0 || ei >= m->nedges)
                break;
            v0 = m->edges[ei].v[0];
            v1 = m->edges[ei].v[1];
            vi = (se >= 0) ? v0 : v1;
            if (vi < 0 || vi >= m->nverts)
                break;
            f->loop[nv++] = vi;
        }
        f->nloop = nv;
        f->node = -1;
    }

    /* dueno por nodo (rangos firstsurface/numsurfaces particionan) */
    if (ssize[SEC_RNODE] > 0)
    {
        uint32_t nn = ssize[SEC_RNODE] / 44, k, f2;
        for (k = 0; k < nn; k++)
        {
            const uint8_t *p = d + soff[SEC_RNODE] + k * 44;
            uint16_t ff = rd16(p + 40), nn2 = rd16(p + 42);
            for (f2 = 0; f2 < nn2 && (uint32_t)(ff + f2) < (uint32_t)m->nfaces; f2++)
                m->faces[ff + f2].node = (int)k;
        }
    }

    {
        /* mapname = basename sin extension */
        const char *b = strrchr(path, '/');
        size_t k;
        b = b ? b + 1 : path;
        for (k = 0; k < sizeof(m->mapname) - 1 && b[k] && b[k] != '.'; k++)
            m->mapname[k] = b[k];
        m->mapname[k] = '\0';
    }

    /* sidecar .fusemap.json hermano (n de caras origen por cara).
       Silencioso si no existe: el visor funciona igual sin el dato. */
    {
        char side[1024];
        const char *dot = strrchr(path, '.');
        const char *slash = strrchr(path, '/');
        if (dot && (!slash || dot > slash) &&
            strlen(path) < sizeof(side) - 32)
        {
            size_t base = (size_t)(dot - path);
            FILE *sf;
            memcpy(side, path, base);
            strcpy(side + base, ".fusemap.json");
            sf = fopen(side, "rb");
            if (sf)
            {
                long sn;
                fseek(sf, 0, SEEK_END);
                sn = ftell(sf);
                fseek(sf, 0, SEEK_SET);
                if (sn > 0)
                {
                    char *js = malloc((size_t)sn + 1);
                    if (js && fread(js, 1, (size_t)sn, sf) == (size_t)sn)
                    {
                        /* "faces":[[..],[..],..] -> cuenta miembros/grupo */
                        const char *fk = strstr(js, "\"faces\"");
                        if (fk)
                        {
                            int *tmp = calloc(m->nfaces ? m->nfaces : 1,
                                              sizeof(int));
                            int depth = 0, cnt = 0, ng = 0, innum = 0;
                            const char *q;
                            for (q = fk; *q; q++)
                            {
                                if (*q == '[')
                                {
                                    depth++;
                                    if (depth == 2)
                                    {
                                        cnt = 0;
                                        ng++;
                                        innum = 0;
                                    }
                                }
                                else if (*q == ']')
                                {
                                    if (depth == 2 && ng - 1 < m->nfaces)
                                        tmp[ng - 1] = cnt;
                                    if (depth > 0)
                                        depth--;
                                    innum = 0;
                                    if (depth == 0 && ng > 0)
                                        break; /* fin del array "faces" */
                                }
                                else if (depth >= 2 && (*q == '-' ||
                                         (*q >= '0' && *q <= '9')))
                                {
                                    if (!innum)
                                    {
                                        cnt++;
                                        innum = 1;
                                    }
                                }
                                else
                                    innum = 0;
                            }
                            if (ng == m->nfaces)
                                m->fused_of = tmp;
                            else
                                free(tmp);
                        }
                        free(js);
                    }
                }
                fclose(sf);
            }
        }
    }

    free(d);
    return 0;

fail:
    ml_free(m);
    {
        /* 'd' ya liberado en cada FAIL salvo lectura corta (manejar) */
        (void)0;
    }
    return -1;
#undef FAIL
}

void
ml_free(ml_map_t *m)
{
    int i;
    if (!m)
        return;
    free(m->verts);
    free(m->edges);
    free(m->surfedges);
    free(m->planes);
    free(m->texinfos);
    free(m->texnames);
    free(m->entstring);
    free(m->fused_of);
    if (m->faces)
    {
        for (i = 0; i < m->nfaces; i++)
            free(m->faces[i].loop);
        free(m->faces);
    }
    memset(m, 0, sizeof(*m));
}

/* crc32 zlib-compat (tabla generada en frio). */
static uint32_t crc_tab[256];
static int crc_init;

uint32_t
ml_file_crc32(const char *path)
{
    FILE *f;
    uint8_t buf[16384];
    size_t n;
    uint32_t crc = 0xFFFFFFFFu;
    int i, k;

    if (!crc_init)
    {
        for (i = 0; i < 256; i++)
        {
            uint32_t c = i;
            for (k = 0; k < 8; k++)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            crc_tab[i] = c;
        }
        crc_init = 1;
    }
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    {
        size_t j;
        for (j = 0; j < n; j++)
            crc = crc_tab[(crc ^ buf[j]) & 0xFF] ^ (crc >> 8);
    }
    fclose(f);
    return crc ^ 0xFFFFFFFFu;
}
