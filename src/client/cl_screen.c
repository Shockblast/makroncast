/*
 * Makroncast - cl_screen.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * This file acts as a wrapper for Yamagi's cl_screen.c.
 * It reuses the entire original codebase (Init, Console, Loading, etc.)
 * but overrides specific functions with optimized Dreamcast implementations.
 */

#include "header/client.h"
#include "menu/header/local.h"

// Renaming original functions to avoid conflicts before including the source
#define SCR_UpdateScreen         Yamagi_SCR_UpdateScreen
#define SCR_DrawSpeed            Yamagi_SCR_DrawSpeed
#define SCR_Framecounter         Yamagi_SCR_Framecounter
#define SCR_ExecuteLayoutString  Yamagi_SCR_ExecuteLayoutString
#define SCR_BeginLoadingPlaque   Yamagi_SCR_BeginLoadingPlaque
#define SCR_EndLoadingPlaque     Yamagi_SCR_EndLoadingPlaque
#define SCR_DrawLayout           Yamagi_SCR_DrawLayout
#define SCR_DrawCrosshair        Yamagi_SCR_DrawCrosshair

// Forward declarations for the renamed Yamagi functions
void Yamagi_SCR_UpdateScreen(void);
static void Yamagi_SCR_DrawSpeed(void);
static void Yamagi_SCR_Framecounter(void);
static void Yamagi_SCR_ExecuteLayoutString(char *s);
void Yamagi_SCR_BeginLoadingPlaque(void);
void Yamagi_SCR_EndLoadingPlaque(void);
static void Yamagi_SCR_DrawLayout(void);
static void Yamagi_SCR_DrawCrosshair(void);

// including the original source below.

// Include the entire original Yamagi cl_screen.c
#include "../../yquake2/src/client/cl_screen.c"

// Restore names
#undef SCR_UpdateScreen
#undef SCR_DrawSpeed
#undef SCR_Framecounter
#undef SCR_ExecuteLayoutString
#undef SCR_BeginLoadingPlaque
#undef SCR_EndLoadingPlaque
#undef SCR_DrawLayout
#undef SCR_DrawCrosshair

/*
 * No-op override: suppresses the upstream call from V_RenderView, which
 * happens while the 3D perspective matrix is active (crosshair would be
 * projected into world space). The real draw happens in SCR_UpdateScreen
 * after R_EndWorldRenderpass() restores 2D ortho mode.
 */
void
SCR_DrawCrosshair(void)
{
}

// =======================================================================
// Makroncast Optimized Implementations
// =======================================================================

extern void SCR_DrawMemOverlay(void);
extern void SCR_DrawProfilingOverlay(void);

extern cvar_t *cl_metrics_mem;
extern cvar_t *cl_metrics_profiling;

void SCR_DrawLayout(void);

static void
SCR_DrawSpeed(void)
{
	if (cl_showspeed->value < 1)  //Disabled, do nothing
		return;

	char spd_str[32];
	float speed, speedxy;
	float scale = SCR_GetConsoleScale();
	int str_len, xPos, yPos = 0;

	GetPlayerSpeed(&speed, &speedxy);
	snprintf(spd_str, sizeof(spd_str), "%6.2f (%6.2f) QU/s", speed, speedxy);
	str_len = scale * (strlen(spd_str) * CHAR_SIZE + 2);

	if (cl_showspeed->value == 1) //Draw speed and xy speed at top right
	{
		int num_fps_lines = 0;
		xPos = viddef.width - str_len;

		if (cl_showfps->value == 1)
			num_fps_lines = 1;
		else if (cl_showfps->value == 2)
			num_fps_lines = 3;
		else if (cl_showfps->value >= 3)
			num_fps_lines = 6;

		yPos = scale * (num_fps_lines * 10);

		DrawStringScaled(xPos, yPos, spd_str, scale);
		SCR_AddDirtyPoint(xPos, yPos);
		SCR_AddDirtyPoint(viddef.width, yPos + scale * 10);
	}

	else if (cl_showspeed->value > 1) //Draw only xy speed under the crosshair
	{
		if (scale != 1)  // Check if low resolution
		{
			scale -= 1;
		}

		snprintf(spd_str, sizeof(spd_str), "%6.2f", speedxy);
		str_len = scale * (strlen(spd_str) * CHAR_SIZE + 2);
		yPos = scr_vrect.y + (scr_vrect.height / 2) + (scale * 10);
		xPos = scr_vrect.x + (scr_vrect.width / 2) - (str_len / 2);
		
		DrawStringScaled(xPos, yPos, spd_str, scale);
		SCR_AddDirtyPoint(xPos, yPos);
		SCR_AddDirtyPoint(xPos + str_len, yPos);
	}
}

static void
SCR_Framecounter(void)
{
	long long newtime;
	static int frame;
	static int frametimes[60] = {0};
	static long long oldtime;
	static char fps_strings[6][64];
	static int num_lines = 0;
	static float last_fps_value = -1;

	/* skip statistics without show fps */
	if (cl_showfps->value < 1)
	{
		return;
	}

	newtime = Sys_Microseconds();
	if (oldtime > 0)
	{
		frametimes[frame] = (int)(newtime - oldtime);
	}
	oldtime = newtime;
	frame = (frame + 1) % 60;

	float scale = SCR_GetConsoleScale();
	int line_height = scale * 10;

	// Update strings every 30 frames or when cl_showfps changes
	if (frame % 30 == 0 || cl_showfps->value != last_fps_value)
	{
		last_fps_value = cl_showfps->value;

		int avg = 0;
		int num = 0;
		int min = 1000000;
		int max = 0;

		for (int i = 0; i < 60; i++)
		{
			if (frametimes[i] > 0)
			{
				avg += frametimes[i];
				if (frametimes[i] < min)
					min = frametimes[i];
				if (frametimes[i] > max)
					max = frametimes[i];
				num++;
			}
		}

		if (num > 0)
		{
			float avg_ms = (float)avg / num;
			float avg_fps = (1000000.0f) / avg_ms;
			float min_fps = (1000000.0f) / max;
			float max_fps = (1000000.0f) / min;

			if (cl_showfps->value == 1)
			{
				snprintf(fps_strings[0], sizeof(fps_strings[0]), "%3.2ffps", avg_fps);
				num_lines = 1;
			}
			else if (cl_showfps->value == 2)
			{
				snprintf(fps_strings[0], sizeof(fps_strings[0]), "Avg: %7.2ffps", avg_fps);
				snprintf(fps_strings[1], sizeof(fps_strings[1]), "Min: %7.2ffps", min_fps);
				snprintf(fps_strings[2], sizeof(fps_strings[2]), "Max: %7.2ffps", max_fps);
				num_lines = 3;
			}
			else
			{
				snprintf(fps_strings[0], sizeof(fps_strings[0]), "Avg: %7.2ffps", avg_fps);
				snprintf(fps_strings[1], sizeof(fps_strings[1]), "Min: %7.2ffps", min_fps);
				snprintf(fps_strings[2], sizeof(fps_strings[2]), "Max: %7.2ffps", max_fps);
				snprintf(fps_strings[3], sizeof(fps_strings[3]), "Avg: %7.2fms ", avg_ms * 0.001f);
				snprintf(fps_strings[4], sizeof(fps_strings[4]), "Min: %7.2fms ", min * 0.001f);
				snprintf(fps_strings[5], sizeof(fps_strings[5]), "Max: %7.2fms ", max * 0.001f);
				num_lines = 6;
			}
		}
	}

	// Draw lines
	for (int i = 0; i < num_lines; i++)
	{
		int y = i * line_height;
		int x = viddef.width - scale * (strlen(fps_strings[i]) * CHAR_SIZE);
		DrawStringScaled(x, y, fps_strings[i], scale);
		SCR_AddDirtyPoint(x, y);
		SCR_AddDirtyPoint(viddef.width, y + line_height);
	}
}

void
SCR_UpdateScreen(void)
{
	// Makroncast: Unified video globals. HUD now uses viddef directly.
	// SCR_UpdateScreen previously performed an incorrect sync here that caused 0x0 coordinates.

	static qboolean in_update = false;
	int numframes;
	int i;
	float separation[2] = {0, 0};
	float scale = SCR_GetMenuScale();

	if (in_update)
	{
		return;
	}

	in_update = true;

	/* if the screen is disabled (loading plaque is
	   up, or vid mode changing) do nothing at all */
	if (cls.disable_screen)
	{
		if (Sys_Milliseconds() - cls.disable_screen > 120000)
		{
			cls.disable_screen = 0;
			Com_Printf("Loading plaque timed out.\n");
		}

		in_update = false;
		return;
	}

	if (!scr_initialized || !con.initialized)
	{
		in_update = false;
		return; /* not initialized yet */
	}

	Metrics_Begin("SCR_UpdateScreen");

	if ( gl1_stereo->value )
	{
		numframes = 2;
		separation[0] = -gl1_stereo_separation->value / 2;
		separation[1] = +gl1_stereo_separation->value / 2;
	}
	else
	{
		separation[0] = 0;
		separation[1] = 0;
		numframes = 1;
	}

	for (i = 0; i < numframes; i++)
	{
		// Sys_DebugPrintf("SCR: Calling R_BeginFrame (state=%d, key_dest=%d, cin_time=%d)\n", 
		// 	cls.state, cls.key_dest, cl.cinematictime);
		R_BeginFrame(separation[i]);

		if (scr_draw_loading == 2)
		{
			// Sys_DebugPrintf("SCR: Path -> Loading (2)\n");
			/* loading plaque over black screen */
			int w, h;

			R_EndWorldRenderpass();
			if(i == 0){
				R_SetPalette(NULL);
			}

			if(i == numframes - 1){
				scr_draw_loading = false;
			}

			Draw_GetPicSize(&w, &h, "loading");
			Draw_PicScaled((viddef.width - w * scale) / 2, (viddef.height - h * scale) / 2, "loading", scale);
		}

		/* if a cinematic is supposed to be running,
		   handle menus and console specially */
		else if (cl.cinematictime > 0)
		{
			// Sys_DebugPrintf("SCR: Path -> Cinematic\n");
			if (cls.key_dest == key_menu)
			{
				if (cl.cinematicpalette_active)
				{
					R_SetPalette(NULL);
					cl.cinematicpalette_active = false;
				}

				R_EndWorldRenderpass();
				M_Draw();
			}
			else if (cls.key_dest == key_console)
			{
				if (cl.cinematicpalette_active)
				{
					R_SetPalette(NULL);
					cl.cinematicpalette_active = false;
				}

				R_EndWorldRenderpass();
				SCR_DrawConsole();
			}
			else
			{
				R_EndWorldRenderpass();
				SCR_DrawCinematic();
			}
		}
		else
		{
			// Sys_DebugPrintf("SCR: Path -> Game\n");
			/* make sure the game palette is active */
			if (cl.cinematicpalette_active)
			{
				R_SetPalette(NULL);
				cl.cinematicpalette_active = false;
			}

			SCR_CalcVrect();
			SCR_TileClear();

			// Makroncast: Background Capture & Freeze Logic
			cvar_t *maxclients = Cvar_Get("maxclients", "1", 0);
			qboolean is_multiplayer = (maxclients && maxclients->value > 1);
			qboolean menu_open = (UI_MenuDepth() > 0);
			qboolean freeze = (menu_open && !is_multiplayer && !cl.attractloop);
			// hud_visible: draw HUD only when NOT frozen (frozen frames use baked capture)
			qboolean hud_visible = !freeze || uis.needs_capture;

			if (freeze && !uis.needs_capture)
			{
				// Frozen SP: show the full captured frame (3D+HUD baked) + dither.
				// Only if a map is loaded; otherwise UI_DrawBackground draws black.
				R_EndWorldRenderpass();
				if (cls.state == ca_active)
					Draw_CapturedBackground(0.5f, true);
			}
			else
			{
				V_RenderView(separation[i]);

				// MAKRONCAST: Reset to 2D mode before drawing HUD elements
				R_EndWorldRenderpass();
			}

			// Draw HUD only when not frozen (frozen uses the baked capture)
			if (hud_visible)
			{
				// Draw crosshair in 2D mode. The upstream call in V_RenderView
				// is suppressed by our SCR_DrawCrosshair no-op override above.
				Yamagi_SCR_DrawCrosshair();

				SCR_DrawStats();
				SCR_DrawSpeed();

				if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 1)
				{
					SCR_DrawLayout();
				}

				if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 2)
				{
					CL_DrawInventory();
				}

				SCR_DrawNet();
				SCR_CheckDrawCenterString();

				if (scr_timegraph->value)
				{
					SCR_DebugGraph(cls.rframetime * 300, 0);
				}

				if (scr_debuggraph->value || scr_timegraph->value ||
					scr_netgraph->value)
				{
					SCR_DrawDebugGraph();
				}

				SCR_DrawPause();
				SCR_DrawConsole();

				// Capture AFTER the full HUD (including buffered text) is flushed.
				// This bakes 3D + HUD into the snapshot so dither covers everything.
				if (uis.needs_capture)
				{
#ifdef RENDERER_GL
					// Flush buffered GL quads (text/chars) to framebuffer before capture
					extern void R_ApplyGLBuffer(void);
					R_ApplyGLBuffer();
#endif
					CaptureBackground();
					uis.needs_capture = false;
				}
			}
			else
			{
				// Frozen: only draw the console (it's a full-screen overlay, not HUD)
				SCR_DrawConsole();
			}

#ifdef RENDERER_GL
			// Flush buffered HUD text/quads to framebuffer BEFORE M_Draw applies
			// the dither overlay. Without this, buffered chars flush in RI_EndFrame
			// AFTER the dither, making the HUD appear in front of it every frame.
			if (menu_open)
			{
				extern void R_ApplyGLBuffer(void);
				R_ApplyGLBuffer();
			}
#endif
			M_Draw();

			SCR_DrawLoading();
		}
	}

	if (cl_metrics_mem && cl_metrics_mem->value)
	{
		SCR_DrawMemOverlay();
	}

	if (cl_metrics_profiling && cl_metrics_profiling->value)
	{
		SCR_DrawProfilingOverlay();
	}

	SCR_Framecounter();
	Metrics_End();
	R_EndFrame();
	in_update = false;
	// Sys_DebugPrintf("SCR: SCR_UpdateScreen Finished.\n");
}

/*
=====================================================================
SCR_BeginLoadingPlaque

Dreamcast Optimized: Prevent cinematic state corruption.
=====================================================================
*/
void
SCR_BeginLoadingPlaque(void)
{
	S_StopAllSounds();
	cl.sound_prepped = false; /* don't play ambients */

	OGG_Stop();

	if (cls.disable_screen)
	{
		return;
	}

	if (developer->value)
	{
		if (cl.cinematictime > 0)
		{
			R_SetPalette(NULL);
		}

		return;
	}

	if (cls.state == ca_disconnected || cls.key_dest == key_console)
	{
		return;
	}

	if (cl.cinematictime > 0)
	{
		scr_draw_loading = 2; /* clear to black first */
	}
	else
	{
		scr_draw_loading = 1;
	}

	SCR_UpdateScreen();

	scr_draw_loading = false;

	/* 
	 * Dreamcast Race Condition Guard:
	 * Only stop the cinematic if we are NOT in the middle of starting 
	 * a new one (indicated by cl.cinematictime being a fresh timestamp).
	 */
	if (cl.cinematictime <= 1)
	{
		SCR_StopCinematic();
		cls.disable_screen = Sys_Milliseconds();
	}
	cls.disable_servercount = cl.servercount;
}

/*
=====================================================================
SCR_EndLoadingPlaque
=====================================================================
*/
void
SCR_EndLoadingPlaque(void)
{

	cls.disable_screen = 0;
	Con_ClearNotify();
	
	// PC/Makroncast Fix: Ensure menu is closed when map loading finishes
	extern void UI_ForceMenuOff(void);
	UI_ForceMenuOff();
}

float SCR_GetConsoleHeight(void) {
	return scr_con_current;
}

// =======================================================================
// Secure HUD Parser Override
// =======================================================================

extern void SCR_ExecuteLayoutString(char *s);

void
SCR_DrawLayout(void)
{
	if (!cl.frame.valid)
	{
		return;
	}

	if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 1)
	{
		SCR_ExecuteLayoutString(cl.layout);
	}
}

static qboolean SCR_IsValidPointer(const char *s)
{
	if (!s) return false;
#ifdef PLATFORM_DC
	// Dreamcast RAM range: 0x8c000000 - 0x8dffffff (32MB)
	// We allow up to 0x8e000000 for safety.
	if ((unsigned long)s < 0x8c000000 || (unsigned long)s > 0x8e000000) return false;
#endif
	return true;
}

void
SCR_ExecuteLayoutString(char *s)
{
	int x, y;
	float scale;
	const char *token;

	if (!s)
	{
		return;
	}

	scale = SCR_GetHUDScale();
	
	// DEBUG: Remove later
	//Com_Printf("HUD: viddef=%dx%d scale=%f\n", viddef.width, viddef.height, scale);

	if ((cls.state != ca_active) || !cl.refresh_prepped)
	{
		return;
	}

	if (!s || !s[0])
	{
		return;
	}

	x = 0;
	y = 0;

	while (s)
	{
		token = COM_Parse(&s);
		if (!token[0])
		{
			break;
		}

		if (!strcmp(token, "xl"))
		{
			token = COM_Parse(&s);
			x = scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "xr"))
		{
			token = COM_Parse(&s);
			x = viddef.width + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "xv"))
		{
			token = COM_Parse(&s);
			x = viddef.width / 2 - scale * 160 + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "yt"))
		{
			token = COM_Parse(&s);
			y = scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "yb"))
		{
			token = COM_Parse(&s);
			y = viddef.height + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "yv"))
		{
			token = COM_Parse(&s);
			y = viddef.height / 2 - scale * 120 + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		// DEBUG: Log pics
		if (!strcmp(token, "pic") || !strcmp(token, "num")) {
			// Com_Printf("HUD: Element %s at (%d, %d)\n", token, x, y);
		}

		if (!strcmp(token, "pic"))
		{
			int index, value;

			/* draw a pic from a stat number */
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				continue;
			}

			value = cl.frame.playerstate.stats[index];

			if (value >= MAX_IMAGES || value < 0)
			{
				continue;
			}

			// DC: SEGMENTATION GUARD
			const char *img_name = cl.configstrings[CS_IMAGES + value];
			if (SCR_IsValidPointer(img_name) && img_name[0] != '\0')
			{
				int w, h;
				Draw_GetPicSize(&w, &h, img_name);
				SCR_AddDirtyPoint(x, y);
				SCR_AddDirtyPoint(x + (w - 1) * scale, y + (h - 1) * scale);
				Draw_PicScaled(x, y, img_name, scale);
			}

			continue;
		}

		if (!strcmp(token, "num"))
		{
			int index, width, value;

			/* draw a number from a stat number */
			token = COM_Parse(&s);
			width = (int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				continue;
			}

			value = cl.frame.playerstate.stats[index];
			Draw_NumScaled(x, y, value, width, scale);
			continue;
		}

		if (!strcmp(token, "statnum"))
		{
			int index, width, value, stat;

			/* draw a number from a stat number */
			token = COM_Parse(&s);
			width = (int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			stat = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS) || (stat < 0) ||
				(stat >= MAX_STATS))
			{
				continue;
			}

			if (cl.frame.playerstate.stats[index])
			{
				value = cl.frame.playerstate.stats[stat];
				Draw_NumScaled(x, y, value, width, scale);
			}
			continue;
		}

		if (!strcmp(token, "ifstat"))
		{
			int index;

			/* draw next token only if stat is non-0 */
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				continue;
			}

			if (!cl.frame.playerstate.stats[index])
			{
				/* skip next token */
				COM_Parse(&s);
			}
			continue;
		}

		if (!strcmp(token, "string"))
		{
			/* draw a string from a stat string index */
			int index;
			const char *text;

			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				continue;
			}

			text = cl.configstrings[CS_STATUSBAR + index];
			if (SCR_IsValidPointer(text))
			{
				DrawStringScaled(x, y, text, scale);
			}
			continue;
		}

		if (!strcmp(token, "picn"))
		{
			/* draw a pic from a name */
			int w, h;
			token = COM_Parse(&s);
			Draw_GetPicSize(&w, &h, token);
			SCR_AddDirtyPoint(x, y);
			SCR_AddDirtyPoint(x + (w - 1) * scale, y + (h - 1) * scale);
			Draw_PicScaled(x, y, token, scale);
			continue;
		}

		if (!strcmp(token, "cstring"))
		{
			token = COM_Parse(&s);
			DrawHUDStringScaled(token, x, y, 320, 0, scale);
			continue;
		}

		if (!strcmp(token, "cstring2"))
		{
			token = COM_Parse(&s);
			DrawHUDStringScaled(token, x, y, 320, 0x80, scale);
			continue;
		}

		if (!strcmp(token, "string2"))
		{
			token = COM_Parse(&s);
			DrawAltStringScaled(x, y, token, scale);
			continue;
		}

		if (!strcmp(token, "if"))
		{
			int index, value;
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				value = 0;
			}
			else
			{
				value = cl.frame.playerstate.stats[index];
			}

			if (!value)
			{
				while (s && strcmp(token, "endif"))
				{
					token = COM_Parse(&s);
				}
			}
			continue;
		}

		if (!strcmp(token, "endif") || !token[0])
		{
			continue;
		}
	}
}
