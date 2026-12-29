/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * The Quake II CVAR subsystem. Implements dynamic variable handling.
 *
 * =======================================================================
 */

#include "header/common.h"
#ifdef PLATFORM_DC
#include "../backends/hal_fs.h"
#endif

#include <stddef.h>

cvar_t *cvar_vars;



static char *
Cvar_CopyString(char *old_str, const char *new_value)
{
	size_t ol, nl;

	if (!new_value)
	{
		new_value = "";
	}

	if (!old_str)
	{
		return CopyString(new_value);
	}

	ol = Z_BlockSize(old_str);
	nl = strlen(new_value) + 1;

	if (nl > ol)
	{
		old_str = Z_Realloc(old_str, nl);
	}

	strcpy(old_str, new_value);

	return old_str;
}

static qboolean
Cvar_InfoValidate(const char *s)
{
	if (strstr(s, "\\"))
	{
		return false;
	}

	if (strstr(s, "\""))
	{
		return false;
	}

	if (strstr(s, ";"))
	{
		return false;
	}

	return true;
}

#ifdef DEBUG_BUILD
#define CVAR_PTR_SANITY(ptr, label, index) \
	do { \
		uintptr_t _ptr = (uintptr_t)(ptr); \
		if (_ptr < PTR_SANITY_LOW) { \
			Com_Error(ERR_FATAL, "CVAR_CORRUPTION: %s at node #%d is 0x%08x (NULL/low)", label, index, (unsigned int)_ptr); \
		} \
		if (PTR_SANITY_HIGH_ENABLED && (_ptr > PTR_SANITY_HIGH)) { \
			Com_Error(ERR_FATAL, "CVAR_CORRUPTION: %s at node #%d is 0x%08x (kernel space)", label, index, (unsigned int)_ptr); \
		} \
	} while(0)

#define CVAR_CANARY_PRE  0xCA1ACADE
#define CVAR_CANARY_POST 0xDEADCA1A

typedef struct {
	uint32_t canary_pre;
	cvar_t   cvar;
	uint32_t canary_post;
} cvar_guarded_t;
#else
#define CVAR_PTR_SANITY(ptr, label, index) ((void)0)
#endif

static cvar_t *
Cvar_FindVar(const char *var_name)
{
	cvar_t *var;
	int count = 0;

	for (var = cvar_vars; var; var = var->next)
	{
		CVAR_PTR_SANITY(var, "var pointer", count);
		CVAR_PTR_SANITY(var->name, "var->name", count);

		if (!strcmp(var_name, var->name))
		{
			return var;
		}
		count++;
	}

	return NULL;
}

#ifdef DEBUG_BUILD
void
Cvar_CheckIntegrity(void)
{
	cvar_t *var;
	int count = 0;

	for (var = cvar_vars; var; var = var->next)
	{
		if (!PTR_SANITY_OK(var))
		{
			Com_Error(ERR_FATAL, "Cvar_CheckIntegrity: corrupt var pointer 0x%08x at node #%d",
				(unsigned int)(uintptr_t)var, count);
		}
		if (!var->name || !PTR_SANITY_OK(var->name))
		{
			Com_Error(ERR_FATAL, "Cvar_CheckIntegrity: corrupt name pointer 0x%08x at node #%d",
				(unsigned int)(uintptr_t)var->name, count);
		}
		if (var == var->next)
		{
			Com_Error(ERR_FATAL, "Cvar_CheckIntegrity: self-referencing next at node #%d (name=%s)",
				count, var->name);
		}

		cvar_guarded_t *g = (cvar_guarded_t *)((char *)var - offsetof(cvar_guarded_t, cvar));
		if (g->canary_pre != CVAR_CANARY_PRE)
		{
			Com_Error(ERR_FATAL, "Cvar_CheckIntegrity: pre-canary overwritten at node #%d (name=%s) "
				"expected=0x%08x got=0x%08x",
				count, var->name, CVAR_CANARY_PRE, (unsigned int)g->canary_pre);
		}
		if (g->canary_post != CVAR_CANARY_POST)
		{
			Com_Error(ERR_FATAL, "Cvar_CheckIntegrity: post-canary overwritten at node #%d (name=%s) "
				"expected=0x%08x got=0x%08x",
				count, var->name, CVAR_CANARY_POST, (unsigned int)g->canary_post);
		}

		count++;
	}
}
#endif

static qboolean
Cvar_IsFloat(const char *s)
{
	int dot = '.';

	if (*s == '-')
	{
		s++;
	}

	if (!*s)
	{
		return false;
	}

	do {
		int c;

		c = *s++;

		if (c == dot)
		{
			dot = 0;
		}
		else if (c < '0' || c > '9')
		{
			return false;
		}
	} while (*s);

	return true;
}

float
Cvar_VariableValue(const char *var_name)
{
	const cvar_t *var;

	var = Cvar_FindVar(var_name);

	if (!var)
	{
		return 0;
	}

	return strtod(var->string, (char **)NULL);
}

const char *
Cvar_VariableString(const char *var_name)
{
	const cvar_t *var;

	var = Cvar_FindVar(var_name);

	return var ? var->string : "";
}

/*
 * If the variable already exists, the value will not be set
 * The flags will be or'ed in if the variable exists.
 */
static cvar_t *
Cvar_AddToList(const char *var_name, const char *var_value, int flags)
{
	cvar_t *var;
	cvar_t **pos;

#ifdef DEBUG_BUILD
	cvar_guarded_t *g = Z_TagMalloc(sizeof(cvar_guarded_t), TAG_CVAR);
	if (g)
	{
		MEM_Zero(g, sizeof(cvar_guarded_t));
		g->canary_pre = CVAR_CANARY_PRE;
		g->canary_post = CVAR_CANARY_POST;
		var = &g->cvar;
	}
	else
	{
		var = NULL;
	}
#else
	var = Z_TagMalloc(sizeof(*var), TAG_CVAR);
	if (var) MEM_Zero(var, sizeof(*var));
#endif

	var->name = CopyString(var_name);
	var->string = CopyString(var_value);
	var->default_string = CopyString(var_value);
	var->flags = flags;
	var->modified = true;
	var->value = strtod(var_value, (char **)NULL);
	cvar_change_serial++;

#ifdef DEBUG_BUILD
	Cvar_CheckIntegrity();
#endif

	pos = &cvar_vars;

	while (*pos && strcmp((*pos)->name, var->name) < 0)
	{
		pos = &(*pos)->next;
	}

	var->next = *pos;
	*pos = var;

#ifdef DEBUG_BUILD
	Cvar_CheckIntegrity();
#endif

	return var;
}

static cvar_t *
Cvar_GetNew(const char *var_name, const char *var_value, int flags)
{
	if (!var_value)
	{
		return NULL;
	}

	if (flags & (CVAR_USERINFO | CVAR_SERVERINFO))
	{
		if (!Cvar_InfoValidate(var_name))
		{
			Com_Printf("invalid info cvar name\n");
			return NULL;
		}

		if (!Cvar_InfoValidate(var_value))
		{
			Com_Printf("invalid info cvar value\n");
			return NULL;
		}
	}

	// if $game is the default one ("baseq2"), then use "" instead because
	// other code assumes this behavior (e.g. FS_BuildGameSpecificSearchPath())
	if (strcmp(var_name, "game") == 0 && strcmp(var_value, BASEDIRNAME) == 0)
	{
		var_value = "";
	}

	return Cvar_AddToList(var_name, var_value, flags);
}

cvar_t *
Cvar_Get(const char *var_name, const char *var_value, int flags)
{
	cvar_t *var;

	if (!var_value)
	{
		return NULL;
	}

	if (flags & (CVAR_USERINFO | CVAR_SERVERINFO))
	{
		if (!Cvar_InfoValidate(var_name))
		{
			Com_Printf("invalid info cvar name\n");
			return NULL;
		}

		if (!Cvar_InfoValidate(var_value))
		{
			Com_Printf("invalid info cvar value\n");
			return NULL;
		}
	}

	// if $game is the default one ("baseq2"), then use "" instead because
	// other code assumes this behavior (e.g. FS_BuildGameSpecificSearchPath())
	if (strcmp(var_name, "game") == 0 && strcmp(var_value, BASEDIRNAME) == 0)
	{
		var_value = "";
	}

	var = Cvar_FindVar(var_name);

	if (var)
	{
		var->flags |= flags;
		var->default_string = Cvar_CopyString(var->default_string, var_value);

		return var;
	}

	return Cvar_AddToList(var_name, var_value, flags);
}

static cvar_t *
Cvar_SetVar(cvar_t *var, const char *value, qboolean force)
{
	if (var->flags & (CVAR_USERINFO | CVAR_SERVERINFO))
	{
		if (!Cvar_InfoValidate(value))
		{
			Com_Printf("invalid info cvar value\n");
			return var;
		}
	}

	// if $game is the default one ("baseq2"), then use "" instead because
	// other code assumes this behavior (e.g. FS_BuildGameSpecificSearchPath())
	if (strcmp(var->name, "game") == 0 && strcmp(value, BASEDIRNAME) == 0)
	{
		value = "";
	}

	if (!force)
	{
		if (var->flags & CVAR_NOSET)
		{
			Com_Printf("%s is write protected.\n", var->name);
			return var;
		}

		if (var->flags & CVAR_LATCH)
		{
			if (var->latched_string)
			{
				if (strcmp(value, var->latched_string) == 0)
				{
					return var;
				}

				Z_Free(var->latched_string);
				var->latched_string = NULL;
			}
			else
			{
				if (strcmp(value, var->string) == 0)
				{
					return var;
				}
			}

			if (Com_ServerState())
			{
				Com_Printf("%s will be changed for next game.\n", var->name);
				var->latched_string = CopyString(value);
			}
			else
			{
				var->string = Cvar_CopyString(var->string, value);
				var->value = (float)strtod(var->string, (char **)NULL);

				if (!strcmp(var->name, "game"))
				{
					FS_BuildGameSpecificSearchPath(var->string);
				}
			}
			cvar_change_serial++;

			return var;
		}
	}
	else
	{
		if (var->latched_string)
		{
			Z_Free(var->latched_string);
			var->latched_string = NULL;
		}
	}

	if (!strcmp(value, var->string))
	{
		return var;
	}

	var->modified = true;

	if (var->flags & CVAR_USERINFO)
	{
		userinfo_modified = true;
	}

	var->string = Cvar_CopyString(var->string, value);
	var->value = strtod(var->string, (char **)NULL);
	cvar_change_serial++;

	return var;
}

static cvar_t *
Cvar_Set2(const char *var_name, const char *value, qboolean force)
{
	cvar_t *var;

#ifdef DEBUG_BUILD
	Cvar_CheckIntegrity();
#endif

	var = Cvar_FindVar(var_name);

#ifdef DEBUG_BUILD
	Cvar_CheckIntegrity();
#endif

	return (!var) ?
		Cvar_GetNew(var_name, value, 0) :
		Cvar_SetVar(var, value, force);
}

cvar_t *
Cvar_ForceSet(const char *var_name, const char *value)
{
	return Cvar_Set2(var_name, value, true);
}

cvar_t *
Cvar_Set(const char *var_name, const char *value)
{
	return Cvar_Set2(var_name, value, false);
}

cvar_t *
Cvar_FullSet(const char *var_name, const char *value, int flags)
{
	cvar_t *var;

	var = Cvar_FindVar(var_name);

	if (!var)
	{
		return Cvar_GetNew(var_name, value, flags);
	}

	var->modified = true;

	if (var->flags & CVAR_USERINFO)
	{
		userinfo_modified = true;
	}

	// if $game is the default one ("baseq2"), then use "" instead because
	// other code assumes this behavior (e.g. FS_BuildGameSpecificSearchPath())
	if (strcmp(var_name, "game") == 0 && strcmp(value, BASEDIRNAME) == 0)
	{
		value = "";
	}

	var->string = Cvar_CopyString(var->string, value);
	var->value = (float)strtod(var->string, (char **)NULL);
	cvar_change_serial++;

	var->flags = flags;

	return var;
}

void
Cvar_SetValue(const char *var_name, float value)
{
	char val[32];

	if (value == (int)value)
	{
		Com_sprintf(val, sizeof(val), "%i", (int)value);
	}
	else
	{
		Com_sprintf(val, sizeof(val), "%f", value);
	}

	Cvar_Set(var_name, val);
}

/*
 * Any variables with latched values will now be updated
 */
void
Cvar_GetLatchedVars(void)
{
	cvar_t *var;

	for (var = cvar_vars; var; var = var->next)
	{
		if (!var->latched_string)
		{
			continue;
		}

		Z_Free(var->string);
		var->string = var->latched_string;
		var->latched_string = NULL;
		var->value = strtod(var->string, (char **)NULL);
		cvar_change_serial++;

		if (!strcmp(var->name, "game"))
		{
			FS_BuildGameSpecificSearchPath(var->string);
		}
	}
}

/*
 * Handles variable inspection and changing from the console
 */
qboolean
Cvar_Command(void)
{
	cvar_t *v;

	/* check variables */
	v = Cvar_FindVar(Cmd_Argv(0));

	if (!v)
	{
		return false;
	}

	/* perform a variable print or set */
	if (Cmd_Argc() == 1)
	{
		Com_Printf("\"%s\" is \"%s\"\n", v->name, v->string);
		return true;
	}

	/* Another evil hack: The user has just changed 'game' trough
	   the console. We reset userGivenGame to that value, otherwise
	   we would revert to the initialy given game at disconnect. */
	if (strcmp(v->name, "game") == 0)
	{
		Q_strlcpy(userGivenGame, Cmd_Argv(1), sizeof(userGivenGame));
	}

	Cvar_SetVar(v, Cmd_Argv(1), false);
	return true;
}

/*
 * Allows setting and defining of arbitrary cvars from console
 */
static void
Cvar_Set_f(void)
{
	const char *firstarg;
	int c;

	c = Cmd_Argc();

	if ((c != 3) && (c != 4))
	{
		Com_Printf("usage: set <variable> <value> [u / s]\n");
		return;
	}

	firstarg = Cmd_Argv(1);

	if (c == 4)
	{
		int flags;

		if (!strcmp(Cmd_Argv(3), "a"))
		{
			flags = CVAR_ARCHIVE;
		}
		else if (!strcmp(Cmd_Argv(3), "u"))
		{
			flags = CVAR_USERINFO;
		}
		else if (!strcmp(Cmd_Argv(3), "s"))
		{
			flags = CVAR_SERVERINFO;
		}
		else
		{
			Com_Printf("flags can only be 'a', 'u' or 's'\n");
			return;
		}

		Cvar_FullSet(firstarg, Cmd_Argv(2), flags);
	}
	else
	{
		Cvar_Set(firstarg, Cmd_Argv(2));
	}
}

/*
 * Appends lines containing "set variable value" for all variables
 * with the archive flag set to true.
 */
void
Cvar_WriteVariables(const char *path)
{
	const cvar_t *var;

#ifdef PLATFORM_DC
	FILE *f;
	char line[512];
	int n;

	/* Dreamcast: append via IO_* (libkosfat's O_APPEND path rejects
	 * writes; IO_FOpen emulates append with seek-to-EOF as r+). Q_fopen
	 * is stdio (real FILE*) and cannot be mixed with IO_FWrite. */
	f = IO_FOpen(path, "a");
	if (!f)
	{
		return;
	}
	for (var = cvar_vars; var; var = var->next)
	{
		if (!(var->flags & CVAR_ARCHIVE))
		{
			continue;
		}
		n = snprintf(line, sizeof(line), "set %s \"%s\"\n",
			var->name, var->string);
		if (n > 0)
		{
			if (n >= (int)sizeof(line))
			{
				n = (int)sizeof(line) - 1;
			}
			IO_FWrite(line, 1, (size_t)n, f);
		}
	}
	IO_FClose(f);
#else
	FILE *f;

	f = Q_fopen(path, "a");
	if (!f)
	{
		return;
	}

	for (var = cvar_vars; var; var = var->next)
	{
		if (var->flags & CVAR_ARCHIVE)
		{
			fprintf(f, "set %s \"%s\"\n", var->name, var->string);
		}
	}

	fclose(f);
#endif
}

static void
Cvar_List_f(void)
{
	cvar_t *var;
	int i, total;
	const char *filter = "";

	/* Optional substring filter (e.g. "cvarlist r_draw" or "cvarlist light"):
	 * serial-friendly lookup of a few cvars without the full 300-line dump. */
	if (Cmd_Argc() > 1)
	{
		filter = Cmd_Argv(1);
	}

	i = 0;
	total = 0;

	for (var = cvar_vars; var; var = var->next, total++)
	{
		if (filter[0] && !strstr(var->name, filter))
		{
			continue;
		}

		i++;

		if (var->flags & CVAR_ARCHIVE)
		{
			Com_Printf("*");
		}
		else
		{
			Com_Printf(" ");
		}

		if (var->flags & CVAR_USERINFO)
		{
			Com_Printf("U");
		}
		else
		{
			Com_Printf(" ");
		}

		if (var->flags & CVAR_SERVERINFO)
		{
			Com_Printf("S");
		}
		else
		{
			Com_Printf(" ");
		}

		if (var->flags & CVAR_NOSET)
		{
			Com_Printf("-");
		}
		else if (var->flags & CVAR_LATCH)
		{
			Com_Printf("L");
		}
		else
		{
			Com_Printf(" ");
		}

		Com_Printf(" %s \"%s\"\n", var->name, var->string);
	}

	if (filter[0])
	{
		Com_Printf("%i cvars matching \"%s\" (%i total)\n", i, filter, total);
	}
	else
	{
		Com_Printf("%i cvars\n", i);
	}
}

qboolean userinfo_modified;
unsigned int cvar_change_serial;

static char *
Cvar_BitInfo(int bit)
{
	static char info[MAX_INFO_STRING];
	cvar_t *var;

	info[0] = 0;

	for (var = cvar_vars; var; var = var->next)
	{
		if (var->flags & bit)
		{
			Info_SetValueForKey(info, var->name, var->string);
		}
	}

	return info;
}

/*
 * returns an info string containing
 * all the CVAR_USERINFO cvars
 */
char *
Cvar_Userinfo(void)
{
	return Cvar_BitInfo(CVAR_USERINFO);
}

/*
 * returns an info string containing
 * all the CVAR_SERVERINFO cvars
 */
char *
Cvar_Serverinfo(void)
{
	return Cvar_BitInfo(CVAR_SERVERINFO);
}

/*
 * Increments the given cvar by 1 or adds the
 * optional given float value to it.
 */
static void
Cvar_Inc_f(void)
{
	const char *var_name;
	char string[MAX_QPATH];
	cvar_t *var;
	float value;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: %s <cvar> [value]\n", Cmd_Argv(0));
		return;
	}

	var_name = Cmd_Argv(1);
	var = Cvar_FindVar(var_name);

	if (!var)
	{
		Com_Printf("%s is not a cvar\n", var_name);
		return;
	}

	if (!Cvar_IsFloat(var->string))
	{
		Com_Printf("\"%s\" is \"%s\", can't %s\n", var->name, var->string, Cmd_Argv(0));
		return;
	}

	value = 1;

	if (Cmd_Argc() > 2)
	{
		value = atof(Cmd_Argv(2));
	}

	if (!strcmp(Cmd_Argv(0), "dec"))
	{
		value = -value;
	}

	Com_sprintf(string, sizeof(string), "%f", var->value + value);
	Cvar_SetVar(var, string, false);
}

/*
 * Resets a cvar to its default value.
 */
static void
Cvar_Reset_f(void)
{
	const char *var_name;
	cvar_t *var;

	if (Cmd_Argc() < 2)
	{
		Com_Printf("Usage: %s <cvar>\n", Cmd_Argv(0));
		return;
	}

	var_name = Cmd_Argv(1);
	var = Cvar_FindVar(var_name);

	if (!var)
	{
		Com_Printf("%s is not a cvar\n", var_name);
		return;
	}

	Com_Printf("%s: %s\n", var->name, var->default_string);
	Cvar_SetVar(var, var->default_string, false);
}

/*
 * Resets all known cvar (with the exception of `game') to
 * their default values.
 */
static void
Cvar_ResetAll_f(void)
{
	cvar_t *var;

	for (var = cvar_vars; var; var = var->next)
	{
		if ((var->flags & CVAR_NOSET))
		{
			continue;
		}
		else if (strcmp(var->name, "game") == 0)
		{
			continue;
		}

		Cvar_SetVar(var, var->default_string, false);
	}
}

/*
 * Toggles a cvar between 0 and 1 or the given values.
 */
static void
Cvar_Toggle_f(void)
{
	const char *var_name;
	cvar_t *var;
	int i, argc = Cmd_Argc();

	if (argc < 2)
	{
		Com_Printf("Usage: %s <cvar> [values]\n", Cmd_Argv(0));
		return;
	}

	var_name = Cmd_Argv(1);
	var = Cvar_FindVar(var_name);

	if (!var)
	{
		Com_Printf("%s is not a cvar\n", var_name);
		return;
	}

	if (argc < 3)
	{
		if (!strcmp(var->string, "0"))
		{
			Cvar_SetVar(var, "1", false);
		}
		else if (!strcmp(var->string, "1"))
		{
			Cvar_SetVar(var, "0", false);
		}
		else
		{
			Com_Printf("\"%s\" is \"%s\", can't toggle\n", var->name, var->string);
		}

		return;
	}

	for (i = 0; i < argc - 2; i++)
	{
		if (!Q_stricmp(var->string, Cmd_Argv(2 + i)))
		{
			i = (i + 1) % (argc - 2);
			Cvar_SetVar(var, Cmd_Argv(2 + i), false);

			return;
		}
	}

	Com_Printf("\"%s\" is \"%s\", can't cycle\n", var->name, var->string);
}

/*
 * Reads in all archived cvars
 */
void
Cvar_Init(void)
{
	cvar_vars = NULL;

	Cmd_AddCommand("cvarlist", Cvar_List_f);
	Cmd_AddCommand("dec", Cvar_Inc_f);
	Cmd_AddCommand("inc", Cvar_Inc_f);
	Cmd_AddCommand("reset", Cvar_Reset_f);
	Cmd_AddCommand("resetall", Cvar_ResetAll_f);
	Cmd_AddCommand("set", Cvar_Set_f);
	Cmd_AddCommand("toggle", Cvar_Toggle_f);
}

/*
 * Free list of cvars
 */
static void
Cvar_FreeList(void)
{
	cvar_t *var;

	for (var = cvar_vars; var;)
	{
		cvar_t *next;

		Z_Free(var->name);
		Z_Free(var->string);
		Z_Free(var->default_string);
		Z_Free(var->latched_string);

		next = var->next;

#ifdef DEBUG_BUILD
		{
			cvar_guarded_t *g = (cvar_guarded_t *)((char *)var - offsetof(cvar_guarded_t, cvar));
			Z_Free(g);
		}
#else
		Z_Free(var);
#endif

		var = next;
	}

	cvar_vars = NULL;
}

void
Cvar_Fini(void)
{
	Cvar_FreeList();

	Cmd_RemoveCommand("cvarlist");
	Cmd_RemoveCommand("dec");
	Cmd_RemoveCommand("inc");
	Cmd_RemoveCommand("reset");
	Cmd_RemoveCommand("resetall");
	Cmd_RemoveCommand("set");
	Cmd_RemoveCommand("toggle");
}

