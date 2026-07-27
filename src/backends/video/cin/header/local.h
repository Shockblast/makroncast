#ifndef CIN_DECODER_H
#define CIN_DECODER_H

#include "../../../../common/header/common.h"

typedef struct {
	const char *extension;
	const char *name;

	qboolean (*open)(const char *filename);
	void (*close)(void);

	byte* (*read_frame)(byte *target_buffer);
	qboolean (*has_audio)(void);
	int (*read_audio)(short *buf, int max_samples);

	int width, height, color_bits;
	int s_rate, s_width, s_channels;
	int fps;
	int total_frames;
} cin_decoder_t;

extern cin_decoder_t cin_decoder_cin;
extern cin_decoder_t cin_decoder_roq;

#endif
