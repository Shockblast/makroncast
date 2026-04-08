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
 * This file implements the 2D stuff. For example the HUD and the
 * networkgraph.
 *
 * =======================================================================
 */

#include "header/client.h"

static float scr_con_current; /* aproaches scr_conlines at scr_conspeed */
static float scr_conlines; /* 0.0 to 1.0 lines of console to display */

static qboolean scr_initialized; /* ready to draw */

static int scr_draw_loading;

vrect_t scr_vrect; /* position of render window on screen */

cvar_t *scr_viewsize;
cvar_t *scr_conspeed;
cvar_t *scr_centertime;
cvar_t *scr_showturtle;
cvar_t *scr_showpause;

cvar_t *scr_netgraph;
cvar_t *scr_timegraph;
cvar_t *scr_debuggraph;
cvar_t *scr_graphheight;
cvar_t *scr_graphscale;
cvar_t *scr_graphshift;
cvar_t *scr_drawall;

cvar_t *r_hudscale; /* named for consistency with R1Q2 */
cvar_t *r_consolescale;
cvar_t *r_menuscale;

typedef struct
{
	int x1, y1, x2, y2;
} dirty_t;

static dirty_t scr_dirty, scr_old_dirty[2];

static char crosshair_pic[MAX_QPATH];
static int crosshair_width, crosshair_height;

extern cvar_t *cl_showfps;
extern cvar_t *crosshair_scale;
extern cvar_t *crosshair_color_r;
extern cvar_t *crosshair_color_g;
extern cvar_t *crosshair_color_b;
extern cvar_t *cl_showspeed;
extern float GetPlayerSpeed(float *, float *);

static void SCR_TimeRefresh_f(void);
static void SCR_Loading_f(void);

#define CHAR_SIZE 8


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
				snprintf(fps_strings[3], sizeof(fps_strings[3]), "Avg: %5.2fms", avg_ms * 0.001f);
				snprintf(fps_strings[4], sizeof(fps_strings[4]), "Min: %5.2fms", min * 0.001f);
				snprintf(fps_strings[5], sizeof(fps_strings[5]), "Max: %5.2fms", max * 0.001f);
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

// ----
/*
 * This is called every frame, and can also be called
 * explicitly to flush text to the screen.
 */
void
SCR_UpdateScreen(void)
{
	int numframes;
	int i;
	float separation[2] = {0, 0};
	float scale = SCR_GetMenuScale();

	/* if the screen is disabled (loading plaque is
	   up, or vid mode changing) do nothing at all */
	if (cls.disable_screen)
	{
		if (Sys_Milliseconds() - cls.disable_screen > 120000)
		{
			cls.disable_screen = 0;
			Com_Printf("Loading plaque timed out.\n");
		}

		return;
	}

	if (!scr_initialized || !con.initialized)
	{
		return; /* not initialized yet */
	}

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
		R_BeginFrame(separation[i]);

		if (scr_draw_loading == 2)
		{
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
			/* make sure the game palette is active */
			if (cl.cinematicpalette_active)
			{
				R_SetPalette(NULL);
				cl.cinematicpalette_active = false;
			}

			/* do 3D refresh drawing, and then update the screen */
			SCR_CalcVrect();

			/* clear any dirty part of the background */
			SCR_TileClear();

			V_RenderView(separation[i]);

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

			M_Draw();

			SCR_DrawLoading();
		}
	}

	if (cl_stats_mem->value)
	{
		SCR_DrawMemoryOverlay();
	}

	if (cl_stats_metrics->value)
	{
		SCR_DrawMetricsOverlay();
	}

	SCR_Framecounter();
	Metrics_End();
	R_EndFrame();
}

