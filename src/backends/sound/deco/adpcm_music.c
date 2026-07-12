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
#include "client.h"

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
	if (sign)
		newval -= diff;
	else
		newval += diff;
	newval = CLAMP(newval, -32768, 32767);

	nstep = (ymz_step_table[delta] * *step_size) >> 8;
	*step_size = CLAMP(nstep, 127, 24576);
	*history = (int16_t)newval;

	return (int16_t)newval;
}

static void decode_byte(uint8_t byte, int16_t *out, int *idx, int16_t *history, int16_t *step_size)
{
	int8_t nib0 = (int8_t)(byte << 4) >> 4;
	int8_t nib1 = (int8_t)byte >> 4;

	*history = (int16_t)((int)*history * 254 / 256);
	out[(*idx)++] = ymz_decode_step((uint8_t)nib0, history, step_size);

	*history = (int16_t)((int)*history * 254 / 256);
	out[(*idx)++] = ymz_decode_step((uint8_t)nib1, history, step_size);
}

int ADPCM_Music_Load(const char *filename, int channels, int rate,
		     short **pcm_out, int *num_samples)
{
	uint8_t *raw = NULL;
	short *pcm = NULL;
	int size, total_pcm;
	int ret = -1;

	*pcm_out = NULL;
	*num_samples = 0;

	{
		FILE *f = fopen(filename, "rb");
		if (!f)
			goto done;
		fseek(f, 0, SEEK_END);
		size = ftell(f);
		fseek(f, 0, SEEK_SET);
		raw = malloc(size);
		if (!raw) {
			fclose(f);
			goto done;
		}
		fread(raw, 1, size, f);
		fclose(f);
	}
	if (size <= 0)
		goto done;

	if (channels == 2)
	{
		/* Stereo ADPCM (wav2adpcm format 0x14): concatenated [left_bytes][right_bytes] */
		int half = size / 2;
		uint8_t *left = raw;
		uint8_t *right = raw + half;
		int samples_per_chan = half * 2;
		int16_t *pcm_l = NULL, *pcm_r = NULL;

		pcm_l = malloc(samples_per_chan * sizeof(short));
		pcm_r = malloc(samples_per_chan * sizeof(short));
		if (!pcm_l || !pcm_r)
			goto done;

		int16_t history_l = 0, history_r = 0;
		int16_t step_l = 127, step_r = 127;
		int idx_l = 0, idx_r = 0;

		for (int i = 0; i < half; i++)
		{
			history_l = (int16_t)((int)history_l * 254 / 256);
			decode_byte(left[i], pcm_l, &idx_l, &history_l, &step_l);
			history_r = (int16_t)((int)history_r * 254 / 256);
			decode_byte(right[i], pcm_r, &idx_r, &history_r, &step_r);
		}

		total_pcm = samples_per_chan * 2;
		pcm = malloc(total_pcm * sizeof(short));
		if (!pcm)
			goto done;

		for (int i = 0; i < samples_per_chan; i++)
		{
			pcm[i * 2]     = pcm_l[i];
			pcm[i * 2 + 1] = pcm_r[i];
		}
		*num_samples = total_pcm;

		free(pcm_l);
		free(pcm_r);
	}
	else
	{
		int16_t history = 0, step = 127;
		int total = size * 2;
		int idx = 0;

		pcm = malloc(total * sizeof(short));
		if (!pcm)
			goto done;

		for (int i = 0; i < size; i++)
		{
			history = (int16_t)((int)history * 254 / 256);
			decode_byte(raw[i], pcm, &idx, &history, &step);
		}
		*num_samples = total;
	}

	*pcm_out = pcm;
	pcm = NULL;
	ret = 0;

done:
	free(raw);
	free(pcm);
	return ret;
}
