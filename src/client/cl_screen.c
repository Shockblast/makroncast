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
#include "header/console.h"
#include "menu/header/local.h"

extern void SCR_DrawSpeed(void);
extern void SCR_DrawLayout(void);
extern void SCR_Framecounter(void);

static float scr_con_current; /* aproaches scr_conlines at scr_conspeed */
static float scr_conlines; /* 0.0 to 1.0 lines of console to display */

static qboolean scr_initialized; /* ready to draw */

static int scr_draw_loading;

vrect_t scr_vrect; /* position of render window on screen */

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

/*
 * A new packet was just parsed
 */
void
CL_AddNetgraph(void)
{
	int i;
	int in;
	int ping;

	/* if using the debuggraph for something
	   else, don't add the net lines */
	if (scr_debuggraph->value || scr_timegraph->value)
	{
		return;
	}

	for (i = 0; i < cls.netchan.dropped; i++)
	{
		SCR_DebugGraph(30, 0x40);
	}

	for (i = 0; i < cl.surpressCount; i++)
	{
		SCR_DebugGraph(30, 0xdf);
	}

	/* see what the latency was on this packet */
	in = cls.netchan.incoming_acknowledged & (CMD_BACKUP - 1);
	ping = cls.realtime - cl.cmd_time[in];
	ping /= 30;

	if (ping > 30)
	{
		ping = 30;
	}

	SCR_DebugGraph((float)ping, 0xd0);
}

typedef struct
{
	float value;
	int color;
} graphsamp_t;

static int current;
static graphsamp_t values[2024];

void
SCR_DebugGraph(float value, int color)
{
	values[current & 1023].value = value;
	values[current & 1023].color = color;
	current++;
}

static void
SCR_DrawDebugGraph(void)
{
	int a, x, y, w, i, h, window;
	int graph_height;
	float v;
	int color;

	/* draw the graph */
	w = scr_vrect.width;
	graph_height = (int)scr_graphheight->value;
	if (graph_height < 1)
	{
		return;
	}

	x = scr_vrect.x;
	/* Raised above the bottom HUD row (was flush with the screen edge,
	   overlapping the fps counter/HUD numbers): one tenth of the view
	   height (~48 px at 480p), scaling with the video mode. */
	y = scr_vrect.y + scr_vrect.height - scr_vrect.height / 10;
	Draw_Fill(x, y - graph_height, w, graph_height, 8);

	/* Show only the newest 128 samples stretched across the width: the
	   vanilla 1-sample-per-column window spans ~49 s at 13 fps, which
	   reads as lagging/stale bars long after the fps has recovered. */
	window = 128;
	for (a = 0; a < w; a++)
	{
		i = (current - 1 - ((w - 1 - a) * window) / w) & 1023;
		v = values[i].value;
		color = values[i].color;
		v = v * scr_graphscale->value + scr_graphshift->value;

		if (v < 0)
		{
			v += graph_height * (1 + (int)(-v / graph_height));
		}

		h = (int)v % graph_height;
		Draw_Fill(x + w - 1 - a, y - h, 1, h, color);
	}
}

static char scr_centerstring[1024];
static float scr_centertime_start; /* for slow victory printing */
static float scr_centertime_off;
static int scr_center_lines;
static int scr_erase_center;

#define SCR_CENTER_LINE_MAX 512

static int
SCR_CenterMaxChars(float scale)
{
	int maxchars;

	if (scale < 1.0f)
	{
		scale = 1.0f;
	}

	/* 320 px / 8 px per char = 40 cols at base resolution;
	   wider modes fit proportionally more (640 -> 80). */
	maxchars = (int)(viddef.width / scale) / CHAR_SIZE;

	if (maxchars < 40)
	{
		maxchars = 40;
	}

	if (maxchars > SCR_CENTER_LINE_MAX - 2)
	{
		maxchars = SCR_CENTER_LINE_MAX - 2;
	}

	return maxchars;
}

/*
 * Scan one visual line: stops at '\n', '\0' or maxchars.
 * On hitting maxchars mid-word, backs up to the last space
 * so words are not split (hard cut only when a single word
 * exceeds maxchars). Returns chars to draw; the caller skips
 * the word-wrap space, the explicit '\n', or continues on a
 * hard cut.
 */
static int
SCR_CenterScanLine(const char *s, int maxchars)
{
	int l, i, last_space;

	for (l = 0; l < maxchars; l++)
	{
		if ((s[l] == '\n') || !s[l])
		{
			break;
		}
	}

	if ((l == maxchars) && s[l] && (s[l] != '\n'))
	{
		last_space = -1;

		for (i = l - 1; i > 0; i--)
		{
			if (s[i] == ' ')
			{
				last_space = i;
				break;
			}
		}

		if (last_space > 0)
		{
			l = last_space;
		}
	}

	return l;
}

/*
 * Called for important messages that should stay
 * in the center of the screen for a few moments
 */
void
SCR_CenterPrint(char *str)
{
	char *s;
	char line[SCR_CENTER_LINE_MAX];
	int i, j, l, maxchars, padwidth;
	float scale;

	Q_strlcpy(scr_centerstring, str, sizeof(scr_centerstring));
	scr_centertime_off = scr_centertime->value;
	scr_centertime_start = cl.time;

	scale = SCR_GetConsoleScale();
	maxchars = SCR_CenterMaxChars(scale);

	/* count visual lines (after word wrap) for centering */
	scr_center_lines = 0;
	s = scr_centerstring;

	while (*s)
	{
		if (*s == '\n')
		{
			scr_center_lines++;
			s++;
			continue;
		}

		l = SCR_CenterScanLine(s, maxchars);
		scr_center_lines++;
		s += l;

		if (*s == ' ')
		{
			s++; /* skip the word-wrap space */
		}
		else if (*s == '\n')
		{
			s++; /* skip the explicit break */
		}
	}

	if (scr_center_lines < 1)
	{
		scr_center_lines = 1;
	}

	/* echo it to the console */
	Com_Printf("\n\n\35\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\37\n\n");

	s = scr_centerstring;

	/* cap console centering pad so high-res widths don't flood the log */
	padwidth = maxchars;

	if (padwidth > 80)
	{
		padwidth = 80;
	}

	do
	{
		if (!*s)
		{
			break;
		}

		if (*s == '\n')
		{
			Com_Printf("\n");
			s++;
			continue;
		}

		/* scan the width of the line */
		l = SCR_CenterScanLine(s, maxchars);

		for (i = 0; i < (padwidth - l) / 2; i++)
		{
			line[i] = ' ';
		}

		for (j = 0; j < l; j++)
		{
			line[i++] = s[j];
		}

		line[i] = '\n';
		line[i + 1] = 0;

		Com_Printf("%s", line);

		s += l;

		if (*s == ' ')
		{
			s++;
		}
		else if (*s == '\n')
		{
			s++;
		}
	}
	while (1);

	Com_Printf("\n\n\35\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\36\37\n\n");
	Con_ClearNotify();
}

static void
SCR_DrawCenterString(void)
{
	char *start, *s;
	int l;
	int j;
	int x, y;
	int remaining;
	int maxchars, visual_lines;
	float scale, pad;
	const int char_unscaled_width = 8;
	const int char_unscaled_height = 8;

	/* the finale prints the characters one at a time */
	remaining = 9999;

	scr_erase_center = 0;
	start = scr_centerstring;
	scale = SCR_GetConsoleScale();

	if (scale < 1.0f)
	{
		scale = 1.0f;
	}

	maxchars = SCR_CenterMaxChars(scale);

	/* count visual lines with the current scale for vertical placement */
	visual_lines = 0;
	s = scr_centerstring;

	while (*s)
	{
		if (*s == '\n')
		{
			visual_lines++;
			s++;
			continue;
		}

		l = SCR_CenterScanLine(s, maxchars);
		visual_lines++;
		s += l;

		if (*s == ' ')
		{
			s++;
		}
		else if (*s == '\n')
		{
			s++;
		}
	}

	if (visual_lines < 1)
	{
		visual_lines = 1;
	}

	scr_center_lines = visual_lines;

	if (visual_lines <= 4)
	{
		y = (viddef.height * 0.35f) / scale;
	}

	else
	{
		y = 48 / scale;
	}

	pad = scr_padding_y ? scr_padding_y->value : 0.0f;

	if (pad < 0.0f)
	{
		pad = 0.0f;
	}

	if (y < pad)
	{
		y = pad;
	}

	do
	{
		/* scan the width of the line */
		l = SCR_CenterScanLine(start, maxchars);

		x = ((viddef.width / scale) - (l * char_unscaled_width)) / 2;
		SCR_AddDirtyPoint(x, y);

		for (j = 0; j < l; j++, x += char_unscaled_width)
		{
			if (!remaining--)
			{
				break;
			}
		}

		/* j chars fit the remaining budget: one batched row from the
		 * line start (x backed up by the counted advance). */
		Draw_StringRow((x - j * char_unscaled_width) * scale, y * scale,
				start, j, scale,
				char_unscaled_width * scale, 0);

		if (j < l)
		{
			return; /* budget exhausted: skip the rest, as before */
		}

		SCR_AddDirtyPoint(x, y + char_unscaled_height);

		y += char_unscaled_height;

		start += l;

		if (!*start)
		{
			break;
		}

		if (*start == ' ')
		{
			start++; /* skip the word-wrap space */
		}
		else if (*start == '\n')
		{
			start++; /* skip the explicit break */
		}
	}
	while (1);
}

static void
SCR_CheckDrawCenterString(void)
{
	scr_centertime_off -= cls.rframetime;

	if (scr_centertime_off <= 0)
	{
		return;
	}

	SCR_DrawCenterString();
}

/*
 * Sets scr_vrect, the coordinates of the rendered window
 */
static void
SCR_CalcVrect(void)
{
	int size;

	/* bound viewsize */
	if (scr_viewsize->value < 40)
	{
		Cvar_Set("viewsize", "40");
	}

	if (scr_viewsize->value > 100)
	{
		Cvar_Set("viewsize", "100");
	}

	size = scr_viewsize->value;

	scr_vrect.width = viddef.width * size / 100;
	scr_vrect.height = viddef.height * size / 100;

	scr_vrect.x = (viddef.width - scr_vrect.width) / 2;
	scr_vrect.y = (viddef.height - scr_vrect.height) / 2;
}

/*
 * Keybinding command
 */
static void
SCR_SizeUp_f(void)
{
	Cvar_SetValue("viewsize", (float)scr_viewsize->value + 10);
}

/*
 * Keybinding command
 */
static void
SCR_SizeDown_f(void)
{
	Cvar_SetValue("viewsize", (float)scr_viewsize->value - 10);
}

/*
 * Set a specific sky and rotation speed
 */
static void
SCR_Sky_f(void)
{
	float rotate = 0;
	vec3_t axis;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: sky <basename|color> <rotate> <axis x y z>\n");
		Com_Printf("Colors: black white red green blue yellow cyan magenta orange purple gray\n");
		return;
	}

	if (Cmd_Argc() > 2)
	{
		rotate = (float)strtod(Cmd_Argv(2), (char **)NULL);
	}

	else
	{
		rotate = 0;
	}

	if (Cmd_Argc() == 6)
	{
		axis[0] = (float)strtod(Cmd_Argv(3), (char **)NULL);
		axis[1] = (float)strtod(Cmd_Argv(4), (char **)NULL);
		axis[2] = (float)strtod(Cmd_Argv(5), (char **)NULL);
	}
	else
	{
		axis[0] = 0;
		axis[1] = 0;
		axis[2] = 1;
	}

	R_SetSky(Cmd_Argv(1), rotate, axis);
}

void
SCR_Init(void)
{
	/* register our commands */
	Cmd_AddCommand("timerefresh", SCR_TimeRefresh_f);
	Cmd_AddCommand("loading", SCR_Loading_f);
	Cmd_AddCommand("sizeup", SCR_SizeUp_f);
	Cmd_AddCommand("sizedown", SCR_SizeDown_f);
	Cmd_AddCommand("sky", SCR_Sky_f);

	scr_initialized = true;
}

static void
SCR_DrawNet(void)
{
	float scale = SCR_GetMenuScale();

	if (cls.netchan.outgoing_sequence - cls.netchan.incoming_acknowledged < CMD_BACKUP - 1)
	{
		return;
	}

	Draw_PicScaled(scr_vrect.x + 64 * scale, scr_vrect.y, "net", scale);
}

static void
SCR_DrawPause(void)
{
	int w, h;
	float scale = SCR_GetMenuScale();

	if (!scr_showpause->value) /* turn off for screenshots */
	{
		return;
	}

	if (!cl_paused->value)
	{
		return;
	}

	Draw_GetPicSize(&w, &h, "pause");
	Draw_PicScaled((viddef.width - w * scale) / 2, viddef.height / 2 + 8 * scale, "pause", scale);
}

static void
SCR_DrawLoading(void)
{
	int w, h;
	float scale = SCR_GetMenuScale();

	if (!scr_draw_loading)
	{
		return;
	}

	Draw_GetPicSize(&w, &h, "loading");
	Draw_PicScaled((viddef.width - w * scale) / 2, (viddef.height - h * scale) / 2, "loading", scale);
}

/*
 * Scroll it up or down
 */
void
SCR_RunConsole(void)
{
	/* src_conspeed must be a positiv integer,
	   otherwise things go wrong. Clamp it. */
	if (scr_conspeed->value < 0.1f)
	{
		Cvar_Set("scr_conspeed", "0.1");
	}

	/* decide on the height of the console */
	if (cls.key_dest == key_console)
	{
		scr_conlines = 0.5; /* half screen */
	}
	else
	{
		scr_conlines = 0; /* none visible */
	}

	if (scr_conlines < scr_con_current)
	{
		scr_con_current -= scr_conspeed->value * cls.rframetime;

		if (scr_conlines > scr_con_current)
		{
			scr_con_current = scr_conlines;
		}
	}
	else if (scr_conlines > scr_con_current)
	{
		scr_con_current += scr_conspeed->value * cls.rframetime;

		if (scr_conlines < scr_con_current)
		{
			scr_con_current = scr_conlines;
		}
	}
}

static void
SCR_DrawConsole(void)
{
	Con_CheckResize();

	if ((cls.state == ca_disconnected) || (cls.state == ca_connecting))
	{
		/* Fullscreen console, unless the menu owns a disconnected
		 * screen (boot menu): translucent menu panels can't cover PT
		 * text on every TA (lists render OP, TR, PT in fixed order),
		 * so the menu would sit under its own console. Connecting
		 * keeps the console (progress text matters there). */
		if (cls.key_dest == key_menu && cls.state == ca_disconnected)
		{
			return;
		}

		/* forced full screen console */
		Con_DrawConsole(1.0);
		return;
	}

	if ((cls.state != ca_active) || !cl.refresh_prepped)
	{
		/* Connected, but can't render (ROQ parked with the menu open,
		 * loading, cinematic server): the menu owns the screen, so it
		 * gets no console underneath — same rule as the disconnected
		 * boot above. PT console text composites over the menu on a
		 * real TA (lists render OP, TR, PT in fixed order) while
		 * Flycast keeps submit order, so only the text would wrongly
		 * survive. Skipping also restores PC parity: there a RoQ/.cin
		 * with the menu open draws M_Draw only (cinematic path), never
		 * this forced half console. */
		if (cls.key_dest == key_menu)
		{
			return;
		}
		Con_DrawConsole(0.5);
		Draw_Fill(0, viddef.height / 2, viddef.width, viddef.height / 2, 0);
		return;
	}

	if (scr_con_current)
	{
		Con_DrawConsole(scr_con_current);
	}
	else
	{
		if ((cls.key_dest == key_game) || (cls.key_dest == key_message))
		{
			Con_DrawNotify(); /* only draw notify in game */
		}
	}
}



static void
SCR_Loading_f(void)
{
	SCR_BeginLoadingPlaque();
}

static void
SCR_TimeRefresh_f(void)
{
	int i;
	int start, stop;
	float time;

	if (cls.state != ca_active)
	{
		return;
	}

	/* This refdef never passed through V_RenderView, so publish the
	 * live lightstyle table (otherwise NULL): the renderer reads it
	 * unconditionally for every lit surface. */
	cl.refdef.lightstyles = V_GetLightstyles();

	start = Sys_Milliseconds();

	if (Cmd_Argc() == 2)
	{
		/* run without page flipping */
		int j;

		for (j = 0; j < 1000; j++)
		{
			R_BeginFrame(0);

			for (i = 0; i < 128; i++)
			{
				cl.refdef.viewangles[1] = i / 128.0f * 360.0f;
				R_RenderFrame(&cl.refdef);
			}

			R_EndFrame();
		}
	}
	else
	{
		for (i = 0; i < 128; i++)
		{
			cl.refdef.viewangles[1] = i / 128.0f * 360.0f;

			R_BeginFrame(0);
			R_RenderFrame(&cl.refdef);
			R_EndFrame();
		}
	}

	stop = Sys_Milliseconds();
	time = (stop - start) / 1000.0f;
	Com_Printf("%f seconds (%f fps)\n", time, 128 / time);
}

void
SCR_AddDirtyPoint(int x, int y)
{
	if (x < scr_dirty.x1)
	{
		scr_dirty.x1 = x;
	}

	if (x > scr_dirty.x2)
	{
		scr_dirty.x2 = x;
	}

	if (y < scr_dirty.y1)
	{
		scr_dirty.y1 = y;
	}

	if (y > scr_dirty.y2)
	{
		scr_dirty.y2 = y;
	}
}

void
SCR_DirtyScreen(void)
{
	SCR_AddDirtyPoint(0, 0);
	SCR_AddDirtyPoint(viddef.width - 1, viddef.height - 1);
}

/*
 * Clear any parts of the tiled background that were drawn on last frame
 */
static void
SCR_TileClear(void)
{
	int i;
	int top, bottom, left, right;
	dirty_t clear;

	if (scr_con_current == 1.0)
	{
		return; /* full screen console */
	}

	if (scr_viewsize->value == 100)
	{
		return; /* full screen rendering */
	}

	if (cl.cinematictime > 0)
	{
		return; /* full screen cinematic */
	}


	/* This highly complicated pseudo damage tracking is very effective
	   with the soft render, it gives about 10% speedup. On the GL
	   renderers the speedup is negligible, but in introduce a bug:
	   OpenGL requires to redraw the borders after every glClear(),
	   which the damage tracking doesn't take into account. Fix this
	   by not using the damage tracking when running somethinge else
	   than the soft renderer. Just redraw the borders every frame. */
	if (strcmp(vid_renderer->string, "soft") != 0) {
		// Top
		Draw_TileClear(scr_vrect.x, 0, scr_vrect.width, scr_vrect.y, "backtile");

		// Bottom
		Draw_TileClear(scr_vrect.x, scr_vrect.y + scr_vrect.height, scr_vrect.width, viddef.height, "backtile");

		// Left
		Draw_TileClear(0, 0, scr_vrect.x, viddef.height, "backtile");

		// Right
		Draw_TileClear(scr_vrect.x + scr_vrect.width, 0, viddef.width, viddef.height, "backtile");
	} else {
		/* erase rect will be the union of the past three
		   frames so tripple buffering works properly */
		clear = scr_dirty;

		for (i = 0; i < 2; i++)
		{
			if (scr_old_dirty[i].x1 < clear.x1)
			{
				clear.x1 = scr_old_dirty[i].x1;
			}

			if (scr_old_dirty[i].x2 > clear.x2)
			{
				clear.x2 = scr_old_dirty[i].x2;
			}

			if (scr_old_dirty[i].y1 < clear.y1)
			{
				clear.y1 = scr_old_dirty[i].y1;
			}

			if (scr_old_dirty[i].y2 > clear.y2)
			{
				clear.y2 = scr_old_dirty[i].y2;
			}
		}

		scr_old_dirty[1] = scr_old_dirty[0];
		scr_old_dirty[0] = scr_dirty;

		scr_dirty.x1 = 9999;
		scr_dirty.x2 = -9999;
		scr_dirty.y1 = 9999;
		scr_dirty.y2 = -9999;

		/* don't bother with anything convered by the console */
		top = (int)(scr_con_current * viddef.height);

		if (top >= clear.y1)
		{
			clear.y1 = top;
		}

		if (clear.y2 <= clear.y1)
		{
			return; /* nothing disturbed */
		}

		top = scr_vrect.y;
		bottom = top + scr_vrect.height - 1;
		left = scr_vrect.x;
		right = left + scr_vrect.width - 1;

		if (clear.y1 < top)
		{
			/* clear above view screen */
			i = clear.y2 < top - 1 ? clear.y2 : top - 1;
			Draw_TileClear(clear.x1, clear.y1,
					clear.x2 - clear.x1 + 1, i - clear.y1 + 1, "backtile");
			clear.y1 = top;
		}

		if (clear.y2 > bottom)
		{
			/* clear below view screen */
			i = clear.y1 > bottom + 1 ? clear.y1 : bottom + 1;
			Draw_TileClear(clear.x1, i,
					clear.x2 - clear.x1 + 1, clear.y2 - i + 1, "backtile");
			clear.y2 = bottom;
		}

		if (clear.x1 < left)
		{
			/* clear left of view screen */
			i = clear.x2 < left - 1 ? clear.x2 : left - 1;
			Draw_TileClear(clear.x1, clear.y1,
					i - clear.x1 + 1, clear.y2 - clear.y1 + 1, "backtile");
			clear.x1 = left;
		}

		if (clear.x2 > right)
		{
			/* clear left of view screen */
			i = clear.x1 > right + 1 ? clear.x1 : right + 1;
			Draw_TileClear(i, clear.y1,
					clear.x2 - i + 1, clear.y2 - clear.y1 + 1, "backtile");
			clear.x2 = right;
		}
	}
}

#define STAT_MINUS 10
static char *sb_nums[2][11] = {
	{
		"num_0", "num_1", "num_2", "num_3", "num_4", "num_5",
		"num_6", "num_7", "num_8", "num_9", "num_minus"
	},
	{
		"anum_0", "anum_1", "anum_2", "anum_3", "anum_4", "anum_5",
		"anum_6", "anum_7", "anum_8", "anum_9", "anum_minus"
	}
};

#define ICON_WIDTH 24
#define ICON_HEIGHT 24
#define CHARACTER_WIDTH 16
#define ICON_SPACE 8

static void
DrawHUDStringScaled(const char *string, int x, int y, int centerwidth, int xor, float factor)
{
	int margin;
	margin = x;

	while (*string)
	{
		/* scan out one line of text from the string */
		int width;
		char line[1024];

		width = 0;

		while (*string && *string != '\n' && width < (int)sizeof(line) - 1)
		{
			line[width++] = *string++;
		}

		line[width] = 0;

		if (centerwidth)
		{
			x = margin + (centerwidth - width * 8)*factor / 2;
		}

		else
		{
			x = margin;
		}

		Draw_StringRow(x, y, line, width, factor, (int)(8*factor), xor);

		if (*string)
		{
			string++; /* skip the \n */
			y += CHAR_SIZE * factor;
		}
	}
}

/*
 * CRT safe-area inset for the in-game HUD, in virtual 320x240 px.
 * Only the game HUD uses this (not menus, console or cinematics).
 */
static float
SCR_HUDPadX(float scale)
{
	float v = scr_padding_x ? scr_padding_x->value : 0.0f;
	if (v < 0.0f)
	{
		v = 0.0f;
	}
	return v * scale;
}

static float
SCR_HUDPadY(float scale)
{
	float v = scr_padding_y ? scr_padding_y->value : 0.0f;
	if (v < 0.0f)
	{
		v = 0.0f;
	}
	return v * scale;
}

void
SCR_DrawFieldScaled(int x, int y, int color, int width, int value, float factor)
{
	char num[16], *ptr;
	int l;
	int frame;

	if (width < 1)
	{
		return;
	}

	/* draw number string */
	if (width > 5)
	{
		width = 5;
	}

	SCR_AddDirtyPoint(x, y);
	SCR_AddDirtyPoint(x + (width * CHARACTER_WIDTH + 2) * factor, y + factor * 24);

	Com_sprintf(num, sizeof(num), "%i", value);
	l = (int)strlen(num);

	if (l > width)
	{
		l = width;
	}

	x += (2 + CHARACTER_WIDTH * (width - l)) * factor;

	ptr = num;

	while (*ptr && l)
	{
		if (*ptr == '-')
		{
			frame = STAT_MINUS;
		}

		else
		{
			frame = *ptr - '0';
		}

		Draw_PicScaled(x, y, sb_nums[color][frame], factor);
		x += CHARACTER_WIDTH * factor;
		ptr++;
		l--;
	}
}

/*
 * Allows rendering code to cache all needed sbar graphics
 */
void
SCR_TouchPics(void)
{
	int i, j;

	for (i = 0; i < 2; i++)
	{
		for (j = 0; j < 11; j++)
		{
			Draw_FindPic(sb_nums[i][j]);
		}
	}

	if (crosshair->value)
	{
		if ((crosshair->value > 3) || (crosshair->value < 0))
		{
			crosshair->value = 3;
		}

		Com_sprintf(crosshair_pic, sizeof(crosshair_pic), "ch%i",
				(int)(crosshair->value));
		Draw_GetPicSize(&crosshair_width, &crosshair_height, crosshair_pic);

		if (!crosshair_width)
		{
			crosshair_pic[0] = 0;
		}
	}
}

static void
SCR_ExecuteLayoutString(char *s)
{
	int x, y;
	float scale;

	scale = SCR_GetHUDScale();

	if ((cls.state != ca_active) || !cl.refresh_prepped)
	{
		return;
	}

	if (!s[0])
	{
		return;
	}

	x = SCR_HUDPadX(scale);
	y = SCR_HUDPadY(scale);

	while (s)
	{
		const char *token;

		token = COM_Parse(&s);

		if (!strcmp(token, "xl"))
		{
			token = COM_Parse(&s);
			x = SCR_HUDPadX(scale) + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "xr"))
		{
			token = COM_Parse(&s);
			x = viddef.width - SCR_HUDPadX(scale) + scale * (int)strtol(token, (char **)NULL, 10);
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
			y = SCR_HUDPadY(scale) + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "yb"))
		{
			token = COM_Parse(&s);
			y = viddef.height - SCR_HUDPadY(scale) + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "yv"))
		{
			token = COM_Parse(&s);
			y = viddef.height / 2 - scale * 120 + scale * (int)strtol(token, (char **)NULL, 10);
			continue;
		}

		if (!strcmp(token, "pic"))
		{
			int index, value;

			/* draw a pic from a stat number */
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in pic\n",
					__func__, index, index);
				continue;
			}

			value = cl.frame.playerstate.stats[index];

			if ((value < 0) || (value >= MAX_IMAGES))
			{
				Com_DPrintf("%s: Pic %d out of range in pic\n",
					__func__, value);
				continue;
			}

			if (cl.configstrings[CS_IMAGES + value][0] != '\0')
			{
				const char *text;
				int w, h;

				text = cl.configstrings[CS_IMAGES + value];
				Draw_GetPicSize(&w, &h, text);
				SCR_AddDirtyPoint(x, y);
				SCR_AddDirtyPoint(x + (w - 1) * scale, y + (h - 1) * scale);
				Draw_PicScaled(x, y, text, scale);
			}

			continue;
		}

		if (!strcmp(token, "client"))
		{
			/* draw a deathmatch client block */
			int score, ping, time, value;
			clientinfo_t *ci;

			token = COM_Parse(&s);
			x = viddef.width / 2 - scale * 160 + scale * (int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			y = viddef.height / 2 - scale * 120 + scale * (int)strtol(token, (char **)NULL, 10);
			SCR_AddDirtyPoint(x, y);
			SCR_AddDirtyPoint(x + scale * 159, y + scale * 31);

			token = COM_Parse(&s);
			value = (int)strtol(token, (char **)NULL, 10);

			if ((value >= MAX_CLIENTS) || (value < 0))
			{
				Com_DPrintf("%s: client >= MAX_CLIENTS in client\n", __func__);
				continue;
			}

			ci = &cl.clientinfo[value];

			token = COM_Parse(&s);
			score = (int)strtol(token, (char **)NULL, 10);

			token = COM_Parse(&s);
			ping = (int)strtol(token, (char **)NULL, 10);

			token = COM_Parse(&s);
			time = (int)strtol(token, (char **)NULL, 10);

			DrawAltStringScaled(x + scale * 32, y, ci->name, scale);
			DrawAltStringScaled(x + scale * 32, y + scale * CHAR_SIZE, "Score: ", scale);
			DrawAltStringScaled(x + scale * (32 + 7 * CHAR_SIZE), y + scale * CHAR_SIZE, va("%i", score), scale);
			DrawStringScaled(x + scale * 32, y + scale * 16, va("Ping:  %i", ping), scale);
			DrawStringScaled(x + scale * 32, y + scale * 24, va("Time:  %i", time), scale);

			if (!ci->icon)
			{
				ci = &cl.baseclientinfo;
			}

			Draw_PicScaled(x, y, ci->iconname, scale);
			continue;
		}

		if (!strcmp(token, "ctf"))
		{
			/* draw a ctf client block */
			int score, ping, value;
			clientinfo_t *ci;
			char block[80];

			token = COM_Parse(&s);
			x = viddef.width / 2 - scale * 160 + scale*(int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			y = viddef.height / 2 - scale * 120 + scale*(int)strtol(token, (char **)NULL, 10);
			SCR_AddDirtyPoint(x, y);
			SCR_AddDirtyPoint(x + scale * 159, y + scale * 31);

			token = COM_Parse(&s);
			value = (int)strtol(token, (char **)NULL, 10);

			if ((value >= MAX_CLIENTS) || (value < 0))
			{
				Com_DPrintf("%s: client >= MAX_CLIENTS in client\n", __func__);
				continue;
			}

			ci = &cl.clientinfo[value];

			token = COM_Parse(&s);
			score = (int)strtol(token, (char **)NULL, 10);

			token = COM_Parse(&s);
			ping = (int)strtol(token, (char **)NULL, 10);

			if (ping > 999)
			{
				ping = 999;
			}

			Com_sprintf(block, sizeof(block), "%3d %3d %-12.12s",
				score, ping, ci->name);

			if (value == cl.playernum)
			{
				DrawAltStringScaled(x, y, block, scale);
			}

			else
			{
				DrawStringScaled(x, y, block, scale);
			}

			continue;
		}

		if (!strcmp(token, "picn"))
		{
			int w, h;

			/* draw a pic from a name */
			token = COM_Parse(&s);
			Draw_GetPicSize(&w, &h, token);
			SCR_AddDirtyPoint(x, y);
			SCR_AddDirtyPoint(x + scale * (w - 1), y + scale * (h - 1));
			Draw_PicScaled(x, y, token, scale);
			continue;
		}

		if (!strcmp(token, "num"))
		{
			int value, width, index;

			/* draw a number */
			token = COM_Parse(&s);
			width = (int)strtol(token, (char **)NULL, 10);
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in num\n",
					__func__, index, index);
				continue;
			}

			value = cl.frame.playerstate.stats[index];
			SCR_DrawFieldScaled(x, y, 0, width, value, scale);
			continue;
		}

		if (!strcmp(token, "hnum"))
		{
			/* health number */
			int color, value, width;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_HEALTH];

			if (value > 25)
			{
				color = 0;  /* green */
			}
			else if (value > 0)
			{
				color = (cl.frame.serverframe >> 2) & 1; /* flash */
			}
			else
			{
				color = 1;
			}

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 1)
			{
				Draw_PicScaled(x, y, "field_3", scale);
			}

			SCR_DrawFieldScaled(x, y, color, width, value, scale);
			continue;
		}

		if (!strcmp(token, "anum"))
		{
			/* ammo number */
			int color, value, width;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_AMMO];

			if (value > 5)
			{
				color = 0; /* green */
			}
			else if (value >= 0)
			{
				color = (cl.frame.serverframe >> 2) & 1; /* flash */
			}
			else
			{
				continue; /* negative number = don't show */
			}

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 4)
			{
				Draw_PicScaled(x, y, "field_3", scale);
			}

			SCR_DrawFieldScaled(x, y, color, width, value, scale);
			continue;
		}

		if (!strcmp(token, "rnum"))
		{
			/* armor number */
			int color, value, width;

			width = 3;
			value = cl.frame.playerstate.stats[STAT_ARMOR];

			if (value < 1)
			{
				continue;
			}

			color = 0; /* green */

			if (cl.frame.playerstate.stats[STAT_FLASHES] & 2)
			{
				Draw_PicScaled(x, y, "field_3", scale);
			}

			SCR_DrawFieldScaled(x, y, color, width, value, scale);
			continue;
		}

		if (!strcmp(token, "stat_string"))
		{
			int index;

			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in stat_string\n",
					__func__, index, index);
				continue;
			}

			index = cl.frame.playerstate.stats[index];

			if ((index < 0) || (index >= MAX_CONFIGSTRINGS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in stat_string\n",
					__func__, index, index);
				continue;
			}

			DrawStringScaled(x, y, cl.configstrings[index], scale);
			continue;
		}

		if (!strcmp(token, "cstring"))
		{
			token = COM_Parse(&s);
			DrawHUDStringScaled(token, x, y, 320, 0, scale); // FIXME: or scale 320 here?
			continue;
		}

		if (!strcmp(token, "string"))
		{
			token = COM_Parse(&s);
			DrawStringScaled(x, y, token, scale);
			continue;
		}

		if (!strcmp(token, "cstring2"))
		{
			token = COM_Parse(&s);
			DrawHUDStringScaled(token, x, y, 320, 0x80, scale); // FIXME: or scale 320 here?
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

			/* draw a number */
			token = COM_Parse(&s);
			index = (int)strtol(token, (char **)NULL, 10);

			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in if\n",
					__func__, index, index);
				value = 0;
			}
			else
			{
				value = cl.frame.playerstate.stats[index];
			}

			if (!value)
			{
				/* skip to endif */
				while (s && strcmp(token, "endif"))
				{
					token = COM_Parse(&s);
				}
			}

			continue;
		}

		if (!strcmp(token, "endif") || !token[0])
		{
			/* just skip endif and empty line */
			continue;
		}

		Com_DPrintf("%s: Unknown token: %s\n", __func__, token);
	}
}

/*
 * Cached statusbar layout (O4): the statusbar mini-program changes only with
 * the CS_STATUSBAR configstrings, but is executed every frame. Compile it
 * once into a small opcode list and re-run only that per frame.
 */
typedef enum
{
	LAYOUT_XL,
	LAYOUT_XR,
	LAYOUT_XV,
	LAYOUT_YT,
	LAYOUT_YB,
	LAYOUT_YV,
	LAYOUT_PIC,
	LAYOUT_CLIENT,
	LAYOUT_CTF,
	LAYOUT_PICN,
	LAYOUT_NUM,
	LAYOUT_HNUM,
	LAYOUT_ANUM,
	LAYOUT_RNUM,
	LAYOUT_STAT_STRING,
	LAYOUT_CSTRING,
	LAYOUT_STRING,
	LAYOUT_CSTRING2,
	LAYOUT_STRING2,
	LAYOUT_IF,
	LAYOUT_ENDIF
} layout_cmd_type_t;

typedef struct
{
	layout_cmd_type_t type;
	int arg[6];
} layout_cmd_t;

#define LAYOUT_MAX_CMDS 160
#define LAYOUT_SRC_MAX 2048
#define LAYOUT_POOL_MAX 1024

static layout_cmd_t layout_cmds[LAYOUT_MAX_CMDS];
static char layout_src[LAYOUT_SRC_MAX];
static char layout_pool[LAYOUT_POOL_MAX];
static int layout_num_cmds;
static int layout_pool_used;
static int layout_cache_state; /* 0=empty, 1=ready, -1=compile failed */

static int
SCR_LayoutPoolStore(const char *s)
{
	size_t len;
	int off;

	len = strlen(s) + 1;
	if (len > sizeof(layout_pool) - (size_t)layout_pool_used)
	{
		return -1;
	}
	off = layout_pool_used;
	Mem_Copy(layout_pool + off, s, len);
	layout_pool_used += (int)len;
	return off;
}

static qboolean
SCR_CompileLayout(const char *source)
{
	char *s;
	const char *token;
	int n;
	int i;
	int j;
	int index;
	int value;
	int width;
	int score;
	int ping;
	int time;
	int off;
	int xbase;
	int ybase;
	layout_cmd_type_t type;
	layout_cmd_t *cmd;

	s = (char *)source;
	n = 0;
	layout_pool_used = 0;

	while (s)
	{
		token = COM_Parse(&s);
		if (!token[0])
		{
			continue;
		}

		if (n >= LAYOUT_MAX_CMDS)
		{
			return false;
		}
		cmd = &layout_cmds[n];
		Mem_Zero(cmd, sizeof(*cmd));

		if (!strcmp(token, "endif"))
		{
			cmd->type = LAYOUT_ENDIF;
			n++;
		}
		else if (!strcmp(token, "xl") || !strcmp(token, "xr") ||
			!strcmp(token, "xv") || !strcmp(token, "yt") ||
			!strcmp(token, "yb") || !strcmp(token, "yv"))
		{
			if (!strcmp(token, "xl"))
			{
				cmd->type = LAYOUT_XL;
			}
			else if (!strcmp(token, "xr"))
			{
				cmd->type = LAYOUT_XR;
			}
			else if (!strcmp(token, "xv"))
			{
				cmd->type = LAYOUT_XV;
			}
			else if (!strcmp(token, "yt"))
			{
				cmd->type = LAYOUT_YT;
			}
			else if (!strcmp(token, "yb"))
			{
				cmd->type = LAYOUT_YB;
			}
			else
			{
				cmd->type = LAYOUT_YV;
			}
			token = COM_Parse(&s);
			cmd->arg[0] = (int)strtol(token, NULL, 10);
			n++;
		}
		else if (!strcmp(token, "pic"))
		{
			token = COM_Parse(&s);
			index = (int)strtol(token, NULL, 10);
			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in pic\n",
					__func__, index, index);
				continue;
			}
			cmd->type = LAYOUT_PIC;
			cmd->arg[0] = index;
			n++;
		}
		else if (!strcmp(token, "client"))
		{
			token = COM_Parse(&s);
			xbase = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			ybase = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			value = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			score = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			ping = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			time = (int)strtol(token, NULL, 10);
			if ((value >= MAX_CLIENTS) || (value < 0))
			{
				/* Fall back to the uncached parser for malformed layouts. */
				return false;
			}
			cmd->type = LAYOUT_CLIENT;
			cmd->arg[0] = xbase;
			cmd->arg[1] = ybase;
			cmd->arg[2] = value;
			cmd->arg[3] = score;
			cmd->arg[4] = ping;
			cmd->arg[5] = time;
			n++;
		}
		else if (!strcmp(token, "ctf"))
		{
			token = COM_Parse(&s);
			xbase = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			ybase = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			value = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			score = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			ping = (int)strtol(token, NULL, 10);
			if ((value >= MAX_CLIENTS) || (value < 0))
			{
				/* Fall back to the uncached parser for malformed layouts. */
				return false;
			}
			if (ping > 999)
			{
				ping = 999;
			}
			cmd->type = LAYOUT_CTF;
			cmd->arg[0] = xbase;
			cmd->arg[1] = ybase;
			cmd->arg[2] = value;
			cmd->arg[3] = score;
			cmd->arg[4] = ping;
			n++;
		}
		else if (!strcmp(token, "picn"))
		{
			token = COM_Parse(&s);
			off = SCR_LayoutPoolStore(token);
			if (off < 0)
			{
				return false;
			}
			cmd->type = LAYOUT_PICN;
			cmd->arg[0] = off;
			n++;
		}
		else if (!strcmp(token, "num"))
		{
			token = COM_Parse(&s);
			width = (int)strtol(token, NULL, 10);
			token = COM_Parse(&s);
			index = (int)strtol(token, NULL, 10);
			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in num\n",
					__func__, index, index);
				continue;
			}
			cmd->type = LAYOUT_NUM;
			cmd->arg[0] = width;
			cmd->arg[1] = index;
			n++;
		}
		else if (!strcmp(token, "hnum"))
		{
			cmd->type = LAYOUT_HNUM;
			n++;
		}
		else if (!strcmp(token, "anum"))
		{
			cmd->type = LAYOUT_ANUM;
			n++;
		}
		else if (!strcmp(token, "rnum"))
		{
			cmd->type = LAYOUT_RNUM;
			n++;
		}
		else if (!strcmp(token, "stat_string"))
		{
			token = COM_Parse(&s);
			index = (int)strtol(token, NULL, 10);
			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in stat_string\n",
					__func__, index, index);
				continue;
			}
			cmd->type = LAYOUT_STAT_STRING;
			cmd->arg[0] = index;
			n++;
		}
		else if (!strcmp(token, "cstring") || !strcmp(token, "string") ||
			!strcmp(token, "cstring2") || !strcmp(token, "string2"))
		{
			if (!strcmp(token, "cstring"))
			{
				type = LAYOUT_CSTRING;
			}
			else if (!strcmp(token, "string"))
			{
				type = LAYOUT_STRING;
			}
			else if (!strcmp(token, "cstring2"))
			{
				type = LAYOUT_CSTRING2;
			}
			else
			{
				type = LAYOUT_STRING2;
			}
			token = COM_Parse(&s);
			off = SCR_LayoutPoolStore(token);
			if (off < 0)
			{
				return false;
			}
			cmd->type = type;
			cmd->arg[0] = off;
			n++;
		}
		else if (!strcmp(token, "if"))
		{
			token = COM_Parse(&s);
			index = (int)strtol(token, NULL, 10);
			if ((index < 0) || (index >= MAX_STATS))
			{
				Com_DPrintf("%s: bad stats index %d (0x%x) in if\n",
					__func__, index, index);
				index = -1;
			}
			cmd->type = LAYOUT_IF;
			cmd->arg[0] = index;
			n++;
		}
		else
		{
			Com_DPrintf("%s: Unknown token: %s\n", __func__, token);
		}
	}

	/*
	 * Resolve false branches exactly like the uncached parser: skip to the
	 * next textual "endif" (including nested layouts, if any).
	 */
	for (i = 0; i < n; i++)
	{
		if (layout_cmds[i].type != LAYOUT_IF)
		{
			continue;
		}
		for (j = i + 1; j < n; j++)
		{
			if (layout_cmds[j].type == LAYOUT_ENDIF)
			{
				break;
			}
		}
		layout_cmds[i].arg[1] = j;
	}

	layout_num_cmds = n;
	return true;
}

static qboolean
SCR_EnsureLayoutCache(const char *source)
{
	size_t len;

	if (layout_cache_state != 0 && !strcmp(source, layout_src))
	{
		return layout_cache_state > 0;
	}

	len = strlen(source);
	if (len >= sizeof(layout_src))
	{
		return false;
	}
	Mem_Copy(layout_src, source, len + 1);
	if (SCR_CompileLayout(layout_src))
	{
		layout_cache_state = 1;
		return true;
	}
	layout_cache_state = -1;
	return false;
}

static void
SCR_ExecuteLayoutCached(const char *source)
{
	float scale;
	int x, y;
	int i;
	int index, value, width, color;
	int score, ping, time;
	int w, h;
	clientinfo_t *ci;
	const char *text;
	layout_cmd_t *cmd;
	char block[80];

	if ((cls.state != ca_active) || !cl.refresh_prepped)
	{
		return;
	}

	if (!source || !source[0])
	{
		return;
	}

	if (!SCR_EnsureLayoutCache(source))
	{
		SCR_ExecuteLayoutString((char *)source);
		return;
	}

	scale = SCR_GetHUDScale();
	x = SCR_HUDPadX(scale);
	y = SCR_HUDPadY(scale);

	for (i = 0; i < layout_num_cmds; i++)
	{
		cmd = &layout_cmds[i];

		switch (cmd->type)
		{
			case LAYOUT_XL:
				x = SCR_HUDPadX(scale) + scale * cmd->arg[0];
				break;

			case LAYOUT_XR:
				x = viddef.width - SCR_HUDPadX(scale) + scale * cmd->arg[0];
				break;

			case LAYOUT_XV:
				x = viddef.width / 2 - scale * 160 + scale * cmd->arg[0];
				break;

			case LAYOUT_YT:
				y = SCR_HUDPadY(scale) + scale * cmd->arg[0];
				break;

			case LAYOUT_YB:
				y = viddef.height - SCR_HUDPadY(scale) + scale * cmd->arg[0];
				break;

			case LAYOUT_YV:
				y = viddef.height / 2 - scale * 120 + scale * cmd->arg[0];
				break;

			case LAYOUT_PIC:
				index = cmd->arg[0];
				value = cl.frame.playerstate.stats[index];
				if ((value < 0) || (value >= MAX_IMAGES))
				{
					Com_DPrintf("%s: Pic %d out of range in pic\n",
						__func__, value);
					break;
				}
				if (cl.configstrings[CS_IMAGES + value][0] != '\0')
				{
					text = cl.configstrings[CS_IMAGES + value];
					Draw_GetPicSize(&w, &h, text);
					SCR_AddDirtyPoint(x, y);
					SCR_AddDirtyPoint(x + (w - 1) * scale,
						y + (h - 1) * scale);
					Draw_PicScaled(x, y, text, scale);
				}
				break;

			case LAYOUT_CLIENT:
				x = viddef.width / 2 - scale * 160 + scale * cmd->arg[0];
				y = viddef.height / 2 - scale * 120 + scale * cmd->arg[1];
				SCR_AddDirtyPoint(x, y);
				SCR_AddDirtyPoint(x + scale * 159, y + scale * 31);
				value = cmd->arg[2];
				ci = &cl.clientinfo[value];
				score = cmd->arg[3];
				ping = cmd->arg[4];
				time = cmd->arg[5];
				DrawAltStringScaled(x + scale * 32, y, ci->name, scale);
				DrawAltStringScaled(x + scale * 32, y + scale * CHAR_SIZE,
					"Score: ", scale);
				DrawAltStringScaled(x + scale * (32 + 7 * CHAR_SIZE),
					y + scale * CHAR_SIZE, va("%i", score), scale);
				DrawStringScaled(x + scale * 32, y + scale * 16,
					va("Ping:  %i", ping), scale);
				DrawStringScaled(x + scale * 32, y + scale * 24,
					va("Time:  %i", time), scale);
				if (!ci->icon)
				{
					ci = &cl.baseclientinfo;
				}
				Draw_PicScaled(x, y, ci->iconname, scale);
				break;

			case LAYOUT_CTF:
				x = viddef.width / 2 - scale * 160 + scale * cmd->arg[0];
				y = viddef.height / 2 - scale * 120 + scale * cmd->arg[1];
				SCR_AddDirtyPoint(x, y);
				SCR_AddDirtyPoint(x + scale * 159, y + scale * 31);
				value = cmd->arg[2];
				ci = &cl.clientinfo[value];
				score = cmd->arg[3];
				ping = cmd->arg[4];
				Com_sprintf(block, sizeof(block), "%3d %3d %-12.12s",
					score, ping, ci->name);
				if (value == cl.playernum)
				{
					DrawAltStringScaled(x, y, block, scale);
				}
				else
				{
					DrawStringScaled(x, y, block, scale);
				}
				break;

			case LAYOUT_PICN:
				text = layout_pool + cmd->arg[0];
				Draw_GetPicSize(&w, &h, text);
				SCR_AddDirtyPoint(x, y);
				SCR_AddDirtyPoint(x + scale * (w - 1), y + scale * (h - 1));
				Draw_PicScaled(x, y, text, scale);
				break;

			case LAYOUT_NUM:
				value = cl.frame.playerstate.stats[cmd->arg[1]];
				SCR_DrawFieldScaled(x, y, 0, cmd->arg[0], value, scale);
				break;

			case LAYOUT_HNUM:
				width = 3;
				value = cl.frame.playerstate.stats[STAT_HEALTH];
				if (value > 25)
				{
					color = 0;
				}
				else if (value > 0)
				{
					color = (cl.frame.serverframe >> 2) & 1;
				}
				else
				{
					color = 1;
				}
				if (cl.frame.playerstate.stats[STAT_FLASHES] & 1)
				{
					Draw_PicScaled(x, y, "field_3", scale);
				}
				SCR_DrawFieldScaled(x, y, color, width, value, scale);
				break;

			case LAYOUT_ANUM:
				width = 3;
				value = cl.frame.playerstate.stats[STAT_AMMO];
				if (value > 5)
				{
					color = 0;
				}
				else if (value >= 0)
				{
					color = (cl.frame.serverframe >> 2) & 1;
				}
				else
				{
					break;
				}
				if (cl.frame.playerstate.stats[STAT_FLASHES] & 4)
				{
					Draw_PicScaled(x, y, "field_3", scale);
				}
				SCR_DrawFieldScaled(x, y, color, width, value, scale);
				break;

			case LAYOUT_RNUM:
				width = 3;
				value = cl.frame.playerstate.stats[STAT_ARMOR];
				if (value < 1)
				{
					break;
				}
				color = 0;
				if (cl.frame.playerstate.stats[STAT_FLASHES] & 2)
				{
					Draw_PicScaled(x, y, "field_3", scale);
				}
				SCR_DrawFieldScaled(x, y, color, width, value, scale);
				break;

			case LAYOUT_STAT_STRING:
				index = cl.frame.playerstate.stats[cmd->arg[0]];
				if ((index < 0) || (index >= MAX_CONFIGSTRINGS))
				{
					Com_DPrintf("%s: bad stats index %d (0x%x) in stat_string\n",
						__func__, index, index);
					break;
				}
				DrawStringScaled(x, y, cl.configstrings[index], scale);
				break;

			case LAYOUT_CSTRING:
				DrawHUDStringScaled(layout_pool + cmd->arg[0], x, y, 320, 0, scale);
				break;

			case LAYOUT_STRING:
				DrawStringScaled(x, y, layout_pool + cmd->arg[0], scale);
				break;

			case LAYOUT_CSTRING2:
				DrawHUDStringScaled(layout_pool + cmd->arg[0], x, y, 320, 0x80, scale);
				break;

			case LAYOUT_STRING2:
				DrawAltStringScaled(x, y, layout_pool + cmd->arg[0], scale);
				break;

			case LAYOUT_IF:
				index = cmd->arg[0];
				value = ((index >= 0) && (index < MAX_STATS)) ?
					cl.frame.playerstate.stats[index] : 0;
				if (!value)
				{
					/* arg[1] is the index of the matching endif. */
					i = cmd->arg[1];
				}
				break;

			case LAYOUT_ENDIF:
				break;
		}
	}
}

/*
 * The status bar is a small layout program that
 * is based on the stats array
 */
static void
SCR_DrawStats(void)
{
	SCR_ExecuteLayoutCached(cl.configstrings[CS_STATUSBAR]);
}

#define STAT_LAYOUTS 13


// ----



// ----
/*
 * This is called every frame, and can also be called
 * explicitly to flush text to the screen.
 */

static float
SCR_ClampScale(float scale)
{
	float f;

	f = viddef.width / 320.0f;
	if (scale > f)
	{
		scale = f;
	}

	f = viddef.height / 240.0f;
	if (scale > f)
	{
		scale = f;
	}

	if (scale < 1)
	{
		scale = 1;
	}

	return scale;
}

static float
SCR_GetDefaultScale(void)
{
	int i = viddef.width / 640;
	int j = viddef.height / 240;

	if (i > j)
	{
		i = j;
	}
	if (i < 1)
	{
		i = 1;
	}

	return i;
}


float
SCR_GetHUDScale(void)
{
	float scale;

	if (!scr_initialized)
	{
		scale = 1;
	}
	else if (r_hudscale->value < 0)
	{
		scale = SCR_GetDefaultScale();
	}
	else if (r_hudscale->value == 0) /* HACK: allow scale 0 to hide the HUD */
	{
		scale = 0;
	}
	else
	{
		scale = SCR_ClampScale(r_hudscale->value);
	}

	return scale;
}

float
SCR_GetHUDPadY(float scale)
{
	return SCR_HUDPadY(scale);
}

float
SCR_GetConsoleScale(void)
{
	float scale;

	if (!scr_initialized)
	{
		scale = 1;
	}
	else if (r_consolescale->value < 0)
	{
		scale = SCR_GetDefaultScale();
	}
	else
	{
		scale = SCR_ClampScale(r_consolescale->value);
	}

	return scale;
}

float
SCR_GetMenuScale(void)
{
	float scale;

	if (!scr_initialized)
	{
		scale = 1;
	}
	else if (r_menuscale->value < 0)
	{
		scale = SCR_GetDefaultScale();
	}
	else
	{
		scale = SCR_ClampScale(r_menuscale->value);
	}

	return scale;
}

/* Text-only menu multiplier (CRT readability): menu scale times
   r_menu_text_scale (1..4). 1 = identical to SCR_GetMenuScale().
   Resolution is NOT re-clamped: text may exceed the 320x240-virtual
   box, callers center it and the layout reserves tscale-sized rows. */
float
SCR_GetMenuTextScale(void)
{
	float scale;
	float t;

	if (!scr_initialized)
	{
		scale = 1;
	}
	else
	{
		scale = SCR_GetMenuScale();

		t = r_menu_text_scale->value;

		if (t < 1)
		{
			t = 1;
		}

		if (t > 4)
		{
			t = 4;
		}

		scale *= t;
	}

	return scale;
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

	if ( gl_stereo->value )
	{
		numframes = 2;
		separation[0] = -gl_stereo_separation->value / 2;
		separation[1] = +gl_stereo_separation->value / 2;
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
		Metrics_Begin("R_BeginFrame");
		R_BeginFrame(separation[i]);
		Metrics_End();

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
			Metrics_Begin("SCR_Tile");
			SCR_TileClear();
			Metrics_End();   /* SCR_Tile */

			Metrics_Begin("V_View");
			V_RenderView(separation[i]);
			Metrics_End();   /* V_View (CPU vista + R_RenderFrame dentro) */
			Metrics_Begin("R_EndWorld");
			R_EndWorldRenderpass();
			Metrics_End();   /* R_EndWorld */

			Metrics_Begin("SCR_2D");
			Metrics_Begin("SCR_Stats");
			/* Game HUD only exists with a live view: at boot/menu
			 * without gameplay there is no crosshair, health or ammo
			 * (stale cl.frame would show dummy values instead). It is
			 * also skipped while the menu owns the screen: HUD quads are
			 * submitted before M_Draw, and on a real TA they composite
			 * over the menu (fixed OP, TR, PT order) while Flycast keeps
			 * submit order — same artifact as the console cases above. */
			if (cls.state == ca_active && cl.refresh_prepped &&
				cls.key_dest != key_menu)
			{
				Metrics_Begin("SCR_Crosshair");
				SCR_DrawGameCrosshair();
				Metrics_End();   /* SCR_Crosshair */

				Metrics_Begin("SCR_HUDLayout");
				SCR_DrawStats();
				Metrics_End();   /* SCR_HUDLayout */

				Metrics_Begin("SCR_Speed");
				SCR_DrawSpeed();
				Metrics_End();   /* SCR_Speed */
			}
			Metrics_End();   /* SCR_Stats */

			if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 1)
			{
				Metrics_Begin("SCR_Layout");
				SCR_DrawLayout();
				Metrics_End();   /* SCR_Layout */
			}

			if (cl.frame.playerstate.stats[STAT_LAYOUTS] & 2)
			{
				Metrics_Begin("SCR_Inv");
				CL_DrawInventory();
				Metrics_End();   /* SCR_Inv */
			}

			SCR_DrawNet();
			SCR_CheckDrawCenterString();

			if (scr_timegraph->value)
			{
				/* Yellow (0xd0, same as netgraph ping): color 0 read as a
				   flat gray bar on DC/TV at menu frame times. */
				SCR_DebugGraph(cls.rframetime * 300, 0xd0);
			}

			if (scr_debuggraph->value || scr_timegraph->value ||
				scr_netgraph->value)
			{
				SCR_DrawDebugGraph();
			}

			SCR_DrawPause();
			Metrics_Begin("SCR_Console");
			SCR_DrawConsole();
			Metrics_End();   /* SCR_Console */

#ifdef RENDERER_GL
			{
				extern void R_ApplyGLBuffer(void);
				R_ApplyGLBuffer();
			}
#endif
			Metrics_Begin("SCR_Menu");
			M_Draw();
			Metrics_End();   /* SCR_Menu */

			SCR_DrawLoading();
			Metrics_End();
		}
	}

	Metrics_Begin("SCR_Overlay");
#if ENABLE_METRICS
	if (cl_metrics_mem && cl_metrics_mem->value)
	{
		SCR_DrawMemOverlay();
	}

	if (cl_metrics_profiling && cl_metrics_profiling->value)
	{
		SCR_DrawProfilingOverlay();
	}
#endif
	Metrics_End();   /* SCR_Overlay (overlays de métricas, 2D lento) */

	SCR_Framecounter();
	Metrics_End();

	Metrics_Begin("R_EndFrame");
	R_EndFrame();
	Metrics_End();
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

	Music_Stop();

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

	/* Console stays live during loads (typed `map` keeps scrolling
	 * progress); it owns the screen, so no plaque over it. Menu and
	 * disconnected loads DO plaque (vanilla cover-everything): without
	 * it the forced console (drawn whenever state != active) shows
	 * through the menu during connects instead of a clean loading. */
	if (cls.key_dest == key_console)
	{
		return;
	}

	/* Clear to black when there is no live world to keep behind the
	 * plaque (cinematic handoff, connect/menu load): the normal game
	 * draw path would hit the forced half console (state != active or
	 * world not prepped yet) and leave it visible for the whole load. */
	if ((cl.cinematictime > 0) || (cls.state != ca_active) ||
		!cl.refresh_prepped)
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

void
SCR_DrawGameCrosshair(void)
{
	float scale;

	if (!crosshair->value)
	{
		return;
	}

	if (crosshair->modified)
	{
		crosshair->modified = false;
		SCR_TouchPics();
	}

	if (!crosshair_pic[0])
	{
		return;
	}

	if (crosshair_scale->value < 0)
	{
		scale = SCR_GetDefaultScale();
	}
	else
	{
		scale = SCR_ClampScale(crosshair_scale->value);
	}

	float color[3];
	color[0] = crosshair_color_r->value;
	color[1] = crosshair_color_g->value;
	color[2] = crosshair_color_b->value;

	Draw_PicScaledCol(scr_vrect.x + (scr_vrect.width - crosshair_width * scale) / 2,
			scr_vrect.y + (scr_vrect.height - crosshair_height * scale) / 2,
			crosshair_pic, scale, color);
}

void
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
		xPos = viddef.width - SCR_HUDPadX(scale) - str_len;

		if (cl_showfps->value == 1)
			num_fps_lines = 1;
		else if (cl_showfps->value == 2)
			num_fps_lines = 3;
		else if (cl_showfps->value >= 3)
			num_fps_lines = 6;

		yPos = SCR_HUDPadY(scale) + scale * (num_fps_lines * 10);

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

void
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
		int y = SCR_HUDPadY(scale) + i * line_height;
		int x = viddef.width - SCR_HUDPadX(scale) - scale * (strlen(fps_strings[i]) * CHAR_SIZE);
		DrawStringScaled(x, y, fps_strings[i], scale);
		SCR_AddDirtyPoint(x, y);
		SCR_AddDirtyPoint(viddef.width, y + line_height);
	}
}


