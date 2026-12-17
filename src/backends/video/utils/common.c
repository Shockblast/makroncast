/*
 * Makroncast - common.c (Renderer Proxy)
 * 
 * Provides renderer globals while avoiding conflicts with engine-side 
 * Com_Error and Com_DPrintf.
 */

#include "../ref.h"

refdef_t r_newrefdef;
// viddef_t vid; // Makroncast: Removed to unify with Yamagi's viddef global

void R_Printf(int level, const char* msg, ...)
{
	va_list argptr;
	char buffer[1024];

	va_start(argptr, msg);
	vsnprintf(buffer, sizeof(buffer), msg, argptr);
	va_end(argptr);

	if (level == PRINT_DEVELOPER)
	{
		Com_DPrintf("%s", buffer);
	}
	else
	{
		Com_Printf("%s", buffer);
	}
}
