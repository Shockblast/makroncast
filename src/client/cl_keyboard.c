/*
 * Makroncast - cl_keyboard.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Client-side keyboard and binding management.
 */

#include "header/client.h"

// Redefine to allow capturing core implementation
#define Key_SetBinding Key_SetBinding_Original
#define Key_Event Key_Event_Original

// Include the full Yamagi implementation
#include "../../yquake2/src/client/cl_keyboard.c"

#undef Key_SetBinding
#undef Key_Event

/* 
=====================================================================
MAKRONCAST OVERRIDES
=====================================================================
*/

/*
 * Enhanced Key_Event to fix console toggle issues.
 * Forces the "toggleconsole" command to execute even when the console 
 * is open and the key would normally be typed as a character.
 */
void Key_Event(int key, qboolean down, qboolean special)
{
	// Convert special console keys to K_CONSOLE to ensure the console toggles correctly on all layouts
	if (key == '`' || key == '~' || key == '^')
	{
		key = K_CONSOLE;
	}
	else if (key >= 0 && key < K_LAST)
	{
		char *kb = keybindings[key];
		if (kb && !Q_stricmp(kb, "toggleconsole"))
		{
			key = K_CONSOLE;
		}
	}

	if (down && cls.key_dest == key_console)
	{
		char *kb = keybindings[key];
		
		// If the key is bound to toggleconsole, prioritize closing the console
		// over typing the character (fixes Spanish/LatAm keyboard issues)
		if (kb && !Q_stricmp(kb, "toggleconsole"))
		{
			Con_ToggleConsole_f();
			return;
		}
	}

	// Fallback to original Yamagi logic
	Key_Event_Original(key, down, special);
}

/*
 * Returns the key number bound to the specified command.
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
 * Optimized version of Key_SetBinding for Makroncast.
 * Redirects allocations to Z_Malloc for consistency.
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
