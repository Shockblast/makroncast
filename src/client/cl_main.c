/*
 * Makroncast - cl_main.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Dreamcast-specific main client loop.
 * Wraps the Yamagi core cl_main.c to add performance metrics, 
 * aggressive memory cleanup for the 16MB RAM limit, and persistent 
 * state management.
 */

#include "header/client.h"
#include "input/header/input.h"
#include "../common/header/metrics.h"
#include "../common/header/memory.h"

// Redefine functions to allow wrapping
#define CL_Frame CL_Frame_Original
#define CL_ClearState CL_ClearState_Original
#define CL_InitLocal CL_InitLocal_Original

// Include the standard Yamagi implementation
#include "../../yquake2/src/client/cl_main.c"

// Restore original names
#undef CL_Frame
#undef CL_ClearState
#undef CL_InitLocal

// Makroncast: Legacy pointers removed to unify with Yamagi globals.

/*
=====================================================================

DREAMCAST SPECIFIC OVERRIDES

=====================================================================
*/

/*
** CL_ClearState
** Aggressive memory cleanup to prevent OOM on Dreamcast.
*/
void CL_ClearState(void)
{
	/* Dreamcast: Invalidate renderer immediately to prevent race conditions 
	   if Com_Printf triggers a screen update during cleanup. */
	cl.refresh_prepped = false;

	CL_ClearEffects();
	CL_ClearTEnts();

	/* Dreamcast: Aggressive memory cleanup */
	SCR_StopCinematic(); /* Ensure cinematic/static image buffers are freed */
	S_StopAllSounds();
	// S_FreeAllSounds();   /* Safely free sound resources */
	
	extern void R_ClearMapBuffers(void);
	extern void R_FreeAllImages(void);
	
	R_FreeAllImages();   /* Safely free texture resources */
	R_ClearMapBuffers(); /* Free all renderer buffers (surfaces, edges, etc) */
	Mod_FreeAll();       /* Free model memory */

	// Call the original Yamagi cleanup for the core structures
	CL_ClearState_Original();
}

cvar_t *cl_stats_metrics;
cvar_t *cl_stats_mem;

/*
** CL_InitLocal
** Persistent state allocation.
*/
void CL_InitLocal(void)
{
	// Makroncast: Unified client state. 
	// Removed island allocations for cl/cls to prevent memory duplication and state desync.
	// The engine now uses the native BSS globals defined in Yamagi's cl_main.c.

	// Call original initialization
	CL_InitLocal_Original();

	// Register Makroncast-specific cvars that Yamagi doesn't have
	cl_stats_metrics = Cvar_Get("cl_stats_metrics", "1", CVAR_ARCHIVE);
	cl_stats_mem = Cvar_Get("cl_stats_mem", "0", 0);
}

/*
** CL_Frame
** Performance profiling wrapper.
*/
void CL_Frame(int packetdelta, int renderdelta, int timedelta, qboolean packetframe, qboolean renderframe)
{
	static int cl_frame_count = 0;
	if (renderframe) {
		static qboolean last_prepped = false;
		if (cl.refresh_prepped != last_prepped) {
			Com_Printf("DEBUG: cl.refresh_prepped changed to %d (state=%d)\n", cl.refresh_prepped, cls.state);
			last_prepped = cl.refresh_prepped;
		}

		void *sp;
#ifndef PLATFORM_PC
		__asm__ __volatile__("mov r15, %0" : "=r" (sp));
#else
		sp = 0;
#endif
		static int last_state_print = 0;
		int now = Sys_Milliseconds();
		// Safety: Force unpause if we get stuck (checked every frame, logged sparingly)
		if (Cvar_VariableValue("paused")) {
			static int last_pause_fix = 0;
			if (now - last_pause_fix > 5000) {
				Com_Printf("Safety: Forcing unpause\n");
				last_pause_fix = now;
			}
			Cvar_Set("paused", "0");
		}

		// Safety: Fix NaN angles (checked every frame, logged sparingly)
		for (int i=0; i<3; i++) {
			if (cl.viewangles[i] != cl.viewangles[i]) {
				static int last_nan_fix = 0;
				if (now - last_nan_fix > 5000) {
					Com_Printf("Safety: Fixing NaN viewangle[%d]\n", i);
					last_nan_fix = now;
				}
				cl.viewangles[i] = 0;
			}
		}

		if (now - last_state_print > 10000) {
			Com_DPrintf("Client State: %d, KeyDest: %d, Angles: (%.1f, %.1f, %.1f)\n", 
				cls.state, cls.key_dest, cl.viewangles[0], cl.viewangles[1], cl.viewangles[2]);
			last_state_print = now;
		}


		// DC_Debug("CL_Frame: Start Frame %d (State: %d, SP: %p)\n", ++cl_frame_count, cls.state, sp);
	}

	Metrics_Begin("CL_Frame");
	
	// Call original frame loop
	CL_Frame_Original(packetdelta, renderdelta, timedelta, packetframe, renderframe);
	
	Metrics_End();

	if (renderframe) {
		void *sp_end;
#ifndef PLATFORM_PC
		__asm__ __volatile__("mov r15, %0" : "=r" (sp_end));
#else
		sp_end = 0;
#endif
		// DC_Debug("CL_Frame: Finished Frame %d (SP: %p)\n", cl_frame_count, sp_end);
	}
}
