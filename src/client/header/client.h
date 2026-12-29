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
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307,
 * USA.
 *
 * =======================================================================
 *
 * Main header for the client
 *
 * =======================================================================
 */

#ifndef CL_CLIENT_H
#define CL_CLIENT_H

/* =========== Includes =========== */

#include <math.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <limits.h>

#include "../../common/header/common.h"

#include "../../backends/filesystem/curl/header/download.h"
#include "../sound/header/sound.h"
#include "../../backends/sound/music/music_main.h"
#include "../../backends/video/ref.h"
#include "../../backends/video/vid.h"

#include "screen.h"
#include "keyboard.h"
#include "console.h"

/* =========== Defines =========== */

#define MAX_CLIENTWEAPONMODELS 20
#define	CMD_BACKUP 256

/* the cl_parse_entities must be large enough to hold UPDATE_BACKUP frames of
   entities, so that when a delta compressed message arives from the server
   it can be un-deltad from the original */
#define	MAX_PARSE_ENTITIES	1024

#define MAX_SUSTAINS		32
#define	PARTICLE_GRAVITY 40
#define INSTANT_PARTICLE -10000.0

/* This limit is due to entnums being sent in signed 16-bit */
#define MAX_CL_ENTNUM SHRT_MAX

// Number of entries in server addressbook.
#define NUM_ADDRESSBOOK_ENTRIES 9

/* =========== Typedefs =========== */

typedef struct
{
	qboolean		valid;
	int				serverframe;
	int				servertime;
	int				deltaframe;
	byte			areabits[MAX_MAP_AREAS/8];
	player_state_t	playerstate;
	int				num_entities;
	int				parse_entities;
} frame_t;

typedef struct
{
	entity_state_t	baseline;
	entity_state_t	current;
	entity_state_t	prev;
	int				serverframe;
	int				serverframe_created;
	int				trailcount;
	vec3_t			lerp_origin;
	int				fly_stoptime;
} centity_t;

typedef struct
{
	char	name[MAX_QPATH];
	char	cinfo[MAX_QPATH];
	struct image_s	*skin;
	struct image_s	*icon;
	char	iconname[MAX_QPATH];
	struct model_s	*model;
	struct model_s	*weaponmodel[MAX_CLIENTWEAPONMODELS];
} clientinfo_t;

/* the client_state_t structure is wiped completely at every server map change */
typedef struct
{
	int			timeoutcount;
	int			timedemo_frames;
	int			timedemo_start;
	qboolean	refresh_prepped;
	qboolean	sound_prepped;
	qboolean	force_refdef;
	int			parse_entities;
	usercmd_t	cmd;
	usercmd_t	cmds[CMD_BACKUP];
	int			cmd_time[CMD_BACKUP];
	short		predicted_origins[CMD_BACKUP][3];
	float		predicted_step;
	unsigned	predicted_step_time;
	vec3_t		predicted_origin;
	vec3_t		predicted_angles;
	vec3_t		prediction_error;
	frame_t		frame;
	int			surpressCount;
	frame_t		frames[UPDATE_BACKUP];
	vec3_t		viewangles;
	int			time;
	float		lerpfrac;
	refdef_t	refdef;
	vec3_t		v_forward, v_right, v_up;
	char		layout[1024];
	int			inventory[MAX_ITEMS];
	fileHandle_t cinematic_file;
	int			cinematictime;
	int			cinematicframe;
	unsigned char	cinematicpalette[768];
	qboolean	cinematicpalette_active;
	qboolean	attractloop;
	int			servercount;
	char		gamedir[MAX_QPATH];
	int			playernum;
	float		air_accel;
	char		configstrings[MAX_CONFIGSTRINGS][MAX_QPATH];
	struct model_s	*model_draw[MAX_MODELS];
	struct cmodel_s	*model_clip[MAX_MODELS];
	struct sfx_s	*sound_precache[MAX_SOUNDS];
	struct image_s	*image_precache[MAX_IMAGES];
	clientinfo_t	clientinfo[MAX_CLIENTS];
	clientinfo_t	baseclientinfo;
} client_state_t;

typedef struct
{
	int			down[2];
	unsigned	downtime;
	unsigned	msec;
	int			state;
} kbutton_t;

typedef enum
{
	ca_uninitialized,
	ca_disconnected,
	ca_connecting,
	ca_connected,
	ca_active
} connstate_t;

typedef enum
{
	dl_none,
	dl_model,
	dl_sound,
	dl_skin,
	dl_single
} dltype_t;

typedef enum {key_game, key_console, key_message, key_menu} keydest_t;

typedef struct
{
	connstate_t	state;
	keydest_t	key_dest;
	int			framecount;
	int			realtime;
	float		rframetime;
	float		nframetime;
	float		disable_screen;
	int			disable_servercount;
	char		servername[256];
	float		connect_time;
	int			quakePort;
	netchan_t	netchan;
	int			serverProtocol;
	int			challenge;
	qboolean	forcePacket;
	FILE		*download;
	char		downloadtempname[MAX_OSPATH];
	char		downloadname[MAX_OSPATH];
	int			downloadnumber;
	dltype_t	downloadtype;
	size_t		downloadposition;
	int			downloadpercent;
	qboolean	demorecording;
	qboolean	demowaiting;
	FILE		*demofile;
#ifdef USE_CURL
	dlqueue_t   downloadQueue;
	dlhandle_t  HTTPHandles[MAX_HTTP_HANDLES];
	char	    downloadServer[512];
	char	    downloadServerRetry[512];
	char	    downloadReferer[32];
#endif
} client_static_t;

typedef struct
{
	int		key;
	vec3_t	color;
	vec3_t	origin;
	float	radius;
	float	die;
	float	decay;
	float	minlight;
	int		additive; /* Q3: 1 = ONE,ONE pool, 0 = DST_COLOR,ONE pool */
} cdlight_t;

typedef struct cl_sustain
{
	int			id;
	int			type;
	int			endtime;
	int			nextthink;
	int			thinkinterval;
	vec3_t		org;
	vec3_t		dir;
	int			color;
	int			count;
	int			magnitude;
	void		(*think)(struct cl_sustain *self);
} cl_sustain_t;

typedef struct particle_s
{
	struct particle_s	*next;
	float		time;
	vec3_t		org;
	vec3_t		vel;
	vec3_t		accel;
	float		color;
	float		colorvel;
	float		alpha;
	float		alphavel;
} cparticle_t;

typedef enum
{
	LBL_SDL = 0,
	LBL_XBOX,
	LBL_PLAYSTATION,
	LBL_SWITCH,
	LBL_MAX_COUNT
} gamepad_labels_t;

/* =========== Extern variables =========== */

extern client_state_t	cl;
extern client_static_t	cls;
extern	cdlight_t		cl_dlights[MAX_DLIGHTS];
extern	centity_t		*cl_entities;
extern	int				cl_numentities;
extern	entity_state_t	*cl_parse_entities;
extern	netadr_t		net_from;
extern	sizebuf_t		net_message;

void CL_InvalidateClipModels(void);
void CL_InvalidateDrawModels(void);

extern	char	cl_weaponmodels[MAX_CLIENTWEAPONMODELS][MAX_QPATH];
extern	int		num_cl_weaponmodels;
extern	int		num_power_sounds;

extern int abort_cinematic;
extern qboolean paused_at_load;
extern	kbutton_t in_strafe;
extern	int		gun_frame;
extern	struct model_s	*gun_model;

/* =========== Cvar externs =========== */

/* GL stereo (defined in gl_cvar.c) */
extern cvar_t *gl_stereo;
extern cvar_t *gl_stereo_separation;
extern cvar_t *gl_stereo_convergence;

/* Client cvars (defined in cl_cvar.c) */
extern cvar_t *cl_add_blend;
extern cvar_t *cl_add_entities;
extern cvar_t *cl_add_lights;
extern cvar_t *cl_add_particles;
extern cvar_t *cl_anglespeedkey;
extern cvar_t *cl_audiopaused;
extern cvar_t *cl_centertime;
extern cvar_t *cl_footsteps;
extern cvar_t *cl_forwardspeed;
extern cvar_t *cl_gun;
extern cvar_t *cl_kickangles;
extern cvar_t *cl_laseralpha;
extern cvar_t *cl_lightlevel;
extern cvar_t *cl_limitsparksounds;
extern cvar_t *cl_loadpaused;
extern cvar_t *cl_nodelta;
extern cvar_t *cl_nodownload_list;
extern cvar_t *cl_noskins;
extern cvar_t *cl_paused;
extern cvar_t *cl_unpaused_menus;	/* 1 = menus/console don't pause (live-frame metrics dumps) */
extern cvar_t *cl_status_vmu;	/* 1 = SD load-boundary checkpoints (diagnostics; off by default) */
extern cvar_t *cl_pitchspeed;
extern cvar_t *cl_predict;
extern cvar_t *cl_r1q2_lightstyle;
extern cvar_t *cl_run;
extern cvar_t *cl_showclamp;
extern cvar_t *cl_showfps;
extern cvar_t *cl_shownet;
extern cvar_t *cl_showmiss;
extern cvar_t *cl_showspeed;
extern cvar_t *cl_sidespeed;
extern cvar_t *cl_stats;
extern cvar_t *cl_testblend;
extern cvar_t *cl_testentities;
extern cvar_t *cl_testlights;
extern cvar_t *cl_testparticles;
extern cvar_t *cl_testparticles_count;
extern cvar_t *cl_timeout;
extern cvar_t *cl_unpaused_scvis;
extern cvar_t *cl_upspeed;
extern cvar_t *cl_vwep;
extern cvar_t *cl_yawspeed;

/* Engine-owned cl_* (defined in engine_cvar.c) */
extern cvar_t *cl_timedemo;

/* Metrics stubs (defined in cvars_stub.c) */
#if ENABLE_METRICS
extern cvar_t *cl_metrics_mem;
extern cvar_t *cl_metrics_profiling;
#endif

/* Dangling - referenced by client.h but not yet defined anywhere */
extern cvar_t *cl_blendalpha;

/* Userinfo cvars (defined in cl_cvar.c) */
extern cvar_t *name;
extern cvar_t *skin;
extern cvar_t *rate;
extern cvar_t *fov;
extern cvar_t *hand;
extern cvar_t *gender;
extern cvar_t *gender_auto;
extern cvar_t *windowed_mouse;

/* Crosshair cvars (defined in cl_cvar.c) */
extern cvar_t *crosshair;
extern cvar_t *crosshair_3d;
extern cvar_t *crosshair_3d_glow;
extern cvar_t *crosshair_scale;
extern cvar_t *crosshair_color_r;
extern cvar_t *crosshair_color_g;
extern cvar_t *crosshair_color_b;
extern cvar_t *crosshair_3d_glow_r;
extern cvar_t *crosshair_3d_glow_g;
extern cvar_t *crosshair_3d_glow_b;

/* Screen cvars (defined in cl_cvar.c) */
extern cvar_t *scr_viewsize;
extern cvar_t *scr_padding_x;
extern cvar_t *scr_padding_y;
extern cvar_t *scr_conspeed;
extern cvar_t *scr_centertime;
extern cvar_t *scr_showturtle;
extern cvar_t *scr_showpause;
extern cvar_t *scr_netgraph;
extern cvar_t *scr_timegraph;
extern cvar_t *scr_debuggraph;
extern cvar_t *scr_graphheight;
extern cvar_t *scr_graphscale;
extern cvar_t *scr_graphshift;
extern cvar_t *scr_drawall;
extern cvar_t *r_hudscale;
extern cvar_t *r_consolescale;
extern cvar_t *r_menuscale;
extern cvar_t *r_menu_text_scale;

/* Console cvars (defined in cl_cvar.c) */
extern cvar_t *con_notifytime;

/* Keyboard cvars (defined in cl_cvar.c) */
extern cvar_t *cfg_unbindall;

/* Input/backend cvars (defined elsewhere, extern'd for client access) */
extern cvar_t *lookstrafe;
extern cvar_t *gyro_mode;
extern cvar_t *m_pitch;
extern cvar_t *m_yaw;
extern cvar_t *m_forward;
extern cvar_t *m_side;
extern cvar_t *m_up;
extern cvar_t *freelook;

/* Other cvars */
extern cvar_t *cin_force43;
extern cvar_t *vid_fullscreen;
extern cvar_t *vid_renderer;
extern cvar_t *horplus;
extern cvar_t *rcon_client_password;
extern cvar_t *rcon_address;

/* =========== Function prototypes =========== */

/* Init */
void CL_Cvar_Init(void);
void CL_Init(void);
void CL_InitInput(void);
void V_Init(void);
void M_Init(void);
void SCR_Init(void);

/* Screen / HUD */
void SCR_DrawMemOverlay(void);
void SCR_DrawProfilingOverlay(void);
void FrzReport_Init(void);
void FrzReport_AutoHook(void);
void FrzReport_Flush(void);
void Frz_CrashReport(const char *kind, const char *text);	/* DC debug: one-shot SD crash report (fatal errors) */
/* Map + view context for reports (strong impl in cl_diag.c; metrics.c
 * carries a weak "?" fallback so dedicated builds still link). */
void Metrics_ViewContext(char *map, size_t mapsize, vec3_t org, vec3_t ang);
void CL_AddNetgraph(void);

/* Renderer */
void R_ShutdownImages(void);
void R_FreeAllImages(void);
void Mod_FreeAll(void);

/* View */
extern int r_numparticles;
extern particle_t *r_particles;

void V_RenderView(float stereo_separation);
void V_AddEntity(entity_t *ent);

/* Inline hot-path (CL_AddParticles calls this once per live particle/frame).
 * The buffer is created once by V_EnsureParticleBuffer() in V_Init(). */
static inline void
V_AddParticle(vec3_t org, unsigned int color, float alpha)
{
	particle_t *p;

	if (r_numparticles >= MAX_PARTICLES)
	{
		return;
	}

	p = &r_particles[r_numparticles++];
	VectorCopy(org, p->origin);
	p->color = color;
	p->alpha = alpha;
}

void V_AddLight(vec3_t org, float intensity, float r, float g, float b);
void V_AddAdditiveLight(vec3_t org, float intensity, float r, float g, float b);
void V_AddLightStyle(int style, float r, float g, float b);

lightstyle_t *V_GetLightstyles(void);

/* Client main */
void CL_Quit_f(void);
void CL_FixUpGender(void);
void CL_Disconnect(void);
void CL_Disconnect_f(void);
void CL_DumpCent_f(void);
void CL_PingServers_f(void);
void CL_Snd_Restart_f(void);
void CL_RequestNextDownload(void);
void CL_ResetPrecacheCheck(void);
void CL_Disconnect_f(void);
void CL_Stop_f(void);

/* Client state / connection */
void CL_ClearState(void);
void CL_ReadPackets(void);
void CL_ParseServerMessage(void);
void CL_PrepRefresh(void);
void CL_RegisterSounds(void);

/* Client commands / input */
void CL_RefreshCmd(void);
void CL_SendCmd(void);
void CL_RefreshMove(void);
void CL_CalcViewValues(void);
void CL_PredictMovement(void);
void CL_CheckPredictionError(void);
void IN_CenterView(void);

/* Entities */
centity_t *CL_AllocEntity(int entnum);
void CL_ClearEntities(void);
void CL_AddEntities(void);
void CL_EntityEvent(entity_state_t *ent);

/* DLights */
cdlight_t *CL_AllocDlight(int key);
void CL_RunDLights(void);
void CL_AddDLights(void);

/* Light styles */
void CL_SetLightstyle(int i);
void CL_RunLightStyles(void);
void CL_AddLightStyles(void);

/* Particles / effects */
void CL_ClearEffects(void);
void CL_ClearTEnts(void);
void CL_ClearTEntModels(void);
void CL_AddParticles(void);
void CL_ParseTEnt(void);
void CL_AddMuzzleFlash(void);
void CL_AddMuzzleFlash2(void);
void CL_AddTEnts(void);
void CL_BlasterTrail(vec3_t start, vec3_t end);
void CL_QuadTrail(vec3_t start, vec3_t end);
void CL_RailTrail(vec3_t start, vec3_t end);
void CL_BubbleTrail(vec3_t start, vec3_t end);
void CL_FlagTrail(vec3_t start, vec3_t end, int color);
void CL_IonripperTrail(vec3_t start, vec3_t end);
void CL_BlasterParticles2(vec3_t org, vec3_t dir, unsigned int color);
void CL_BlasterTrail2(vec3_t start, vec3_t end);
void CL_DebugTrail(vec3_t start, vec3_t end);
void CL_SmokeTrail(vec3_t start, vec3_t end, int colorStart, int colorRun, int spacing);
void CL_Flashlight(int ent, vec3_t pos);
void CL_ForceWall(vec3_t start, vec3_t end, int color);
void CL_GenericParticleEffect(vec3_t org, vec3_t dir, int color, int count, int numcolors, int dirspread, float alphavel);
void CL_BubbleTrail2(vec3_t start, vec3_t end, int dist);
void CL_Heatbeam(vec3_t start, vec3_t end);
void CL_ParticleSteamEffect(vec3_t org, vec3_t dir, int color, int count, int magnitude);
void CL_ParticleSteamEffect2(cl_sustain_t *self);
void CL_TrackerTrail(vec3_t start, vec3_t end, int particleColor);
void CL_Tracker_Explode(vec3_t origin);
void CL_TagTrail(vec3_t start, vec3_t end, int color);
void CL_ColorFlash(vec3_t pos, int ent, float intensity, float r, float g, float b);
void CL_Tracker_Shell(vec3_t origin);
void CL_MonsterPlasma_Shell(vec3_t origin);
void CL_ColorExplosionParticles(vec3_t org, int color, int run);
void CL_ParticleSmokeEffect(vec3_t org, vec3_t dir, int color, int count, int magnitude);
void CL_Widowbeamout(cl_sustain_t *self);
void CL_Nukeblast(cl_sustain_t *self);
void CL_WidowSplash(vec3_t org);
void CL_TeleporterParticles(entity_state_t *ent);
void CL_ParticleEffect(vec3_t org, vec3_t dir, int color, int count);
void CL_ParticleEffect2(vec3_t org, vec3_t dir, int color, int count);
void CL_ParticleEffect3(vec3_t org, vec3_t dir, int color, int count);
void CL_RocketTrail(vec3_t start, vec3_t end, centity_t *old);
void CL_DiminishingTrail(vec3_t start, vec3_t end, centity_t *old, int flags);
void CL_FlyEffect(centity_t *ent, vec3_t origin);
void CL_BfgParticles(entity_t *ent);
void CL_TrapParticles(entity_t *ent);
void CL_BigTeleportParticles(vec3_t org);
void CL_SmokeAndFlash(vec3_t origin);
struct sfx_s *CL_RandomFootstepSfx(void);
struct sfx_s *CL_RandomWadeSfx(void);
struct model_s *CL_PowerScreenModel(void);

/* Temporal entities */
void CL_RegisterTEntSounds(void);
void CL_RegisterTEntModels(void);

/* Inventory */
void CL_ParseInventory(void);
void CL_DrawInventory(void);

/* Network */
int CL_MaxClients(void);
void CL_WriteDemoMessage(void);
void CL_LoadClientinfo(clientinfo_t *ci, char *s);
void CL_ParseClientinfo(int player);
void CL_Download_f(void);
qboolean CL_CheckOrDownloadFile(const char *filename);

/* Drawing */
void DrawStringScaled(int x, int y, const char *s, float factor);
void DrawAltStringScaled(int x, int y, const char *s, float factor);

/* Keyboard */
char *Key_KeynumToString(int keynum);
char *Key_KeynumToString_Joy(int key);
int  Key_EnumBindings(int start, const char *binding);
void Key_SetBinding(int keynum, const char *binding);

/* Menu */
void M_Keydown(int key);
qboolean UI_KeyWaitActive(void);
void M_Draw(void);
void M_Menu_Main_f(void);
void M_ForceMenuOff(void);
void M_AddToServerList(netadr_t adr, char *info);

/* Trace */
trace_t CL_PMTrace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end);

#endif
