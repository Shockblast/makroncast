#ifndef ADPCM_SFX_H
#define ADPCM_SFX_H

#include <stdint.h>

void ADPCM_Decode(const uint8_t *in, int16_t *out, int num_samples);

#endif /* ADPCM_SFX_H */
