/*
 * Makroncast - cl_input.c (Input Proxy)
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Wraps Yamagi's original cl_input.c to provide diagnostic logging
 * without modifying the core submodule.
 */

#include "header/client.h"
#include "input/header/input.h"

// Redefine functions to allow wrapping
#define CL_BaseMove CL_BaseMove_Original
#define CL_RefreshCmd CL_RefreshCmd_Original
#define CL_SendCmd CL_SendCmd_Original

// Include the standard Yamagi implementation
#include "../../yquake2/src/client/cl_input.c"

// Restore original names
#undef CL_BaseMove
#undef CL_RefreshCmd
#undef CL_SendCmd

void CL_BaseMove(usercmd_t *cmd)
{
	CL_BaseMove_Original(cmd);
}

void CL_RefreshCmd(void)
{
	CL_RefreshCmd_Original();
}

void CL_SendCmd(void)
{
	CL_SendCmd_Original();
}
