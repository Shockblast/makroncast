#ifndef BACKENDS_BRIDGE_VIDEO_H
#define BACKENDS_BRIDGE_VIDEO_H

#include "../../common/header/common.h"

/**
 * Bridge_Video: Hardware Abstraction Layer for Makroncast Video Backend.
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
qboolean Bridge_Vid_Init(void);
void     Bridge_Vid_Shutdown(void);

/* Graphics Lifecycle */
qboolean Bridge_Vid_InitGraphics(vid_config_t *config);
void     Bridge_Vid_ShutdownGraphics(void);
void     Bridge_Vid_SwapBuffers(void);

/* Capabilities */
float    Bridge_Vid_GetRefreshRate(void);
qboolean Bridge_Vid_GetDesktopMode(int *pwidth, int *pheight);

/* App State */
void     Bridge_Vid_AppActivate(qboolean active);
void     Bridge_Vid_GrabInput(qboolean grab);

#endif /* BACKENDS_BRIDGE_VIDEO_H */
