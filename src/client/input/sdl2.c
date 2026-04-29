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

// Avoid conflicts with src/backends/linux/system.c
#define sys_frame_time Yamagi_Internal_sys_frame_time

// Avoid conflicts with src/client/vid/glimp_sdl2.c
#define joy_current_lbls Yamagi_Internal_joy_current_lbls
#define joy_altselector_pressed Yamagi_Internal_joy_altselector_pressed

// Include the standard Yamagi implementation (3000+ lines of robust logic)
#include "../../yquake2/src/client/input/sdl2.c"

// Stub for Gyro calibration (Menu system integration)
void CalibrationFinishedCallback(void) {}

#undef sys_frame_time
#undef joy_current_lbls
#undef joy_altselector_pressed
