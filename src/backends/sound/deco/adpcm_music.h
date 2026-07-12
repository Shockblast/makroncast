#ifndef ADPCM_MUSIC_H
#define ADPCM_MUSIC_H

#include <stdint.h>

int ADPCM_Music_Load(const char *filename, int channels, int rate,
		     short **pcm_out, int *num_samples);

#endif /* ADPCM_MUSIC_H */
