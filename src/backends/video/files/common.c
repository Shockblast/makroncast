/*
 * Makroncast - common.c (Renderer Proxy)
 * 
 * Provides renderer globals while avoiding conflicts with engine-side 
 * Com_Error and Com_DPrintf.
 */

#include "../../../client/vid/header/ref.h"

refdef_t r_newrefdef;
// viddef_t vid; // Makroncast: Removed to unify with Yamagi's viddef global

void R_Printf(int level, const char* msg, ...)
{
	va_list argptr;
	va_start(argptr, msg);
	ri.Com_VPrintf(level, msg, argptr);
	va_end(argptr);
}
