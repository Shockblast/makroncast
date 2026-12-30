/*
 * Copyright (C) 1997-2001 Id Software, Inc.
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
 * This file implements the .cin video codec and the corresponding .pcx
 * bitmap decoder. .cin files are just a bunch of .pcx images.
 *
 * =======================================================================
 */

/*
 * Makroncast - local.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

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
