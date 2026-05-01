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
 */

#ifdef USE_OPENAL

#include <stdint.h>

#include "../header/client.h"
#include "header/local.h"
#include "header/qal.h"
#include "header/vorbis.h"

/* translates from AL coordinate system to quake */
#define AL_UnpackVector(v) - v[1], v[2], -v[0]
#define AL_CopyVector(a, b) ((b)[0] = -(a)[1], (b)[1] = (a)[2], (b)[2] = -(a)[0])

#define AL_METER_OF_Q2_UNIT 0.0315f

#define MIN_CHANNELS 16

#define QAL_EFX_MAX 1
#define QAL_REVERB_EFFECT 0

/* Globals */
int active_buffers;

/* Locals */
static qboolean streamPlaying;
static ALuint s_srcnums[MAX_CHANNELS];
static ALuint streamSource;
static int s_framecount;

#ifdef USE_AL_EFX
static ALuint underwaterFilter;
static ALuint occlusionFilter;
static ALuint ReverbEffect[QAL_EFX_MAX] = {0};
static ALuint ReverbEffectSlot[QAL_EFX_MAX] = {0};
#endif

static int lastreverteffect = -1;
static qboolean snd_is_underwater_enabled = false;

/* ----------------------------------------------------------------- */

static void
AL_StreamDie(void)
{
	int numBuffers;

	if (!qalSourceStop)
	{
		return;
	}

	streamPlaying = false;
	qalSourceStop(streamSource);

	qalGetSourcei(streamSource, AL_BUFFERS_QUEUED, &numBuffers);

	while (numBuffers--)
	{
		ALuint buffer;
		qalSourceUnqueueBuffers(streamSource, 1, &buffer);
		qalDeleteBuffers(1, &buffer);
		active_buffers--;
	}
}

static void
AL_StreamUpdate(void)
{
	int numBuffers;
	ALint state;

	qalGetSourcei(streamSource, AL_SOURCE_STATE, &state);
	qalGetSourcei(streamSource, AL_BUFFERS_PROCESSED, &numBuffers);

	while (numBuffers--)
	{
		ALuint buffer;
		qalSourceUnqueueBuffers(streamSource, 1, &buffer);
		qalDeleteBuffers(1, &buffer);
		active_buffers--;
	}

	if (state == AL_STOPPED)
	{
		streamPlaying = false;
	}

	qalGetSourcei(streamSource, AL_BUFFERS_QUEUED, &numBuffers);
	
	/* Stop the stream logic removed as it causes premature cutouts on PC */

	if (!streamPlaying && numBuffers)
	{
		qalSourcePlay(streamSource);
		streamPlaying = true;
	}
}

/* ----------------------------------------------------------------- */

static ALenum
AL_GetFormat(int width, int channels)
{
	if (width == 1)
	{
		if (channels == 1)
			return AL_FORMAT_MONO8;
		else if (channels == 2)
			return AL_FORMAT_STEREO8;
	}
	else if (width == 2)
	{
		if (channels == 1)
			return AL_FORMAT_MONO16;
		else if (channels == 2)
			return AL_FORMAT_STEREO16;
	}

	return AL_FORMAT_MONO8;
}

sfxcache_t *
AL_UploadSfx(sfx_t *s, wavinfo_t *s_info, byte *data, short volume,
			 int begin_length, int  end_length,
			 int attack_length, int fade_length)
{
	sfxcache_t *sc;
	ALsizei size;
	ALenum format;
	ALuint name;

	size = s_info->samples * s_info->width;
	format = AL_GetFormat(s_info->width, s_info->channels);

	if (!size)
	{
		return NULL;
	}

	qalGetError();
	qalGenBuffers(1, &name);
	qalBufferData(name, format, data, size, s_info->rate);
	active_buffers++;

	if (qalGetError() != AL_NO_ERROR)
	{
		return NULL;
	}

	sc = s->cache = Z_TagMalloc(sizeof(*sc), 0);
	sc->length = s_info->samples;
	sc->loopstart = s_info->loopstart;
	sc->width = s_info->width;
	sc->speed = s_info->rate;
	sc->size = size;
	sc->bufnum = name;
	sc->stereo = s_info->channels - 1;
	sc->volume = volume;
	sc->begin = begin_length * 1000 / s_info->rate;
	sc->end = end_length * 1000 / s_info->rate;
	sc->fade = fade_length * 1000 / s_info->rate;
	sc->attack = attack_length * 1000 / s_info->rate;

	return sc;
}

void
AL_DeleteSfx(sfx_t *s)
{
	sfxcache_t *sc;
	ALuint name;

	sc = s->cache;

	if (!sc)
	{
		return;
	}

	name = sc->bufnum;
	qalDeleteBuffers(1, &name);
	active_buffers--;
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

#define EFX_REVERB_SIZE (sizeof(ReverbPresets) / sizeof(ReverbPresets[0]))

static char ReverbPresetsNames[][32] = {
	"Generic", "Padded Cell", "Room", "Bathroom", "LivingRoom", "StoneRoom",
	"Auditorium", "ConcertHall", "Cave", "Arena", "Hangar", "Carpeted Hallway",
	"Hallway", "Stone Corridor", "Alley", "Forest", "City", "Mountains",
	"Quarry", "Plain", "Parking Lot", "Sewer Pipe", "Underwater", "Drugged",
	"Dizzy", "Psychotic", "Castle Small Room", "Castle Short Passage",
	"Castle Medium Room", "Castle Large Room", "Castle Long Passage",
	"Castle Hall", "Castle Cupboard", "Castle Courtyard", "Castle Alcove",
	"Factory Small Room", "Factory Short Passage", "Factory Medium Room",
	"Factory Large Room", "Factory Long Passage", "Factory Hall",
	"Factory Cupboard", "Factory Courtyard", "Factory Alcove",
	"Icepalace Small Room", "Icepalace Short Passage", "Icepalace Medium Room",
	"Icepalace Large Room", "Icepalace Long Passage", "Icepalace Hall",
	"Icepalace Cupboard", "Icepalace Courtyard", "Icepalace Alcove",
	"Spacestation Small Room", "Spacestation Short Passage",
	"Spacestation Medium Room", "Spacestation Large Room",
	"Spacestation Long Passage", "Spacestation Hall", "Spacestation Cupboard",
	"Spacestation Alcove", "Wooden Small Room", "Wooden Short Passage",
	"Wooden Medium Room", "Wooden Large Room", "Wooden Long Passage",
	"Wooden Hall", "Wooden Cupboard", "Wooden CourtYard", "Wooden Alcove",
	"Sport Empty Stadium", "Sport Squash Court", "Sport Small Swimming Pool",
	"Sport Large Swimming Pool", "Sport Gymnasium", "Sport Full Stadium",
	"Sport Stadium Tannoy", "Prefab Workshop", "Prefab School Room",
	"Prefab Practise Room", "Prefab Outhouse", "Prefab Caravan", "Dome Tomb",
	"Pipe Small", "Dome Saintpauls", "Pipe Longthin", "Pipe Large",
	"Pipe Resonant", "Outdoors Backyard", "Outdoors Rolling Plains",
	"Outdoors Deep Canyon", "Outdoors Creek", "Outdoors Valley", "Mood Heaven",
	"Mood Hell", "Mood Memory", "Driving Commentator", "Driving Pit Garage",
	"Driving Incar Racer", "Driving Incar Sports", "Driving Incar Luxury",
	"Driving Full Grandstand", "Driving Empty Grandstand", "Driving Tunnel",
	"City Streets", "City Subway", "City Museum", "City Library",
	"City Underpass", "City Abandoned", "Dusty Room", "Chapel", "Smallwater Room"
};
#endif

static void
AL_SetReverb(int reverb_effect)
{
#ifdef USE_AL_EFX
	EFXEAXREVERBPROPERTIES reverb;

	if (reverb_effect == lastreverteffect ||
		reverb_effect < 0 ||
		reverb_effect >= EFX_REVERB_SIZE)
	{
		return;
	}

	reverb = ReverbPresets[reverb_effect];
	lastreverteffect = reverb_effect;

	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_DENSITY, reverb.flDensity);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_DIFFUSION, reverb.flDiffusion);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_GAIN, reverb.flGain);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_GAINHF, reverb.flGainHF);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_DECAY_TIME, reverb.flDecayTime);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_DECAY_HFRATIO, reverb.flDecayHFRatio);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_REFLECTIONS_GAIN, reverb.flReflectionsGain);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_REFLECTIONS_DELAY, reverb.flReflectionsDelay);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_LATE_REVERB_GAIN, reverb.flLateReverbGain);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_LATE_REVERB_DELAY, reverb.flLateReverbDelay);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_AIR_ABSORPTION_GAINHF, reverb.flAirAbsorptionGainHF);
	qalEffectf(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_ROOM_ROLLOFF_FACTOR, reverb.flRoomRolloffFactor);
	qalEffecti(ReverbEffect[QAL_REVERB_EFFECT], AL_REVERB_DECAY_HFLIMIT, reverb.iDecayHFLimit);

	qalAuxiliaryEffectSloti(ReverbEffectSlot[QAL_REVERB_EFFECT],
		AL_EFFECTSLOT_EFFECT, ReverbEffect[QAL_REVERB_EFFECT]);
#endif
}

static void
AL_ApplyReverb(void)
{
#ifdef USE_AL_EFX
	vec3_t mins = {0, 0, 0}, maxs = {0, 0, 0};
	vec3_t direction[6] = {
		{1000000, 0, 0}, { -1000000, 0, 0 }, { 0, 1000000, 0 },
		{ 0, -1000000, 0 }, { 0, 0, 1000000 }, { 0, 0, -1000000 }
	};
	float average = 0;
	int i;

	if (ReverbEffect[QAL_REVERB_EFFECT] == 0)
		return;

	for (i=0; i < 6; i++)
	{
		trace_t trace;
		vec3_t length;
		trace = CM_BoxTrace(listener_origin, direction[i], mins, maxs, 0, MASK_DEADSOLID);
		VectorSubtract(trace.endpos, listener_origin, length);
		average += VectorLength(length);
	}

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
#endif
}

static void
AL_Spatialize(channel_t *ch)
{
	vec3_t origin;
	vec3_t velocity;

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		qboolean reverb_enabled = false;

		if (snd_is_underwater_enabled && snd_is_underwater)
		{
#ifdef USE_AL_EFX
			AL_SetReverb(22);
			reverb_enabled = true;
#endif
		}
		else
		{
			if (s_reverb_preset->value == -2)
				AL_ApplyReverb();
			else if (s_reverb_preset->value >= 0)
				AL_SetReverb(s_reverb_preset->value);

#ifdef USE_AL_EFX
			if(s_reverb_preset->value != -1)
			{
				qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER,
					ReverbEffectSlot[QAL_REVERB_EFFECT], 0, AL_FILTER_NULL);
				reverb_enabled = true;
			}
#endif
		}

		if (!reverb_enabled)
		{
#ifdef USE_AL_EFX
			qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, 0, 0, AL_FILTER_NULL);
#endif
		}
		return;
	}
	else if (ch->fixed_origin)
	{
		VectorCopy(ch->origin, origin);
		qalSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(origin));
		return;
	}
	else
	{
		qboolean source_occluded = false;
		qboolean reverb_enabled = false;

		GetEntitySoundOrigin(ch->entnum, listener_origin, origin);
		qalSource3f(ch->srcnum, AL_POSITION, AL_UnpackVector(origin));

		if (s_doppler->value) {
			CL_GetEntitySoundVelocity(ch->entnum, velocity);
			VectorScale(velocity, AL_METER_OF_Q2_UNIT, velocity);
			qalSource3f(ch->srcnum, AL_VELOCITY, AL_UnpackVector(velocity));
		}

#ifdef USE_AL_EFX
		if (!snd_is_underwater && s_occlusion_strength->value && occlusionFilter != 0)
		{
			trace_t trace;
			vec3_t mins = { 0, 0, 0 }, maxs = { 0, 0, 0 };

			trace = CM_BoxTrace(origin, listener_origin, mins, maxs, 0, MASK_PLAYERSOLID);
			if (trace.fraction < 1.0)
			{
				vec3_t distance;
				float dist, final, gain_hf;

				VectorSubtract(origin, listener_origin, distance);
				dist = VectorLength(distance);
				final = (1.0 - ((dist / 1000) * (1.0 - s_occlusion_strength->value))) * vol;
				qalSourcef(ch->srcnum, AL_GAIN, Q_min(Q_max(final, 0), 1));

				gain_hf = 1.0f - (0.5f * s_occlusion_strength->value * Q_min(dist / 1000.0f, 1.0f));
				gain_hf = Q_min(Q_max(gain_hf, AL_LOWPASS_MIN_GAINHF), AL_LOWPASS_MAX_GAINHF);
				qalFilterf(occlusionFilter, AL_LOWPASS_GAINHF, gain_hf);
				qalSourcei(ch->srcnum, AL_DIRECT_FILTER, occlusionFilter);
				source_occluded = true;
			}
		}
#endif

		if (!source_occluded)
		{
#ifdef USE_AL_EFX
			if (!snd_is_underwater)
				qalSourcei(ch->srcnum, AL_DIRECT_FILTER, 0) ;
#endif
			if(s_reverb_preset->value == -2)
				AL_ApplyReverb();
			else if (s_reverb_preset->value >= 0)
				AL_SetReverb(s_reverb_preset->value);

#ifdef USE_AL_EFX
			if(s_reverb_preset->value != -1)
			{
				qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER,
					ReverbEffectSlot[QAL_REVERB_EFFECT], 0, AL_FILTER_NULL);
				reverb_enabled = true;
			}
#endif
		}

		if (!reverb_enabled)
		{
#ifdef USE_AL_EFX
			qalSource3i(ch->srcnum, AL_AUXILIARY_SEND_FILTER, 0, 0, AL_FILTER_NULL);
#endif
		}
	}
}

void
AL_PlayChannel(channel_t *ch)
{
	sfxcache_t *sc;
	float vol;

	if (!ch->sfx || !ch->sfx->cache)
	{
		return;
	}

	vol = (float)ch->master_vol / 255.0f;
	vol *= s_volume->value;
	if (vol > 1.0f) vol = 1.0f;
	if (vol < 0.0f) vol = 0.0f;

	sc = ch->sfx->cache;
	ch->srcnum = s_srcnums[ch - channels];

	qalGetError();
	qalSourcef(ch->srcnum, AL_REFERENCE_DISTANCE, 256.0f);
	qalSourcef(ch->srcnum, AL_MAX_DISTANCE, 8192.0f);
	qalSourcef(ch->srcnum, AL_ROLLOFF_FACTOR, (ch->dist_mult == 0.0f) ? 0.0f : 1.0f);
	qalSourcef(ch->srcnum, AL_GAIN, vol);
	qalSourcei(ch->srcnum, AL_BUFFER, sc->bufnum);
	qalSourcei(ch->srcnum, AL_LOOPING, ch->autosound ? AL_TRUE : AL_FALSE);

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		qalSource3f(ch->srcnum, AL_POSITION, 0.0f, 0.0f, 0.0f);
		qalSourcei(ch->srcnum, AL_SOURCE_RELATIVE, AL_TRUE);
	}
	else
	{
		qalSourcei(ch->srcnum, AL_SOURCE_RELATIVE, AL_FALSE);
	}

	AL_Spatialize(ch);
	qalSourcePlay(ch->srcnum);

	if (qalGetError() != AL_NO_ERROR)
	{
		AL_StopChannel(ch);
	}
}

void
AL_StopChannel(channel_t *ch)
{
	qalSourceStop(ch->srcnum);
	qalSourcei(ch->srcnum, AL_BUFFER, AL_NONE);
	ch->sfx = NULL;
	ch->end = 0;
	ch->looping = -1;
	ch->autosound = false;
	// DO NOT memset ch, as we need to preserve srcnum and start_time for logic
}

void
AL_StopAllChannels(void)
{
	int i;
	channel_t *ch;

	ch = channels;
	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx) continue;
		AL_StopChannel(ch);
	}
	s_rawend = 0;
	AL_StreamDie();
}

static channel_t *
AL_FindLoopingSound(int entnum, sfx_t *sfx)
{
	int i;
	channel_t *ch;

	ch = channels;
	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx || !ch->autosound || ch->entnum != entnum || ch->sfx != sfx)
			continue;
		return ch;
	}
	return NULL;
}

static void
AL_AddLoopSounds(void)
{
	int i;
	int sounds[MAX_EDICTS];

	if ((cls.state != ca_active) || (cl_paused->value && cl_audiopaused->value) || !s_ambient->value)
		return;

	memset(&sounds, 0, sizeof(int) * MAX_EDICTS);
	S_BuildSoundList(sounds);

	for (i = 0; i < cl.frame.num_entities; i++)
	{
		channel_t *ch;
		sfx_t *sfx;
		sfxcache_t *sc;
		int num;
		entity_state_t *ent;

		if (!sounds[i]) continue;
		sfx = cl.sound_precache[sounds[i]];
		if (!sfx || !sfx->cache) continue;
		sc = sfx->cache;

		num = (cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1);
		ent = &cl_parse_entities[num];

		ch = AL_FindLoopingSound(ent->number, sfx);
		if (ch)
		{
			ch->autoframe = s_framecount;
			ch->end = paintedtime + sc->length;
			continue;
		}

		ch = S_PickChannel(0, 0);
		if (!ch) continue;

		ch->autosound = true;
		ch->autoframe = s_framecount;
		ch->sfx = sfx;
		ch->entnum = ent->number;
		ch->master_vol = 255;
		ch->dist_mult = SOUND_LOOPATTENUATE;
		ch->end = paintedtime + sc->length;

		AL_PlayChannel(ch);
	}
}

static void
AL_IssuePlaysounds(void)
{
	playsound_t *ps;
	while (1)
	{
		ps = s_pendingplays.next;
		if (ps == &s_pendingplays || ps->begin > paintedtime)
			break;
		S_IssuePlaysound(ps);
	}
}

void
AL_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	ALuint buffer;
	ALuint format = AL_GetFormat(width, channels);

	qalGenBuffers(1, &buffer);
	qalBufferData(buffer, format, (ALvoid *)data, (samples * width * channels), rate);
	active_buffers++;

	if (volume > 1.0f) volume = 1.0f;
	qalSourcef(streamSource, AL_GAIN, volume);
	qalSourceQueueBuffers(streamSource, 1, &buffer);
	s_rawend += samples;
}

void
AL_UnqueueRawSamples()
{
	AL_StreamDie();
}

#ifdef USE_AL_EFX
static void
AL_UpdateReverb()
{
	int reverb_effect;
	if (!s_reverb_preset->modified) return;
	s_reverb_preset->modified = false;
	reverb_effect = s_reverb_preset->value;

	if (reverb_effect == -2)
		Com_Printf("Reverb set to: AUTO\\n");
	else if (reverb_effect == -1)
		Com_Printf("Reverb set to: Disabled\\n");
	else if (reverb_effect >= 0 && reverb_effect < EFX_REVERB_SIZE)
	{
		Com_Printf("Reverb set to: %s\\n", ReverbPresetsNames[reverb_effect]);
		AL_SetReverb(reverb_effect);
	}
}

static void
AL_UpdateUnderwater()
{
	int i;
	float gain_hf;
	qboolean update = false;
	ALuint filter;

	if (underwaterFilter == 0) return;

	if (s_underwater->modified) {
		update = true;
		s_underwater->modified = false;
		snd_is_underwater_enabled = ((int)s_underwater->value != 0);
	}

	if (s_underwater_gain_hf->modified) {
		update = true;
		s_underwater_gain_hf->modified = false;
	}

	if (!update) return;

	gain_hf = s_underwater_gain_hf->value;
	if (gain_hf < AL_LOWPASS_MIN_GAINHF) gain_hf = AL_LOWPASS_MIN_GAINHF;
	if (gain_hf > AL_LOWPASS_MAX_GAINHF) gain_hf = AL_LOWPASS_MAX_GAINHF;

	qalFilterf(underwaterFilter, AL_LOWPASS_GAINHF, gain_hf);
	filter = (snd_is_underwater_enabled && snd_is_underwater) ? underwaterFilter : 0;

	for (i = 0; i < s_numchannels; ++i)
		qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, filter);
}
#endif

void
AL_Update(void)
{
	int i;
	channel_t *ch;
	vec_t orientation[6];
	vec3_t listener_velocity;

	// paintedtime should be managed by the engine (sound.c)

	if (!QAL_RecoverLostDevice()) return;

	qalListenerfv(AL_POSITION, listener_origin);
	qalListenerfv(AL_VELOCITY, vec3_origin);

	orientation[0] = listener_forward[0];
	orientation[1] = listener_forward[1];
	orientation[2] = listener_forward[2];
	orientation[3] = listener_up[0];
	orientation[4] = listener_up[1];
	orientation[5] = listener_up[2];
	qalListenerfv(AL_ORIENTATION, orientation);

	qalDistanceModel(AL_LINEAR_DISTANCE_CLAMPED);

	// Force music/cinematic stream volume to follow master volume
	if (streamPlaying && s_volume->modified)
	{
		qalSourcef(streamSource, AL_GAIN, s_volume->value);
		s_volume->modified = false;
	}

	if (s_doppler->value) {
		CL_GetViewVelocity(listener_velocity);
		VectorScale(listener_velocity, AL_METER_OF_Q2_UNIT, listener_velocity);
		qalListener3f(AL_VELOCITY, AL_UnpackVector(listener_velocity));
	}

	ch = channels;
	for (i = 0; i < s_numchannels; i++, ch++)
	{
		if (!ch->sfx) continue;
		if (ch->autosound)
		{
			if (ch->autoframe != s_framecount)
			{
				AL_StopChannel(ch);
				continue;
			}
		}
		else
		{
			ALenum state;
			qalGetError();
			qalGetSourcei(ch->srcnum, AL_SOURCE_STATE, &state);
			if ((qalGetError() != AL_NO_ERROR) || (state == AL_STOPPED))
			{
				AL_StopChannel(ch);
				continue;
			}
		}
		AL_Spatialize(ch);
	}

	s_framecount++;
	AL_AddLoopSounds();
	OGG_Stream();
	AL_StreamUpdate();
	// AL_IssuePlaysounds removed as it is redundant with S_Update in sound.c

#ifdef USE_AL_EFX
	AL_UpdateUnderwater();
	AL_UpdateReverb();
#endif
}

void
AL_Underwater()
{
#ifdef USE_AL_EFX
	int i;
	if (sound_started != SS_OAL || !snd_is_underwater_enabled || underwaterFilter == 0)
		return;

	for (i = 0; i < s_numchannels; i++)
		qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, underwaterFilter);

	AL_SetReverb(22);
#endif
}

void
AL_Overwater()
{
#ifdef USE_AL_EFX
	int i;
	if (sound_started != SS_OAL || !snd_is_underwater_enabled || underwaterFilter == 0)
		return;

	for (i = 0; i < s_numchannels; i++)
		qalSourcei(s_srcnums[i], AL_DIRECT_FILTER, 0);

	AL_SetReverb(s_reverb_preset->value);
#endif
}

static void
AL_InitStreamSource()
{
 	qalSource3f(streamSource, AL_POSITION, 0.0, 0.0, 0.0);
	qalSource3f(streamSource, AL_VELOCITY, 0.0, 0.0, 0.0);
	qalSource3f(streamSource, AL_DIRECTION, 0.0, 0.0, 0.0);
	qalSourcef(streamSource, AL_ROLLOFF_FACTOR, 0.0);
	qalSourcei(streamSource, AL_BUFFER, 0);
	qalSourcei(streamSource, AL_LOOPING, AL_FALSE);
	qalSourcei(streamSource, AL_SOURCE_RELATIVE, AL_TRUE);
}

#ifdef USE_AL_EFX
static qboolean
AL_Efx_Enabled()
{
	if (qalAuxiliaryEffectSloti && qalDeleteAuxiliaryEffectSlots && qalDeleteEffects &&
		qalDeleteFilters && qalEffectf && qalEffecti && qalFilterf && qalFilteri &&
		qalGenAuxiliaryEffectSlots && qalGenEffects && qalGenFilters)
		return true;
	return false;
}

static void
AL_InitUnderwaterFilter()
{
	underwaterFilter = 0;
	if (!AL_Efx_Enabled()) return;

	qalGenFilters(1, &underwaterFilter);
	if (qalGetError() != AL_NO_ERROR) return;

	qalFilteri(underwaterFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
	if (qalGetError() != AL_NO_ERROR) return;

	qalFilterf(underwaterFilter, AL_LOWPASS_GAIN, 1.0f);
	s_underwater->modified = true;
	s_underwater_gain_hf->modified = true;
}

static void
AL_InitOcclusionFilter(void)
{
	occlusionFilter = 0;
	if (!AL_Efx_Enabled()) return;

	qalGenFilters(1, &occlusionFilter);
	if (qalGetError() != AL_NO_ERROR) return;

	qalFilteri(occlusionFilter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
	if (qalGetError() != AL_NO_ERROR) {
		occlusionFilter = 0;
		return;
	}

	qalFilterf(occlusionFilter, AL_LOWPASS_GAIN, 1.0f);
	qalFilterf(occlusionFilter, AL_LOWPASS_GAINHF, 1.0f);
}

static void
AL_InitReverbEffect(void)
{
	if (!AL_Efx_Enabled()) return;

	qalGenEffects(QAL_EFX_MAX, ReverbEffect);
	if (qalGetError() != AL_NO_ERROR) return;

	qalGenAuxiliaryEffectSlots(QAL_EFX_MAX, ReverbEffectSlot);
	if (qalGetError() != AL_NO_ERROR) return;

	qalEffecti(ReverbEffect[QAL_REVERB_EFFECT], AL_EFFECT_TYPE, AL_EFFECT_REVERB);
	AL_SetReverb(s_reverb_preset->value);
}
#endif

qboolean
AL_Init(void)
{
	int i;

	if (!QAL_Init()) return false;

	if (!qalIsExtensionPresent("AL_EXT_LINEAR_DISTANCE"))
	{
		Com_Printf("ERROR: Required AL_EXT_LINEAR_DISTANCE extension is missing.\\n");
		QAL_Shutdown();
		return false;
	}

	qalGetError();
	qalGenSources(1, &streamSource);

	if (qalGetError() != AL_NO_ERROR)
	{
		QAL_Shutdown();
		return false;
	}
	else
	{
		for (i = 0; i < MAX_CHANNELS; i++)
		{
			qalGenSources(1, &s_srcnums[i]);
			if (qalGetError() != AL_NO_ERROR) break;
		}

		if (i < MIN_CHANNELS - 1)
		{
			QAL_Shutdown();
			return false;
		}
	}

	s_numchannels = i;
	AL_InitStreamSource();
#ifdef USE_AL_EFX
	AL_InitUnderwaterFilter();
	AL_InitOcclusionFilter();
	AL_InitReverbEffect();
#endif

	if (s_doppler->value) {
		qalDopplerFactor(2.0f);
	}

	return true;
}

void
AL_Shutdown(void)
{
	AL_StopAllChannels();

	qalDeleteSources(1, &streamSource);
#ifdef USE_AL_EFX
	qalDeleteFilters(1, &underwaterFilter);
	qalDeleteFilters(1, &occlusionFilter);
	qalDeleteAuxiliaryEffectSlots(QAL_EFX_MAX, ReverbEffectSlot);
	qalDeleteEffects(QAL_EFX_MAX, ReverbEffect);
#endif

	if (s_numchannels)
	{
		qalDeleteSources(s_numchannels, s_srcnums);
		memset(s_srcnums, 0, sizeof(s_srcnums));
		s_numchannels = 0;
	}

	QAL_Shutdown();
}

/* Makroncast Backend Bridge */
qboolean Backend_Init(void) {
	return AL_Init();
}

void Backend_Shutdown(void) {
	AL_Shutdown();
}

void Backend_Update(void) {
	AL_Update();
}

void Backend_StopAllSounds(void) {
	AL_StopAllChannels();
}

void Backend_PlaySound(channel_t *ch) {
	AL_PlayChannel(ch);
}

void Backend_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume) {
	AL_RawSamples(samples, rate, width, channels, data, volume);
}

sfxcache_t *Backend_LoadSound(sfx_t *s, wavinfo_t *info, byte *data, int len) {
	/* volume=1.0, lengths=0 */
	return AL_UploadSfx(s, info, data, 255, 0, 0, 0, 0);
}

void Backend_FreeSound(sfx_t *s) {
	AL_DeleteSfx(s);
}

/* Dummies for AICA specific stuff */
void S_LoadADPCM(char *name, wavinfo_t *info, void **data) {
	Com_DPrintf("S_LoadADPCM: Not supported in OpenAL\n");
}

int S_GetSoundRamStats(void) {
	return 0;
}

#endif /* USE_OPENAL */
