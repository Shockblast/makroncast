/*
 * Makroncast - adpcm_music.c
 *
 * ADPCM streaming decoder for music files.
 * Decodes 4-bit Yamaha/AICA ADPCM to 16-bit PCM for OpenAL streaming.
 * Supports both mono and stereo interleaved formats.
 *
 * Stereo interleaving matches ffmpeg adpcm_yamaha output / KOS format 0x20:
 *   Byte 0: L1 (high), R1 (low)
 *   Byte 1: L2 (high), R2 (low)
 * Each byte = 2 nibbles; 2 bytes = 4 ADPCM samples (2 per channel).
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "../../../client/header/client.h"
#include "adpcm_music.h"

#define CLAMP(x, low, high) (((x) > (high)) ? (high) : (((x) < (low)) ? (low) : (x)))

static const int16_t ymz_step_table[8] = {
	230, 230, 230, 230, 307, 409, 512, 614
};

static int16_t ymz_decode_step(uint8_t step, int16_t *history, int16_t *step_size)
{
	int sign  = step & 8;
	int delta = step & 7;
	int diff, newval, nstep;

	diff = ((1 + (delta << 1)) * *step_size) >> 3;
	diff = CLAMP(diff, 0, 32767);

	newval = *history;
	if (sign) newval -= diff;
	else      newval += diff;
	newval = CLAMP(newval, -32768, 32767);

	nstep = (ymz_step_table[delta] * *step_size) >> 8;
	*step_size = CLAMP(nstep, 127, 24576);
	*history = (int16_t)newval;

	return (int16_t)newval;
}

static void decode_byte(uint8_t byte, int16_t *out, int16_t *history, int16_t *step_size)
{
	int8_t nib0 = (int8_t)(byte << 4) >> 4;
	int8_t nib1 = (int8_t)byte >> 4;

	*history = (int16_t)((int)*history * 254 / 256);
	out[0] = ymz_decode_step((uint8_t)nib0, history, step_size);

	*history = (int16_t)((int)*history * 254 / 256);
	out[1] = ymz_decode_step((uint8_t)nib1, history, step_size);
}

adpcm_stream_t *ADPCM_Music_Open(const char *filename, int channels, int rate)
{
	adpcm_stream_t *s = (adpcm_stream_t *)Z_TagMalloc(sizeof(*s), TAG_SOUND);
	if (!s) return NULL;

	CPU_Memset(s, 0, sizeof(*s));
	s->channels = channels;
	s->rate = rate;
	s->history[0] = 0;
	s->history[1] = 0;
	s->step_size[0] = 127;
	s->step_size[1] = 127;

	s->file = fopen(filename, "rb");
	if (!s->file) {
		Z_Free(s);
		return NULL;
	}

	fseek(s->file, 0, SEEK_END);
	s->file_size = ftell(s->file);
	s->half = (channels == 2) ? (int)(s->file_size / 2) : (int)s->file_size;
	fseek(s->file, 0, SEEK_SET);

	return s;
}

int ADPCM_Music_Read(adpcm_stream_t *s, short *pcm, int max_samples)
{
	if (!s || !s->file) return 0;

	long pos = ftell(s->file);
	if (pos >= s->half) return 0;

	int max_read = (max_samples + 1) / (2 * s->channels); /* bytes per channel */
	if (max_read > 4096) max_read = 4096;

	int to_read = max_read;
	if (pos + to_read > s->half)
		to_read = s->half - pos;
	if (to_read <= 0) return 0;

	uint8_t buf[4096];

	/* Read left (or mono) channel */
	fseek(s->file, pos, SEEK_SET);
	if ((int)fread(buf, 1, to_read, s->file) != to_read)
		return 0;

	uint8_t buf_r[4096];
	if (s->channels == 2)
	{
		fseek(s->file, pos + s->half, SEEK_SET);
		if ((int)fread(buf_r, 1, to_read, s->file) != to_read)
			return 0;
	}

	/* Advance file position for next call */
	fseek(s->file, pos + to_read, SEEK_SET);

	/* Decode left/mono channel */
	int16_t dec[8192]; /* max 4096 bytes × 2 samples per byte */
	int dec_count = 0;
	for (int i = 0; i < to_read; i++)
	{
		decode_byte(buf[i], dec + dec_count, &s->history[0], &s->step_size[0]);
		dec_count += 2;
	}

	if (s->channels == 2)
	{
		int16_t dec_r[8192];
		int dec_r_count = 0;
		for (int i = 0; i < to_read; i++)
		{
			decode_byte(buf_r[i], dec_r + dec_r_count, &s->history[1], &s->step_size[1]);
			dec_r_count += 2;
		}

		int written = 0;
		int limit = (dec_count < dec_r_count) ? dec_count : dec_r_count;
		for (int i = 0; i < limit && written + 2 < max_samples; i++)
		{
			pcm[written++] = dec[i];
			pcm[written++] = dec_r[i];
		}
		return written;
	}
	else
	{
		int copy = (dec_count < max_samples) ? dec_count : max_samples;
		CPU_Memcpy32(pcm, dec, copy * sizeof(short));
		return copy;
	}
}

void ADPCM_Music_SeekStart(adpcm_stream_t *s)
{
	if (!s || !s->file) return;
	fseek(s->file, 0, SEEK_SET);
	s->history[0] = 0;
	s->history[1] = 0;
	s->step_size[0] = 127;
	s->step_size[1] = 127;
}

void ADPCM_Music_Close(adpcm_stream_t *s)
{
	if (!s) return;
	if (s->file) fclose(s->file);
	CPU_Memset(s, 0, sizeof(*s));
	Z_Free(s);
}
