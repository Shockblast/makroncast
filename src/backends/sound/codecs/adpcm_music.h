/*
 * Makroncast - adpcm_music.h
 *
 */

#ifndef ADPCM_MUSIC_H
#define ADPCM_MUSIC_H

#include <stdint.h>
#include <stdio.h>

typedef struct {
	FILE   *file;
	int     channels;
	int     rate;
	int     half;       /* stereo: mid-point = size/2 */
	long    file_size;
	int16_t history[2]; /* per-channel history */
	int16_t step_size[2];
} adpcm_stream_t;

adpcm_stream_t *ADPCM_Music_Open(const char *filename, int channels, int rate);
/* Same as Open, but for a caller-owned struct (no heap allocation: used by
 * the DC music I/O thread, which must not call ramcast). */
int  ADPCM_Music_Init(adpcm_stream_t *s, const char *filename, int channels, int rate);
void ADPCM_Music_CloseFile(adpcm_stream_t *s);
int  ADPCM_Music_Read(adpcm_stream_t *s, short *pcm, int max_samples);
/* Hardware path: copy one planar chunk (left/right halves) without decoding,
 * so the AICA can decode the 4-bit data itself. With loop != 0 it wraps at
 * the end of each half (the file is a loop); with loop == 0 it stops at EOF
 * and returns the bytes actually read per channel (0 at EOF or on error). */
int  ADPCM_Music_ReadPlanarRaw(adpcm_stream_t *s, void *left, void *right, int bytes, int loop);
void ADPCM_Music_SeekPos(adpcm_stream_t *s, long pos);
void ADPCM_Music_SeekStart(adpcm_stream_t *s);
void ADPCM_Music_Close(adpcm_stream_t *s);

#endif /* ADPCM_MUSIC_H */
