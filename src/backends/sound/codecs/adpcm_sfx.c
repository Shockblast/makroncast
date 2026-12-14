/*
 * Makroncast - adpcm_sfx.c
 *
 * Software ADPCM decode for SFX (Yamaha/AICA 4-bit -> 16-bit PCM).
 * ymz_step matches KOS wav2adpcm / AICA hardware, but the reference
 * decoder's per-sample history*254/256 "high pass" is deliberately
 * omitted: the encoder never models it, so keeping it would make the
 * decoder the non-inverse of the encoder and add audible distortion
 * (see the NOTE in adpcm_music.c decode_byte()).
 * Reference: https://github.com/KallistiOS/KallistiOS/blob/master/utils/wav2adpcm/wav2adpcm.c
 */

#include <stdint.h>
#include <stdlib.h>
#include "../../../client/header/client.h"
#include "adpcm_sfx.h"

#define CLAMP(x, low, high) (((x) > (high)) ? (high) : (((x) < (low)) ? (low) : (x)))

static const int16_t ymz_step_table[8] = {
	230, 230, 230, 230, 307, 409, 512, 614
};

static int16_t ymz_decode_sample(uint8_t step, int16_t *history, int16_t *step_size)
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

void ADPCM_Decode(const uint8_t *in, int16_t *out, int num_samples)
{
	int16_t history   = 0;
	int16_t step_size = 127;
	int i;
	int sample_idx = 0;

	for (i = 0; i < num_samples; i += 2)
	{
		uint8_t byte = in[sample_idx++];

		int8_t nib0 = (int8_t)(byte << 4) >> 4;
		int8_t nib1 = (int8_t)byte >> 4;

		out[i] = ymz_decode_sample((uint8_t)nib0, &history, &step_size);

		if (i + 1 < num_samples)
		{
			out[i + 1] = ymz_decode_sample((uint8_t)nib1, &history, &step_size);
		}
	}
}

void ADPCM_StateInit(adpcm_state_t *st)
{
	st->hist = 0;
	st->step = 127;
}

void ADPCM_DecodeStream(adpcm_state_t *st, const uint8_t *in, int16_t *out,
		int start_sample, int num_samples)
{
	int16_t history   = (int16_t)st->hist;
	int16_t step_size = (int16_t)st->step;
	int i;

	for (i = 0; i < num_samples; i++)
	{
		int pos = start_sample + i;
		uint8_t byte = in[pos >> 1];
		uint8_t code = (pos & 1) ? (byte >> 4) : (byte & 0x0F);

		out[i] = ymz_decode_sample(code, &history, &step_size);
	}

	st->hist = history;
	st->step = step_size;
}
