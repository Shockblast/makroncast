/*
 * Makroncast - hal_sound.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BACKENDS_BRIDGE_SOUND_H
#define BACKENDS_BRIDGE_SOUND_H

#include "../common/header/common.h"

/**
 * Bridge_Sound: Hardware Abstraction Layer for Makroncast Audio Backend.
 */

typedef struct {
	int speed;
	int channels;
	int samples;
	int submission_chunk;
	qboolean hardware_managed;
} snd_info_t;

/* Mandatory Bridge Interface */
qboolean SND_Init(snd_info_t *info);
void     SND_Shutdown(void);

/* Audio Lifecycle */
void     SND_Paint(void *buffer, int samples);
void     SND_Update(void);
void     SND_Submit(void);

/* Stats and Capabilities */
int      SND_GetSamples(void);
void     SND_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume);

/* Music / Streaming Interface */
qboolean MUS_Play(const char *filename, qboolean loop);
void     MUS_Stop(void);
void     MUS_Pause(qboolean pause);
void     MUS_SetVolume(float volume);
void     MUS_Update(void);

/* Backend capability queries (keep platform/backend policy out of sound.c). */
qboolean SND_PreferCookedAdpcm(void);
qboolean SND_HasLongSfxStream(void);
qboolean SND_OverlapVoices(void);
qboolean SND_NativeAdpcm(void);

#endif /* BACKENDS_BRIDGE_SOUND_H */
