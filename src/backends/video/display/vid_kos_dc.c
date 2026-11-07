/*
 * Makroncast - vid_kos_dc.c
 *
 * Dreamcast video driver for GLdc without SDL (WITH_SDL2=no, F4).
 * Replaces vid_sdl_dc.c: no window, no SDL GL context. The display
 * mode is set directly (vid_set_mode) and GLdc is initialized with
 * the exact parameters SDL2-DC used (see DREAMCAST_GL_Initialize in
 * SDL_dreamcastopengl.c): autosort off, FSAA off, shared palette
 * RGBA4, texture twiddle off.
 *
 * Lifecycle mirrors the SDL path: R_InitContext() (=> GFX_Init) runs
 * here after GLdc init; per-frame swap stays in GFX_EndFrame() =>
 * glKosSwapBuffers(); shutdown here owns the single glKosShutdown().
 */

#include "header/hal_video.h"
#include "../ref.h"
#include <dc/video.h>
#include <GL/gl.h>
#include <GL/glkos.h>

int8_t vid_check_cable(void)
{
	/* Same as vid_sdl_dc.c: force CT_VGA (progressive 640x480 @ 60Hz)
	 * for host emulator stability instead of trusting the cable. */
	return 0;
}

static float vid_refreshRate = -1.0f;
static qboolean kos_gldc_inited = false;

qboolean Display_InitGraphics(vid_config_t *config)
{
	GLdcConfig glconfig;
	int render_flags;

	Com_Printf("Video-Backend: KOS direct GLdc init (%ix%i)\n",
		config->width, config->height);

	/* Tell the renderer to prepare (e.g. set OpenGL attributes) */
	render_flags = R_PrepareForWindow();
	(void)render_flags;

	vid_set_mode(DM_640x480, PM_RGB565);

	glKosInitConfig(&glconfig);
	glconfig.autosort_enabled = GL_FALSE;
	glconfig.fsaa_enabled = GL_FALSE;
	glconfig.internal_palette_format = GL_RGBA4;
	glconfig.texture_twiddle = GL_FALSE;
	glKosInitEx(&glconfig);
	kos_gldc_inited = true;

	/* Initialize rendering context via renderer */
	if (!R_InitContext(NULL))
	{
		Com_Printf("Video-Backend: Renderer InitContext failed.\n");
		return false;
	}

	return true;
}

void Display_ShutdownGraphics(void)
{
	R_ShutdownContext();

	if (kos_gldc_inited)
	{
		glKosShutdown();
		kos_gldc_inited = false;
	}

	vid_refreshRate = -1.0f;
}

float Display_GetRefreshRate(void)
{
	extern cvar_t *vid_displayrefreshrate;
	if (vid_displayrefreshrate && (vid_displayrefreshrate->value > -1 || vid_displayrefreshrate->modified))
	{
		vid_refreshRate = vid_displayrefreshrate->value;
		vid_displayrefreshrate->modified = false;
	}
	else if (vid_refreshRate == -1)
	{
		vid_refreshRate = 60.0f;
	}

	return vid_refreshRate;
}

qboolean Display_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

void Display_GrabInput(qboolean grab) { (void)grab; }

void Display_SetVSync(qboolean enabled)
{
	/* KOS GLdc directo: vblank es HW (vid_set_mode 60Hz), sin intervalo
	 * configurable. No-op por el mismo motivo que en vid_sdl_dc.c. */
	(void)enabled;
}
