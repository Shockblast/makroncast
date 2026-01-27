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
 * NULL FILE
 *
 * =======================================================================
 */

#include "../client/header/client.h"
#include "../client/sound/header/local.h"
#include "../client/sound/header/vorbis.h"

/* ----------------------------------------------------------------- */
/* ----------------------------------------------------------------- */
qboolean snd_is_underwater;
sndstarted_t sound_started = SS_NOT;

/* DUMMY SFX for safety */
static sfx_t known_sfx = { "null_sfx", 0, NULL };

static qboolean S_IsShortSilence(const wavinfo_t *info, const void *raw_data) { return true; }
static qboolean S_IsSilencedMuzzleFlash(const wavinfo_t *info, const void *raw_data, const char *name) { return true; }
static void S_LoadVorbis(const char *path, wavinfo_t *info, void **buffer) {}
static void S_GetVolume(const byte *data, int sound_length, int width, double *sound_volume) {}
static void S_GetStatistics(const byte *data, int sound_length, int width, int channels, double sound_volume, int *begin_length, int *end_length, int *attack_length, int *fade_length) {}
sfxcache_t *S_LoadSound(sfx_t *s) { return NULL; }
static sfx_t *S_FindName(char *name, qboolean create) { return &known_sfx; }
static sfx_t *S_AliasName(char *aliasname, char *truename) { return &known_sfx; }
void S_BeginRegistration(void) {}
sfx_t *S_RegisterSound(const char *name) { return &known_sfx; }
static struct sfx_s *S_RegisterSexedSound(entity_state_t *ent, char *base) { return &known_sfx; }
static qboolean S_HasFreeSpace(void) { return false; }
void S_EndRegistration(void) {}
channel_t *S_PickChannel(int entnum, int entchannel, sfx_t *sfx) { return NULL; }
static playsound_t *S_AllocPlaysound(void) { return NULL; }
static void S_FreePlaysound(playsound_t *ps) {}
void S_IssuePlaysound(playsound_t *ps) {}
void S_StartSound(vec3_t origin, int entnum, int entchannel, sfx_t *sfx, float fvol, float attenuation, float timeofs) {}
void S_StartLocalSound(char *sound) {}
void S_StopAllSounds(void) {}
void S_BuildSoundList(int *sounds) {}
void S_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume) {}
void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up) {}
static void S_Play(void) {}
static void S_SoundList(void) {}
static void S_SoundInfo_f(void) {}
void S_Activate(qboolean active) {}
void S_Init(void) {
	Com_Printf("frequency : 0\n");
	Com_Printf("samples : 0\n");
	Com_Printf("channels : 0\n");
	Com_Printf("Sound Initialization : NULL (Silent Mode)\n");
	sound_started = SS_NULL;
}
void S_Shutdown(void) {
	sound_started = SS_NOT;
}
qboolean GetBSPEntitySoundOrigin(int ent, const vec3_t listener_org, vec3_t org) { return true; }
void GetEntitySoundOrigin(int ent, const vec3_t listener_org, vec3_t org) {}
int S_GetSoundRamStats(void) { return 0; }
void KOS_ClearAudioMemory(void) {}
void S_FreeAllSounds(void) {}
void S_DrawChannelMetrics(void) {}
cvar_t *s_volume;

/* OGG Stubs */
int OGG_Status(void) { return STOP; }
void OGG_InitTrackList(void) {}
void OGG_Init(void) {}
void OGG_PlayTrack(const char* track, qboolean cdtrack, qboolean immediate) {}
void OGG_RecoverState(void) {}
void OGG_SaveState(void) {}
void OGG_Shutdown(void) {}
void OGG_Stop(void) {}
void OGG_Stream(void) {}
void OGG_LoadAsWav(char *filename, wavinfo_t *info, void **buffer) {}
