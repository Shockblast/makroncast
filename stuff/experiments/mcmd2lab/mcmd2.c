/* MCMD2 decoder v1. Ver mcmd2.h / SPEC.md. */

#include "mcmd2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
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
mcmd_load(const char *path, mcmd_t *m)
{
    FILE *f;
    uint32_t magic, version;
    uint32_t i;
    long n;

    memset(m, 0, sizeof(*m));

    f = fopen(path, "rb");
    if (!f)
    {
        m->error = "no se puede abrir el fichero";
        return -1;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 68)
    {
        fclose(f);
        m->error = "fichero demasiado corto";
        return -1;
    }
    m->file = malloc(n);
    if (!m->file)
    {
        fclose(f);
        m->error = "sin memoria";
        return -1;
    }
    m->size = n;
    if (fread(m->file, 1, n, f) != (size_t)n)
    {
        fclose(f);
        m->error = "lectura incompleta";
        return -1;
    }
    fclose(f);

    magic = rd32(m->file);
    version = rd32(m->file + 4);
    if (magic != MCMD_MAGIC ||
        (version != MCMD_VERSION_1 && version != MCMD_VERSION_2))
    {
        m->error = "magic/version inválidos";
        return -1;
    }
    m->version = version;

    m->num_xyz = rd32(m->file + 8);
    m->num_st = rd32(m->file + 12);
    m->num_tris = rd32(m->file + 16);
    m->num_glcmds = rd32(m->file + 20);
    m->num_frames = rd32(m->file + 24);
    m->num_groups = rd32(m->file + 28);
    m->num_skins = rd32(m->file + 32);
    m->skinwidth = rd32(m->file + 36);
    m->skinheight = rd32(m->file + 40);
    m->ofs_skins = rd32(m->file + 44);
    m->ofs_groups = rd32(m->file + 48);
    m->ofs_framedir = rd32(m->file + 52);
    m->ofs_st = rd32(m->file + 56);
    m->ofs_tris = rd32(m->file + 60);
    m->ofs_glcmds = rd32(m->file + 64);

    if (m->num_xyz == 0 || m->num_xyz > 4096 ||
        m->num_frames == 0 || m->num_frames > 4096 ||
        m->num_groups == 0 || m->num_groups > m->num_frames)
    {
        m->error = "cabecera fuera de rango";
        return -1;
    }

    m->groups = malloc(m->num_groups * sizeof(mcmd_group_t));
    m->framedir = malloc(m->num_frames * sizeof(uint32_t));
    m->scratch = malloc(m->num_xyz * 4);
    if (!m->groups || !m->framedir || !m->scratch)
    {
        m->error = "sin memoria";
        return -1;
    }
    if (version == MCMD_VERSION_2)
    {
        m->gscale = malloc(m->num_groups * 3 * sizeof(float));
        m->gtrans = malloc(m->num_groups * 3 * sizeof(float));
        if (!m->gscale || !m->gtrans)
        {
            m->error = "sin memoria";
            return -1;
        }
    }

    for (i = 0; i < m->num_groups; i++)
    {
        const uint8_t *g = m->file + m->ofs_groups +
                           i * (version == MCMD_VERSION_2 ? 48 : 24);
        memcpy(m->groups[i].name, g, 16);
        m->groups[i].name[15] = '\0';
        m->groups[i].first = rd32(g + 16);
        m->groups[i].count = rd32(g + 20);
        if (m->groups[i].first + m->groups[i].count > m->num_frames ||
            m->groups[i].count == 0)
        {
            m->error = "grupo fuera de rango";
            return -1;
        }
        if (version == MCMD_VERSION_2)
        {
            int k;
            for (k = 0; k < 3; k++)
            {
                m->gscale[i * 3 + k] = rdf32(g + 24 + k * 4);
                m->gtrans[i * 3 + k] = rdf32(g + 36 + k * 4);
            }
        }
    }

    for (i = 0; i < m->num_frames; i++)
        m->framedir[i] = rd32(m->file + m->ofs_framedir + i * 4);

    return 0;
}

/* Lector de bits MSB-first (gemelo del BitW del encoder). */
typedef struct {
    const uint8_t *buf;
    uint32_t pos; /* en bits */
} bitr_t;

static int
bget(bitr_t *r, int nbits)
{
    int v = 0, k;

    for (k = 0; k < nbits; k++)
    {
        v = (v << 1) | ((r->buf[r->pos >> 3] >> (7 - (r->pos & 7))) & 1);
        r->pos++;
    }
    return v;
}

/* Un delta VLC. Los rangos replican SPEC.md. */
static int
dec_delta(bitr_t *r)
{
    int v;

    if (bget(r, 1) == 0)
        return 0;
    if (bget(r, 1) == 0)
    {
        v = bget(r, 4);
        return (v & 8) ? v - 16 : v;
    }
    if (bget(r, 1) == 0)
    {
        v = bget(r, 6);
        return (v & 32) ? v - 64 : v;
    }
    v = bget(r, 9);
    return (v & 256) ? v - 512 : v;
}

/* Decodifica UN record sobre ref->out (ref y out pueden ser el mismo).
   v2: sin scale/trans propios (q = 0/1 -> mismo layout VLC, distinto
   prefijo y rejilla del grupo). Devuelve el payload tras kind en *body. */
static int
decode_record(mcmd_t *m, const uint8_t *rec, const uint8_t *ref, uint8_t *out,
              float scale[3], float trans[3], int qgroup)
{
    uint32_t v, c, nbits;
    const uint8_t *body;
    bitr_t r;
    int kind = rec[0];

    if (m->version == MCMD_VERSION_2)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            scale[k] = m->gscale[qgroup * 3 + k];
            trans[k] = m->gtrans[qgroup * 3 + k];
        }
        body = rec + 1;
    }
    else
    {
        scale[0] = rdf32(rec + 1);
        scale[1] = rdf32(rec + 5);
        scale[2] = rdf32(rec + 9);
        trans[0] = rdf32(rec + 13);
        trans[1] = rdf32(rec + 17);
        trans[2] = rdf32(rec + 21);
        body = rec + 25;
    }

    if (kind == 0)
    {
        memcpy(out, body, m->num_xyz * 4);
        return 0;
    }
    if (kind != 1)
    {
        m->error = "kind de frame desconocido";
        return -1;
    }

    nbits = rd32(body);
    r.buf = body + 4;
    r.pos = 0;

    for (v = 0; v < m->num_xyz; v++)
    {
        for (c = 0; c < 3; c++)
        {
            int nv = (int)ref[v * 4 + c] + dec_delta(&r);
            out[v * 4 + c] = (uint8_t)(nv & 0xFF);
        }
        if (bget(&r, 1) == 0)
            out[v * 4 + 3] = ref[v * 4 + 3];
        else
            out[v * 4 + 3] = (uint8_t)bget(&r, 8);
    }

    if (r.pos > nbits)
    {
        m->error = "overread en el stream VLC";
        return -1;
    }
    return 0;
}

/* Localiza la racha del frame; grupo en retorno, base en *base. */
static int
find_group(mcmd_t *m, int frame, uint32_t *base)
{
    uint32_t g;

    for (g = 0; g < m->num_groups; g++)
    {
        if ((uint32_t)frame >= m->groups[g].first &&
            (uint32_t)frame < m->groups[g].first + m->groups[g].count)
        {
            *base = m->groups[g].first;
            return (int)g;
        }
    }
    return -1;
}

int
mcmd_decode_from(mcmd_t *m, int target, int startframe,
                 const uint8_t *startverts, float scale[3], float trans[3],
                 uint8_t *out)
{
    uint32_t base, i;
    const uint8_t *rec, *ref;
    uint8_t *dst;
    float *os, *ot;
    float ds[3], dt[3];
    int g;

    if (target < 0 || (uint32_t)target >= m->num_frames)
    {
        m->error = "frame fuera de rango";
        return -1;
    }

    g = find_group(m, target, &base);
    if (g < 0)
    {
        m->error = "frame sin grupo";
        return -1;
    }

    /* Vía rápida: resume desde un frame cacheado de la misma racha. */
    if (startverts && (uint32_t)startframe >= base &&
        (uint32_t)startframe <= (uint32_t)target)
    {
        if (startframe == target)
        {
            rec = m->file + m->framedir[target];
            if (m->version == MCMD_VERSION_2)
            {
                int k;
                for (k = 0; k < 3; k++)
                {
                    scale[k] = m->gscale[g * 3 + k];
                    trans[k] = m->gtrans[g * 3 + k];
                }
            }
            else
            {
                scale[0] = rdf32(rec + 1);
                scale[1] = rdf32(rec + 5);
                scale[2] = rdf32(rec + 9);
                trans[0] = rdf32(rec + 13);
                trans[1] = rdf32(rec + 17);
                trans[2] = rdf32(rec + 21);
            }
            memcpy(out, startverts, m->num_xyz * 4);
            return 0;
        }
        ref = startverts;
        for (i = (uint32_t)startframe + 1; i <= (uint32_t)target; i++)
        {
            dst = (i == (uint32_t)target) ? out : m->scratch;
            os = (i == (uint32_t)target) ? scale : ds;
            ot = (i == (uint32_t)target) ? trans : dt;
            rec = m->file + m->framedir[i];
            if (decode_record(m, rec, ref, dst, os, ot, g))
                return -1;
            ref = dst;
        }
        return 0;
    }

    /*
     * Integrar desde la cabeza hasta el pedido. Invariante: al empezar
     * la iteración i>base, scratch contiene el frame i-1 decodificado.
     * El paso intermedio escribe in-place sobre scratch, que es seguro
     * porque la salida del vértice v solo depende del ref del mismo v.
     */
    rec = m->file + m->framedir[base];
    if (rec[0] != 0)
    {
        m->error = "la cabeza de grupo no es ABS";
        return -1;
    }
    if (decode_record(m, rec, NULL, (base == (uint32_t)target) ? out : m->scratch,
                      (base == (uint32_t)target) ? scale : ds,
                      (base == (uint32_t)target) ? trans : dt, g))
        return -1;

    for (i = base + 1; i <= (uint32_t)target; i++)
    {
        dst = (i == (uint32_t)target) ? out : m->scratch;
        os = (i == (uint32_t)target) ? scale : ds;
        ot = (i == (uint32_t)target) ? trans : dt;
        rec = m->file + m->framedir[i];
        if (decode_record(m, rec, m->scratch, dst, os, ot, g))
            return -1;
    }
    return 0;
}

int
mcmd_decode(mcmd_t *m, int frame, float scale[3], float trans[3],
            uint8_t *verts)
{
    return mcmd_decode_from(m, frame, -1, NULL, scale, trans, verts);
}

void
mcmd_free(mcmd_t *m)
{
    if (!m)
        return;
    free(m->file);
    free(m->groups);
    free(m->framedir);
    free(m->scratch);
    free(m->gscale);
    free(m->gtrans);
    memset(m, 0, sizeof(*m));
}
