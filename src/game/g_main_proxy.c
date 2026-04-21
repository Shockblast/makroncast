/*
 * Makroncast - g_main_proxy.c
 * 
 * Wraps Yamagi's g_main.c to avoid conflicts with engine-side 
 * Sys_Error and Com_Printf.
 */

// Avoid conflicts with engine
#define Com_Printf Yamagi_Game_Com_Printf
#define Sys_Error Yamagi_Game_Sys_Error

#include "../../yquake2/src/game/g_main.c"

#undef Com_Printf
#undef Sys_Error
