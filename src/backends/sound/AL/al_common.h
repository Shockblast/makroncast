/*
 * Makroncast - al_common.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef SND_OPENAL_COMMON_H
#define SND_OPENAL_COMMON_H

#include "../../../common/header/common.h"

#ifdef USE_AICA
/* Native AICA build (DC, SND_BACKEND=aica): no OpenAL headers available.
 * This header stays includable so shared TUs don't need per-backend
 * guards; only the AL-free compat surface is exposed. The AL-dependent
 * API (al_music_source, AL_Common_GetFormat, ...) is unavailable here —
 * DC music/SFX go through kos_stream/sfx_stream instead. */
extern int al_music_queued;
void AL_Platform_Update(void);
#define AL_UnpackVector(v) -v[1], v[2], -v[0]
#ifndef AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC
#define AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC 0xDC00
#define AL_FORMAT_STEREO_YAMAHA_ADPCM_ALDC 0xDC01
#endif
#else
#include <AL/al.h>
#include <AL/alc.h>

/* No QAL abstraction needed - OpenAL linked directly on both platforms */

/* Shared OpenAL State */
extern ALuint al_music_source;

/* Number of buffers currently queued on al_music_source. ALdc does not
   implement AL_BUFFERS_QUEUED, so the music/raw-sample streams track the
   count themselves (bounded streaming, MAX_BUFFERS_PER_QUEUE = 8). */
extern int al_music_queued;

/* Platform-specific update hook */
void AL_Platform_Update(void);

/* Coordinates translation (Quake to OpenAL) */
#define AL_UnpackVector(v) -v[1], v[2], -v[0]

/* Native 4-bit Yamaha ADPCM (AL_ALDC_YAMAHA_ADPCM extension, ALDC >= Oct-2026).
 * Fallback values if the ALDC headers predate the extension; harmless on PC
 * where these formats are never used (software decode path instead). */
#ifndef AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC
#define AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC 0xDC00
#define AL_FORMAT_STEREO_YAMAHA_ADPCM_ALDC 0xDC01
#endif

/* Format mapping helper */
static inline ALenum AL_Common_GetFormat(int width, int channels)
{
	if (width == 1) return (channels == 1) ? AL_FORMAT_MONO8 : AL_FORMAT_STEREO8;
	return (channels == 1) ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16;
}

#endif /* USE_AICA */

#endif /* SND_OPENAL_COMMON_H */
