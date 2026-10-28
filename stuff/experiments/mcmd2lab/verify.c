/* verify: v1 → memcmp bit-exact vs MD2. v2/Q → error máximo en
 * unidades mundo (lossy acotado). Uso: verify model.mcmd2 model.md2 [--maxerr U]
 */
#include "mcmd2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int
main(int argc, char **argv)
{
    FILE *f;
    long n;
    uint8_t *md2;
    uint32_t num_xyz, num_frames, framesize, ofs_frames;
    uint32_t i, fails = 0;
    mcmd_t m;
    uint8_t *verts;
    float sc[3], tr[3];

    if (argc < 3)
    {
        fprintf(stderr, "uso: %s model.mcmd2 model.md2 [--maxerr U]\n", argv[0]);
        return 2;
    }
    if (mcmd_load(argv[1], &m) != 0)
    {
        fprintf(stderr, "MCMD2: %s\n", m.error);
        return 1;
    }

    f = fopen(argv[2], "rb");
    if (!f)
    {
        fprintf(stderr, "no se puede abrir %s\n", argv[2]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    md2 = malloc(n);
    if (fread(md2, 1, n, f) != (size_t)n)
    {
        fprintf(stderr, "lectura incompleta\n");
        return 1;
    }
    fclose(f);

    if (rd32(md2) != 0x32504449 || rd32(md2 + 4) != 8)
    {
        fprintf(stderr, "el segundo fichero no es un MD2 v8\n");
        return 1;
    }
    framesize = rd32(md2 + 16);
    num_xyz = rd32(md2 + 24);
    num_frames = rd32(md2 + 40);
    ofs_frames = rd32(md2 + 56);

    if (num_xyz != m.num_xyz || num_frames != m.num_frames)
    {
        fprintf(stderr, "mismatch: md2 xyz=%u fr=%u vs mcmd2 xyz=%u fr=%u\n",
                num_xyz, num_frames, m.num_xyz, m.num_frames);
        return 1;
    }

    verts = malloc(num_xyz * 4);

    /* Vía resume-desde-anterior (política de caché fase 2): cada frame
     * decodificado desde el previo debe coincidir con la integración
     * completa. Determinista en v1 y v2: corre para ambas. */
    {
        uint8_t *prev = malloc(num_xyz * 4);
        uint8_t *cur = malloc(num_xyz * 4);
        uint8_t *via = malloc(num_xyz * 4);
        float csc[3], ctr[3], vsc[3], vtr[3];
        uint32_t fromfails = 0;
        for (i = 0; i < num_frames; i++)
        {
            if (mcmd_decode(&m, i, csc, ctr, cur) != 0)
            {
                fromfails++;
                continue;
            }
            if (i > 0)
            {
                /* prev trae el frame i-1 (full de la iteración anterior) */
                if (mcmd_decode_from(&m, i, i - 1, prev, vsc, vtr, via) != 0)
                {
                    fprintf(stderr, "frame %u: from-cache: %s\n", i, m.error);
                    fromfails++;
                }
                else if (memcmp(via, cur, num_xyz * 4) != 0 ||
                         memcmp(vsc, csc, 12) != 0 || memcmp(vtr, ctr, 12) != 0)
                {
                    fprintf(stderr, "frame %u: from-cache DIFIERE\n", i);
                    fromfails++;
                }
            }
            memcpy(prev, cur, num_xyz * 4);
        }
        free(prev);
        free(cur);
        free(via);
        if (fromfails)
        {
            printf("%s: from-cache %u fallo(s) (FAIL)\n", argv[1], fromfails);
            fails += fromfails;
        }
        else
            printf("%s: from-cache OK (%u frames)\n", argv[1], num_frames);
    }

    if (m.version == MCMD_VERSION_2)
    {
        /* Perfil Q: error en mundo contra cap. */
        double maxerr = 0.0, cap = 1.0;
        uint32_t worst = 0;
        int a;
        for (a = 3; a < argc; a++)
        {
            if (!strcmp(argv[a], "--maxerr") && a + 1 < argc)
                cap = atof(argv[++a]);
        }
        for (i = 0; i < num_frames; i++)
        {
            const uint8_t *orig = md2 + ofs_frames + i * framesize;
            const float *os, *ot;
            uint32_t v;
            float o_sc[3], o_tr[3];
            memcpy(o_sc, orig, 12);
            memcpy(o_tr, orig + 12, 12);
            os = o_sc;
            ot = o_tr;
            if (mcmd_decode(&m, i, sc, tr, verts) != 0)
            {
                fprintf(stderr, "frame %u: %s\n", i, m.error);
                fails++;
                continue;
            }
            for (v = 0; v < num_xyz; v++)
            {
                int k;
                for (k = 0; k < 3; k++)
                {
                    double wq = tr[k] + verts[v * 4 + k] * sc[k];
                    double wo = ot[k] + orig[40 + v * 4 + k] * os[k];
                    double e = fabs(wq - wo);
                    if (e > maxerr)
                    {
                        maxerr = e;
                        worst = i;
                    }
                }
            }
        }
        printf("%s: v2 error mundo max=%.3f u (frame %u, cap %.1f) (%s)\n",
               argv[1], maxerr, worst, cap, maxerr <= cap ? "OK" : "FAIL");
        free(md2);
        free(verts);
        mcmd_free(&m);
        return (maxerr <= cap && !fails) ? 0 : 1;
    }
    for (i = 0; i < num_frames; i++)
    {
        const uint8_t *orig = md2 + ofs_frames + i * framesize;
        /* orig: scale[3] trans[3] name[16] verts... */
        if (mcmd_decode(&m, i, sc, tr, verts) != 0)
        {
            fprintf(stderr, "frame %u: %s\n", i, m.error);
            fails++;
            continue;
        }
        if (memcmp(sc, orig, 12) != 0 || memcmp(tr, orig + 12, 12) != 0 ||
            memcmp(verts, orig + 40, num_xyz * 4) != 0)
        {
            char name[17];
            memcpy(name, orig + 24, 16);
            name[16] = '\0';
            fprintf(stderr, "frame %u (%s): DIFIERE\n", i, name);
            fails++;
        }
    }

    printf("%s: %u/%u frames idénticos (%s)\n", argv[1], num_frames - fails,
           num_frames, fails ? "FAIL" : "OK");
    free(md2);
    free(verts);
    mcmd_free(&m);
    return fails ? 1 : 0;
}
