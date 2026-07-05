/*
 * Makroncast - snd_openal_dc.c
 * 
 * [Native Makroncast Module]
 * 
 * OpenAL Hardware driver for Dreamcast using ALDC library.
 * This backend provides 3D spatialization and hardware mixing.
 */

#include "header/snd_openal_common.h"
#include "../header/client.h"
#include "../../client/sound/header/local.h"
#include "../../backends/bridge_sound.h"

/* Internal state */
static ALCdevice  *al_device = NULL;
static ALCcontext *al_context = NULL;
static ALuint     al_sources[MAX_CHANNELS];
static ALsizei    al_source_count = 0; /* voices actually allocated by AICA */
static qboolean   al_initialized = false;

/* Music streaming state */
#define MUSIC_BUFFERS 4
#define MUSIC_BUF_SIZE (32 * 1024)
static ALuint     al_music_buffers[MUSIC_BUFFERS];

/* ----------------------------------------------------------------- */

/* Mandatory Bridge Interface */

qboolean Bridge_Snd_Init(snd_info_t *info)
{
	if (al_initialized) return true;

	Com_Printf("Snd_OpenAL_DC: Initializing ALDC...\n");

	/* Clear any stale error state before opening the device */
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
	alGetError(); /* clear post-context errors */

	/* Generate sources for SFX -- allocate one at a time so we can detect
	 * exactly how many voices AICA actually has, instead of blindly trusting
	 * MAX_CHANNELS and ending up with garbage handles that crash later. */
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
	Com_Printf("Snd_OpenAL_DC: %d/%d SFX sources allocated.\n",
	           generated_sources, MAX_CHANNELS);

	/* Generate source for Music (used by snd_openal_common.c) */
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

	/* Setup default listener */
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

void Bridge_Snd_Shutdown(void)
{
	if (!al_initialized) return;

	for (int i = 0; i < al_source_count; i++)
		alSourceStop(al_sources[i]);

	alDeleteSources(al_source_count, al_sources);
	if (al_music_source != AL_NONE) {
		alDeleteSources(1, &al_music_source);
		al_music_source = AL_NONE;
	}
	/* Be defensive: ALDC may fail deletion silently if buffers are queued */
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

int Bridge_Snd_GetSamples(void)
{
	return 0; /* Not applicable for hardware managed */
}

void AL_Platform_Update(void)
{
	/* Dreamcast currently doesn't need additional update logic per frame */
}

void Bridge_Snd_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	/* Used for cinematics or direct streaming */
	if (!al_initialized || al_music_source == AL_NONE) return;

	/* Unqueue processed buffers to keep the queue from growing
	   and to avoid leaving the source in a stale STOPPED state */
	ALint processed;
	alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);
	while (processed--) {
		ALuint old_buffer;
		alSourceUnqueueBuffers(al_music_source, 1, &old_buffer);
		alDeleteBuffers(1, &old_buffer);
	}

	ALuint buffer;
	alGenBuffers(1, &buffer);
	alBufferData(buffer, AL_Common_GetFormat(width, channels), data, samples * width * channels, rate);
	alSourceQueueBuffers(al_music_source, 1, &buffer);

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING) alSourcePlay(al_music_source);
}

void AL_Underwater(void)
{
	/* Lowpass stub for Dreamcast (hardware mixing handles 3D spatialization) */
}

void AL_Overwater(void)
{
	/* Lowpass stub for Dreamcast */
}

void AL_UnqueueRawSamples(void)
{
	/* Queue clear stub */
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

sfxcache_t *AL_UploadSfx(sfx_t *s, wavinfo_t *s_info, byte *data, short volume,
                         int begin_length, int end_length,
                         int attack_length, int fade_length)
{
	sfxcache_t *sc;
	ALsizei size;
	ALenum format;
	ALuint name;

	size = s_info->samples * s_info->width;

	if (!size)
	{
		return NULL;
	}

	/* Work out format */
	format = AL_Common_GetFormat(s_info->width, s_info->channels);

	alGetError();
	alGenBuffers(1, &name);
	alBufferData(name, format, data, size, s_info->rate);

	if (alGetError() != AL_NO_ERROR)
	{
		return NULL;
	}

	/* allocate placeholder sfxcache */
	sc = s->cache = Z_TagMalloc(sizeof(*sc), 0);
	sc->length = ((uint64_t)s_info->samples * 1000) / s_info->rate;
	sc->loopstart = s_info->loopstart;
	sc->width = s_info->width;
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

void AL_DeleteSfx(sfx_t *s)
{
	sfxcache_t *sc;
	ALuint name;

	sc = s->cache;

	if (!sc)
	{
		return;
	}

	name = sc->bufnum;
	alDeleteBuffers(1, &name);
}
