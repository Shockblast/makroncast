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
 *  =======================================================================
 *
 * This file implements the camera, e.g the player's view
 *
 * =======================================================================
 */

#include "header/client.h"
#include "input/header/input.h"
#include "../backends/video/refresh/r_shared.h"
#include "../backends/metrics/metrics_load.h"

/* development tools for weapons */
int gun_frame;
struct model_s *gun_model;

static int r_numdlights;
static dlight_t r_dlights[MAX_DLIGHTS];

static int r_numentities;
static entity_t r_entities[MAX_ENTITIES];

int r_numparticles;
particle_t *r_particles;
static mem_buffer_t r_particles_buf = NULL;

/* Dev stress pool: cl_testparticles_count may exceed MAX_PARTICLES
 * (regular gameplay stays capped at MAX_PARTICLES). Allocated lazily only
 * when the stress hook asks for more than the normal buffer; 8192 * 20 B =
 * 160 KiB, kept until process exit (dev/test only). */
#define MAX_STRESS_PARTICLES 8192
static particle_t *r_testparticles;
static mem_buffer_t r_testparticles_buf = NULL;

/* r_particles lives in the managed heap (NOT the hunk): the hunk is
   Mem_ClearIsland'd every map change, and particles are read every frame by
   the renderer (cl.refdef.particles) while the client may still be in the
   previous map during a live transition - a stale hunk pointer could be read
   by the particle renderer. The heap buffer persists for the whole session. */
static void
V_EnsureParticleBuffer(void)
{
	if (!r_particles_buf) {
		size_t sz = MAX_PARTICLES * sizeof(particle_t);
		r_particles_buf = Mem_BufferCreateDynamic(
							"r_particles",
							sz, sz,
							TAG_CLIENT
						);

		r_particles = Mem_BufferData(r_particles_buf);
		Mem_Zero(r_particles, sz);
	}
}

static lightstyle_t r_lightstyles[MAX_LIGHTSTYLES];

char cl_weaponmodels[MAX_CLIENTWEAPONMODELS][MAX_QPATH];
int num_cl_weaponmodels;

/*
 * Specifies the model that will be used as the world
 */
void
V_ClearScene(void)
{
	r_numdlights = 0;
	r_numentities = 0;
	r_numparticles = 0;
}

void
V_AddEntity(entity_t *ent)
{
	if (r_numentities >= MAX_ENTITIES)
	{
		return;
	}

	r_entities[r_numentities++] = *ent;
}

void
V_AddLight(vec3_t org, float intensity, float r, float g, float b)
{
	dlight_t *dl;

	if (r_numdlights >= MAX_DLIGHTS)
	{
		return;
	}

	dl = &r_dlights[r_numdlights++];
	VectorCopy(org, dl->origin);
	dl->intensity = intensity;
	dl->color[0] = r;
	dl->color[1] = g;
	dl->color[2] = b;
	dl->additive = 1;
}

void
V_AddAdditiveLight(vec3_t org, float intensity, float r, float g, float b)
{
	dlight_t *dl;

	if (r_numdlights >= MAX_DLIGHTS)
	{
		return;
	}

	dl = &r_dlights[r_numdlights++];
	VectorCopy(org, dl->origin);
	dl->intensity = intensity;
	dl->color[0] = r;
	dl->color[1] = g;
	dl->color[2] = b;
	dl->additive = 1;
}

void
V_AddLightStyle(int style, float r, float g, float b)
{
	lightstyle_t *ls;

	if ((style < 0) || (style >= MAX_LIGHTSTYLES))
	{
		Com_Error(ERR_DROP, "Bad light style %i", style);
		return;
	}

	ls = &r_lightstyles[style];

	ls->white = r + g + b;
	ls->rgb[0] = r;
	ls->rgb[1] = g;
	ls->rgb[2] = b;
}

/*
 * Live client lightstyle table, for render paths that bypass
 * V_RenderView (SCR_TimeRefresh_f): V_RenderView publishes this same
 * pointer into every refdef it prepares, and the renderer reads it
 * unconditionally for lit surfaces.
 */
lightstyle_t *
V_GetLightstyles(void)
{
	return r_lightstyles;
}

/*
 * Dev stress particles (cl_testparticles != 0): fill the view with a
 * 16x16 grid per depth layer, scaled to depth so every layer covers the
 * screen. cl_testparticles_count selects the total (2048..8192; above
 * MAX_PARTICLES uses the lazy dev pool). The old test placed particles in
 * a thin forward cylinder that barely registered as a stress load.
 */
static void
V_TestParticles(void)
{
	particle_t *p;
	particle_t *dst = r_particles;
	int i, j;
	int count = MAX_PARTICLES;
	int cell, layer;
	float d, r, u, span_x, span_y;

	if (cl_testparticles_count)
	{
		count = (int)cl_testparticles_count->value;
		if (count < 1)
		{
			count = 1;
		}
		if (count > MAX_STRESS_PARTICLES)
		{
			count = MAX_STRESS_PARTICLES;
		}
	}

	if (count > MAX_PARTICLES)
	{
		if (!r_testparticles_buf)
		{
			size_t sz = (size_t)MAX_STRESS_PARTICLES * sizeof(particle_t);
			r_testparticles_buf = Mem_BufferCreateDynamic(
							"r_testparticles",
							sz, sz,
							TAG_CLIENT);
			r_testparticles = Mem_BufferData(r_testparticles_buf);
		}
		if (r_testparticles)
		{
			dst = r_testparticles;
		}
		else
		{
			count = MAX_PARTICLES;
		}
	}

	r_numparticles = count;

	for (i = 0; i < count; i++)
	{
		cell = i & 255;
		layer = i >> 8;
		/* 16..32 distinct depths; 16x16 grid covers ~80% x ~60% of view. */
		d = 32.0f + (float)(layer % 32) * 14.0f;
		span_x = 0.85f * d;
		span_y = 0.65f * d;
		r = (((float)(cell & 15) - 7.5f) / 7.5f) * span_x;
		u = (((float)((cell >> 4) & 15) - 7.5f) / 7.5f) * span_y;
		p = &dst[i];

		for (j = 0; j < 3; j++)
		{
			p->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * d +
						   cl.v_right[j] * r + cl.v_up[j] * u;
		}

		p->color = 8;
		p->alpha = cl_testparticles->value;
	}
}

/*
 * If cl_testentities is set, create 32 player models
 */
static void
V_TestEntities(void)
{
	int i, j;
	float f, r;
	entity_t *ent;

	r_numentities = 32;
	Mem_Zero(r_entities, sizeof(r_entities));

	for (i = 0; i < r_numentities; i++)
	{
		ent = &r_entities[i];

		r = 64.0f * ((float)(i % 4) - 1.5f);
		f = (float)(64 * (i / 4) + 128);

		for (j = 0; j < 3; j++)
		{
			ent->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * f +
							 cl.v_right[j] * r;
		}

		ent->model = cl.baseclientinfo.model;
		ent->skin = cl.baseclientinfo.skin;
	}
}

/*
 * If cl_testlights is set, create 32 lights models
 */
static void
V_TestLights(void)
{
	int i;

	r_numdlights = 32;
	Mem_Zero(r_dlights, sizeof(r_dlights));

	for (i = 0; i < r_numdlights; i++)
	{
		dlight_t *dl;
		float f, r;
		int j;

		dl = &r_dlights[i];

		r = 64 * ((i % 4) - 1.5f);
		f = 64 * (i / 4.0f) + 128;

		for (j = 0; j < 3; j++)
		{
			dl->origin[j] = cl.refdef.vieworg[j] + cl.v_forward[j] * f +
							cl.v_right[j] * r;
		}

		dl->color[0] = (float)(((i % 6) + 1) & 1);
		dl->color[1] = (float)((((i % 6) + 1) & 2) >> 1);
		dl->color[2] = (float)((((i % 6) + 1) & 4) >> 2);
		dl->intensity = 200;
	}
}

/*
 * Call before entering a new level, or after changing dlls
 */
void
CL_PrepRefresh(void)
{
	char mapname[MAX_QPATH];
	int i;
	char *name;
	float rotate;
	vec3_t axis;
	size_t mapname_len;
#if ENABLE_METRICS
	int mload_t0;
#endif

	if (!cl.configstrings[CS_MODELS + 1][0])
	{
		return;
	}

	/* Model/image (re)registration does blocking SD/VRAM work (notably on
	 * vid_restart); keep the music stream stopped across it. The final
	 * Music_PlayTrack below is deferred and started by Music_Resume. */
	Music_Suspend();

	SCR_AddDirtyPoint(0, 0);
	SCR_AddDirtyPoint(viddef.width - 1, viddef.height - 1);

	/* let the refresher load the map */
	Q_strlcpy(mapname, cl.configstrings[CS_MODELS + 1] + 5, sizeof(mapname)); /* skip "maps/" */
	mapname_len = strlen(mapname);
	if (mapname_len <= 4)
	{
		Com_Error(ERR_DROP, "%s: bad map name", __func__);
		return;
	}
	mapname[mapname_len - 4] = 0; /* cut off ".bsp" */

	/* register models, pics, and skins */
	Com_Printf("Map: %s\r", mapname);
	SCR_UpdateScreen();
	R_BeginRegistration (mapname);

	/* precache status bar pics */
	Com_Printf("pics\r");
	SCR_UpdateScreen();
	SCR_TouchPics();

	CL_RegisterTEntModels();

	num_cl_weaponmodels = 1;
	Q_strlcpy(cl_weaponmodels[0], "weapon.md2",
		sizeof(cl_weaponmodels[0]));

	Com_Printf("models\r");
	SCR_UpdateScreen();

	for (i = 1; i < MAX_MODELS && cl.configstrings[CS_MODELS + i][0]; i++)
	{
		name = cl.configstrings[CS_MODELS + i];

		if (*name == '#')
		{
			/* special player weapon model */
			if (num_cl_weaponmodels < MAX_CLIENTWEAPONMODELS)
			{
				Q_strlcpy(cl_weaponmodels[num_cl_weaponmodels],
						cl.configstrings[CS_MODELS + i] + 1,
						sizeof(cl_weaponmodels[num_cl_weaponmodels]));

				num_cl_weaponmodels++;
			}
		}
		else
		{
			cl.model_draw[i] = R_RegisterModel(cl.configstrings[CS_MODELS + i]);

			if (*name == '*')
			{
				int model_num = (int)strtol(name + 1, NULL, 10);
				if (model_num > 0 && model_num < CM_NumInlineModels())
				{
					cl.model_clip[i] = CM_InlineModel(name);
				}
				else
				{
					cl.model_clip[i] = NULL;
				}
			}
			else
			{
				cl.model_clip[i] = NULL;
			}
		}
	}

	Com_Printf("images\r");
	SCR_UpdateScreen();

	for (i = 1; i < MAX_IMAGES && cl.configstrings[CS_IMAGES + i][0]; i++)
	{
		cl.image_precache[i] = Draw_FindPic(cl.configstrings[CS_IMAGES + i]);
	}

	Com_Printf("clients\r");
	SCR_UpdateScreen();

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		if (cl.configstrings[CS_PLAYERSKINS + i][0])
		{
			CL_ParseClientinfo(i);
		}
	}

	CL_LoadClientinfo(&cl.baseclientinfo, "unnamed\\male/grunt");

	/* The renderer can now free unneeded stuff. Runs BEFORE R_SetSky:
	 * stale VRAM from the previous map is released first, so the sky
	 * faces (uploaded last, ~110KB) don't starve behind it. The sky
	 * images just registered carry the current sequence and are kept. */
#if ENABLE_METRICS
	mload_t0 = Sys_Milliseconds();
#endif
	R_EndRegistration();
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_PHASE, "phase:endreg", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
	mload_t0 = Sys_Milliseconds();
#endif

	/* set sky textures and speed */
	Com_Printf("sky\r");
	SCR_UpdateScreen();
	rotate = (float)strtod(cl.configstrings[CS_SKYROTATE], (char **)NULL);
	sscanf(cl.configstrings[CS_SKYAXIS], "%f %f %f", &axis[0], &axis[1], &axis[2]);
	R_SetSky(cl.configstrings[CS_SKY], rotate, axis);
#if ENABLE_METRICS
	MLOAD_Record(MLOAD_PHASE, "phase:sky", 0,
		(unsigned)(Sys_Milliseconds() - mload_t0));
#endif

	Com_Printf("                                     \r");

	/* clear any lines of console text */
	Con_ClearNotify();

	SCR_UpdateScreen();
	cl.refresh_prepped = true;
	cl.force_refdef = true; /* make sure we have a valid refdef */

	/* start the cd track */
	Music_PlayTrack(cl.configstrings[CS_CDTRACK], true, true);
	Music_Resume();
}

float
CalcFov(float fov_x, float width, float height)
{
	const float pi = (float)M_PI;
	float a;
	float x;

	if ((fov_x < 1.0f) || (fov_x > 179.0f))
	{
		Com_Error(ERR_DROP, "Bad fov: %f", fov_x);
		return 0.0f;
	}

	x = width / tanf(fov_x / 360.0f * pi);
	a = atanf(height / x);

	return a * 360.0f / pi;
}

/* gun frame debugging functions */
static void
V_Gun_Next_f(void)
{
	gun_frame++;
	Com_Printf("frame %i\n", gun_frame);
}

static void
V_Gun_Prev_f(void)
{
	gun_frame--;

	if (gun_frame < 0)
	{
		gun_frame = 0;
	}

	Com_Printf("frame %i\n", gun_frame);
}

static void
V_Gun_Model_f(void)
{
	char name[MAX_QPATH];

	if (Cmd_Argc() != 2)
	{
		gun_model = NULL;
		return;
	}

	Com_sprintf(name, sizeof(name), "models/%s/tris.md2", Cmd_Argv(1));
	gun_model = R_RegisterModel(name);
}

static int
entitycmpfnc(const entity_t *a, const entity_t *b)
{
	/* all other models are sorted by model then skin */
	if (a->model == b->model)
	{
		return (a->skin == b->skin) ? 0 :
			(a->skin > b->skin) ? 1 : -1;
	}
	else
	{
		return (a->model > b->model) ? 1 : -1;
	}
}

static void
V_Render3dCrosshair(void)
{
	trace_t crosshair_trace;
	vec3_t end;

	if(crosshair_3d->value || crosshair_3d_glow->value){
		VectorMA(cl.refdef.vieworg, 8192, cl.v_forward,end);
		crosshair_trace = CL_PMTrace(cl.refdef.vieworg, vec3_origin, vec3_origin, end);

		if(crosshair_3d_glow->value){
			V_AddLight(
				crosshair_trace.endpos,
				crosshair_3d_glow->value,
				crosshair_3d_glow_r->value,
				crosshair_3d_glow_g->value,
				crosshair_3d_glow_b->value
			);
		}

		if(crosshair_3d->value){
			entity_t crosshair_ent = {0};

			crosshair_ent.origin[0] = crosshair_trace.endpos[0];
			crosshair_ent.origin[1] = crosshair_trace.endpos[1];
			crosshair_ent.origin[2] = crosshair_trace.endpos[2];

			crosshair_ent.model = R_RegisterModel("models/crosshair/tris.md2");
			//crosshair_ent.skin = R_RegisterSkin("models/crosshair/skin.pcx");

			AngleVectors2(crosshair_trace.plane.normal, crosshair_ent.angles);
			crosshair_ent.flags = RF_DEPTHHACK | RF_FULLBRIGHT | RF_NOSHADOW;

			V_AddEntity(&crosshair_ent);
		}
	}
}

void
V_RenderView(float stereo_separation)
{
	static float cached_fov_x = 0.0f;
	static float cached_fov_y = 0.0f;
	static int cached_width = 0;
	static int cached_height = 0;

	if (cls.state != ca_active)
	{
		R_EndWorldRenderpass();
		return;
	}

	if (!cl.refresh_prepped)
	{
		R_EndWorldRenderpass();
		return;			// still loading
	}

	if (cl_timedemo->value)
	{
		if (!cl.timedemo_start)
		{
			cl.timedemo_start = Sys_Milliseconds();
		}

		cl.timedemo_frames++;
	}

	/* an invalid frame will just use the exact previous refdef
	   we can't use the old frame if the video mode has changed, though... */
	if (cl.frame.valid && (cl.force_refdef || !cl_paused->value))
	{
		cl.force_refdef = false;

		V_ClearScene();

		/* build a refresh entity list and calc cl.sim*
		   this also calls CL_CalcViewValues which loads
		   v_forward, etc. */
		CL_AddEntities();

		// before changing viewport we should trace the crosshair position
		V_Render3dCrosshair();

		if (cl_testparticles->value)
		{
			V_TestParticles();
		}

		if (cl_testentities->value)
		{
			V_TestEntities();
		}

		if (cl_testlights->value)
		{
			V_TestLights();
		}

		if (cl_testblend->value)
		{
			cl.refdef.blend[0] = 1;
			cl.refdef.blend[1] = 0.5;
			cl.refdef.blend[2] = 0.25;
			cl.refdef.blend[3] = 0.5;
		}

		/* offset vieworg appropriately if
		   we're doing stereo separation */

		if (stereo_separation != 0)
		{
			vec3_t tmp;

			VectorScale(cl.v_right, stereo_separation, tmp);
			VectorAdd(cl.refdef.vieworg, tmp, cl.refdef.vieworg);
		}

		/* never let it sit exactly on a node line, because a water plane can
		   dissapear when viewed with the eye exactly on it. the server protocol
		   only specifies to 1/8 pixel, so add 1/16 in each axis */
		cl.refdef.vieworg[0] += 0.0625f;
		cl.refdef.vieworg[1] += 0.0625f;
		cl.refdef.vieworg[2] += 0.0625f;

		cl.refdef.time = cl.time * 0.001f;

		cl.refdef.areabits = cl.frame.areabits;

		if (!cl_add_entities->value)
		{
			r_numentities = 0;
		}

		if (!cl_add_particles->value && !cl_testparticles->value)
		{
			r_numparticles = 0;
		}

		if (!cl_add_lights->value)
		{
			r_numdlights = 0;
		}

		if (!cl_add_blend->value)
		{
			VectorClear(cl.refdef.blend);
		}

		/* user-scaled screen blend alpha (damage/pickup tint) */
		cl.refdef.blend[3] *= cl_blendalpha->value;

		cl.refdef.num_entities = r_numentities;
		cl.refdef.entities = r_entities;
		cl.refdef.num_particles = r_numparticles;
		cl.refdef.particles =
			(cl_testparticles->value && r_numparticles > MAX_PARTICLES &&
			 r_testparticles) ? r_testparticles : r_particles;
		cl.refdef.num_dlights = r_numdlights;
		cl.refdef.dlights = r_dlights;
		cl.refdef.lightstyles = r_lightstyles;

		cl.refdef.rdflags = cl.frame.playerstate.rdflags;

		/* sort entities for better cache locality */
		qsort(cl.refdef.entities, cl.refdef.num_entities,
				sizeof(cl.refdef.entities[0]), (int (*)(const void *, const void *))
				entitycmpfnc);
	} else if (cl.frame.valid && cl_paused->value && gl_stereo->value) {
		// We need to adjust the refdef in stereo mode when paused.
		vec3_t tmp;
		CL_CalcViewValues();
		VectorScale( cl.v_right, stereo_separation, tmp );
		VectorAdd( cl.refdef.vieworg, tmp, cl.refdef.vieworg );

		cl.refdef.vieworg[0] += 0.0625f;
		cl.refdef.vieworg[1] += 0.0625f;
		cl.refdef.vieworg[2] += 0.0625f;

		cl.refdef.time = cl.time * 0.001f;
	}

	cl.refdef.x = scr_vrect.x;
	cl.refdef.y = scr_vrect.y;
	cl.refdef.width = scr_vrect.width;
	cl.refdef.height = scr_vrect.height;
	if (cl.refdef.fov_x != cached_fov_x ||
		cl.refdef.width != cached_width ||
		cl.refdef.height != cached_height)
	{
		cached_fov_x = cl.refdef.fov_x;
		cached_width = cl.refdef.width;
		cached_height = cl.refdef.height;
		cached_fov_y = CalcFov(cl.refdef.fov_x, (float)cl.refdef.width,
				(float)cl.refdef.height);
	}
	cl.refdef.fov_y = cached_fov_y;

	R_RenderFrame(&cl.refdef);

	if (cl_stats->value)
	{
		Com_Printf("ent:%i  lt:%i  part:%i\n", r_numentities,
				r_numdlights, r_numparticles);
	}

	if (log_stats->value && (log_stats_file != 0))
	{
		Q_FWritef(log_stats_file, "%i,%i,%i,", r_numentities,
				r_numdlights, r_numparticles);
	}

	SCR_AddDirtyPoint(scr_vrect.x, scr_vrect.y);
	SCR_AddDirtyPoint(scr_vrect.x + scr_vrect.width - 1,
			scr_vrect.y + scr_vrect.height - 1);
}

static void
V_Viewpos_f(void)
{
	Com_Printf("position: %i %i %i, angles: %i %i %i\n",
			(int)cl.refdef.vieworg[0], (int)cl.refdef.vieworg[1],
			(int)cl.refdef.vieworg[2],
			(int)cl.refdef.viewangles[PITCH], (int)cl.refdef.viewangles[YAW],
			(int)cl.refdef.viewangles[ROLL]);
}

void
V_Init(void)
{
	Cmd_AddCommand("gun_next", V_Gun_Next_f);
	Cmd_AddCommand("gun_prev", V_Gun_Prev_f);
	Cmd_AddCommand("gun_model", V_Gun_Model_f);

	Cmd_AddCommand("viewpos", V_Viewpos_f);

	V_EnsureParticleBuffer();
}

