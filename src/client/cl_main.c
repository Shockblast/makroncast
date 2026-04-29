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

// Memory pointers used by the legacy Makroncast cl_main
static void *cl_ptr = NULL;
static void *cls_ptr = NULL;
static void *cl_parse_entities_island = NULL;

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
	// Legacy Makroncast pointer logic (kept for compatibility)
	if (!cl_ptr)
	{
		cl_ptr = Mem_IslandAlloc(globals_island, sizeof(client_state_t));
		cls_ptr = Mem_IslandAlloc(globals_island, sizeof(client_static_t));
		if (!cl_ptr || !cls_ptr)
			Com_Error(ERR_FATAL, "CL_InitLocal: Failed to allocate cl/cls from globals_island");
		Mem_Zero(cl_ptr, sizeof(client_state_t));
		Mem_Zero(cls_ptr, sizeof(client_static_t));
	}

	if (!cl_parse_entities_island)
	{
		cl_parse_entities_island = Mem_IslandAlloc(globals_island, MAX_PARSE_ENTITIES * sizeof(entity_state_t));
		if (!cl_parse_entities_island)
			Com_Error(ERR_FATAL, "CL_InitLocal: Failed to allocate cl_parse_entities from globals_island");
		Mem_Zero(cl_parse_entities_island, MAX_PARSE_ENTITIES * sizeof(entity_state_t));
	}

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
		void *sp;
#ifndef PLATFORM_PC
		__asm__ __volatile__("mov r15, %0" : "=r" (sp));
#else
		sp = 0;
#endif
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
