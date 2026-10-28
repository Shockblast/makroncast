/*
 * view: visor de pruebas MD2 vs MCMD2.
 *
 * Imita la semántica de reproducción del engine (ref: gl_mesh.c,
 * R_DrawAliasFrameLerp): avance a 10 Hz (FRAMETIME 0.1, game/header/local.h)
 * e interpolación lineal entre frame viejo y nuevo con fracción temporal.
 * Renderiza por glcmds (strips/fans), como el renderer GL real.
 *
 * La iluminación NO se imita: la corrección del lightnormalindex la cubre
 * `verify` (memcmp). Aquí hay textura (PCX) y fullbright para juzgar
 * geometría, más wireframe para cazar vértices sueltos.
 *
 * Uso: view model.md2 [--skin x.pcx] [--mcmd2 model.mcmd2] [--frames N]
 * Teclas: espacio pausa · n/p grupo · [/] o ,/. paso de frame ·
 *          t md2/mcmd2 · w wireframe · f fullbright · +/- zoom · q salir
 *          r auto-rotación on/off · arrastrar ratón: órbita manual ·
 *          rueda: zoom
 * --frames N rinde N frames y sale (humo bajo xvfb).
 */
#include "mcmd2.h"

#include <SDL2/SDL.h>
#include <GL/gl.h>

/* stb_image: solo PNG/JPG/TGA/etc. El PCX lo sigue llevando pcx_load(). */
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <math.h>

/* ---------- MD2 mínimo ---------- */
typedef struct {
    uint8_t *file;
    uint32_t num_xyz, num_frames, framesize, ofs_frames;
    uint32_t num_glcmds, ofs_glcmds, skinwidth, skinheight;
} md2_t;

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

static int
md2_load(const char *path, md2_t *m)
{
    FILE *f;
    long n;

    memset(m, 0, sizeof(*m));
    f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    m->file = malloc(n);
    if (fread(m->file, 1, n, f) != (size_t)n)
        return -1;
    fclose(f);
    if (rd32(m->file) != 0x32504449 || rd32(m->file + 4) != 8)
        return -1;
    m->skinwidth = rd32(m->file + 8);
    m->skinheight = rd32(m->file + 12);
    m->framesize = rd32(m->file + 16);
    m->num_xyz = rd32(m->file + 24);
    m->num_glcmds = rd32(m->file + 36);
    m->num_frames = rd32(m->file + 40);
    m->ofs_glcmds = rd32(m->file + 60);
    m->ofs_frames = rd32(m->file + 56);
    return 0;
}

static void
md2_frame(md2_t *m, int fr, float *scale, float *trans, uint8_t **verts)
{
    const uint8_t *p = m->file + m->ofs_frames + fr * m->framesize;
    int i;

    for (i = 0; i < 3; i++)
    {
        scale[i] = rdf32(p + i * 4);
        trans[i] = rdf32(p + 12 + i * 4);
    }
    *verts = (uint8_t *)(p + 40);
}

/* ---------- PCX 8-bit (paleta embebida al final) ---------- */
static int
pcx_load(const char *path, int *w, int *h, uint8_t **rgb)
{
    FILE *f;
    long n;
    uint8_t *d, *px;
    int width, height, x, y;
    long pos;
    uint8_t *pal;

    f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = malloc(n);
    if (fread(d, 1, n, f) != (size_t)n)
        return -1;
    fclose(f);
    if (d[0] != 0x0A || d[3] != 8)
        return -1; /* no es PCX 8-bit */
    width = (d[9] << 8 | d[8]) - (d[5] << 8 | d[4]) + 1;
    height = (d[11] << 8 | d[10]) - (d[7] << 8 | d[6]) + 1;
    pal = d + n - 768;
    px = malloc(width * height * 3);
    pos = 128;
    for (y = 0; y < height; y++)
    {
        x = 0;
        while (x < width)
        {
            uint8_t b = d[pos++];
            int run, k;
            uint8_t v;
            if ((b & 0xC0) == 0xC0)
            {
                run = b & 0x3F;
                v = d[pos++];
            }
            else
            {
                run = 1;
                v = b;
            }
            for (k = 0; k < run && x < width; k++, x++)
            {
                px[(y * width + x) * 3 + 0] = pal[v * 3 + 0];
                px[(y * width + x) * 3 + 1] = pal[v * 3 + 1];
                px[(y * width + x) * 3 + 2] = pal[v * 3 + 2];
            }
        }
    }
    free(d);
    *w = width;
    *h = height;
    *rgb = px;
    return 0;
}

/* ---------- estado ---------- */
static md2_t md2;
static mcmd_t mcmd;
static int use_mcmd = 0;
static int group = 0;      /* índice de grupo (activo según la fuente) */
static int paused = 0;
static int wire = 0, fullbright = 1;
static double anim_t = 0.0;
static int step_hold = -1; /* frame fijo cuando se usa [/] */
static float zoom = 1.0f;
static int rot_auto = 1;     /* turntable */
static float yaw_off = 0.0f; /* órbita manual (grados) */
static float pitch = 0.0f;   /* elevación (grados, ±80) */

/* Grupos derivados del MD2 (misma regla que el encoder: base del nombre
   sin dígitos finales; racha nueva al cambiar). Así el modo MD2 y el
   modo MCMD2 reproducen igual: en bucle dentro del grupo. */
typedef struct {
    char name[16];
    int first, count;
} vgroup_t;
static vgroup_t *md2groups;
static int md2ngroups;

static void
md2_build_groups(void)
{
    uint32_t i;
    char cur[16] = "";
    int n = 0, k;

    /* cuenta */
    for (i = 0; i < md2.num_frames; i++)
    {
        const uint8_t *p = md2.file + md2.ofs_frames + i * md2.framesize;
        char base[16];
        int len;
        memcpy(base, p + 24, 16);
        base[15] = '\0';
        len = strlen(base);
        while (len > 0 && base[len - 1] >= '0' && base[len - 1] <= '9')
            len--;
        base[len] = '\0';
        if (strcmp(base, cur) != 0)
        {
            strcpy(cur, base);
            n++;
        }
    }
    md2groups = malloc(n * sizeof(vgroup_t));
    md2ngroups = 0;
    cur[0] = '\0';
    for (i = 0; i < md2.num_frames; i++)
    {
        const uint8_t *p = md2.file + md2.ofs_frames + i * md2.framesize;
        char base[16];
        int len;
        memcpy(base, p + 24, 16);
        base[15] = '\0';
        len = strlen(base);
        while (len > 0 && base[len - 1] >= '0' && base[len - 1] <= '9')
            len--;
        base[len] = '\0';
        if (strcmp(base, cur) != 0)
        {
            strcpy(cur, base);
            strcpy(md2groups[md2ngroups].name, base);
            md2groups[md2ngroups].first = i;
            md2groups[md2ngroups].count = 1;
            md2ngroups++;
        }
        else
        {
            md2groups[md2ngroups - 1].count++;
        }
    }
    (void)k;
}

static int
active_ngroups(void)
{
    if (use_mcmd && mcmd.num_groups)
        return mcmd.num_groups;
    return md2ngroups;
}

static int
group_first(void)
{
    if (use_mcmd && mcmd.num_groups)
        return mcmd.groups[group].first;
    if (group < md2ngroups)
        return md2groups[group].first;
    return 0;
}

static int
group_count(void)
{
    if (use_mcmd && mcmd.num_groups)
        return mcmd.groups[group].count;
    if (group < md2ngroups)
        return md2groups[group].count;
    return md2.num_frames;
}

static const char *
group_name(void)
{
    static char tmp[32];
    if (use_mcmd && mcmd.num_groups)
    {
        snprintf(tmp, sizeof(tmp), "%s", mcmd.groups[group].name);
        return tmp;
    }
    if (group < md2ngroups)
    {
        snprintf(tmp, sizeof(tmp), "%s", md2groups[group].name);
        return tmp;
    }
    return "all";
}

/* Decodifica posiciones float de un frame (vía MD2 o MCMD2). */
static uint8_t *dec_verts;
static void
frame_pos(int fr, float *out)
{
    float sc[3], tr[3];
    uint8_t *v;
    uint32_t i;

    if (use_mcmd)
    {
        mcmd_decode(&mcmd, fr, sc, tr, dec_verts);
        v = dec_verts;
    }
    else
    {
        md2_frame(&md2, fr, sc, tr, &v);
    }
    for (i = 0; i < md2.num_xyz; i++)
    {
        out[i * 3 + 0] = tr[0] + v[i * 4 + 0] * sc[0];
        out[i * 3 + 1] = tr[1] + v[i * 4 + 1] * sc[1];
        out[i * 3 + 2] = tr[2] + v[i * 4 + 2] * sc[2];
    }
}

static void
render_frame(float *pos)
{
    const int32_t *cmd = (const int32_t *)(md2.file + md2.ofs_glcmds);

    /* Los s,t del glcmd YA vienen normalizados (como los consume el
       engine en gl_mesh.c:161-162, sin dividir por skinwidth). */
    (void)md2;

    while (1)
    {
        int32_t n = *cmd++;
        int fan;
        int i;

        if (n == 0)
            break;
        fan = n < 0;
        if (fan)
            n = -n;
        glBegin(fan ? GL_TRIANGLE_FAN : GL_TRIANGLE_STRIP);
        for (i = 0; i < n; i++)
        {
            float s, t;
            int32_t idx;
            memcpy(&s, cmd++, 4);
            memcpy(&t, cmd++, 4);
            idx = *cmd++;
            glTexCoord2f(s, t);
            glVertex3fv(pos + idx * 3);
        }
        glEnd();
    }
}

int
main(int argc, char **argv)
{
    const char *skin_path = NULL, *mcmd_path = NULL;
    const char *shot_path = NULL;
    int max_frames = -1;
    int at_frame = -1;
    float fixed_angle = -1.0f;
    int i, rendered = 0;
    SDL_Window *win;
    SDL_GLContext ctx;
    GLuint tex = 0;
    float *posA, *posB, *pos, *posC;
    double selfcheck_max = 0.0;
    int selfcheck_n = 0;
    uint32_t last_tc = 0;
    uint32_t t0;
    int pw, ph;
    uint8_t *prgb;
    float extent = 60.0f;
    int quit = 0;

    for (i = 2; i < argc; i++)
    {
        if (!strcmp(argv[i], "--skin") && i + 1 < argc)
            skin_path = argv[++i];
        else if (!strcmp(argv[i], "--mcmd2") && i + 1 < argc)
            mcmd_path = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc)
            shot_path = argv[++i];
        else if (!strcmp(argv[i], "--at") && i + 1 < argc)
            at_frame = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--angle") && i + 1 < argc)
            fixed_angle = atof(argv[++i]);
    }
    if (argc < 2)
    {
        fprintf(stderr, "uso: %s model.md2 [--skin x.pcx] [--mcmd2 y.mcmd2] [--frames N]\n",
                argv[0]);
        return 2;
    }
    if (md2_load(argv[1], &md2) != 0)
    {
        fprintf(stderr, "no es un MD2 válido: %s\n", argv[1]);
        return 1;
    }
    md2_build_groups();
    if (mcmd_path)
    {
        if (mcmd_load(mcmd_path, &mcmd) != 0)
        {
            fprintf(stderr, "MCMD2: %s\n", mcmd.error);
            return 1;
        }
        use_mcmd = 1;
    }

    dec_verts = malloc(md2.num_xyz * 4);
    posA = malloc(md2.num_xyz * 3 * sizeof(float));
    posB = malloc(md2.num_xyz * 3 * sizeof(float));
    pos = malloc(md2.num_xyz * 3 * sizeof(float));
    posC = malloc(md2.num_xyz * 3 * sizeof(float));

    /* Auto-fit: mide la extensión real del modelo. */
    {
        uint32_t f, v;
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (f = 0; f < md2.num_frames; f += 7)
        {
            frame_pos(f, pos);
            for (v = 0; v < md2.num_xyz; v++)
            {
                int k;
                for (k = 0; k < 3; k++)
                {
                    if (pos[v * 3 + k] < mn[k])
                        mn[k] = pos[v * 3 + k];
                    if (pos[v * 3 + k] > mx[k])
                        mx[k] = pos[v * 3 + k];
                }
            }
        }
        extent = mx[2] - mn[2];
        if (extent < 1.0f)
            extent = 60.0f;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    win = SDL_CreateWindow("mcmd2lab view",
                           SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           800, 600, SDL_WINDOW_OPENGL);
    ctx = SDL_GL_CreateContext(win);

    if (max_frames > 0 || shot_path)
        printf("view: GL %s | %s\n", glGetString(GL_VERSION),
               glGetString(GL_RENDERER));

    glViewport(0, 0, 800, 600);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    {
        float znear = 1.0f, zfar = extent * 20.0f, top = znear * 0.36f;
        glFrustum(-top * 4 / 3, top * 4 / 3, -top, top, znear, zfar);
    }
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_2D);

    if (skin_path)
    {
        const char *ext = strrchr(skin_path, '.');
        int ok = -1;
        if (ext && (!strcasecmp(ext, ".pcx")))
            ok = pcx_load(skin_path, &pw, &ph, &prgb);
        else
        {
            /* PNG/JPG/TGA/vía stb_image, forzado a RGB. */
            prgb = stbi_load(skin_path, &pw, &ph, NULL, 3);
            ok = (prgb != NULL) ? 0 : -1;
        }
        if (ok != 0)
        {
            fprintf(stderr, "piel no cargada (¿PCX o PNG válido?): %s\n",
                    skin_path);
            if (ext && strcasecmp(ext, ".pcx") && strcasecmp(ext, ".png") &&
                strcasecmp(ext, ".jpg") && strcasecmp(ext, ".tga"))
                fprintf(stderr, "pista: los .dds/.pvr del mirror no valen; "
                        "usa los .pcx/.png de gamedata/assets\n");
        }
        else
        {
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, pw, ph, 0, GL_RGB,
                         GL_UNSIGNED_BYTE, prgb);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if (!ext || strcasecmp(ext, ".pcx"))
                stbi_image_free(prgb);
            else
                free(prgb);
            {
                GLenum e = glGetError();
                if (e != GL_NO_ERROR)
                    fprintf(stderr, "piel: error GL tras upload: 0x%x\n", e);
            }
        }
    }

    t0 = SDL_GetTicks();
    if (at_frame >= 0)
    {
        /* Frame fijo determinista (para comparar md2 vs mcmd2). */
        step_hold = at_frame;
        paused = 1;
    }
    last_tc = t0;
    while (!quit)
    {
        SDL_Event ev;
        double now = (SDL_GetTicks() - t0) / 1000.0;
        {
            /* turntable acumulado (sin saltos al pausar/retomar) */
            uint32_t tc = SDL_GetTicks();
            float dt = (tc - last_tc) / 1000.0f;
            last_tc = tc;
            if (rot_auto && fixed_angle < 0.0f)
                yaw_off += dt * 20.0f;
        }
        double at = anim_t + (paused ? 0.0 : now);
        double fpos = at * 10.0; /* 10 Hz como el engine */
        int count = group_count();
        int first = group_first();
        int li = ((int)floor(fpos) % count + count) % count;
        double frac = fpos - floor(fpos);
        int fa, fb;
        uint32_t v;
        char title[256];

        if (step_hold >= 0)
        {
            fa = fb = first + step_hold % count;
            frac = 0.0;
        }
        else
        {
            fa = first + li;
            fb = first + (li + 1) % count;
        }

        while (SDL_PollEvent(&ev))
        {
            if (ev.type == SDL_QUIT)
                quit = 1;
            else if (ev.type == SDL_MOUSEMOTION &&
                     (ev.motion.state & SDL_BUTTON_LMASK))
            {
                /* órbita manual; al tocarla se apaga el turntable */
                rot_auto = 0;
                yaw_off += ev.motion.xrel * 0.5f;
                pitch += ev.motion.yrel * 0.5f;
                if (pitch > 80.0f)
                    pitch = 80.0f;
                if (pitch < -80.0f)
                    pitch = -80.0f;
            }
            else if (ev.type == SDL_MOUSEWHEEL)
            {
                if (ev.wheel.y > 0)
                    zoom *= 0.9f;
                else if (ev.wheel.y < 0)
                    zoom *= 1.1f;
            }
            else if (ev.type == SDL_KEYDOWN)
            {
                switch (ev.key.keysym.sym)
                {
                case SDLK_q:
                    quit = 1;
                    break;
                case SDLK_SPACE:
                    if (!paused)
                    {
                        anim_t += now;
                        t0 = SDL_GetTicks();
                    }
                    else
                    {
                        t0 = SDL_GetTicks();
                    }
                    paused = !paused;
                    break;
                case SDLK_n:
                    group = (group + 1) % active_ngroups();
                    step_hold = -1;
                    break;
                case SDLK_p:
                    group = (group - 1 + active_ngroups()) % active_ngroups();
                    step_hold = -1;
                    break;
                case SDLK_t:
                    if (mcmd_path)
                    {
                        use_mcmd = !use_mcmd;
                        if (group >= active_ngroups())
                            group = 0;
                    }
                    break;
                case SDLK_w:
                    wire = !wire;
                    break;
                case SDLK_f:
                    fullbright = !fullbright;
                    break;
                case SDLK_LEFTBRACKET:
                case SDLK_COMMA:
                    step_hold = (step_hold < 0 ? li : step_hold) - 1;
                    if (step_hold < 0)
                        step_hold += count;
                    break;
                case SDLK_RIGHTBRACKET:
                case SDLK_PERIOD:
                    step_hold = (step_hold < 0 ? li : step_hold) + 1;
                    if (step_hold >= count)
                        step_hold -= count;
                    break;
                case SDLK_r:
                    rot_auto = !rot_auto;
                    break;
                case SDLK_PLUS:
                case SDLK_KP_PLUS:
                    zoom *= 0.9f;
                    break;
                case SDLK_MINUS:
                case SDLK_KP_MINUS:
                    zoom *= 1.1f;
                    break;
                }
            }
        }

        frame_pos(fa, posA);
        frame_pos(fb, posB);
        for (v = 0; v < md2.num_xyz * 3; v++)
            pos[v] = posA[v] + (float)frac * (posB[v] - posA[v]);

        /* Selfcheck: misma pose por la otra fuente, compara vértices. */
        if (mcmd_path)
        {
            int saved = use_mcmd;
            float *qA = posC, *qB;
            uint32_t k;
            qB = malloc(md2.num_xyz * 3 * sizeof(float));
            use_mcmd = !saved;
            frame_pos(fa, qA);
            frame_pos(fb, qB);
            use_mcmd = saved;
            for (k = 0; k < md2.num_xyz * 3; k++)
            {
                float c = qA[k] + (float)frac * (qB[k] - qA[k]);
                double dd = fabs(pos[k] - c);
                if (dd > selfcheck_max)
                    selfcheck_max = dd;
            }
            free(qB);
            selfcheck_n++;
        }

        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glLoadIdentity();
        glTranslatef(0, 0, (float)(-extent * 2.4 * zoom));
        glRotatef(-90.0f, 1, 0, 0);            /* z-up -> y-up */
        if (fixed_angle >= 0.0f)
            glRotatef(fixed_angle, 0, 0, 1);  /* ángulo fijo (comparativas) */
        else
            glRotatef(yaw_off, 0, 0, 1);      /* turntable u órbita manual */
        glRotatef(pitch, 1, 0, 0);            /* elevación */
        if (wire)
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        else
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        if (!fullbright || tex == 0)
            glDisable(GL_TEXTURE_2D);
        else
        {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, tex);
        }
        if (tex == 0)
            glColor3f(0.8f, 0.8f, 0.8f);
        else
            glColor3f(1, 1, 1);
        render_frame(pos);

        snprintf(title, sizeof(title),
                 "[%s] grupo %s frame %d/%d %s %s",
                 use_mcmd ? "mcmd2" : "md2", group_name(),
                 fa - first, count,
                 paused ? "PAUSA" : "", wire ? "WIRE" : "");
        SDL_SetWindowTitle(win, title);
        SDL_GL_SwapWindow(win);
        rendered++;
        if (shot_path && rendered == 30)
        {
            /* Captura PPM (800x600 RGB, flip vertical). */
            uint8_t *px = malloc(800 * 600 * 3);
            FILE *sf;
            int y;
            glReadPixels(0, 0, 800, 600, GL_RGB, GL_UNSIGNED_BYTE, px);
            sf = fopen(shot_path, "wb");
            fprintf(sf, "P6\n800 600\n255\n");
            for (y = 599; y >= 0; y--)
                fwrite(px + y * 800 * 3, 1, 800 * 3, sf);
            fclose(sf);
            free(px);
            printf("view: captura en %s\n", shot_path);
            break;
        }
        if (max_frames > 0 && rendered >= max_frames)
            break;
        SDL_Delay(16);
    }

    printf("view: %d frames renderizados (%s)\n", rendered,
           use_mcmd ? "mcmd2" : "md2");
    if (max_frames > 0 || shot_path)
        printf("view: grupo %s [%d..%d]\n", group_name(), group_first(),
               group_first() + group_count() - 1);
    if (selfcheck_n)
        printf("view: selfcheck md2-vs-mcmd2: maxdiff=%g en %d frames\n",
               selfcheck_max, selfcheck_n);
    SDL_GL_DeleteContext(ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
