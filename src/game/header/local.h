/*
 * Makroncast - local.h (Game Module Wrapper)
 * 
 * This wrapper is now simplified because memory tag interception 
 * is handled globally in src/common/header/memory.h.
 */

#ifndef MAKRONCAST_G_LOCAL_H
#define MAKRONCAST_G_LOCAL_H

/* 
 * Symbol Protection:
 * Since we link the game module statically on Dreamcast, we rename 
 * these functions to avoid conflicts with the engine's symbols.
 */
#define Com_Printf  Yamagi_Game_Com_Printf
#define Sys_Error   Yamagi_Game_Sys_Error

// Original Yamagi local.h (Game Logic Definitions)
#include "../../../../yquake2/src/game/header/local.h"

/*
 * Cleanup:
 * We undefine them after the original header to ensure we don't 
 * break anything that specifically relies on the original names 
 * inside the game module, or we can keep them defined if we want 
 * the entire module to use the renamed versions.
 * 
 * For Makroncast, we want the entire module to use the renamed symbols.
 */

#endif
