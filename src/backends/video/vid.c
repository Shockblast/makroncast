/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * API between the client and renderers.
 *
 * =======================================================================
 */

/*
 * Makroncast - vid.c
 * 
 * 
 * Video API layer between the engine and the renderer.
 */

#include "../../client/header/client.h"
#include "vid.h"
#include "ref.h"
#include <errno.h>

viddef_t viddef;
cvar_t *vid_renderer;
cvar_t *vid_fullscreen;
cvar_t *vid_displayrefreshrate;
void VID_CheckChanges(void);
void VID_RequestRestart(ref_restart_t rs);
void VID_WriteScreenshot(int width, int height, int comp, const void* data);

qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight);

/*
==============================================================================

DRAW WRAPPERS

These functions provide the engine-facing Draw_* API, forwarding to the
renderer's R_Draw* implementations.
==============================================================================
*/

void Draw_GetPicSize(int *w, int *h, const char *name)
{
	R_DrawGetPicSize(w, h, name);
}

void Draw_PicScaled(int x, int y, const char *pic, float factor)
{
	R_DrawPicScaled(x, y, pic, factor);
}

void Draw_PicScaledCol(int x, int y, const char *pic, float factor, const float color[3])
{
	R_DrawPicScaledCol(x, y, pic, factor, color);
}

void Draw_StretchPic(int x, int y, int w, int h, const char *name)
{
	R_DrawStretchPic(x, y, w, h, name);
}

void Draw_CharScaled(int x, int y, int num, float scale)
{
	R_DrawCharScaled(x, y, num, scale);
}

/* Row-batched text: one TA state setup for the whole run (PVR), plain
 * per-char loop on GL (no perf need there, same pixels). adv = pixel
 * advance per char (callers pass exactly what their old loop added:
 * (int)(8*scale), (int)(char_w*scale)); xor transforms the glyph index
 * (0 normal, 0x80 alt). Skips spaces and fully-offscreen rows, like the
 * per-char path. */
void Draw_StringRow(int x, int y, const char *s, int n, float scale, int adv, int xor)
{
	R_DrawStringRow(x, y, s, n, scale, adv, xor);
}

void Draw_TileClear(int x, int y, int w, int h, const char *name)
{
	R_DrawTileClear(x, y, w, h, name);
}

void Draw_Fill(int x, int y, int w, int h, int c)
{
	R_DrawFill(x, y, w, h, c);
}

void Draw_FadeScreen(void)
{
	R_DrawFadeScreen();
}

void Draw_DitherScreen(void)
{
	R_DrawDitherScreen();
}

void Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
	R_DrawStretchRaw(x, y, w, h, cols, rows, data, bits);
}

struct image_s *Draw_FindPic(const char *name) { return R_DrawFindPic(name); }

/* Makroncast Native Extensions Implementation */

void Draw_NumScaled(int x, int y, int value, int width, float scale)
{
	char str[16];
	char format[16];
	snprintf(format, sizeof(format), "%%%di", width);
	snprintf(str, sizeof(str), format, value);
	DrawStringScaled(x, y, str, scale);
}

/*
==============================================================================

VID MANAGEMENT

==============================================================================
*/

qboolean
VID_GetModeInfo(int *width, int *height, int mode)
{
	cvar_t *r_customwidth = Cvar_Get("r_customwidth", "1024", CVAR_ARCHIVE);
	cvar_t *r_customheight = Cvar_Get("r_customheight", "768", CVAR_ARCHIVE);

	if (mode == -1 || mode == 3) // Custom resolution
	{
		*width = r_customwidth ? (int)r_customwidth->value : 640;
		*height = r_customheight ? (int)r_customheight->value : 480;
		return true;
	}

	if (mode == 1) // 480p (640x480)
	{
		*width = 640;
		*height = 480;
	}
	else // 240p (320x240 - Default / mode 0)
	{
		*width = 320;
		*height = 240;
	}

	return true;
}

void
VID_LoadRenderer(const char *name)
{
	Com_Printf("VID_LoadRenderer: Static linking to %s\n", name);

	if (!R_Init())
	{
		Com_Error(ERR_FATAL, "Renderer initialization failed.");
	}

	/* Persistent low-hunk model pools (top 5 monsters + first-person
	 * weapons) must load before the first map allocates in the hunk. */
	extern void Mod_InitPools(void);
	Mod_InitPools();
}

static ref_restart_t vid_restart_state = RESTART_UNDEF;

extern void Key_MarkAllUp(void);
extern void IN_Update(void);
extern void GLimp_GrabInput(qboolean grab);

void 
VID_CheckChanges(void)
{
	if (vid_restart_state == RESTART_FULL)
	{
		vid_restart_state = RESTART_NO;
		Com_Printf("VID: Restarting renderer (Safe)...\n");
		
		Music_Suspend();
		VID_Shutdown();
		VID_Init();
		Music_Resume();

		// Reset cinematic palette state after renderer restart
		cl.cinematicpalette_active = false;

		// Notify client that a re-prep is required for the new renderer instance
		cl.refresh_prepped = false;
		cl.force_refdef = true;

		/* vid_restart: Preserve hunk and mod_known[].
		   The map did not change - collision data and BSP model data
		   in the hunk are still valid. Only the GL context was destroyed
		   and recreated. CL_PrepRefresh will find all models cached in
		   mod_known[] (in globals_island, which survives the restart)
		   and re-register their textures without reloading from disk.
		   Clearing the hunk here would create corruption windows where
		   CM_HeadnodeForBox writes into reused memory during reload. */
		Mem_Zero(cl.model_clip, sizeof(cl.model_clip));

		// Reset input states, pump SDL events and re-grab input focus
		Key_MarkAllUp();
		IN_Update();
		GLimp_GrabInput(true);
	}
}

void 
VID_WriteScreenshot(int width, int height, int comp, const void* data)
{
	/* Minimal TGA writer for the screenshot command.
	 * Names: <gamedir>/scrnshot/shotNNNN.tga */
	char path[MAX_OSPATH];
	char dir[MAX_OSPATH];
	FILE *f;
	int i, n;
	const byte *src = (const byte *)data;
	byte header[18];
	byte px[3];

	if (comp != 3)
	{
		Com_Printf("VID_WriteScreenshot: unsupported bpp (%d)\n", comp * 8);
		return;
	}

	Com_sprintf(dir, sizeof(dir), "%s/scrnshot", FS_Gamedir());
	FS_CreatePath(va("%s/", dir));

	n = -1;

	for (i = 0; i <= 9999; i++)
	{
		Com_sprintf(path, sizeof(path), "%s/shot%04d.tga", dir, i);
		f = IO_FOpen(path, "rb");

		if (!f)
		{
			n = i;
			break;
		}

		IO_FClose(f);
	}

	if (n < 0)
	{
		Com_Printf("VID_WriteScreenshot: scrnshot full\n");
		return;
	}

	f = IO_FOpen(path, "wb");

	if (!f)
	{
		Com_Printf("VID_WriteScreenshot: cannot write %s\n", path);
		return;
	}

	memset(header, 0, sizeof(header));
	header[2] = 2; /* uncompressed RGB */
	header[12] = width & 0xFF;
	header[13] = (width >> 8) & 0xFF;
	header[14] = height & 0xFF;
	header[15] = (height >> 8) & 0xFF;
	header[16] = 24;
	header[17] = 0x20; /* top-left origin (no vertical flip needed) */
	IO_FWrite(header, 1, sizeof(header), f);

	for (i = 0; i < height; i++)
	{
		/* R_GetScreenPixels delivers top-down RGB; TGA with top-left
		 * origin stores rows in the same order. BGR swap per pixel. */
		const byte *row = src + (size_t)i * width * 3;
		int x;

		for (x = 0; x < width; x++)
		{
			px[0] = row[x * 3 + 2];
			px[1] = row[x * 3 + 1];
			px[2] = row[x * 3];
			IO_FWrite(px, 1, sizeof(px), f);
		}
	}

	IO_FClose(f);
	Com_Printf("Wrote %s\n", path);
}

void 
VID_RequestRestart(ref_restart_t rs)
{
	vid_restart_state = rs;
}

void 
VID_Restart_f(void)
{
	vid_restart_state = RESTART_FULL;
}

void 
VID_Init(void)
{
	const char *default_renderer;

#ifdef RENDERER_PVR
	default_renderer = "pvr";
#else
	default_renderer = "gl";
#endif

	vid_renderer = Cvar_Get("vid_renderer", default_renderer, CVAR_ARCHIVE);
	/* Static link: exactly one renderer per binary. Pin the cvar so a
	 * stale archived value (e.g. "gl" saved by the GLdc binary) can't
	 * mislabel -- or misgate -- the linked renderer. */
	if (strcmp(vid_renderer->string, default_renderer) != 0)
		Cvar_Set("vid_renderer", default_renderer);
	vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_displayrefreshrate = Cvar_Get("vid_displayrefreshrate", "-1", CVAR_ARCHIVE);

	Cmd_AddCommand("vid_restart", VID_Restart_f);

	// Makroncast: Initialize logical resolution to a safe default
	viddef.width = 640;
	viddef.height = 480;

	if (!GLimp_Init())
	{
		Com_Error(ERR_FATAL, "Couldn't initialize the graphics subsystem!\n");
	}

	VID_LoadRenderer(vid_renderer->string);
}

void 
VID_Shutdown(void)
{
	R_Shutdown();

	/* Explicit ordered teardown first (drain + disarm vsync + unbind +
	 * delete context + destroy window). Relying on SDL_QuitSubSystem
	 * below destroys the window implicitly while the still-current GL
	 * context leaks, which wedges NVIDIA's vsync wait on the next
	 * window (drmSyncobjTimelineWait+ETIME, ~5s/frame). */
	GLimp_ShutdownGraphics();
	GLimp_Shutdown();
}
