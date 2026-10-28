/* mcbsplab/view.c - visor y marcador de caras fusionables (formato MCB1).
 *
 * Parte de view.c de mcmd2lab (SDL+GL, shot/frames headless): en vez de
 * modelos MD2/MCMD2, carga mapas .mcbsp (load.c) y deja marcar caras para
 * el flujo de review de fuse.py (cook --mcbsp --apply marks.json ...).
 *
 * Camara fly: WASD mueve, Q/E baja/sube, Shift rapido, arrastrar mira,
 * rueda = velocidad. Click (sin arrastrar) = pick por rayo CPU.
 * Grupos: n = grupo nuevo, m = cicla metodo (auto/single/split/off),
 * c = limpia grupo actual, x = limpia todo. f = fusiona (trial),
 * t = alterna orig/trial, r = revierte (descarta trial), p = guarda JSON,
 * w = wireframe, v = texturas on/off, ESC = salir.
 * --shot y --frames rinden sin display (xvfb), como en mcmd2lab.
 */
#include "load.h"

#include <SDL2/SDL.h>
#include <GL/gl.h>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------- estado ---------- */
/* FOV horizontal 90 (estilo Quake): semi-ancho = near * 1.0. */
#define VW0 1024
#define VH0 768
#define TAN_H 1.0f
static int vw = VW0, vh = VH0;
static float g_tanv = TAN_H * VH0 / (float)VW0;
static ml_map_t g_map, g_trial;
static ml_map_t *g_active = &g_map;
static char g_mapname[64];
static const char *g_mkdc = "./mkdc";
static const char *g_texdir = "gamedata/quake2/baseq2";
static const char *g_mappath;
static const char *g_bsppath;

/* camara fly (Z up, yaw grados desde +X, pitch grados) */
static float cam_pos[3];
static float cam_yaw, cam_pitch;
static float cam_speed = 250.0f;

/* render */
static int wire; /* 0=textura 1=bordes 2=tris */
static int usetex = 1;
static int show_trig = 1;

/* texturas por texinfo (indiceado igual en orig y trial: mismo orden) */
typedef struct {
    GLuint gl;
    int w, h, ok;
} texslot_t;
static texslot_t *g_tex;
static int g_ntex;

static void
tex_free_all(void)
{
    int i;
    if (!g_tex)
        return;
    for (i = 0; i < g_ntex; i++)
        if (g_tex[i].gl)
            glDeleteTextures(1, &g_tex[i].gl);
    free(g_tex);
    g_tex = NULL;
    g_ntex = 0;
}

/* ---------- marcas ---------- */
typedef struct {
    int id;
    int method; /* 0 auto, 1 single, 2 split, 3 off */
    int *faces;
    int n, cap;
} markgroup_t;

static markgroup_t *g_groups;
static int g_ngroups, g_cur;
static const char *g_methodname[4] = {"auto", "single", "split", "off"};

static void
groups_ensure_cur(void)
{
    if (g_cur < 0 || g_cur >= g_ngroups)
    {
        g_groups = realloc(g_groups, sizeof(markgroup_t) * (g_ngroups + 1));
        memset(&g_groups[g_ngroups], 0, sizeof(markgroup_t));
        g_groups[g_ngroups].id = g_ngroups;
        g_cur = g_ngroups;
        g_ngroups++;
    }
}

static int
mark_has(int idx)
{
    int g, i;
    for (g = 0; g < g_ngroups; g++)
        for (i = 0; i < g_groups[g].n; i++)
            if (g_groups[g].faces[i] == idx)
                return 1;
    return 0;
}

static void
mark_toggle(int idx)
{
    int i;
    groups_ensure_cur();
    for (i = 0; i < g_groups[g_cur].n; i++)
    {
        if (g_groups[g_cur].faces[i] == idx)
        {
            g_groups[g_cur].faces[i] =
                g_groups[g_cur].faces[--g_groups[g_cur].n];
            return;
        }
    }
    /* una cara solo vive en un grupo */
    {
        int g, j;
        for (g = 0; g < g_ngroups; g++)
        {
            if (g == g_cur)
                continue;
            for (j = 0; j < g_groups[g].n; j++)
            {
                if (g_groups[g].faces[j] == idx)
                {
                    g_groups[g].faces[j] =
                        g_groups[g].faces[--g_groups[g].n];
                    break;
                }
            }
        }
    }
    if (g_groups[g_cur].n >= g_groups[g_cur].cap)
    {
        g_groups[g_cur].cap = g_groups[g_cur].cap ? g_groups[g_cur].cap * 2 : 16;
        g_groups[g_cur].faces = realloc(g_groups[g_cur].faces,
                                        sizeof(int) * g_groups[g_cur].cap);
    }
    g_groups[g_cur].faces[g_groups[g_cur].n++] = idx;
}

/* ---------- JSON review (escritura + lectura minima) ---------- */
static void
marks_save(const char *outdir, const char *mapname, uint32_t checksum)
{
    char path[1024];
    FILE *f;
    int g, i;
    snprintf(path, sizeof(path), "%s/marks.json", outdir);
    f = fopen(path, "w");
    if (!f)
    {
        printf("marks: no se puede escribir %s\n", path);
        return;
    }
    fprintf(f, "{\"map\":\"%s\",\"bsp_checksum\":%u,\"space\":\"fused\","
               "\"groups\":[",
            mapname, checksum);
    for (g = 0; g < g_ngroups; g++)
    {
        if (g)
            fprintf(f, ",");
        fprintf(f, "{\"id\":%d,\"faces\":[", g_groups[g].id);
        for (i = 0; i < g_groups[g].n; i++)
            fprintf(f, "%s%d", i ? "," : "", g_groups[g].faces[i]);
        fprintf(f, "],\"method\":\"%s\",\"note\":\"\"}",
                g_methodname[g_groups[g].method & 3]);
    }
    fprintf(f, "]}\n");
    fclose(f);
    printf("marks: guardado %s (%d grupos)\n", path, g_ngroups);
}

static void
marks_load(const char *outdir)
{
    char path[1024], *d, *p;
    FILE *f;
    long n;
    snprintf(path, sizeof(path), "%s/marks.json", outdir);
    f = fopen(path, "rb");
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = malloc(n + 1);
    if (fread(d, 1, n, f) != (size_t)n)
    {
        fclose(f);
        free(d);
        return;
    }
    fclose(f);
    d[n] = '\0';
    /* parser minimo: grupos {"id":N,"faces":[...],"method":"xxx"} */
    p = d;
    while ((p = strstr(p, "\"faces\"")) != NULL)
    {
        int vals[4096], nv = 0, id = 0;
        char meth[16] = "auto";
        char *q = strchr(p, '[');
        /* id: busca '"id":' hacia atras (ventana corta) */
        {
            char *r = p - 64;
            char *fnd;
            if (r < d)
                r = d;
            fnd = strstr(r, "\"id\"");
            if (fnd && fnd < p)
                id = atoi(fnd + 5);
        }
        if (q)
        {
            q++;
            while (nv < 4096)
            {
                while (*q == ' ' || *q == ',')
                    q++;
                if (*q == ']' || *q == '\0')
                    break;
                vals[nv++] = atoi(q);
                while ((*q >= '0' && *q <= '9') || *q == '-')
                    q++;
            }
        }
        {
            char *fm = strstr(p, "\"method\"");
            if (fm)
            {
                char *c = strchr(fm + 9, '"');
                int k = 0;
                if (c)
                {
                    c++;
                    while (*c && *c != '"' && k < 15)
                        meth[k++] = *c++;
                    meth[k] = '\0';
                }
            }
        }
        if (nv > 0)
        {
            int m = 0, k;
            /* method -> indice */
            for (k = 0; k < 4; k++)
                if (!strcmp(meth, g_methodname[k]))
                    m = k;
            groups_ensure_cur();
            /* reutiliza grupos por id cuando encajan */
            g_cur = g_ngroups - 1;
            g_groups[g_cur].id = id;
            g_groups[g_cur].method = m;
            g_groups[g_cur].faces = malloc(sizeof(int) * nv);
            memcpy(g_groups[g_cur].faces, vals, sizeof(int) * nv);
            g_groups[g_cur].n = g_groups[g_cur].cap = nv;
            {
                markgroup_t ng;
                memset(&ng, 0, sizeof(ng));
                ng.id = g_ngroups;
                g_groups = realloc(g_groups,
                                   sizeof(markgroup_t) * (g_ngroups + 1));
                g_groups[g_ngroups++] = ng;
                g_cur = g_ngroups - 1;
            }
        }
        p++;
    }
    free(d);
    while (g_ngroups > 0 && g_groups[g_ngroups - 1].n == 0)
        g_ngroups--;
    if (g_ngroups > 0)
        g_cur = 0;
    printf("marks: cargado %s (%d grupos)\n", path, g_ngroups);
}

/* ---------- texturas ---------- */
static int
tex_load_one(const char *texname, GLuint *out, int *tw, int *th)
{
    char path[1024];
    const char *exts[] = {".png", ".tga", ".jpg", NULL};
    int e, w = 0, h = 0;
    uint8_t *px = NULL;

    for (e = 0; exts[e]; e++)
    {
        snprintf(path, sizeof(path), "%s/textures/%s%s", g_texdir, texname,
                 exts[e]);
        px = stbi_load(path, &w, &h, NULL, 3);
        if (px)
            break;
    }
    if (!px)
        return -1;
    glGenTextures(1, out);
    glBindTexture(GL_TEXTURE_2D, *out);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE,
                 px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    stbi_image_free(px);
    *tw = w;
    *th = h;
    return 0;
}

static void
tex_ensure(ml_map_t *m)
{
    int i;
    tex_free_all();
    g_ntex = m->ntexinfos;
    g_tex = calloc(g_ntex ? g_ntex : 1, sizeof(texslot_t));
    int nload = 0, nmiss = 0;
    for (i = 0; i < m->ntexinfos; i++)
    {
        char clean[32];
        int k;
        memcpy(clean, m->texnames[i], 32);
        clean[31] = '\0';
        /* ignora prefijos especiales del motor */
        if (clean[0] == '*' || !strncmp(clean, "sky", 3))
            continue;
        for (k = 0; clean[k]; k++)
            if (clean[k] >= 'A' && clean[k] <= 'Z')
                clean[k] += 32;
        if (tex_load_one(clean, &g_tex[i].gl, &g_tex[i].w,
                         &g_tex[i].h) == 0)
        {
            g_tex[i].ok = 1;
            nload++;
        }
        else
            nmiss++;
    }
    printf("texturas: %d ok, %d sin fichero (texdir=%s)\n", nload, nmiss,
           g_texdir);
}

/* ---------- dibujo ---------- */
static int
is_trig(ml_map_t *m, int ti)
{
    /* basename tras la ultima '/' (los nombres vienen como dir/nombre) */
    const char *b, *s2;
    char c[8];
    int k;
    if (ti < 0 || ti >= m->ntexinfos)
        return 0;
    b = m->texnames[ti];
    for (s2 = b; s2 < b + 32 && *s2; s2++)
        if (*s2 == '/')
            b = s2 + 1;
    for (k = 0; k < 7 && b[k]; k++)
    {
        c[k] = b[k];
        if (c[k] >= 'A' && c[k] <= 'Z')
            c[k] += 32;
    }
    c[k] = '\0';
    return !strncmp(c, "trig", 4);
}
static void
draw_model(ml_map_t *m, int wire_all)
{
    /* pase base: siempre textura (o plano) con TRIANGLE_FAN, como el engine */
    int i, j;
    for (i = 0; i < m->nfaces; i++)
    {
        ml_face_t *f = &m->faces[i];
        ml_texinfo_t *ti;
        GLuint tx = 0;
        float tw = 64.0f, th = 64.0f;

        if (f->nloop < 3 || f->texinfo < 0 || f->texinfo >= m->ntexinfos)
            continue;
        ti = &m->texinfos[f->texinfo];
        if (ti->flags & 0x4) /* SURF_SKY: fuera */
            continue;
        if (!show_trig && is_trig(m, f->texinfo))
            continue;
        if (usetex && f->texinfo < g_ntex && g_tex[f->texinfo].ok)
        {
            tx = g_tex[f->texinfo].gl;
            tw = (float)g_tex[f->texinfo].w;
            th = (float)g_tex[f->texinfo].h;
        }

        if (tx)
        {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, tx);
            glColor3f(1, 1, 1);
        }
        else
        {
            glDisable(GL_TEXTURE_2D);
            glColor3f(0.55f, 0.55f, 0.6f);
        }

        glBegin(GL_TRIANGLE_FAN);
        for (j = 0; j < f->nloop; j++)
        {
            float *v = m->verts[f->loop[j]].pos;
            if (tx)
            {
                glTexCoord2f((v[0] * ti->vecs[0][0] +
                              v[1] * ti->vecs[0][1] +
                              v[2] * ti->vecs[0][2] + ti->vecs[0][3]) / tw,
                             (v[0] * ti->vecs[1][0] +
                              v[1] * ti->vecs[1][1] +
                              v[2] * ti->vecs[1][2] + ti->vecs[1][3]) / th);
            }
            glVertex3fv(v);
        }
        glEnd();
    }
    glEnable(GL_TEXTURE_2D);
    if (!wire_all)
        return;

    /* overlay de lineas estilo Q2 (showtris): bordes (1) o triangulacion
       completa con diagonales (2), con depth para no ver a traves. */
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_POLYGON_OFFSET_LINE);
    glPolygonOffset(-1.0f, -1.0f);
    glColor3f(1.0f, 1.0f, 1.0f);
    for (i = 0; i < m->nfaces; i++)
    {
        ml_face_t *f = &m->faces[i];
        if (f->nloop < 3 || f->texinfo < 0 || f->texinfo >= m->ntexinfos)
            continue;
        if (m->texinfos[f->texinfo].flags & 0x4)
            continue;
        if (!show_trig && is_trig(m, f->texinfo))
            continue;
        if (wire_all == 2)
        {
            for (j = 1; j + 1 < f->nloop; j++)
            {
                glBegin(GL_LINE_LOOP);
                glVertex3fv(m->verts[f->loop[0]].pos);
                glVertex3fv(m->verts[f->loop[j]].pos);
                glVertex3fv(m->verts[f->loop[j + 1]].pos);
                glEnd();
            }
        }
        else
        {
            glBegin(GL_LINE_LOOP);
            for (j = 0; j < f->nloop; j++)
                glVertex3fv(m->verts[f->loop[j]].pos);
            glEnd();
        }
    }
    glDisable(GL_POLYGON_OFFSET_LINE);
    glEnable(GL_TEXTURE_2D);
}
static void
draw_marks(ml_map_t *m)
{
    int g, i, j;
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_POLYGON_OFFSET_LINE);
    glPolygonOffset(-1.0f, -1.0f);
    glLineWidth(2.0f);
    for (g = 0; g < g_ngroups; g++)
    {
        if (g == g_cur)
            glColor3f(1.0f, 1.0f, 0.0f);
        else
            glColor3f(1.0f, 0.4f, 0.0f);
        for (i = 0; i < g_groups[g].n; i++)
        {
            int fi = g_groups[g].faces[i];
            ml_face_t *f;
            if (fi < 0 || fi >= m->nfaces)
                continue;
            f = &m->faces[fi];
            if (f->nloop < 3)
                continue;
            if (!show_trig && is_trig(m, f->texinfo))
                continue;
            glBegin(GL_LINE_LOOP);
            for (j = 0; j < f->nloop; j++)
                glVertex3fv(m->verts[f->loop[j]].pos);
            glEnd();
        }
    }
    glLineWidth(1.0f);
    glDisable(GL_POLYGON_OFFSET_LINE);
    glEnable(GL_TEXTURE_2D);
}

/* ---------- picking por rayo CPU ---------- */
static void
cam_basis(float fwd[3], float right[3], float up[3])
{
    float cp = cosf(cam_pitch * M_PI / 180.0f);
    float sp = sinf(cam_pitch * M_PI / 180.0f);
    float cy = cosf(cam_yaw * M_PI / 180.0f);
    float sy = sinf(cam_yaw * M_PI / 180.0f);
    fwd[0] = cp * cy;
    fwd[1] = cp * sy;
    fwd[2] = sp;
    /* right = fwd x up_world, con up_world=(0,0,1) */
    right[0] = fwd[1];
    right[1] = -fwd[0];
    right[2] = 0.0f;
    {
        float l = sqrtf(right[0] * right[0] + right[1] * right[1]);
        if (l > 1e-6f)
        {
            right[0] /= l;
            right[1] /= l;
        }
        else
        {
            right[0] = 1.0f;
            right[1] = 0.0f;
        }
    }
    /* up = right x fwd */
    up[0] = right[1] * fwd[2] - right[2] * fwd[1];
    up[1] = right[2] * fwd[0] - right[0] * fwd[2];
    up[2] = right[0] * fwd[1] - right[1] * fwd[0];
}

static int
pick_face(ml_map_t *m, int px, int py, int W, int H)
{
    float fwd[3], right[3], up[3], dir[3];
    float nx, ny, best = 1e30f;
    int i, j, hit = -1;

    cam_basis(fwd, right, up);
    nx = (2.0f * px / W - 1.0f) * TAN_H;
    ny = (1.0f - 2.0f * py / H) * g_tanv;
    for (i = 0; i < 3; i++)
        dir[i] = fwd[i] + nx * right[i] + ny * up[i];

    for (i = 0; i < m->nfaces; i++)
    {
        ml_face_t *f = &m->faces[i];
        ml_plane_t *pl;
        float denom, t, hx, hy, hz;
        float qx[64], qy[64];
        int inside = 0, ax, n;

        if (f->nloop < 3 || f->plane < 0 || f->plane >= m->nplanes ||
            f->texinfo < 0 || f->texinfo >= m->ntexinfos)
            continue;
        if (m->texinfos[f->texinfo].flags & 0x4)
            continue; /* sky no elegible */
        if (!show_trig && is_trig(m, f->texinfo))
            continue;
        pl = &m->planes[f->plane];
        denom = pl->normal[0] * dir[0] + pl->normal[1] * dir[1] +
                pl->normal[2] * dir[2];
        if (fabsf(denom) < 1e-9f)
            continue;
        t = (pl->dist - (pl->normal[0] * cam_pos[0] +
                         pl->normal[1] * cam_pos[1] +
                         pl->normal[2] * cam_pos[2])) / denom;
        if (t < 0.5f || t >= best)
            continue;
        hx = cam_pos[0] + dir[0] * t;
        hy = cam_pos[1] + dir[1] * t;
        hz = cam_pos[2] + dir[2] * t;
        /* proyeccion al eje dominante del plano */
        {
            float ax_ = fabsf(pl->normal[0]), ay_ = fabsf(pl->normal[1]),
                  az_ = fabsf(pl->normal[2]);
            ax = (ax_ >= ay_ && ax_ >= az_) ? 0 : (ay_ >= az_ ? 1 : 2);
        }
        n = f->nloop > 64 ? 64 : f->nloop;
        for (j = 0; j < n; j++)
        {
            float *v = m->verts[f->loop[j]].pos;
            qx[j] = v[(ax + 1) % 3];
            qy[j] = v[(ax + 2) % 3];
        }
        /* punto del hit en 2D (reordena segun ax) */
        {
            float p2[3] = {hx, hy, hz};
            float qhx_ = p2[(ax + 1) % 3], qhy_ = p2[(ax + 2) % 3];
            int c;
            for (c = 0; c < n; c++)
            {
                float x1 = qx[c], y1 = qy[c];
                float x2 = qx[(c + 1) % n], y2 = qy[(c + 1) % n];
                if (((y1 > qhy_) != (y2 > qhy_)) &&
                    (qhx_ < (x2 - x1) * (qhy_ - y1) / (y2 - y1) + x1))
                    inside = !inside;
            }
        }
        if (inside)
        {
            best = t;
            hit = i;
        }
    }
    return hit;
}

/* ---------- spawn inicial (info_player_start) ---------- */
static int
spawn_find(ml_map_t *m, float *org, float *yaw)
{
    char *p;
    if (!m->entstring)
        return 0;
    p = strstr(m->entstring, "info_player_start");
    if (!p)
        return 0;
    /* busca "origin" hacia atras (ventana) u "angle" hacia delante */
    {
        char *q = p;
        int guard = 0;
        while (q > m->entstring && guard++ < 2000)
        {
            q--;
            if (!strncmp(q, "\"origin\"", 8))
            {
                if (sscanf(q + 8, " \"%f %f %f\"", &org[0], &org[1],
                           &org[2]) == 3)
                    break;
                org[0] = org[1] = org[2] = 0;
            }
        }
        (void)guard;
    }
    {
        char *q = strstr(p, "\"angle\"");
        *yaw = 0.0f;
        if (q)
            sscanf(q + 7, " \"%f\"", yaw);
    }
    return (org[0] != 0.0f || org[1] != 0.0f || org[2] != 0.0f);
}

/* checksum del .bsp origen (hermano del .mcbsp o --bsp) */
static const char *g_bsppath;
static uint32_t
src_checksum(void)
{
    char sp[1024];
    if (g_bsppath)
        return ml_file_crc32(g_bsppath);
    {
        extern const char *g_mappath;
        size_t L = strlen(g_mappath);
        if (L > 6 && !strcmp(g_mappath + L - 6, ".mcbsp"))
        {
            snprintf(sp, sizeof(sp), "%.*s.bsp", (int)(L - 6), g_mappath);
            return ml_file_crc32(sp);
        }
    }
    return 0;
}

/* ---------- programa ---------- */
static void
usage(const char *a0)
{
    printf("uso: %s mapa.mcbsp [--texdir DIR] [--bsp map.bsp] "
           "[--mkdc CMD] [--outdir DIR]\n"
           "     [--shot out.ppm] [--frames N] [--pos x y z] [--yaw d]\n"
           "     [--pitch d] [--wire 0|1|2]\n",
           a0);
}

int
main(int argc, char **argv)
{
    const char *mappath = NULL;
    const char *bsppath = NULL;
    const char *shot_path = NULL;
    const char *outdir_arg = NULL;
    char outdir[512] = "";
    int max_frames = -1;
    int i, rendered = 0;
    int have_trial = 0;
    int show_trial = 0;
    int quit = 0;
    int fixed_pos = 0;
    SDL_Window *win;
    SDL_GLContext ctx;
    uint32_t last_tc;
    float extent = 2000.0f;
    int down_x = -1, down_y = -1, dragging = 0;
    char title[256];
    ml_map_t trial;

    memset(&trial, 0, sizeof(trial));

    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--texdir") && i + 1 < argc)
            g_texdir = argv[++i];
        else if (!strcmp(argv[i], "--bsp") && i + 1 < argc)
            bsppath = argv[++i];
        else if (!strcmp(argv[i], "--mkdc") && i + 1 < argc)
            g_mkdc = argv[++i];
        else if (!strcmp(argv[i], "--outdir") && i + 1 < argc)
            outdir_arg = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc)
            shot_path = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pos") && i + 3 < argc)
        {
            cam_pos[0] = atof(argv[++i]);
            cam_pos[1] = atof(argv[++i]);
            cam_pos[2] = atof(argv[++i]);
            fixed_pos = 1;
        }
        else if (!strcmp(argv[i], "--yaw") && i + 1 < argc)
            cam_yaw = atof(argv[++i]);
        else if (!strcmp(argv[i], "--pitch") && i + 1 < argc)
            cam_pitch = atof(argv[++i]);
        else if (!strcmp(argv[i], "--wire") && i + 1 < argc)
            wire = atoi(argv[++i]) % 3;
        else if (argv[i][0] != '-')
            mappath = argv[i];
        else
        {
            usage(argv[0]);
            return 2;
        }
    }
    if (!mappath)
    {
        usage(argv[0]);
        return 2;
    }
    {
        char err[256] = "";
        if (ml_load_mcbsp(mappath, &g_map, err, sizeof(err)) != 0)
        {
            fprintf(stderr, "mcbsplab: %s\n", err);
            return 1;
        }
    }
    strncpy(g_mapname, g_map.mapname, sizeof(g_mapname) - 1);
    if (!strcmp(g_mapname, "trial"))
    {
        /* trial.mcbsp: el mapa es el nombre del directorio padre */
        size_t L = strlen(mappath);
        size_t i = L > 1 ? L - 2 : 0;
        while (i > 0 && mappath[i - 1] != '/')
            i--;
        {
            size_t j = i, k = 0;
            while (mappath[j] && mappath[j] != '/' &&
                   k + 1 < sizeof(g_mapname))
                g_mapname[k++] = mappath[j++];
            g_mapname[k] = '\0';
        }
    }
    g_mappath = mappath;
    g_bsppath = bsppath;
    /* outdir: flag, o subcarpeta con el nombre del mapa */
    if (outdir_arg)
        snprintf(outdir, sizeof(outdir), "%s", outdir_arg);
    else
        snprintf(outdir, sizeof(outdir), "./%s", g_mapname);
    mkdir(outdir,
#ifdef _WIN32
          0755
#else
          0755
#endif
    );
    (void)mkdir;
    marks_load(outdir);

    /* extent para frustum */
    {
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        int v;
        for (v = 0; v < g_map.nverts; v++)
        {
            int k;
            for (k = 0; k < 3; k++)
            {
                if (g_map.verts[v].pos[k] < mn[k])
                    mn[k] = g_map.verts[v].pos[k];
                if (g_map.verts[v].pos[k] > mx[k])
                    mx[k] = g_map.verts[v].pos[k];
            }
        }
        extent = mx[0] - mn[0];
        if (mx[1] - mn[1] > extent)
            extent = mx[1] - mn[1];
        if (mx[2] - mn[2] > extent)
            extent = mx[2] - mn[2];
        if (extent < 1.0f)
            extent = 2000.0f;
        if (!fixed_pos)
        {
            float yaw0 = 0.0f;
            if (spawn_find(&g_map, cam_pos, &yaw0))
            {
                cam_yaw = yaw0;
                cam_pitch = -5.0f;
                cam_pos[2] += 20.0f;
            }
            else
            {
                cam_pos[0] = (mn[0] + mx[0]) / 2.0f;
                cam_pos[1] = (mn[1] + mx[1]) / 2.0f;
                cam_pos[2] = (mn[2] + mx[2]) / 2.0f;
                cam_yaw = 0.0f;
                cam_pitch = -30.0f;
            }
        }
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    win = SDL_CreateWindow("mcbsplab", SDL_WINDOWPOS_CENTERED,
                           SDL_WINDOWPOS_CENTERED, vw, vh,
                           SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    ctx = SDL_GL_CreateContext(win);

    if (max_frames > 0 || shot_path)
        printf("view: GL %s | %s\n", glGetString(GL_VERSION),
               glGetString(GL_RENDERER));

    glViewport(0, 0, 1024, 768);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    {
        float znear = 1.0f, zfar = extent * 20.0f + 1000.0f;
        g_tanv = TAN_H * vh / (float)vw;
        glViewport(0, 0, vw, vh);
        glFrustum(-znear * TAN_H, znear * TAN_H,
                  -znear * g_tanv, znear * g_tanv, znear, zfar);
    }
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_DEPTH_TEST);

    tex_ensure(&g_map);

    last_tc = SDL_GetTicks();
    while (!quit)
    {
        SDL_Event ev;
        uint32_t tc = SDL_GetTicks();
        float dt = (tc - last_tc) / 1000.0f;
        float sp = cam_speed * ((SDL_GetModState() & KMOD_SHIFT) ? 4.0f : 1.0f);
        const uint8_t *keys;
        float fwd[3], right[3], up[3];
        int W = vw, H = vh;

        if (dt > 0.1f)
            dt = 0.1f;
        last_tc = tc;

        cam_basis(fwd, right, up);
        keys = SDL_GetKeyboardState(NULL);
        if (keys[SDL_SCANCODE_W])
            for (i = 0; i < 3; i++)
                cam_pos[i] += fwd[i] * sp * dt;
        if (keys[SDL_SCANCODE_S])
            for (i = 0; i < 3; i++)
                cam_pos[i] -= fwd[i] * sp * dt;
        if (keys[SDL_SCANCODE_A])
        {
            cam_pos[0] -= right[0] * sp * dt;
            cam_pos[1] -= right[1] * sp * dt;
        }
        if (keys[SDL_SCANCODE_D])
        {
            cam_pos[0] += right[0] * sp * dt;
            cam_pos[1] += right[1] * sp * dt;
        }
        if (keys[SDL_SCANCODE_Q])
            cam_pos[2] -= sp * dt;
        if (keys[SDL_SCANCODE_E])
            cam_pos[2] += sp * dt;

        while (SDL_PollEvent(&ev))
        {
            if (ev.type == SDL_QUIT)
                quit = 1;
            else if (ev.type == SDL_WINDOWEVENT &&
                     ev.window.event == SDL_WINDOWEVENT_RESIZED)
            {
                vw = ev.window.data1;
                vh = ev.window.data2;
                if (vw < 1)
                    vw = 1;
                if (vh < 1)
                    vh = 1;
                g_tanv = TAN_H * vh / (float)vw;
                glViewport(0, 0, vw, vh);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                {
                    float znear = 1.0f;
                    float zfar = extent * 20.0f + 1000.0f;
                    glFrustum(-znear * TAN_H, znear * TAN_H,
                              -znear * g_tanv, znear * g_tanv,
                              znear, zfar);
                }
                glMatrixMode(GL_MODELVIEW);
            }
            else if (ev.type == SDL_MOUSEBUTTONDOWN &&
                     ev.button.button == SDL_BUTTON_LEFT)
            {
                down_x = ev.button.x;
                down_y = ev.button.y;
                dragging = 0;
            }
            else if (ev.type == SDL_MOUSEBUTTONUP &&
                     ev.button.button == SDL_BUTTON_LEFT)
            {
                if (!dragging && down_x >= 0)
                {
                    /* Las marcas viven en el mapa orig: en trial no se pica */
                    if (show_trial)
                    {
                        printf("pick: cambia a orig (t) para marcar\n");
                    }
                    else
                    {
                    int hit = pick_face(g_active, ev.button.x, ev.button.y,
                                         W, H);
                    if (hit >= 0)
                    {
                        int ti = g_active->faces[hit].texinfo;
                        int flags = (ti >= 0 && ti < g_active->ntexinfos) ?
                                    g_active->texinfos[ti].flags : 0;
                        if (flags & 0xC)
                        {
                            printf("cara %d: warp/sky, no fusionable\n",
                                   hit);
                        }
                        else
                        {
                            int _nf = (g_active->fused_of &&
                                       hit >= 0 && hit < g_active->nfaces) ?
                                      g_active->fused_of[hit] : 0;
                            mark_toggle(hit);
                            printf("cara %d %s (grupo %d [%s] tex %d plano %d nodo %d%s)\n",
                                   hit,
                                   mark_has(hit) ? "marcada" : "liberada",
                                   g_cur, g_methodname[g_groups[g_cur].method & 3],
                                   g_active->faces[hit].texinfo,
                                   g_active->faces[hit].plane,
                                   g_active->faces[hit].node,
                                   _nf > 1 ? ", YA FUSIONADA" : "");
                            if (mark_has(hit))
                            {
                                int _k, _seen, _mixed = 0, _gi = g_cur;
                                _seen = g_active->faces[hit].node;
                                for (_k = 0; _k < g_groups[_gi].n; _k++)
                                {
                                    int _f2 = g_groups[_gi].faces[_k];
                                    if (_f2 != hit &&
                                        g_active->faces[_f2].node != _seen)
                                    {
                                        _mixed = 1;
                                        break;
                                    }
                                }
                                if (_mixed)
                                    printf("aviso: grupo %d mezcla nodos: el bake lo separara (culling)\n",
                                           g_cur);
                            }
                        }
                    }
                    else
                    {
                        printf("pick: nada\n");
                    }
                    }
                }
                down_x = -1;
                dragging = 0;
            }
            else if (ev.type == SDL_MOUSEMOTION &&
                     (ev.motion.state & SDL_BUTTON_LMASK))
            {
                if (down_x >= 0 && (abs(ev.motion.x - down_x) +
                                     abs(ev.motion.y - down_y) > 6))
                    dragging = 1;
                if (dragging)
                {
                    cam_yaw -= ev.motion.xrel * 0.25f;
                    cam_pitch -= ev.motion.yrel * 0.25f;
                    if (cam_pitch > 89.0f)
                        cam_pitch = 89.0f;
                    if (cam_pitch < -89.0f)
                        cam_pitch = -89.0f;
                }
            }
            else if (ev.type == SDL_MOUSEWHEEL)
            {
                if (ev.wheel.y > 0)
                    cam_speed *= 1.2f;
                else if (ev.wheel.y < 0)
                    cam_speed /= 1.2f;
            }
            else if (ev.type == SDL_KEYDOWN)
            {
                int shift = (ev.key.keysym.mod & KMOD_SHIFT) != 0;
                (void)shift;
                switch (ev.key.keysym.sym)
                {
                case SDLK_ESCAPE:
                    quit = 1;
                    break;
                case SDLK_n:
                    {
                        /* grupo nuevo: las siguientes marcas van a el */
                        markgroup_t ng;
                        memset(&ng, 0, sizeof(ng));
                        ng.id = g_ngroups;
                        g_groups = realloc(g_groups, sizeof(markgroup_t) *
                                           (g_ngroups + 1));
                        g_groups[g_ngroups++] = ng;
                        g_cur = g_ngroups - 1;
                    }
                    printf("grupo nuevo %d [auto]\n", g_cur);
                    break;
                case SDLK_m:
                    groups_ensure_cur();
                    g_groups[g_cur].method =
                        (g_groups[g_cur].method + 1) & 3;
                    printf("grupo %d -> %s\n", g_cur,
                           g_methodname[g_groups[g_cur].method]);
                    break;
                case SDLK_c:
                    if (g_cur >= 0 && g_cur < g_ngroups)
                    {
                        free(g_groups[g_cur].faces);
                        g_groups[g_cur].faces = NULL;
                        g_groups[g_cur].n = g_groups[g_cur].cap = 0;
                        printf("grupo %d limpio\n", g_cur);
                    }
                    break;
                case SDLK_x:
                    for (i = 0; i < g_ngroups; i++)
                    {
                        free(g_groups[i].faces);
                        g_groups[i].faces = NULL;
                        g_groups[i].n = g_groups[i].cap = 0;
                    }
                    printf("todas las marcas limpias\n");
                    break;
                case SDLK_p:
                    marks_save(outdir, g_mapname, src_checksum());
                    break;
                case SDLK_f:
                {
                    /* guarda + hornea trial + recarga */
                    char marks[1024], trial[1024], cmd[2048];
                    marks_save(outdir, g_mapname, src_checksum());
                    snprintf(marks, sizeof(marks), "%s/marks.json", outdir);
                    snprintf(trial, sizeof(trial), "%s/trial.mcbsp", outdir);
                    snprintf(cmd, sizeof(cmd),
                             "%s cook --mcbsp --apply \"%s\" --name \"%s\" "
                             "--force --out \"%s\"",
                             g_mkdc, marks, g_mapname, trial);
                    printf("fuse: %s\n", cmd);
                    if (system(cmd) != 0)
                    {
                        printf("fuse: el bake fallo, conservo original\n");
                        break;
                    }
                    {
                        char err[256] = "";
                        ml_map_t nm;
                        memset(&nm, 0, sizeof(nm));
                        if (ml_load_mcbsp(trial, &nm, err, sizeof(err)) != 0)
                        {
                            printf("fuse: trial no carga: %s\n", err);
                            break;
                        }
                        if (have_trial)
                            ml_free(&g_trial);
                        g_trial = nm;
                        have_trial = 1;
                        show_trial = 1;
                        printf("fuse: trial %d caras (orig %d)\n", nm.nfaces,
                               g_map.nfaces);
                    }
                    break;
                }
                case SDLK_t:
                    if (have_trial)
                    {
                        show_trial = !show_trial;
                        g_active = show_trial ? &g_trial : &g_map;
                        printf("viendo %s\n",
                               show_trial ? "TRIAL" : "ORIGINAL");
                    }
                    break;
                case SDLK_r:
                    if (have_trial)
                    {
                        ml_free(&g_trial);
                        memset(&g_trial, 0, sizeof(g_trial));
                        have_trial = 0;
                        show_trial = 0;
                        g_active = &g_map;
                        printf("trial descartado\n");
                    }
                    break;
                case SDLK_TAB:
                    wire = (wire + 1) % 3;
                    break;
                case SDLK_z:
                    show_trig = !show_trig;
                    printf("triggers %s\n", show_trig ? "visibles" : "ocultos");
                    break;
                case SDLK_v:
                    usetex = !usetex;
                    break;
                case SDLK_h:
                    printf("click=marcar WASDQE=mover n=grupo m=metodo "
                           "c=limpiar x=limpiar_todo p=guardar f=fusionar "
                           "t=orig/trial r=revertir TAB=modo z=triggers v=tex ESC=salir\n");
                    break;
                }
            }
        }

        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glLoadIdentity();
        {
            float fwd2[3], r2[3], u2[3], tgt[3];
            cam_basis(fwd2, r2, u2);
            tgt[0] = cam_pos[0] + fwd2[0];
            tgt[1] = cam_pos[1] + fwd2[1];
            tgt[2] = cam_pos[2] + fwd2[2];
            /* lookAt manual (sin GLU) */
            {
                float z[3] = {-fwd2[0], -fwd2[1], -fwd2[2]};
                float x[3] = {r2[0], r2[1], r2[2]};
                float y[3] = {u2[0], u2[1], u2[2]};
                float m[16] = {x[0], y[0], z[0], 0, x[1], y[1], z[1], 0,
                               x[2], y[2], z[2], 0, 0, 0, 0, 1};
                glMultMatrixf(m);
                glTranslatef(-cam_pos[0], -cam_pos[1], -cam_pos[2]);
                (void)tgt;
            }
        }
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        draw_model(g_active, wire);
        if (!show_trial)
            draw_marks(g_active);

        {
            int sel = 0, g;
            for (g = 0; g < g_ngroups; g++)
                sel += g_groups[g].n;
            snprintf(title, sizeof(title),
                     "[%s %s %df] sel %d grupo %d [%s]%s%s%s",
                     g_mapname, show_trial ? "TRIAL" : "orig",
                     g_active->nfaces, sel, g_cur,
                     g_methodname[(g_cur >= 0 && g_cur < g_ngroups) ?
                                  g_groups[g_cur].method & 3 : 0],
                     have_trial ? "" : "",
                     wire == 1 ? " BORDES" : wire == 2 ? " TRIS" : "",
                     show_trig ? "" : " NOTRIG");
        }
        SDL_SetWindowTitle(win, title);
        SDL_GL_SwapWindow(win);
        rendered++;
        if (shot_path && rendered == 30)
        {
            uint8_t *px = malloc((size_t)vw * vh * 3);
            FILE *sf;
            int y;
            glReadPixels(0, 0, vw, vh, GL_RGB, GL_UNSIGNED_BYTE, px);
            sf = fopen(shot_path, "wb");
            fprintf(sf, "P6\n%d %d\n255\n", vw, vh);
            for (y = vh - 1; y >= 0; y--)
                fwrite(px + y * vw * 3, 1, vw * 3, sf);
            fclose(sf);
            free(px);
            printf("view: captura en %s\n", shot_path);
            break;
        }
        if (max_frames > 0 && rendered >= max_frames)
            break;
        SDL_Delay(16);
    }

    printf("view: %d frames (%s)\n", rendered, show_trial ? "trial" : "orig");
    tex_free_all();
    if (have_trial)
        ml_free(&g_trial);
    ml_free(&g_map);
    for (i = 0; i < g_ngroups; i++)
        free(g_groups[i].faces);
    free(g_groups);
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
