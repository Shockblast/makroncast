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

/*
 * Makroncast - al_dc.c
 *
 * [Native Makroncast Module]
 *
 * OpenAL Hardware driver for Dreamcast using ALDC library.
 * This backend provides 3D spatialization and hardware mixing.
 */

#include "al_common.h"
#include "../../../client/header/client.h"
#include "../../../client/sound/header/local.h"
#include "../../hal_sound.h"
#include "../kos_stream.h"

extern void Music_Stream(void);

/* Internal state */
static ALCdevice  *al_device = NULL;
static ALCcontext *al_context = NULL;
static ALuint     al_sources[MAX_CHANNELS];
static ALsizei    al_source_count = 0;
static qboolean   al_initialized = false;

/* Newborn-source reap grace (ms). alSourcePlay on AICA is async: right
 * after the call the source may still read INITIAL (or even STOPPED)
 * until the hardware start takes effect. The per-frame update runs right
 * after issue at high framerates, so reaping on the first STOPPED read
 * murders sounds milliseconds after they start (rapid-fire stutter).
 * Sounds shorter than the grace keep playing; genuinely finished ones
 * stay STOPPED and are reaped on the next poll. */
#define AL_REAP_GRACE_MS 100

/* ----------------------------------------------------------------- */

qboolean SND_Init(snd_info_t *info)
{
	if (al_initialized) return true;

	Com_Printf("Snd_OpenAL_DC: Initializing ALDC...\n");

	alGetError();

	al_device = alcOpenDevice(NULL);
	if (!al_device) {
		Com_Printf("Snd_OpenAL_DC: Failed to open device.\n");
		return false;
	}

	al_context = alcCreateContext(al_device, NULL);
	if (!al_context) {
		Com_Printf("Snd_OpenAL_DC: Failed to create context.\n");
		alcCloseDevice(al_device);
		al_device = NULL;
		return false;
	}
	alcMakeContextCurrent(al_context);
	alGetError();

	/* Quake 2 attenuation is linear (gain ~= 1 - dist*dist_mult). The
	 * per-source params below (ref 1.0, max 8192, rolloff dist_mult*8191)
	 * only reproduce that under the LINEAR clamped model; ALDC defaults
	 * to INVERSE, which mutes everything past a few units
	 * (gain = 1/(1+4.1*(dist-1)) for ATTN_NORM: 0.026 at 10 units). */
	alDistanceModel(AL_LINEAR_DISTANCE_CLAMPED);

	int generated_sources = 0;
	for (int i = 0; i < MAX_CHANNELS; i++) {
		ALuint src = AL_NONE;
		alGetError();
		alGenSources(1, &src);
		if (alGetError() != AL_NO_ERROR || src == AL_NONE) {
			Com_Printf("Snd_OpenAL_DC: AICA ran out of voices at %d/%d.\n",
			           i, MAX_CHANNELS);
			break;
		}
		al_sources[i] = src;
		++generated_sources;
	}

	if (generated_sources == 0) {
		Com_Printf("Snd_OpenAL_DC: Could not allocate any SFX source.\n");
		alcMakeContextCurrent(NULL);
		alcDestroyContext(al_context);
		alcCloseDevice(al_device);
		al_device = NULL;
		al_context = NULL;
		return false;
	}
	al_source_count = generated_sources;
	s_numchannels = generated_sources;
	Com_Printf("Snd_OpenAL_DC: %d/%d SFX sources allocated.\n",
	           generated_sources, MAX_CHANNELS);

	/* Per-source constants for the Quake 2 linear attenuation model
	 * (ref 1.0, max 8192): identical on every play, so set once here
	 * instead of per AL_PlayChannel call. Fewer commands per play =
	 * less SH-4/AICA command traffic under rapid fire (each AL call
	 * takes the context mutex against the ALdc device thread's 5 ms
	 * sweep). ROLLOFF stays per-play (depends on dist_mult). */
	for (int i = 0; i < al_source_count; i++) {
		alGetError();
		alSourcef(al_sources[i], AL_REFERENCE_DISTANCE, SOUND_FULLVOLUME);
		alSourcef(al_sources[i], AL_MAX_DISTANCE, 8192);
		alGetError(); /* drain (ignore init-time errors here) */
	}

	/* Music and cinematic audio stream through KOS snd_stream (gapless),
	 * not through an ALdc source, so no music source/buffers are created. */
	if (KOS_Stream_Init() != 0) {
		Com_Printf("Snd_OpenAL_DC: Failed to init KOS streaming.\n");
	}

	/* Long-SFX voices share the KOS stream pool (music owns one of the
	 * SND_STREAM_MAX handles); failure only means longs stay silent. */
	SFXStream_Init();

	alListener3f(AL_POSITION, 0, 0, 0);
	alListener3f(AL_VELOCITY, 0, 0, 0);

	info->speed = s_khz->value * 1000;
	info->channels = 2;
	info->samples = 1024;
	info->submission_chunk = 512;
	info->hardware_managed = true;

	al_initialized = true;
	return true;
}

void SND_Shutdown(void)
{
	if (!al_initialized) return;

	for (int i = 0; i < al_source_count; i++)
		alSourceStop(al_sources[i]);

	alDeleteSources(al_source_count, al_sources);
	SFXStream_Shutdown();
	KOS_Stream_Shutdown();

	for (int i = 0; i < al_source_count; i++)
		al_sources[i] = AL_NONE;
	al_source_count = 0;

	alcMakeContextCurrent(NULL);
	alcDestroyContext(al_context);
	alcCloseDevice(al_device);

	al_device = NULL;
	al_context = NULL;
	al_initialized = false;
}

int SND_GetSamples(void)
{
	return 0;
}

/* ----------------------------------------------------------------- */
/* SFX playback (ALdc)                                                */
/*                                                                    */
/* Ported from al_pc.c minus the PC EFX extensions. Without this the  */
/* per-frame driver never issues playsounds, so nothing plays on DC.  */
/* ----------------------------------------------------------------- */

static int s_framecount;

static ALuint AL_ChannelSource(channel_t *ch)
{
	return al_sources[ch - channels];
}

void AL_StopChannel(channel_t *ch)
{
	ALuint src;

	if (ch->sfx && ch->sfx->cache && ch->sfx->cache->is_stream)
	{
		SFXStream_ReleaseChannel((int)(ch - channels));
		Mem_Zero(ch, sizeof(*ch));
		return;
	}

	src = AL_ChannelSource(ch);

	alSourceStop(src);
	alSourcei(src, AL_BUFFER, AL_NONE);
	Mem_Zero(ch, sizeof(*ch));
}

static void AL_Spatialize(channel_t *ch)
{
	ALuint src = AL_ChannelSource(ch);
	vec3_t origin;
	qboolean relative;

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		VectorClear(origin);
		relative = true;
	}
	else if (ch->fixed_origin)
	{
		VectorCopy(ch->origin, origin);
		relative = false;
	}
	else
	{
		GetEntitySoundOrigin(ch->entnum, listener_origin, origin);
		relative = false;
	}

	/* Positional AL calls are the hottest per-frame traffic into the
	   driver (every active channel, every S_Update). Skip when nothing
	   changed: rapid-fire overlaps keep dozens of mostly static voices
	   alive, and re-sending identical state each frame saturates the
	   AICA command path at high FPS (dropped starts = cuts/silence).
	   Moving entities differ every frame, so they keep updating. */
	if (ch->snd_placed && ch->snd_last_relative == relative &&
	    VectorCompare(origin, ch->snd_last_origin))
	{
		return;
	}

	if (relative)
	{
		alSource3f(src, AL_POSITION, 0.0f, 0.0f, 0.0f);
		alSourcei(src, AL_SOURCE_RELATIVE, AL_TRUE);
	}
	else
	{
		alSource3f(src, AL_POSITION, AL_UnpackVector(origin));
		alSourcei(src, AL_SOURCE_RELATIVE, AL_FALSE);
	}

	VectorCopy(origin, ch->snd_last_origin);
	ch->snd_last_relative = relative;
	ch->snd_placed = true;
}

void AL_PlayChannel(channel_t *ch)
{
	sfxcache_t *sc;
	ALuint src;
	float vol;

	if (s_show->value > 1)
	{
		Com_Printf("%s: %s\n", __func__, ch->sfx->name);
	}

	vol = ch->oal_vol;

	if (vol > 1.0f)
	{
		vol = 1.0f;
	}

	sc = ch->sfx->cache;

	if (!sc)
	{
		return;
	}

	/* Long ADPCM plays through the KOS stream pool, not an AL source. */
	if (sc->is_stream)
	{
		SFXStream_Play(ch);
		return;
	}

	if (!sc->bufnum)
	{
		return;
	}

	src = AL_ChannelSource(ch);
	ch->srcnum = src;

	alGetError();

	/* ALdc requires the source to be stopped before rebinding a buffer
	 * (S_PickChannel already stopped this voice; the call below is
	 * kept as the cheap guarantee for paths that bypass the picker).
	 * REFERENCE/MAX_DISTANCE live on the source since init (constants);
	 * only the per-play state (rolloff, gain, buffer, loop, pose) is
	 * resent here to keep command traffic minimal under rapid fire. */
	alSourceStop(src);
	alSourcef(src, AL_ROLLOFF_FACTOR, ch->dist_mult * (8192 - SOUND_FULLVOLUME));
	alSourcef(src, AL_GAIN, vol);
	alSourcei(src, AL_BUFFER, sc->bufnum);
	alSourcei(src, AL_LOOPING, ch->autosound ? AL_TRUE : AL_FALSE);

	AL_Spatialize(ch);

	if (alGetError() != AL_NO_ERROR)
	{
		AL_StopChannel(ch);
		return;
	}

	alSourcePlay(src);
}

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
			continue;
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

		ch = S_PickChannel(0, 0);

		if (!ch)
		{
			continue;
		}

		ch->autosound = true;
		ch->autoframe = s_framecount;
		ch->sfx = sfx;
		ch->entnum = ent->number;
		ch->master_vol = 1;
		ch->dist_mult = SOUND_LOOPATTENUATE;
		ch->end = paintedtime + sc->length;
		ch->oal_vol = s_volume->value;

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

		if (ps == &s_pendingplays)
		{
			break;
		}

		if (ps->begin > paintedtime)
		{
			break;
		}

		S_IssuePlaysound(ps);
	}
}

static void
AL_PrintChannel(const channel_t *ch)
{
	const char *name = ch->sfx->name;
	char adpcm[128];

	/* The resident data usually comes from the pre-cooked .adpcm
	 * twin, while the channel keeps the requested .wav name. */
	if (ch->sfx->cache && ch->sfx->cache->format == ADPCM_FORMAT)
	{
		COM_StripExtension(ch->sfx->name, adpcm);
		Q_strlcat(adpcm, ".adpcm", sizeof(adpcm));
		name = adpcm;
	}

	Com_Printf("%3i %s\n", ch->master_vol, name);
}

void AL_Platform_Update(void)
{
	int i;
	channel_t *ch;

	if (!al_initialized)
	{
		return;
	}

	paintedtime = cls.realtime;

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

		if (ch->sfx->cache && ch->sfx->cache->is_stream)
		{
			/* Stream voices age out on their own clock and carry
			 * their own spatialization; the AL source bound to
			 * this channel was never started. */
			if (ch->autosound && ch->autoframe != s_framecount)
			{
				AL_StopChannel(ch);
				continue;
			}

			if (SFXStream_ChannelDone((int)(ch - channels)))
			{
				AL_StopChannel(ch);
				continue;
			}

			continue;
		}
		else if (ch->autosound)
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
			alGetSourcei(AL_ChannelSource(ch), AL_SOURCE_STATE, &state);

			/* Never reap a newborn voice: right after (re)bind/play
			 * the driver may report INITIAL, a transient error, or
			 * a stale STOPPED before the AICA start takes effect. A
			 * persistently broken source keeps failing and is reaped
			 * once the grace below expires. */
			if (alGetError() != AL_NO_ERROR)
			{
				if (paintedtime - ch->start_time > AL_REAP_GRACE_MS)
				{
					AL_StopChannel(ch);
					continue;
				}
			}
			else if (state == AL_INITIAL)
			{
				/* not started yet is not dead */
				continue;
			}
			else if (state == AL_STOPPED &&
			         paintedtime - ch->start_time > AL_REAP_GRACE_MS &&
			         paintedtime >= ch->end)
			{
				/* Only reap what actually finished: a STOPPED read
				 * while end is still in the future means the driver
				 * lost track of a live voice (killing it here cuts
				 * audible audio under sustained fire). Leave it alone;
				 * step 2 reuses the channel once end passes. */
				AL_StopChannel(ch);
				continue;
			}
		}

		AL_Spatialize(ch);
	}

	s_framecount++;

	/* add loopsounds */
	AL_AddLoopSounds();

	/* add music */
	Music_Stream();

	/* refill the KOS streaming buffer (music / cinematics) */
	KOS_Stream_Poll();

	/* refill long-SFX stream voices, age out finished one-shots */
	SFXStream_Update();

	/* start any pending playsounds */
	AL_IssuePlaysounds();
}

void AL_Underwater(void)
{
}

void AL_Overwater(void)
{
}

void AL_UnqueueRawSamples(void)
{
	/* raw samples are unqueued as they finish in AL_RawSamples */
}

void AL_StopAllChannels(void)
{
	int i;

	if (!al_initialized) return;
	for (i = 0; i < al_source_count; i++) {
		alSourceStop(al_sources[i]);
		alSourcei(al_sources[i], AL_BUFFER, AL_NONE);
	}
	for (i = 0; i < MAX_CHANNELS; i++)
		SFXStream_ReleaseChannel(i);
}

void AL_SoundInfo(void)
{
	Com_Printf("OpenAL Hardware Driver (Dreamcast ALDC)\n");
	Com_Printf("Initialized: %s\n", al_initialized ? "yes" : "no");
}
