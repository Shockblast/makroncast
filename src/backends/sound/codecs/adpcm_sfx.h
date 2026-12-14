/*
 * Makroncast - adpcm_sfx.h
 */

#ifndef ADPCM_SFX_H
#define ADPCM_SFX_H

#include <stdint.h>

void ADPCM_Decode(const uint8_t *in, int16_t *out, int num_samples);

/*
 * Incremental decoder state for streaming. Same algorithm as ADPCM_Decode
 * (low nibble first, no reference-decoder history decay), but the history
 * and step size persist across chunk calls so a long sound can be decoded
 * in successive refills without resetting mid-stream.
 */
typedef struct {
	int hist;
	int step;
} adpcm_state_t;

void ADPCM_StateInit(adpcm_state_t *st);
void ADPCM_DecodeStream(adpcm_state_t *st, const uint8_t *in, int16_t *out,
		int start_sample, int num_samples);

#endif /* ADPCM_SFX_H */
