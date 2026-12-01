/* boundcheck: verifica que los grids MCMD sirven como bounds.
 *
 * Dos propiedades separadas:
 * - SEGURIDAD (gate): cada frame decodificado esta contenido en su
 *   grid (world = tr + byte*sc con byte en [0,255] lo garantiza por
 *   construccion; si falla, fichero corrupto o bug del decoder).
 *   v1 exige contencion exacta; v2 admite epsilon (los grids vienen
 *   de doubles de Python).
 * - TIGHTNESS (info): grid == bounds exactos bit a bit (v1: grids
 *   tight heredados del MD2; solo frames degenerados tool-quirk
 *   como a_grenades son loose-pero-contenidos).
 *
 * El engine (Mod_LoadMCMD2) usa los grids como bounds: seguro siempre
 * que la SEGURIDAD pase; la tightness solo dice cuanto culling se
 * pierde en los ficheros loose.
 *
 * Uso: boundcheck model.mcmd2 [model.mcmd2 ...]
 * Salida: una linea OK/FAIL por fichero + resumen. Exit != 0 si hay
 * fallo de SEGURIDAD.
 */
#include "mcmd2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

int
main(int argc, char **argv)
{
    int files_ok = 0, files_fail = 0, a, f, v;
    int ai;

    if (argc < 2)
    {
        fprintf(stderr, "uso: %s model.mcmd2 [model.mcmd2 ...]\n", argv[0]);
        return 2;
    }

    for (ai = 1; ai < argc; ai++)
    {
        mcmd_t m;
        uint8_t *verts;
        float sc[3], tr[3];
        uint32_t fails = 0;
        uint32_t loose = 0;
        uint32_t checked = 0;

        if (mcmd_load(argv[ai], &m) != 0)
        {
            printf("%s: no se pudo cargar (%s) (FAIL)\n", argv[ai],
                m.error ? m.error : "?");
            files_fail++;
            continue;
        }

        verts = malloc(m.num_xyz * 4);
        if (!verts)
        {
            fprintf(stderr, "sin memoria\n");
            return 1;
        }

        for (f = 0; (uint32_t)f < m.num_frames; f++)
        {
            float emn[3], emx[3];
            float w;

            if (mcmd_decode(&m, f, sc, tr, verts) != 0)
            {
                printf("%s: frame %d: %s (FAIL)\n", argv[ai], f,
                    m.error ? m.error : "?");
                fails++;
                continue;
            }

            for (a = 0; a < 3; a++)
            {
                emn[a] = 1e30f;
                emx[a] = -1e30f;
            }
            for (v = 0; (uint32_t)v < m.num_xyz; v++)
            {
                for (a = 0; a < 3; a++)
                {
                    w = tr[a] + verts[v * 4 + a] * sc[a];
                    if (w < emn[a])
                        emn[a] = w;
                    if (w > emx[a])
                        emx[a] = w;
                }
            }

            for (a = 0; a < 3; a++)
            {
                float lo = tr[a];
                float hi = tr[a] + 255.0f * sc[a];
                int inside, tight;

                if (m.version == 1)
                {
                    inside = (emn[a] >= lo && emx[a] <= hi);
                    tight = (memcmp(&emn[a], &lo, 4) == 0 &&
                             memcmp(&emx[a], &hi, 4) == 0);
                }
                else
                {
                    /* v2: union box del grupo en doubles; epsilon. */
                    inside = (emn[a] >= lo - 1e-3f &&
                              emx[a] <= hi + 1e-3f);
                    tight = inside &&
                            (fabsf(emn[a] - lo) <= 1e-3f &&
                             fabsf(emx[a] - hi) <= 1e-3f);
                }

                if (!inside)
                {
                    if (fails < 4)
                        printf("%s: frame %d eje %d: frame [%g,%g] "
                            "fuera del grid [%g,%g] (FAIL)\n",
                            argv[ai], f, a, emn[a], emx[a], lo, hi);
                    fails++;
                }
                else if (!tight)
                {
                    loose++;
                }
            }
            checked++;
        }

        free(verts);

        if (fails)
        {
            printf("%s: v%u %u frames, %u fallo(s) de SEGURIDAD (FAIL)\n",
                argv[ai], m.version, checked, fails);
            files_fail++;
        }
        else
        {
            printf("%s: v%u %u frames OK (%u ejes loose-pero-contenidos)\n",
                argv[ai], m.version, checked, loose);
            files_ok++;
        }
    }

    printf("boundcheck: %d OK, %d FAIL\n", files_ok, files_fail);
    return files_fail ? 1 : 0;
}
