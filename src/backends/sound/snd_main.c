#include "../bridge_sound.h"
#include "../../client/sound/header/local.h"

/* Global sound state */
sound_t sound;
qboolean s_active = false;

/*
==============================================================================
QUAKE II Sound Backend Dispatcher
==============================================================================
*/

qboolean Backend_Snd_Init(void)
{
	snd_info_t info;
	info.speed = s_khz->value * 1000;
	info.channels = 2;
	info.samples = 2048; // Default DMA buffer size
	
	Com_Printf("Sound Backend: Initializing Bridge...\n");

	if (!Bridge_Snd_Init(&info))
	{
		Com_Printf("Sound Backend: Bridge initialization failed.\n");
		return false;
	}

	/* Sync engine state with bridge values */
	sound.speed = info.speed;
	sound.channels = info.channels;
	sound.samples = info.samples;
	sound.submission_chunk = info.submission_chunk;
	sound.hardware_managed = info.hardware_managed;

	return true;
}

void Backend_Snd_Shutdown(void)
{
	Bridge_Snd_Shutdown();
}

void Backend_Snd_Update(void)
{
	Bridge_Snd_Update();
	Bridge_Snd_Submit();
}

void Backend_Snd_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	Bridge_Snd_RawSamples(samples, rate, width, channels, data, volume);
}

/* 
 * Wrapper for the software mixer 
 * This is called by sound backends that don't have hardware mixing.
 */
void Backend_Snd_Paint(void *buffer, int samples)
{
	Bridge_Snd_Paint(buffer, samples);
}

/* 
==============================================================================
MUSIC DISPATCHER
==============================================================================
*/

void Backend_Mus_Play(const char *name, qboolean loop)
{
	Bridge_Music_Play(name, loop);
}

void Backend_Mus_Stop(void)
{
	Bridge_Music_Stop();
}

void Backend_Mus_Pause(qboolean pause)
{
	Bridge_Music_Pause(pause);
}

void Backend_Mus_SetVolume(float volume)
{
	Bridge_Music_SetVolume(volume);
}

void Backend_Mus_Update(void)
{
	Bridge_Music_Update();
}
