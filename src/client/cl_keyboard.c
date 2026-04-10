/*
 * Makroncast - cl_keyboard.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Client-side keyboard and binding management.
 * Wraps the Yamagi core cl_keyboard.c to provide custom memory allocation
 * for bindings (Z_Malloc integration) and adds Key_EnumBindings for the 
 * Makroncast menu system.
 */

#include "header/client.h"

// Redefine to allow capturing core implementation
#define Key_SetBinding Key_SetBinding_Original

// Include the full Yamagi implementation to recover 1500+ lines of logic
#include "../../yquake2/src/client/cl_keyboard.c"

#undef Key_SetBinding

/*
=====================================================================

NATIVE MAKRONCAST ADDITIONS

=====================================================================
*/

/*
 * Returns the key number bound to the specified command.
 * If multiple keys are bound, start searching from 'start'.
 * Returns -1 if no (more) keys are bound.
 * Used by the Dreamcast-specific menu system.
 */
int
Key_EnumBindings(int start, char *binding)
{
	int i;

	if (!binding || !binding[0])
	{
		return -1;
	}

	for (i = start; i < K_LAST; i++)
	{
		if (keybindings[i] && !Q_stricmp(keybindings[i], binding))
		{
			return i;
		}
	}

	return -1;
}

/* 
 * Optimized version of Key_SetBinding for Dreamcast.
 * Redirects allocations to Z_Malloc to support Dreamcast memory islands 
 * and persistent state management.
 */
void
Key_SetBinding(int keynum, char *binding)
{
	char *new;
	int l;

	if (keynum == -1)
	{
		return;
	}

	/* free old bindings */
	if (keybindings[keynum])
	{
		Z_Free(keybindings[keynum]);
		keybindings[keynum] = NULL;
	}

	if (!binding || !binding[0])
	{
		return;
	}

	/* allocate memory for new binding */
	l = strlen(binding);
	new = Z_Malloc(l + 1);
	Q_strlcpy(new, binding, l + 1);
	new[l] = 0;
	keybindings[keynum] = new;
}
