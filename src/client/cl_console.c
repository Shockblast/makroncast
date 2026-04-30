/*
 * Makroncast - cl_console.c
 * 
 * [Tier 3 Override]
 * 
 * Proxy for the console system. Fixes the annoying Quake 2 behavior 
 * where the console cannot be toggled OFF using the console key 
 * while disconnected (at the main menu).
 */

#include "header/client.h"

// Redefine to allow wrapping the original implementation
#define Con_ToggleConsole_f Con_ToggleConsole_Original_f

// Include the full Yamagi implementation
#include "../../yquake2/src/client/cl_console.c"

#undef Con_ToggleConsole_f

/*
========================
Con_ToggleConsole_f
========================
*/
void Con_ToggleConsole_f(void)
{
	// Makroncast Fix: If the console is already open, always allow closing it.
	// Original Q2 logic prevents closing via toggle key if cls.state == ca_disconnected.
	if (cls.key_dest == key_console)
	{
		M_ForceMenuOff();
		Cvar_Set("paused", "0");

		/* play music if it was paused by the console */
		if (Cvar_VariableValue("ogg_pausewithgame") == 1 &&
		    OGG_Status() == PAUSE)
		{
		    Cbuf_AddText("ogg toggle\n");
		}
		return;
	}

	// Otherwise, use the original logic to open it or restart demo loop
	Con_ToggleConsole_Original_f();
}
