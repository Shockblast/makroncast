/*
 * Makroncast - local.h (Game Module Wrapper)
 * 
 * This wrapper is now simplified because memory tag interception 
 * is handled globally in src/common/header/memory.h.
 */

#ifndef MAKRONCAST_G_LOCAL_H
#define MAKRONCAST_G_LOCAL_H

// The original Yamagi local.h defines TAG_GAME (765) and TAG_LEVEL (766).
// These values are identical to the ones defined in our memory.h,
// so there are no redefinition conflicts.
#include "../../../../yquake2/src/game/header/local.h"

#endif
