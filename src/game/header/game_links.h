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
 * Direct links from the game module into the engine.
 *
 * The game and the server are compiled together, so the game calls the
 * engine directly instead of going through a game_import_t interface.
 *
 * =======================================================================
 */

#ifndef MAKRONCAST_GAME_LINKS_H
#define MAKRONCAST_GAME_LINKS_H

/* server-side wrappers replacing the old game_import_t function pointers */
void GAME_Unicast(const edict_t *ent, qboolean reliable);
void GAME_cprintf(const edict_t *ent, int printlevel, const char *fmt, ...);
void GAME_Centerprintf(const edict_t *ent, const char *fmt, ...);
YQ2_ATTR_NORETURN_FUNCPTR void GAME_Error(const char *fmt, ...);
void GAME_setmodel(edict_t *ent, const char *name);
qboolean GAME_inPVS(vec3_t p1, vec3_t p2);
qboolean GAME_inPHS(vec3_t p1, vec3_t p2);
void GAME_Configstring(int index, const char *val);
const char *SV_VMU_GetLightstyle(int style);	/* live CS_LIGHTS+style */
void GAME_StartSound(const edict_t *entity, int channel, int sound_num,
		float volume, float attenuation, float timeofs);
void *GAME_TagMalloc(int size, int tag);
void *GAME_LevelStringAlloc(size_t size);
void GAME_FreeTags(int tag);
void GAME_WriteChar(int c);
void GAME_WriteByte(int c);
void GAME_WriteShort(int c);
void GAME_WriteLong(int c);
void GAME_WriteFloat(float f);
void GAME_WriteString(const char *s);
void GAME_WritePos(const vec3_t pos);
void GAME_WriteDir(const vec3_t dir);
void GAME_WriteAngle(float f);

/* engine functions called directly by the game */
void SV_Multicast(const vec3_t origin, multicast_t to);
void SV_BroadcastPrintf(int level, const char *fmt, ...);
void SV_LinkEdict(edict_t *ent);
void SV_UnlinkEdict(edict_t *ent);
int SV_AreaEdicts(const vec3_t mins, const vec3_t maxs, edict_t **list,
		int maxcount, int areatype);
int SV_PointContents(const vec3_t p);
trace_t SV_Trace(const vec3_t start, const vec3_t mins, const vec3_t maxs,
		const vec3_t end, const edict_t *passent, int contentmask);
int SV_ModelIndex(const char *name);
int SV_SoundIndex(const char *name);
int SV_ImageIndex(const char *name);
void SV_StartSound(const vec3_t origin, const edict_t *entity, int channel,
		int soundindex, float volume, float attenuation, float timeofs);

#endif /* MAKRONCAST_GAME_LINKS_H */
