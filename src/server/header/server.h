/*
 * Makroncast - server.h (Server Module Wrapper)
 * 
 * Centralizes server-side overrides and captures for the SH-4 
 * optimized virtual forking.
 */

#ifndef MAKRONCAST_SV_SERVER_H
#define MAKRONCAST_SV_SERVER_H

/*
 * Virtual Forking Helpers:
 * These defines allow us to include the original Yamagi source files
 * while capturing their main functions under an "_Original" suffix.
 * This lets us call the original code from our optimized versions.
 */

#ifdef CAPTURE_SV_MAIN
    #define SV_PrepWorldFrame SV_PrepWorldFrame_Original
    #define SV_Frame          SV_Frame_Original
#endif

#ifdef CAPTURE_SV_ENTITIES
    #define SV_FatPVS           SV_FatPVS_Original
    #define SV_BuildClientFrame SV_BuildClientFrame_Original
#endif

// Original Yamagi server.h (Server Definitions)
#include "../../../../yquake2/src/server/header/server.h"

/*
 * Cleanup of captures:
 * This ensures that other files including server.h see the 
 * standard function names.
 */
#undef SV_PrepWorldFrame
#undef SV_Frame
#undef SV_FatPVS
#undef SV_BuildClientFrame

#endif
