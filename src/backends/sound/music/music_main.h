/*
 * Makroncast - music_main.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef MUSIC_MAIN_H
#define MUSIC_MAIN_H

#include "../../../client/sound/header/local.h"

typedef enum
{
	PLAY,
	PAUSE,
	STOP
} music_status_t;

void Music_Init(void);
void Music_Shutdown(void);
void Music_Stream(void);
void Music_PlayTrack(const char *track, qboolean cdtrack, qboolean immediate);
void Music_Stop(void);
int  Music_Status(void);
void Music_InitTrackList(void);
void Music_Suspend(void);
void Music_Resume(void);
void Music_SaveState(void);
void Music_RecoverState(void);
size_t Music_GetBufferSize(void);

#endif /* MUS_MAIN_H */
