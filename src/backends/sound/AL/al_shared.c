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
 * Makroncast - al_shared.c 
 *
 */

#include "al_common.h"
#include "../../hal_sound.h"
#include "../../../client/sound/header/local.h"
#include "../codecs/adpcm_sfx.h"
#ifdef PLATFORM_DC
#include "../kos_stream.h"
#endif

int active_buffers;
int al_music_queued = 0;
#ifdef PLATFORM_PC
static qboolean streamPlaying;
#endif

#define AL_MAX_BUFTRACK 512
static struct { unsigned int buf; size_t size; } al_buftrack[AL_MAX_BUFTRACK];
static int al_buftrack_count;

static void al_track_add(unsigned int buf, size_t size)
{
	if (al_buftrack_count < AL_MAX_BUFTRACK) {
		al_buftrack[al_buftrack_count].buf = buf;
		al_buftrack[al_buftrack_count].size = size;
		al_buftrack_count++;
	}
}

static void al_track_remove(unsigned int buf)
{
	for (int i = 0; i < al_buftrack_count; i++) {
		if (al_buftrack[i].buf == buf) {
			al_buftrack[i] = al_buftrack[--al_buftrack_count];
			return;
		}
	}
}

static size_t al_track_total(void)
{
	size_t total = 0;
	for (int i = 0; i < al_buftrack_count; i++)
		total += al_buftrack[i].size;
	return total;
}

static ALenum
AL_GetFormat(int width, int channels)
{
	return AL_Common_GetFormat(width, channels);
}

sfxcache_t *
AL_UploadSfx(sfx_t *s, wavinfo_t *s_info, byte *data, short volume,
			 int begin_length, int end_length,
			 int attack_length, int fade_length)
{
	sfxcache_t *sc;
	ALsizei size;
	ALenum format;
	ALuint name;

	format = AL_GetFormat(s_info->width, s_info->channels);

	if (s_info->format == ADPCM_FORMAT)
	{
#ifdef PLATFORM_DC
		/* Native 4-bit Yamaha ADPCM upload (AL_ALDC_YAMAHA_ADPCM extension):
		   the AICA decodes in hardware. Two samples per byte, first in the
		   low nibble — matches the KOS wav2adpcm output used by `cook --adpcm`.
		   Quarter the SPU RAM of the decoded 16-bit upload. */
		size = s_info->samples >> 1;
		format = AL_FORMAT_MONO_YAMAHA_ADPCM_ALDC;

		if (!size)
		{
			return NULL;
		}

		alGetError();
		alGenBuffers(1, &name);
		alBufferData(name, format, data, size, s_info->rate);
		al_track_add(name, size);
#else
		short *decoded = Z_TagMalloc(s_info->samples * sizeof(short), TAG_SOUND);
		if (!decoded)
		{
			return NULL;
		}
		ADPCM_Decode(data, decoded, s_info->samples);
		size = s_info->samples * sizeof(short);
		format = AL_FORMAT_MONO16;

		alGetError();
		alGenBuffers(1, &name);
		alBufferData(name, format, decoded, size, s_info->rate);
		al_track_add(name, size);
		Z_Free(decoded);
#endif
	}
	else
	{
		size = s_info->samples * s_info->width;

		if (!size)
		{
			return NULL;
		}

		alGetError();
		alGenBuffers(1, &name);
		alBufferData(name, format, data, size, s_info->rate);
		al_track_add(name, size);
	}

	active_buffers++;

	if (alGetError() != AL_NO_ERROR)
	{
		alDeleteBuffers(1, &name);
		al_track_remove(name);
		active_buffers--;
		return NULL;
	}

	sc = Z_TagMalloc(sizeof(*sc), TAG_SOUND);
	if (!sc)
	{
		alDeleteBuffers(1, &name);
		al_track_remove(name);
		active_buffers--;
		return NULL;
	}
	s->cache = sc;
	sc->length = ((uint64_t)(s_info->samples / s_info->channels) * 1000) /
		s_info->rate;
	sc->loopstart = s_info->loopstart;
	sc->width = (s_info->format == ADPCM_FORMAT) ? 2 : s_info->width;
	sc->size = size;
	sc->format = s_info->format;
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

	if (sc->is_stream)
	{
		/* DC long-SFX: no AL buffer was ever created. Release the
		 * arena slot and stop any voice on it (PC stub: no-op).
		 * The Zone cache itself is freed by the caller. */
		SFXStream_FreeSfx(s);
		return;
	}

	name = sc->bufnum;
	al_track_remove(name);
	alDeleteBuffers(1, &name);
	active_buffers--;
}

#ifdef PLATFORM_PC
void
AL_RawSamples(int samples, int rate, int width, int channels,
		const byte *data, float volume)
{
	ALuint buffer;
	ALuint format = 0;

	format = AL_GetFormat(width, channels);

	size_t buf_size = samples * width * channels;

	/* Bounded streaming: release chunks already played before queueing a new
	   one. Without this the cinematic raw-samples path floods the music source
	   and overruns ALdc's MAX_BUFFERS_PER_QUEUE (crash in source_queue_at). */
	ALint processed = 0;
	alGetSourcei(al_music_source, AL_BUFFERS_PROCESSED, &processed);
	while (processed-- > 0)
	{
		ALuint done;
		alSourceUnqueueBuffers(al_music_source, 1, &done);
		alDeleteBuffers(1, &done);
		al_track_remove(done);
		al_music_queued--;
		active_buffers--;
	}

	alGenBuffers(1, &buffer);
	alBufferData(buffer, format, (ALvoid *)data, buf_size, rate);
	al_track_add(buffer, buf_size);
	active_buffers++;

	if (volume > 1.0f)
	{
		volume = 1.0f;
	}

	alSourcef(al_music_source, AL_GAIN, volume);

	alSourceQueueBuffers(al_music_source, 1, &buffer);
	al_music_queued++;

	ALint state;
	alGetSourcei(al_music_source, AL_SOURCE_STATE, &state);
	if (state != AL_PLAYING)
	{
		alSourcePlay(al_music_source);
		streamPlaying = true;
	}

	s_rawend += samples;
}
#endif

void SND_RawSamples(int samples, int rate, int width, int channels, const byte *data, float volume)
{
#ifdef PLATFORM_DC
	KOS_Stream_RawSamples(samples, rate, width, channels, data, volume);
#elif defined(PLATFORM_PC)
	AL_RawSamples(samples, rate, width, channels, data, volume);
#else
#error "SND_RawSamples: add a raw-sample backend for this platform"
#endif
}

void SND_Update(void)
{
	alListener3f(AL_POSITION, AL_UnpackVector(listener_origin));

	ALfloat orientation[] = {
		-listener_forward[1], listener_forward[2], -listener_forward[0],
		-listener_up[1], listener_up[2], -listener_up[0]
	};
	alListenerfv(AL_ORIENTATION, orientation);

	AL_Platform_Update();
}

void SND_Paint(void *buffer, int samples)
{
}

void SND_Submit(void)
{
}

void AL_TrackBuffer(unsigned int buf, size_t size)
{
	al_track_add(buf, size);
}

void AL_RemoveBuffer(unsigned int buf)
{
	al_track_remove(buf);
}

size_t AL_GetTotalBytes(void)
{
	return al_track_total();
}
