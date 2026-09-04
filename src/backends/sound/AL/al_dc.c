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
#include <dc/sound/sound.h>

extern void Music_Stream(void);

/* Internal state */
static ALCdevice  *al_device = NULL;
static ALCcontext *al_context = NULL;
static ALuint     al_sources[MAX_CHANNELS];
static ALsizei    al_source_count = 0;
static qboolean   al_initialized = false;

/* Music streaming state */
#define MUSIC_BUFFERS 4
#define MUSIC_BUF_SIZE (32 * 1024)
static ALuint     al_music_buffers[MUSIC_BUFFERS];

/* ----------------------------------------------------------------- */

qboolean SND_Init(snd_info_t *info)
{
	if (al_initialized) return true;

	Com_Printf("Snd_OpenAL_DC: Initializing ALDC...\n");

	alGetError();

	/* Workaround ALdc: init_spu() llama snd_sh4_to_aica_start() (que hace
	   mutex_unlock) sin haber llamado antes a snd_sh4_to_aica_stop().
	   Pre-bloqueamos el mutex de la cola KOS para que ese unlock sea valido.
	   Ver IA/bugs/investigacion-crash-audio-mutex-aldc.md */
	snd_sh4_to_aica_stop();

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

	alGetError();
	alGenSources(1, &al_music_source);
	if (alGetError() != AL_NO_ERROR) {
		Com_Printf("Snd_OpenAL_DC: Could not allocate music source.\n");
		al_music_source = AL_NONE;
	} else {
		alGenBuffers(MUSIC_BUFFERS, al_music_buffers);
		if (alGetError() != AL_NO_ERROR) {
			Com_Printf("Snd_OpenAL_DC: Could not allocate music buffers.\n");
		}
	}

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
	if (al_music_source != AL_NONE) {
		alDeleteSources(1, &al_music_source);
		al_music_source = AL_NONE;
	}
	alDeleteBuffers(MUSIC_BUFFERS, al_music_buffers);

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
	ALuint src = AL_ChannelSource(ch);

	alSourceStop(src);
	alSourcei(src, AL_BUFFER, AL_NONE);
	Mem_Zero(ch, sizeof(*ch));
}

static void AL_Spatialize(channel_t *ch)
{
	ALuint src = AL_ChannelSource(ch);

	if ((ch->entnum == -1) || (ch->entnum == cl.playernum + 1) || !ch->dist_mult)
	{
		alSource3f(src, AL_POSITION, 0.0f, 0.0f, 0.0f);
		alSourcei(src, AL_SOURCE_RELATIVE, AL_TRUE);
	}
	else if (ch->fixed_origin)
	{
		alSource3f(src, AL_POSITION, AL_UnpackVector(ch->origin));
		alSourcei(src, AL_SOURCE_RELATIVE, AL_FALSE);
	}
	else
	{
		vec3_t origin;

		GetEntitySoundOrigin(ch->entnum, listener_origin, origin);
		alSource3f(src, AL_POSITION, AL_UnpackVector(origin));
		alSourcei(src, AL_SOURCE_RELATIVE, AL_FALSE);
	}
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

	if (!sc || !sc->bufnum)
	{
		return;
	}

	src = AL_ChannelSource(ch);
	ch->srcnum = src;

	alGetError();

	/* ALdc requires the source to be stopped before rebinding a buffer */
	alSourceStop(src);
	alSourcef(src, AL_REFERENCE_DISTANCE, SOUND_FULLVOLUME);
	alSourcef(src, AL_MAX_DISTANCE, 8192);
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

	for (i = 0; i < cl.frame.num_entities; i++)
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
			alGetSourcei(AL_ChannelSource(ch), AL_SOURCE_STATE, &state);

			if ((alGetError() != AL_NO_ERROR) || (state == AL_STOPPED))
			{
				AL_StopChannel(ch);
				continue;
			}
		}

		if (s_show->value)
		{
			Com_Printf("%3i %s\n", ch->master_vol, ch->sfx->name);
		}

		AL_Spatialize(ch);
	}

	s_framecount++;

	/* add loopsounds */
	AL_AddLoopSounds();

	/* add music */
	Music_Stream();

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
	if (!al_initialized) return;
	for (int i = 0; i < al_source_count; i++) {
		alSourceStop(al_sources[i]);
		alSourcei(al_sources[i], AL_BUFFER, AL_NONE);
	}
}

void AL_SoundInfo(void)
{
	Com_Printf("OpenAL Hardware Driver (Dreamcast ALDC)\n");
	Com_Printf("Initialized: %s\n", al_initialized ? "yes" : "no");
}
