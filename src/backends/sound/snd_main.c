/*
 * Makroncast - snd_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../hal_sound.h"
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

	if (!SND_Init(&info))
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
	SND_Shutdown();
}

void Backend_Snd_Update(void)
{
	SND_Update();
	SND_Submit();
}

void Backend_Snd_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
	SND_RawSamples(samples, rate, width, channels, data, volume);
}

/* 
 * Wrapper for the software mixer 
 * This is called by sound backends that don't have hardware mixing.
 */
void Backend_Snd_Paint(void *buffer, int samples)
{
	SND_Paint(buffer, samples);
}

/* 
==============================================================================
MUSIC DISPATCHER
==============================================================================
*/

void Backend_Mus_Play(const char *name, qboolean loop)
{
	MUS_Play(name, loop);
}

void Backend_Mus_Stop(void)
{
	MUS_Stop();
}

void Backend_Mus_Pause(qboolean pause)
{
	MUS_Pause(pause);
}

void Backend_Mus_SetVolume(float volume)
{
	MUS_SetVolume(volume);
}

void Backend_Mus_Update(void)
{
	MUS_Update();
}

/* Backend capabilities. DC (AICA/ALDC) uses the KOS stream pool for long
 * ADPCM, native 4-bit ADPCM accounting and the voice-overlap policy;
 * desktop PC uses cooked/raw fallbacks and AL buffers. */
qboolean SND_PreferCookedAdpcm(void)
{
#ifdef PLATFORM_DC
	return true;
#else
	return false;
#endif
}

qboolean SND_HasLongSfxStream(void)
{
#ifdef PLATFORM_DC
	return true;
#else
	return false;
#endif
}

qboolean SND_OverlapVoices(void)
{
#ifdef PLATFORM_DC
	return true;
#else
	return false;
#endif
}

qboolean SND_NativeAdpcm(void)
{
#ifdef PLATFORM_DC
	return true;
#else
	return false;
#endif
}
