/*
 * Makroncast - hal_video.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BACKENDS_VIDEO_H
#define BACKENDS_VIDEO_H

#include "../../../../common/header/common.h"

/**
 * Hardware Abstraction Layer for Makroncast Video Backend.
 * 
 * This interface decouples the Quake II renderer requirements (GLimp) from 
 * the platform-specific windowing and context management (SDL, KOS, etc).
 */

typedef struct {
	int width;
	int height;
	int flags;
	float refresh_rate;
	qboolean fullscreen;
} vid_config_t;

/* Mandatory Bridge Interface */
qboolean Display_Init(void);
void     Display_Shutdown(void);

/* Graphics Lifecycle */
qboolean Display_InitGraphics(vid_config_t *config);
void     Display_ShutdownGraphics(void);
void     Display_SwapBuffers(void);

/* Capabilities */
float    Display_GetRefreshRate(void);
qboolean Display_GetDesktopMode(int *pwidth, int *pheight);

/* VSync control (PC: SDL swap interval; DC: no-op, vblank es HW) */
void     Display_SetVSync(qboolean enabled);

/* App State */
void     Display_AppActivate(qboolean active);
void     Display_GrabInput(qboolean grab);

#endif /* BACKENDS_VIDEO_H */
