/*
 * Makroncast - local.h (Game Module)
 * 
 * Wrapper for Yamagi's game local.h to resolve memory tag conflicts
 * with the Dreamcast ramcast memory manager.
 */

#ifndef MAKRONCAST_G_LOCAL_H
#define MAKRONCAST_G_LOCAL_H

// Temporarily rename the original tags to avoid redefinition warnings/errors
#define TAG_GAME _UNUSED_YQ2_TAG_GAME_
#define TAG_LEVEL _UNUSED_YQ2_TAG_LEVEL_

#include "../../../../yquake2/src/game/header/local.h"

// Restore Makroncast's ramcast-compatible tags
#undef TAG_GAME
#undef TAG_LEVEL

// Re-include our memory header to ensure the correct tags are active
#include "../../../../src/common/header/memory.h"

#endif
