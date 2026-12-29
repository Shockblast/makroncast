/*
 * Copyright (C) 1997-2005 Id Software, Inc.
 *           (C) 2010 skuller.net
 *           (C) 2005 Stuart Dalton (badcdev@gmail.com)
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
 * This is the OpenAL backend for the Quake II Soundsystem. Most of these
 * functions were optained from the Q2Pro project, and some are from zeq2.
 * We adapted them to work with Yamagi Quake II. The OpenAL backend is
 * split into two layers. This is the upper layer, doing the actual work.
 * The lower layer implements the interface between Q2 and the OpenAL
 * implementation. This backend is overmuch complicated due to the
 * restrictions of the frontend.
 *
 * =======================================================================
 */

#ifdef USE_OPENAL

#include <stdint.h>

#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"
#include "al_common.h"

extern void Music_Stream(void);

/* translates from AL coordinate system to quake */
#define AL_CopyVector(a, b) ((b)[0] = -(a)[1], (b)[1] = (a)[2], (b)[2] = -(a)[0])

// avg US male height / q2PlayerHeight = 1.764f / 56.0f = 0.0315f
// see: https://en.wikipedia.org/wiki/List_of_average_human_height_worldwide
// see: PutClientInServer(edict_t *ent) bbox
#define AL_METER_OF_Q2_UNIT 0.0315f

/* The OpenAL implementation should support
   at least this number of sources */
#define MIN_CHANNELS 16

#define AL_EFX_MAX 1
#define AL_REVERB_SLOT 0

/* Globals */
extern int active_buffers;

/* Locals */
static ALCdevice *al_device = NULL;
static ALCcontext *al_context = NULL;
static cvar_t *al_device_name;
static qboolean streamPlaying;
static ALuint s_srcnums[MAX_CHANNELS - 1];
static int s_framecount;
static qboolean AL_RecoverLostDevice(void);
static ALuint underwaterFilter = 0;
static ALuint occlusionFilter = 0;
#ifdef USE_AL_EFX
static ALuint ReverbEffect[AL_EFX_MAX] = {0};
static ALuint ReverbEffectSlot[AL_EFX_MAX] = {0};
static int lastreverteffect = -1; /* just some invalid index value */
#endif
static qboolean snd_is_underwater_enabled = false;
static qboolean hasAlcExtDisconnect = false;

#ifndef ALC_CONNECTED
#define ALC_CONNECTED 0x313
#endif

/* ----------------------------------------------------------------- */

/*
 * Silence / stop all OpenAL streams
 */
static void
AL_StreamDie(void)
{
	int numBuffers;

	/* openal might not be initialised yet */
	if (!al_device)
	{
		return;
	}

	streamPlaying = false;
	alSourceStop(al_music_source);

	/* Un-queue any buffers, and delete them */
	alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &numBuffers);

	while (numBuffers--)
	{
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
		AL_RemoveBuffer(buffer);
		active_buffers--;
	}

	/* The queue is now empty by construction: reset the manual counter
	 * (ALdc lacks AL_BUFFERS_QUEUED, so MUS_Update trusts it). Without
	 * this, a focus-loss mute (S_Activate(false) on window recreation)
	 * or stopsound nukes the music buffers while the counter still
	 * claims a full queue: MUS_Update never refills, the source plays
	 * empty, ogg_status stays PLAY and Music_PlayTrack early-returns
	 * forever -> permanent silence after vid_restart. */
	al_music_queued = 0;
}

/*
 * Updates stream sources by removing all played
 * buffers and restarting playback if necessary.
 */
static void
AL_StreamUpdate(void)
{
	int numBuffers;
	ALint state;

	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);

	if (state == AL_STOPPED)
	{
		streamPlaying = false;
		/* If stopped, all buffers in the queue are processed/old. Purge them to prevent looping. */
		alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &numBuffers);
	}
	else
	{
		if (state == AL_PLAYING)
		{
			streamPlaying = true;
		}
		/* Only un-queue actually finished buffers. */
		alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &numBuffers);
	}

	while (numBuffers--)
	{
		ALuint buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &buffer);
		alDeleteBuffers(1, &buffer);
		AL_RemoveBuffer(buffer);
		active_buffers--;
		if (al_music_queued > 0)
			al_music_queued--;
	}

	/* Start the al_music_source playing if necessary */
	alGetSourcei(al_music_source, AL_BUFFERS_QUEUED, &numBuffers);

	if (!streamPlaying && numBuffers)
	{
		alSourcePlay(al_music_source);
		streamPlaying = true;
	}
}

/* ----------------------------------------------------------------- */

#ifdef USE_AL_EFX
static EFXEAXREVERBPROPERTIES ReverbPresets[] = {
	EFX_REVERB_PRESET_GENERIC,
	EFX_REVERB_PRESET_PADDEDCELL,
	EFX_REVERB_PRESET_ROOM,
	EFX_REVERB_PRESET_BATHROOM,
	EFX_REVERB_PRESET_LIVINGROOM,
	EFX_REVERB_PRESET_STONEROOM,
	EFX_REVERB_PRESET_AUDITORIUM,
	EFX_REVERB_PRESET_CONCERTHALL,
	EFX_REVERB_PRESET_CAVE,
	EFX_REVERB_PRESET_ARENA,
	EFX_REVERB_PRESET_HANGAR,
	EFX_REVERB_PRESET_CARPETEDHALLWAY,
	EFX_REVERB_PRESET_HALLWAY,
	EFX_REVERB_PRESET_STONECORRIDOR,
	EFX_REVERB_PRESET_ALLEY,
	EFX_REVERB_PRESET_FOREST,
	EFX_REVERB_PRESET_CITY,
	EFX_REVERB_PRESET_MOUNTAINS,
	EFX_REVERB_PRESET_QUARRY,
	EFX_REVERB_PRESET_PLAIN,
	EFX_REVERB_PRESET_PARKINGLOT,
	EFX_REVERB_PRESET_SEWERPIPE,
	EFX_REVERB_PRESET_UNDERWATER,
	EFX_REVERB_PRESET_DRUGGED,
	EFX_REVERB_PRESET_DIZZY,
	EFX_REVERB_PRESET_PSYCHOTIC,
	EFX_REVERB_PRESET_CASTLE_SMALLROOM,
	EFX_REVERB_PRESET_CASTLE_SHORTPASSAGE,
	EFX_REVERB_PRESET_CASTLE_MEDIUMROOM,
	EFX_REVERB_PRESET_CASTLE_LARGEROOM,
	EFX_REVERB_PRESET_CASTLE_LONGPASSAGE,
	EFX_REVERB_PRESET_CASTLE_HALL,
	EFX_REVERB_PRESET_CASTLE_CUPBOARD,
	EFX_REVERB_PRESET_CASTLE_COURTYARD,
	EFX_REVERB_PRESET_CASTLE_ALCOVE,
	EFX_REVERB_PRESET_FACTORY_SMALLROOM,
	EFX_REVERB_PRESET_FACTORY_SHORTPASSAGE,
	EFX_REVERB_PRESET_FACTORY_MEDIUMROOM,
	EFX_REVERB_PRESET_FACTORY_LARGEROOM,
	EFX_REVERB_PRESET_FACTORY_LONGPASSAGE,
	EFX_REVERB_PRESET_FACTORY_HALL,
	EFX_REVERB_PRESET_FACTORY_CUPBOARD,
	EFX_REVERB_PRESET_FACTORY_COURTYARD,
	EFX_REVERB_PRESET_FACTORY_ALCOVE,
	EFX_REVERB_PRESET_ICEPALACE_SMALLROOM,
	EFX_REVERB_PRESET_ICEPALACE_SHORTPASSAGE,
	EFX_REVERB_PRESET_ICEPALACE_MEDIUMROOM,
	EFX_REVERB_PRESET_ICEPALACE_LARGEROOM,
	EFX_REVERB_PRESET_ICEPALACE_LONGPASSAGE,
	EFX_REVERB_PRESET_ICEPALACE_HALL,
	EFX_REVERB_PRESET_ICEPALACE_CUPBOARD,
	EFX_REVERB_PRESET_ICEPALACE_COURTYARD,
	EFX_REVERB_PRESET_ICEPALACE_ALCOVE,
	EFX_REVERB_PRESET_SPACESTATION_SMALLROOM,
	EFX_REVERB_PRESET_SPACESTATION_SHORTPASSAGE,
	EFX_REVERB_PRESET_SPACESTATION_MEDIUMROOM,
	EFX_REVERB_PRESET_SPACESTATION_LARGEROOM,
	EFX_REVERB_PRESET_SPACESTATION_LONGPASSAGE,
	EFX_REVERB_PRESET_SPACESTATION_HALL,
	EFX_REVERB_PRESET_SPACESTATION_CUPBOARD,
	EFX_REVERB_PRESET_SPACESTATION_ALCOVE,
	EFX_REVERB_PRESET_WOODEN_SMALLROOM,
	EFX_REVERB_PRESET_WOODEN_SHORTPASSAGE,
	EFX_REVERB_PRESET_WOODEN_MEDIUMROOM,
	EFX_REVERB_PRESET_WOODEN_LARGEROOM,
	EFX_REVERB_PRESET_WOODEN_LONGPASSAGE,
	EFX_REVERB_PRESET_WOODEN_HALL,
	EFX_REVERB_PRESET_WOODEN_CUPBOARD,
	EFX_REVERB_PRESET_WOODEN_COURTYARD,
	EFX_REVERB_PRESET_WOODEN_ALCOVE,
	EFX_REVERB_PRESET_SPORT_EMPTYSTADIUM,
	EFX_REVERB_PRESET_SPORT_SQUASHCOURT,
	EFX_REVERB_PRESET_SPORT_SMALLSWIMMINGPOOL,
	EFX_REVERB_PRESET_SPORT_LARGESWIMMINGPOOL,
	EFX_REVERB_PRESET_SPORT_GYMNASIUM,
	EFX_REVERB_PRESET_SPORT_FULLSTADIUM,
	EFX_REVERB_PRESET_SPORT_STADIUMTANNOY,
	EFX_REVERB_PRESET_PREFAB_WORKSHOP,
	EFX_REVERB_PRESET_PREFAB_SCHOOLROOM,
	EFX_REVERB_PRESET_PREFAB_PRACTISEROOM,
	EFX_REVERB_PRESET_PREFAB_OUTHOUSE,
	EFX_REVERB_PRESET_PREFAB_CARAVAN,
	EFX_REVERB_PRESET_DOME_TOMB,
	EFX_REVERB_PRESET_PIPE_SMALL,
	EFX_REVERB_PRESET_DOME_SAINTPAULS,
	EFX_REVERB_PRESET_PIPE_LONGTHIN,
	EFX_REVERB_PRESET_PIPE_LARGE,
	EFX_REVERB_PRESET_PIPE_RESONANT,
	EFX_REVERB_PRESET_OUTDOORS_BACKYARD,
	EFX_REVERB_PRESET_OUTDOORS_ROLLINGPLAINS,
	EFX_REVERB_PRESET_OUTDOORS_DEEPCANYON,
	EFX_REVERB_PRESET_OUTDOORS_CREEK,
	EFX_REVERB_PRESET_OUTDOORS_VALLEY,
	EFX_REVERB_PRESET_MOOD_HEAVEN,
	EFX_REVERB_PRESET_MOOD_HELL,
	EFX_REVERB_PRESET_MOOD_MEMORY,
	EFX_REVERB_PRESET_DRIVING_COMMENTATOR,
	EFX_REVERB_PRESET_DRIVING_PITGARAGE,
	EFX_REVERB_PRESET_DRIVING_INCAR_RACER,
	EFX_REVERB_PRESET_DRIVING_INCAR_SPORTS,
	EFX_REVERB_PRESET_DRIVING_INCAR_LUXURY,
	EFX_REVERB_PRESET_DRIVING_FULLGRANDSTAND,
	EFX_REVERB_PRESET_DRIVING_EMPTYGRANDSTAND,
	EFX_REVERB_PRESET_DRIVING_TUNNEL,
	EFX_REVERB_PRESET_CITY_STREETS,
	EFX_REVERB_PRESET_CITY_SUBWAY,
	EFX_REVERB_PRESET_CITY_MUSEUM,
	EFX_REVERB_PRESET_CITY_LIBRARY,
	EFX_REVERB_PRESET_CITY_UNDERPASS,
	EFX_REVERB_PRESET_CITY_ABANDONED,
	EFX_REVERB_PRESET_DUSTYROOM,
	EFX_REVERB_PRESET_CHAPEL,
	EFX_REVERB_PRESET_SMALLWATERROOM
};

#define EFX_REVERB_SIZE ARRLEN(ReverbPresets)

static char ReverbPresetsNames[][32] = {
	"Generic",
	"Padded Cell",
	"Room",
	"Bathroom",
	"LivingRoom",
	"StoneRoom",
	"Auditorium",
	"ConcertHall",
	"Cave",
	"Arena",
	"Hangar",
	"Carpeted Hallway",
	"Hallway",
	"Stone Corridor",
	"Alley",
	"Forest",
	"City",
	"Mountains",
	"Quarry",
	"Plain",
	"Parking Lot",
	"Sewer Pipe",
	"Underwater",
	"Drugged",
	"Dizzy",
	"Psychotic",
	"Castle Small Room",
	"Castle Short Passage",
	"Castle Medium Room",
	"Castle Large Room",
	"Castle Long Passage",
	"Castle Hall",
	"Castle Cupboard",
	"Castle Courtyard",
	"Castle Alcove",
	"Factory Small Room",
	"Factory Short Passage",
	"Factory Medium Room",
	"Factory Large Room",
	"Factory Long Passage",
	"Factory Hall",
	"Factory Cupboard",
	"Factory Courtyard",
	"Factory Alcove",
	"Icepalace Small Room",
	"Icepalace Short Passage",
	"Icepalace Medium Room",
	"Icepalace Large Room",
	"Icepalace Long Passage",
	"Icepalace Hall",
	"Icepalace Cupboard",
	"Icepalace Courtyard",
	"Icepalace Alcove",
	"Spacestation Small Room",
	"Spacestation Short Passage",
	"Spacestation Medium Room",
	"Spacestation Large Room",
	"Spacestation Long Passage",
	"Spacestation Hall",
	"Spacestation Cupboard",
	"Spacestation Alcove",
	"Wooden Small Room",
	"Wooden Short Passage",
	"Wooden Medium Room",
	"Wooden Large Room",
	"Wooden Long Passage",
	"Wooden Hall",
	"Wooden Cupboard",
	"Wooden CourtYard",
	"Wooden Alcove",
	"Sport Empty Stadium",
	"Sport Squash Court",
	"Sport Small Swimming Pool",
	"Sport Large Swimming Pool",
	"Sport Gymnasium",
	"Sport Full Stadium",
	"Sport Stadium Tannoy",
	"Prefab Workshop",
	"Prefab School Room",
	"Prefab Practise Room",
	"Prefab Outhouse",
	"Prefab Caravan",
	"Dome Tomb",
	"Pipe Small",
	"Dome Saintpauls",
	"Pipe Longthin",
	"Pipe Large",
	"Pipe Resonant",
	"Outdoors Backyard",
	"Outdoors Rolling Plains",
	"Outdoors Deep Canyon",
	"Outdoors Creek",
	"Outdoors Valley",
	"Mood Heaven",
	"Mood Hell",
	"Mood Memory",
	"Driving Commentator",
	"Driving Pit Garage",
	"Driving Incar Racer",
	"Driving Incar Sports",
	"Driving Incar Luxury",
	"Driving Full Grandstand",
	"Driving Empty Grandstand",
	"Driving Tunnel",
	"City Streets",
	"City Subway",
	"City Museum",
	"City Library",
	"City Underpass",
	"City Abandoned",
	"Dusty Room",
	"Chapel",
	"Smallwater Room"
};
#endif

/*
 * Update reverb setting without apply
 */
#ifdef USE_AL_EFX
static void
AL_SetReverb(int reverb_effect)
{
	EFXEAXREVERBPROPERTIES reverb;

	if (reverb_effect == lastreverteffect ||
		reverb_effect < 0 ||
		reverb_effect >= EFX_REVERB_SIZE)
	{
		return;
	}

	reverb = ReverbPresets[reverb_effect];
	lastreverteffect = reverb_effect;

	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_DENSITY, reverb.flDensity);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_DIFFUSION, reverb.flDiffusion);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_GAIN, reverb.flGain);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_GAINHF, reverb.flGainHF);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_DECAY_TIME, reverb.flDecayTime);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_DECAY_HFRATIO, reverb.flDecayHFRatio);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_REFLECTIONS_GAIN, reverb.flReflectionsGain);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_REFLECTIONS_DELAY, reverb.flReflectionsDelay);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_LATE_REVERB_GAIN, reverb.flLateReverbGain);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_LATE_REVERB_DELAY, reverb.flLateReverbDelay);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_AIR_ABSORPTION_GAINHF, reverb.flAirAbsorptionGainHF);
	alEffectf(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_ROOM_ROLLOFF_FACTOR, reverb.flRoomRolloffFactor);
	alEffecti(ReverbEffect[AL_REVERB_SLOT], AL_REVERB_DECAY_HFLIMIT, reverb.iDecayHFLimit);

	alAuxiliaryEffectSloti(ReverbEffectSlot[AL_REVERB_SLOT],
		AL_EFFECTSLOT_EFFECT, ReverbEffect[AL_REVERB_SLOT]);
}
#else
static void AL_SetReverb(int reverb_effect) {}
static void AL_ApplyReverb(void) {}
#endif

/*
 * Apply Reverb effect
 */
#ifdef USE_AL_EFX
static void
AL_ApplyReverb(void)
{
	vec3_t mins = {0, 0, 0}, maxs = {0, 0, 0};
	vec3_t direction[6] = {
		{1000000, 0, 0}, /* forward */
		{-1000000, 0, 0}, /* backward */
		{0, 1000000, 0}, /* left */
		{0, -1000000, 0}, /* right */
		{ 0, 0, 1000000 }, /* up */
		{ 0, 0, -1000000 }, /* down */
	};
	float average = 0;
	int i;

	if (ReverbEffect[AL_REVERB_SLOT] == 0)
		return;

	for (i=0; i < 6; i++)
	{
		trace_t trace;
		vec3_t length;

		trace = CM_BoxTrace(listener_origin, direction[i], mins, maxs, 0, MASK_DEADSOLID);
		VectorSubtract(trace.endpos, listener_origin, length);
		average += VectorLength(length);
	}

	/* Use five as down is near to us */
	average /= 5;

	if (average < 100)
		AL_SetReverb(41);
	else if (average < 200)
		AL_SetReverb(26);
	else if (average < 330)
		AL_SetReverb(5);
	else if (average < 450)
		AL_SetReverb(12);
	else if (average < 650)
		AL_SetReverb(18);
	else
		AL_SetReverb(17);
}
#endif

/*
 * Performance stereo spatialization
 * of a channel in the frontends
 * sense.
 */
static void
AL_Spatialize(channel_t *ch)
{
	vec3_t origin;
	vec3_t velocity;

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		/* from view entity (player) => nothing to do,
		 * position is still (0,0,0) and relative,
		 * as set in AL_PlayChannel() */

		return;
	}
	else if (ch->fixed_origin)
	{
		VectorCopy(ch->origin, origin);
		alSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(origin));
		return;
	}
	else
	{
#ifdef USE_AL_EFX
		qboolean source_occluded = false;
		qboolean reverb_enabled = false;
#endif

		GetEntitySoundOrigin(ch->entnum, listener_origin, origin);
		alSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(origin));

		if (s_doppler->value) {
			CL_GetEntitySoundVelocity(ch->entnum, velocity);
			VectorScale(velocity, AL_METER_OF_Q2_UNIT, velocity);
			alSource3f(ch->srcnum, AL_VELOCITY, AL_UnpackVector(velocity));
		}

#ifdef USE_AL_EFX
		if (!snd_is_underwater &&
			s_occlusion_strength->value &&
			occlusionFilter != 0)
		{
			trace_t trace;
			vec3_t mins = { 0, 0, 0 }, maxs = { 0, 0, 0 };

			trace = CM_BoxTrace(origin, listener_origin, mins, maxs, 0, MASK_PLAYERSOLID);
			if (trace.fraction < 1.0 &&
				!(ch->entnum == -1 || ch->entnum == cl.playernum + 1 || !ch->dist_mult)
			)
			{
				vec3_t distance;
				float dist;
				float final;
				float gain_hf;

				VectorSubtract(origin, listener_origin, distance);
				dist = VectorLength(distance);

				final = 1.0 - ((dist / 1000) * (1.0 - s_occlusion_strength->value));

				alSourcef(ch->srcnum, AL_GAIN, Q_min(Q_max(final, 0), 1));

				/* Scale high-frequency attenuation with distance.
				   Preserve enough HF content for HRTF spatial cues */
				gain_hf = 1.0f - (0.5f * s_occlusion_strength->value *
					Q_min(dist / 1000.0f, 1.0f));
				gain_hf = Q_min(Q_max(gain_hf, AL_LOWPASS_MIN_GAINHF),
					AL_LOWPASS_MAX_GAINHF);
				alFilterf(occlusionFilter, AL_LOWPASS_GAINHF, gain_hf);

				alSourcei(ch->srcnum, AL_DIRECT_FILTER, occlusionFilter);

				source_occluded = true;
			}
		}

		if (!source_occluded)
		{
			/* Remove filter */
			if (!snd_is_underwater)
				alSourcei(ch->srcnum, AL_DIRECT_FILTER, 0) ;

			if(s_reverb_preset->value != -1) /* Non Disabled reverb */
			{
				/* Apply reverb effect */
				alSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER,
					ReverbEffectSlot[AL_REVERB_SLOT], 0, AL_FILTER_NULL);
				reverb_enabled = true;
			}
		}

		if (!reverb_enabled)
		{
			/* Disable filtering */
			alSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER,
				0, 0, AL_FILTER_NULL);
		}
#endif

		return;
	}
}

/*
 * Plays a channel (in the frontends
 * sense) with OpenAL.
 */
void
AL_PlayChannel(channel_t *ch)
{
	sfxcache_t *sc;
	float vol;

	/* Debug */
	if (s_show->value > 1)
	{
		Com_Printf("%s: %s\n", __func__, ch->sfx->name);
	}

	/* Clamp volume */
	vol = ch->oal_vol;

	if (vol > 1.0f)
	{
		vol = 1.0f;
	}

	sc = ch->sfx->cache;
	ch->srcnum = s_srcnums[ch - channels];

	alGetError();
	alSourcef(ch->srcnum, AL_REFERENCE_DISTANCE, SOUND_FULLVOLUME);
	alSourcef(ch->srcnum, AL_MAX_DISTANCE, 8192);
	alSourcef(ch->srcnum, AL_ROLLOFF_FACTOR, ch->dist_mult * (8192 - SOUND_FULLVOLUME));
	alSourcef(ch->srcnum, AL_GAIN, vol);
 	alSourcei(ch->srcnum, AL_BUFFER, sc->bufnum);
	alSourcei(ch->srcnum, AL_LOOPING, ch->autosound ? AL_TRUE : AL_FALSE);

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		/* anything coming from the view entity will always
		 * be full volume and at the listeners position */
		alSource3f(ch->srcnum, AL_POSITION, 0.0f, 0.0f, 0.0f);
		alSourcei(ch->srcnum, AL_SOURCE_RELATIVE, AL_TRUE);
	}
	else
	{
		/* all other sources are *not* relative */
		alSourcei(ch->srcnum, AL_SOURCE_RELATIVE, AL_FALSE);
	}


	/* Spatialize it */
	AL_Spatialize(ch);

	/* Play it */
	alSourcePlay(ch->srcnum);

	/* Do not play broken channels */
	if (alGetError() != AL_NO_ERROR)
	{
		AL_StopChannel(ch);
	}
}

/*
 * Stops playback of a "channel"
 * in the frontends sense.
 */
void
AL_StopChannel(channel_t *ch)
{
	/* Debug output */
	if (s_show->value > 1)
	{
		Com_Printf("%s: %s\n", __func__, ch->sfx->name);
	}

	/* stop it */
	alSourceStop(ch->srcnum);
	alSourcei(ch->srcnum, AL_BUFFER, AL_NONE);
	Mem_Zero(ch, sizeof(*ch));
}

/*
 * Stops playback of all channels.
 */
void
AL_StopAllChannels(void)
{
	int i;
	channel_t *ch;

	ch = channels;

	/* It doesn't matter if a channel
	   is active or not. */
	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx)
		{
			continue;
		}

		AL_StopChannel(ch);
	}

	s_rawend = 0;

	/* Remove all pending samples */
	AL_StreamDie();
}

/* ----------------------------------------------------------------- */

/*
 * Returns the channel which contains
 * the looping sound for the entity
 * "entnum".
 */
static channel_t *
AL_FindLoopingSound(int entnum, sfx_t *sfx)
{
	int i;
	channel_t *ch;

	ch = channels;

	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx)
		{
			continue;
		}

		if (!ch->autosound)
		{
			continue;
		}

		if (ch->entnum != entnum)
		{
			continue;
		}

		if (ch->sfx != sfx)
		{
			continue;
		}

		return ch;
	}

	return NULL;
}

/*
 * Plays an looping sound with OpenAL
 */
static void
AL_AddLoopSounds(void)
{
	int i;
	int sounds[MAX_EDICTS];

	if ((cls.state != ca_active) || (cl_paused->value && cl_audiopaused->value) || !s_ambient->value)
	{
		return;
	}

	Mem_Zero(&sounds, sizeof(int) * MAX_EDICTS);
	S_BuildSoundList(sounds);

	for (i = 0; i < cl.frame.num_entities && i < MAX_EDICTS; i++)
	{
		channel_t *ch;
		sfx_t *sfx;
		sfxcache_t *sc;
		int num;
		entity_state_t *ent;

		if (!sounds[i])
		{
			continue;
		}

		sfx = cl.sound_precache[sounds[i]];

		if (!sfx)
		{
			continue; /* bad sound effect */
		}

		sc = sfx->cache;

		if (!sc)
		{
			continue;
		}

		num = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		ent = &cl_parse_entities[num];

		ch = AL_FindLoopingSound(ent->number, sfx);

		if (ch)
		{
			ch->autoframe = s_framecount;
			ch->end = paintedtime + sc->length;
			continue;
		}

		/* allocate a channel */
		ch = S_PickChannel(0, 0);

		if (!ch)
		{
			continue;
		}

		ch->autosound = true; /* remove next frame */
		ch->autoframe = s_framecount;
		ch->sfx = sfx;
		ch->entnum = ent->number;
		ch->master_vol = 1;
		ch->dist_mult = SOUND_LOOPATTENUATE;
		ch->end = paintedtime + sc->length;

		/* it seems like looped sounds are always played at full volume
		 * see SDL_AddLoopSounds() which calls SDL_SpatializeOrigin() with volume 255.0f
		 * so set it to full volume (1.0 * s_volume). */
		ch->oal_vol = s_volume->value;

		AL_PlayChannel(ch);
	}
}

/*
 * Starts all pending playsounds.
 */
static void
AL_IssuePlaysounds(void)
{
	playsound_t *ps;

	/* start any playsounds */
	while (1)
	{
		ps = s_pendingplays.next;

		if (ps == &s_pendingplays)
		{
			break; /* no more pending sounds */
		}

		if (ps->begin > paintedtime)
		{
			break;
		}

		S_IssuePlaysound(ps);
	}
}

/*
 * Kills all raw samples still in flight.
 * This is used to stop music playback
 * when silence is triggered.
 */
void
AL_UnqueueRawSamples(void)
{
	AL_StreamDie();
}

static void
AL_UpdateReverb(void)
{
#ifdef USE_AL_EFX
	int reverb_effect;

	if (!s_reverb_preset->modified)
	{
		return;
	}

	s_reverb_preset->modified = false;

	reverb_effect = s_reverb_preset->value;

	if (reverb_effect == -2)
	{
		Com_Printf("Reverb set to: AUTO\n");
		return;
	}
	else if (reverb_effect == -1)
	{
		Com_Printf("Reverb set to: Disabled\n");
		return;
	}
	/* We have only EFX_REVERB_SIZE(113) effects */
	else if (reverb_effect >= 0 && reverb_effect < EFX_REVERB_SIZE)
	{
		Com_Printf("Reverb set to: %s\n", ReverbPresetsNames[reverb_effect]);

		AL_SetReverb(reverb_effect);
	}
	else
	{
		int i;
		Com_Printf("Uknown reverb effect, supported:\n-2: Auto\n-1: Disabled\n");
		for (i = 0; i < EFX_REVERB_SIZE; i++)
		{
			Com_Printf("%d: %s\n", i, ReverbPresetsNames[i]);
		}
	}
#endif
}

static void
AL_UpdateUnderwater(void)
{
#ifdef USE_AL_EFX
	int i;
	float gain_hf;
	qboolean update = false;
	ALuint filter;

	if (underwaterFilter == 0) {
		return;
	}

	if (s_underwater->modified) {
		update = true;
		s_underwater->modified = false;
		snd_is_underwater_enabled = ((int)s_underwater->value != 0);
	}

	if (s_underwater_gain_hf->modified) {
		update = true;
		s_underwater_gain_hf->modified = false;
	}

	if (!update) {
		return;
	}

	gain_hf = s_underwater_gain_hf->value;

	if (gain_hf < AL_LOWPASS_MIN_GAINHF) {
		gain_hf = AL_LOWPASS_MIN_GAINHF;
	}

	if (gain_hf > AL_LOWPASS_MAX_GAINHF) {
		gain_hf = AL_LOWPASS_MAX_GAINHF;
	}

	alFilterf(underwaterFilter, AL_LOWPASS_GAINHF, gain_hf);

	if (snd_is_underwater_enabled && snd_is_underwater) {
		filter = underwaterFilter;
	} else {
		filter = 0;
	}

	for (i = 0; i < s_numchannels; ++i) {
		alSourcei(s_srcnums[i], AL_DIRECT_FILTER, filter);
	}
#endif
}

/*
 * Main update function. Called every frame,
 * performes all necessary calculations.
 */
static void
AL_PrintChannel(const channel_t *ch)
{
	const char *name = ch->sfx->name;
	char adpcm[128];

	/* The resident data may come from a pre-cooked .adpcm twin
	 * while the channel keeps the requested name. */
	if (ch->sfx->cache && ch->sfx->cache->format == ADPCM_FORMAT)
	{
		COM_StripExtension(ch->sfx->name, adpcm);
		Q_strlcat(adpcm, ".adpcm", sizeof(adpcm));
		name = adpcm;
	}

	Com_Printf("%3i %s\n", ch->master_vol, name);
}

void
AL_Platform_Update(void)
{
	int i;
	channel_t *ch;
	vec3_t listener_velocity;

	paintedtime = cls.realtime;

	/* Do nothing if we aren't connected to a output device. */
	if (!AL_RecoverLostDevice()) {
		return;
	}

	if (s_reverb_preset->value == -2)
	{
		AL_ApplyReverb();
	}
	else if (s_reverb_preset->value >= 0)
	{
		AL_SetReverb(s_reverb_preset->value);
	}

	if (s_doppler->value) {
		CL_GetViewVelocity(listener_velocity);
		VectorScale(listener_velocity, AL_METER_OF_Q2_UNIT, listener_velocity);
		alListener3f(AL_VELOCITY, AL_UnpackVector(listener_velocity));
	}

	/* update spatialization for dynamic sounds */
	ch = channels;

	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx)
		{
			continue;
		}

		if (s_show->value)
		{
			AL_PrintChannel(ch);
		}

		if (ch->autosound)
		{
			/* autosounds are regenerated fresh each frame */
			if (ch->autoframe != s_framecount)
			{
				AL_StopChannel(ch);
				continue;
			}
		}
		else
		{
			ALenum state;

			alGetError();
			alGetSourcei(ch->srcnum, AL_SOURCE_STATE, &state);

			if ((alGetError() != AL_NO_ERROR) || (state == AL_STOPPED))
			{
				AL_StopChannel(ch);
				continue;
			}
		}

		/* respatialize channel */
		AL_Spatialize(ch);
	}

	s_framecount++;

	/* add loopsounds */
	AL_AddLoopSounds();

	/* add music */
	Music_Stream();

	AL_StreamUpdate();
	AL_IssuePlaysounds();

	AL_UpdateUnderwater();
	AL_UpdateReverb();
}

/* ----------------------------------------------------------------- */

/*
 * Enables underwater effect
 */
void
AL_Underwater(void)
{
	int i;

	if (sound_started == SS_NOT || !snd_is_underwater_enabled)
	{
		return;
	}

	if (underwaterFilter == 0)
		return;

	/* Apply to all sources */
	for (i = 0; i < s_numchannels; i++)
	{
#ifdef USE_AL_EFX
		alSourcei(s_srcnums[i], AL_DIRECT_FILTER, underwaterFilter);
#endif
	}

	AL_SetReverb(22);
}

/*
 * Disables the underwater effect
 */
void
AL_Overwater(void)
{
	int i;

	if (sound_started == SS_NOT || !snd_is_underwater_enabled)
	{
		return;
	}

	if (underwaterFilter == 0)
	{
		return;
	}

	/* Apply to all sources */
	for (i = 0; i < s_numchannels; i++)
	{
#ifdef USE_AL_EFX
		alSourcei(s_srcnums[i], AL_DIRECT_FILTER, AL_FILTER_NULL);
#endif
	}

	AL_SetReverb(s_reverb_preset->value);
}

/* ----------------------------------------------------------------- */

/*
 * Set up the stream sources
 */
static void
AL_InitStreamSource(void)
{
 	alSource3f(al_music_source, AL_POSITION, 0.0, 0.0, 0.0);
	alSource3f(al_music_source, AL_VELOCITY, 0.0, 0.0, 0.0);
	alSource3f(al_music_source, AL_DIRECTION, 0.0, 0.0, 0.0);
	alSourcef(al_music_source, AL_ROLLOFF_FACTOR, 0.0);
	alSourcei(al_music_source, AL_BUFFER, 0);
	alSourcei(al_music_source, AL_LOOPING, AL_FALSE);
	alSourcei(al_music_source, AL_SOURCE_RELATIVE, AL_TRUE);
}

#ifdef USE_AL_EFX
static qboolean
AL_Efx_Enabled(void)
{
	if (alAuxiliaryEffectSloti &&
		alDeleteAuxiliaryEffectSlots &&
		alDeleteEffects &&
		alDeleteFilters &&
		alEffectf &&
		alEffecti &&
		alFilterf &&
		alFilteri &&
		alGenAuxiliaryEffectSlots &&
		alGenEffects &&
		alGenFilters)
		return true;
	return false;
}
#endif

/*
 * Set up the underwater filter
 */
static void
AL_InitUnderwaterFilter(void)
{
	underwaterFilter = 0;

#ifdef USE_AL_EFX
	if (!AL_Efx_Enabled())
		return;

	/* Generate a filter */
	alGenFilters(1, &underwaterFilter);

	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Couldn't generate an OpenAL filter!\n");
		return;
	}

	/* Low pass filter for underwater effect */
	alFilteri(underwaterFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);

	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Low pass filter is not supported!\n");
		return;
	}

	alFilterf(underwaterFilter, AL_LOWPASS_GAIN, AL_LOWPASS_DEFAULT_GAIN);

	s_underwater->modified = true;
	s_underwater_gain_hf->modified = true;
#endif
}

/*
 * Set up the occlusion filter (separate from underwater)
 */
static void
AL_InitOcclusionFilter(void)
{
	occlusionFilter = 0;

#ifdef USE_AL_EFX
	if (!AL_Efx_Enabled())
		return;

	alGenFilters(1, &occlusionFilter);

	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Couldn't generate occlusion filter!\n");
		return;
	}

	alFilteri(occlusionFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);

	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Low pass filter is not supported!\n");
		occlusionFilter = 0;
		return;
	}

	alFilterf(occlusionFilter, AL_LOWPASS_GAIN, AL_LOWPASS_DEFAULT_GAIN);
	alFilterf(occlusionFilter, AL_LOWPASS_GAINHF, AL_LOWPASS_DEFAULT_GAINHF);
#endif
}

static void
AL_InitReverbEffect(void)
{
#ifdef USE_AL_EFX
	if (!AL_Efx_Enabled())
		return;

	alGenEffects(AL_EFX_MAX, ReverbEffect);
	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Couldn't generate an OpenAL effect!\n");
		return;
	}

	alGenAuxiliaryEffectSlots(AL_EFX_MAX, ReverbEffectSlot);
	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("Couldn't generate an OpenAL auxiliary effect slot!\n");
		return;
	}

	alEffecti(ReverbEffect[AL_REVERB_SLOT], AL_EFFECT_TYPE, AL_EFFECT_REVERB);
	AL_SetReverb(s_reverb_preset->value);
#endif
}

/*
 * Initializes the OpenAL backend
 */
qboolean
AL_Init(void)
{
	int i;

	/* Initialize OpenAL directly (no QAL) */
	al_device_name = Cvar_Get("al_device", "", CVAR_ARCHIVE);

	al_device = alcOpenDevice(al_device_name->string[0] ? al_device_name->string : NULL);
	if (!al_device)
	{
		Com_Printf("ERROR: Could not open OpenAL device.\n");
		return false;
	}

	al_context = alcCreateContext(al_device, NULL);
	if (!al_context)
	{
		Com_Printf("ERROR: Could not create OpenAL context.\n");
		alcCloseDevice(al_device);
		al_device = NULL;
		return false;
	}

	if (!alcMakeContextCurrent(al_context))
	{
		Com_Printf("ERROR: Could not make OpenAL context current.\n");
		alcDestroyContext(al_context);
		al_context = NULL;
		alcCloseDevice(al_device);
		al_device = NULL;
		return false;
	}

	Com_Printf("OpenAL: device '%s' initialized.\n",
		al_device_name->string[0] ? al_device_name->string : "(default)");

	/* Check for disconnect extension */
	hasAlcExtDisconnect = al_context && alcIsExtensionPresent(al_device, "ALC_EXT_disconnect");

	/* check for linear distance extension */
	if (!alIsExtensionPresent("AL_EXT_LINEAR_DISTANCE"))
	{
		Com_Printf("ERROR: Required AL_EXT_LINEAR_DISTANCE extension is missing.\n");
		alcMakeContextCurrent(NULL);
		if (al_context) { alcDestroyContext(al_context); al_context = NULL; }
		if (al_device) { alcCloseDevice(al_device); al_device = NULL; }
		return false;
	}

	/* generate source names */
	alGetError();
	alGenSources(1, &al_music_source);

	if (alGetError() != AL_NO_ERROR)
	{
		Com_Printf("ERROR: Couldn't get a single Source.\n");
		if (al_context) { alcDestroyContext(al_context); al_context = NULL; }
		if (al_device) { alcCloseDevice(al_device); al_device = NULL; }
		return false;
	}
	else
	{
		/* -1 because we already got one channel for streaming */
		for (i = 0; i < MAX_CHANNELS - 1; i++)
		{
			alGenSources(1, &s_srcnums[i]);

			if (alGetError() != AL_NO_ERROR)
			{
				break;
			}
		}

		if (i < MIN_CHANNELS - 1)
		{
			Com_Printf("ERROR: Required at least %d sources, but got %d.\n",
					MIN_CHANNELS, i + 1);
			if (al_context) { alcDestroyContext(al_context); al_context = NULL; }
			if (al_device) { alcCloseDevice(al_device); al_device = NULL; }
			return false;
		}
	}

	s_numchannels = i;
	AL_InitStreamSource();
	AL_InitUnderwaterFilter();
	AL_InitOcclusionFilter();
	AL_InitReverbEffect();

	Com_Printf("Number of OpenAL sources: %d\n\n", s_numchannels);

	// exaggerate 2x because realistic is barely noticeable
	if (s_doppler->value) {
		alDopplerFactor(2.0f);
	}

	alDistanceModel(AL_LINEAR_DISTANCE_CLAMPED);

	return true;
}

/*
 * Check if OpenAL device is still connected, attempt recovery if lost
 */
qboolean
AL_RecoverLostDevice(void)
{
#ifdef PLATFORM_PC
	static int discoCount = 0;

	if (!hasAlcExtDisconnect)
	{
		return true;
	}

	if (discoCount == 0)
	{
		ALCint connected;
		alcGetIntegerv(al_device, ALC_CONNECTED, 1, &connected);

		if (!connected)
		{
			discoCount++;
			return false;
		}
		else
		{
			return true;
		}
	}
	else
	{
		if (discoCount < (int)(Cvar_VariableValue("cl_maxfps") * 2.5))
		{
			discoCount++;
			return false;
		}
		else
		{
			Cbuf_AddText("snd_restart\n");
			discoCount = 0;
			return false;
		}
	}
#else
	return true;
#endif
}

void AL_SoundInfo(void)
{
	Com_Printf("OpenAL Driver\n");
	Com_Printf("  Device: %s\n", al_device_name ? al_device_name->string : "(default)");
	Com_Printf("  Samples: %d\n", s_numchannels);
	Com_Printf("  AL_EXT_LINEAR_DISTANCE: %s\n",
		alIsExtensionPresent("AL_EXT_LINEAR_DISTANCE") ? "yes" : "no");
	Com_Printf("  ALC_EXT_disconnect: %s\n",
		hasAlcExtDisconnect ? "yes" : "no");
}

/*
 * Shuts the OpenAL backend down
 */
void
AL_Shutdown(void)
{
	Com_Printf("Shutting down OpenAL.\n");

	AL_StopAllChannels();

	alDeleteSources(1, &al_music_source);
#ifdef USE_AL_EFX
	alDeleteFilters(1, &underwaterFilter);
	alDeleteFilters(1, &occlusionFilter);
	alDeleteAuxiliaryEffectSlots(AL_EFX_MAX, ReverbEffectSlot);
	alDeleteEffects(AL_EFX_MAX, ReverbEffect);
#endif

	if (s_numchannels)
	{
		/* delete source names */
		alDeleteSources(s_numchannels, s_srcnums);
		Mem_Zero(s_srcnums, sizeof(s_srcnums));
		s_numchannels = 0;
	}

	alcMakeContextCurrent(NULL);
	if (al_context) { alcDestroyContext(al_context); al_context = NULL; }
	if (al_device) { alcCloseDevice(al_device); al_device = NULL; }
}

/* 
==============================================================================
BRIDGE INTERFACE (PC)
==============================================================================
*/
#include "../../hal_sound.h"

qboolean SND_Init(snd_info_t *info)
{
	if (!AL_Init())
		return false;

	info->speed = s_khz->value * 1000;
	info->channels = 2;
	info->samples = 1024;
	info->submission_chunk = 512;
	info->hardware_managed = true;

	return true;
}

void SND_Shutdown(void)
{
	AL_Shutdown();
}

int  SND_GetSamples(void) { return s_numchannels; }

#endif /* USE_OPENAL */

