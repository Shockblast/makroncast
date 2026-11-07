/*
 * Makroncast - ref.h
 * 
 * 
 * Based on Yamagi Quake II ref.h with native Dreamcast extensions.
 */

#ifndef CL_REF_H
#define CL_REF_H

#include "../../common/header/common.h"
#include "vid.h"

#define	MAX_DLIGHTS		32
#define	MAX_ENTITIES	128
#define	MAX_PARTICLES	2048	/* StaticPool, 60KB cparticle_t + 20KB particle_t */
#define	MAX_LIGHTSTYLES	256

#define POWERSUIT_SCALE		4.0F

#define SHELL_RED_COLOR		0xF2
#define SHELL_GREEN_COLOR	0xD0
#define SHELL_BLUE_COLOR	0xF3

#define SHELL_RG_COLOR		0xDC
#define SHELL_RB_COLOR		0x68
#define SHELL_BG_COLOR		0x78

#define SHELL_DOUBLE_COLOR		0xDF
#define	SHELL_HALF_DAM_COLOR	0x90
#define SHELL_CYAN_COLOR		0x72

#define SHELL_WHITE_COLOR	0xD7

#define ENTITY_FLAGS	68

typedef struct entity_s {
	struct model_s		*model; /* opaque type outside refresh */
	float				angles[3];

	/* most recent data */
	float				origin[3]; /* also used as RF_BEAM's "from" */
	int					frame; /* also used as RF_BEAM's diameter */

	/* previous data for lerping */
	float				oldorigin[3]; /* also used as RF_BEAM's "to" */
	int					oldframe;

	/* misc */
	float	backlerp; /* 0.0 = current, 1.0 = old */
	int		skinnum; /* also used as RF_BEAM's palette index */
	float	scale; /* 0.0 = no scaling (identity) */

	int		lightstyle; /* for flashing entities */
	float	alpha; /* ignore if RF_TRANSLUCENT isn't set */

	struct image_s	*skin; /* NULL for inline skin */
	int		flags;
} entity_t;

typedef struct {
	vec3_t	origin;
	vec3_t	color;
	float	intensity;
	int		additive; /* Q3: 1 = ONE,ONE pool, 0 = DST_COLOR,ONE pool */
} dlight_t;

typedef struct {
	vec3_t	origin;
	int		color;
	float	alpha;
} particle_t;

typedef struct {
	float		rgb[3]; /* 0.0 - 2.0 */
	float		white; /* r+g+b */
} lightstyle_t;

typedef struct {
	int			x, y, width, height; /* in virtual screen coordinates */
	float		fov_x, fov_y;
	float		vieworg[3];
	float		viewangles[3];
	float		blend[4]; /* rgba 0-1 full screen blend */
	float		time; /* time is used to auto animate */
	int			rdflags; /* RDF_UNDERWATER, etc */

	byte		*areabits; /* if not NULL, only areas with set bits will be drawn */

	lightstyle_t	*lightstyles; /* [MAX_LIGHTSTYLES] */

	int			num_entities;
	entity_t	*entities;

	int			num_dlights; // <= 32 (MAX_DLIGHTS)
	dlight_t	*dlights;

	int			num_particles;
	particle_t	*particles;
} refdef_t;

// Renderer restart type.
typedef enum {
	RESTART_UNDEF,
	RESTART_NO,
	RESTART_FULL,
	RESTART_PARTIAL
} ref_restart_t;

#define	API_VERSION		8

/*
 * Renderer Interface - Direct Function Declarations
 *
 * These replace the old refexport_t vtable. Only one renderer (GL1 or Software)
 * is linked at a time, so there are no symbol conflicts.
 */

/* Lifecycle */
qboolean R_Init(void);
void     R_Shutdown(void);
int      R_PrepareForWindow(void);
int      R_InitContext(void *sdl_window);
void     R_ShutdownContext(void);
qboolean R_IsVSyncActive(void);

/* Registration */
void     R_BeginRegistration(const char *map);
struct model_s *R_RegisterModel(const char *name);
struct image_s *R_RegisterSkin(const char *name);
void     R_SetSky(const char *name, float rotate, vec3_t axis);
void     R_EndRegistration(void);

/* Rendering */
void     R_RenderFrame(refdef_t *fd);

/* 2D Drawing */
struct image_s *R_DrawFindPic(const char *name);
void     R_DrawGetPicSize(int *w, int *h, const char *name);
void     R_DrawPicScaled(int x, int y, const char *pic, float factor);
void     R_DrawPicScaledCol(int x, int y, const char *pic, float factor, const float color[3]);
void     R_DrawStretchPic(int x, int y, int w, int h, const char *name);
void     R_DrawCharScaled(int x, int y, int num, float scale);
void     R_DrawStringRow(int x, int y, const char *s, int n, float scale, int adv, int xor);
void     R_DrawTileClear(int x, int y, int w, int h, const char *name);
void     R_DrawFill(int x, int y, int w, int h, int c);
void     R_DrawFadeScreen(void);
void     R_DrawDitherScreen(void);
void     R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits);

/* Frame Management */
void     R_SetPalette(const unsigned char *palette);
void     R_BeginFrame(float camera_separation);
qboolean R_EndWorldRenderpass(void);
void     R_EndFrame(void);
void     R_ScreenShot(void);

void     R_DrawFreeCinematicBuffer(void);

/* Drawable Size */
void     R_GetDrawableSize(int *width, int *height);

/*
 * Engine-facing Draw API (wrappers defined in vid.c)
 */
struct image_s *Draw_FindPic(const char *name);
void Draw_GetPicSize(int *w, int *h, const char *name);
void Draw_PicScaled(int x, int y, const char *pic, float factor);
void Draw_PicScaledCol(int x, int y, const char *pic, float factor, const float color[3]);
void Draw_StretchPic(int x, int y, int w, int h, const char *name);
void Draw_CharScaled(int x, int y, int num, float scale);
void Draw_StringRow(int x, int y, const char *s, int n, float scale, int adv, int xor);
void Draw_TileClear(int x, int y, int w, int h, const char *name);
void Draw_Fill(int x, int y, int w, int h, int c);
void Draw_FadeScreen(void);
void Draw_DitherScreen(void);
void Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits);
void Draw_NumScaled(int x, int y, int value, int width, float scale);

#endif
