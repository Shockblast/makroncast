/*
 * Makroncast - al_dc.c
 *
 * [Native Makroncast Module]
 *
 * OpenAL Hardware driver for Dreamcast using ALDC library.
 * This backend provides 3D spatialization and hardware mixing.
 */

#include "al_common.h"
#include "../../client/sound/header/local.h"
#include "../../backends/bridge_sound.h"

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

qboolean Bridge_Snd_Init(snd_info_t *info)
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
	return 0;
}

void AL_Platform_Update(void)
{
}

void AL_Underwater(void)
{
}

void AL_Overwater(void)
{
}

void AL_UnqueueRawSamples(void)
{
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
