/*
 * Makroncast - sv_main.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Dreamcast-specific server logic.
 * Wraps the Yamagi core sv_main.c to provide an optimized version of 
 * SV_PrepWorldFrame for the SH-4 architecture.
 */

#include "header/server.h"

// Redefine to allow capturing the core implementation if needed
#define SV_PrepWorldFrame SV_PrepWorldFrame_Original
#define SV_Frame SV_Frame_Original

// Include the standard Yamagi implementation
#include "../../yquake2/src/server/sv_main.c"

#undef SV_PrepWorldFrame
#undef SV_Frame

/*
=====================================================================

DREAMCAST SPECIFIC OVERRIDES

=====================================================================
*/

void SV_Frame(int usec)
{
	Metrics_Begin("SV_Frame");
	SV_Frame_Original(usec);
	Metrics_End();
}

/*
 * Optimized version of SV_PrepWorldFrame for Dreamcast.
 * Minimizes memory access and uses more efficient edict traversal.
 */
void
SV_PrepWorldFrame(void)
{
	edict_t *ent = ge->edicts;
	int i;
	int size = ge->edict_size;

	for (i = 0; i < ge->num_edicts; i++)
	{
		/* events only last for a single message */
		ent->s.event = 0;
		ent = (edict_t *)((byte *)ent + size);
	}
}
