#ifndef LIMITS_DC_H
#define LIMITS_DC_H

/* 
 * Dreamcast Memory Limits
 * Optimized for 16MB RAM environment.
 */

#define MAX_CLIENTS     4      /* Limit to 4 for split-screen */
#define MAX_EDICTS      768    /* "Golden Middle" - Safe for complex maps, saves RAM */
#define MAX_LIGHTSTYLES 256
#define MAX_MODELS      256
#define MAX_SOUNDS      256
#define MAX_IMAGES      256
#define MAX_ITEMS       256
#define MAX_GENERAL     (MAX_CLIENTS * 2)

/* OS / Path Limits */
#define MAX_OSPATH              256
#define LATCH_CVAR_SAVELENGTH   128

#endif /* LIMITS_DC_H */
