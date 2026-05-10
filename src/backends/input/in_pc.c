/*
 * Makroncast - sdl2.c (Input Proxy)
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Wraps Yamagi's original sdl2.c to provide robust PC input 
 * while avoiding symbol conflicts with Makroncast's backend and 
 * graphics modules.
 */

#include "header/client.h"
#include "input/header/input.h"

// Avoid conflicts with src/client/vid/glimp_sdl2.c
#define joy_current_lbls Yamagi_Internal_joy_current_lbls
#define joy_altselector_pressed Yamagi_Internal_joy_altselector_pressed

// Rename original functions to wrap them
#define IN_Update Yamagi_IN_Update
#define IN_Move Yamagi_IN_Move

// Include the standard Yamagi implementation (3000+ lines of robust logic)
#include "../../yquake2/src/client/input/sdl2.c"

// Restore original names
#undef IN_Update
#undef IN_Move

void IN_Update(void)
{
	Yamagi_IN_Update();
}

void IN_Move(usercmd_t *cmd)
{
	Yamagi_IN_Move(cmd);
}

// Stub for Gyro calibration (Menu system integration)
void CalibrationFinishedCallback(void) {}

#undef joy_current_lbls
#undef joy_altselector_pressed
