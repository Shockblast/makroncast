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
 * The Quake II file system, implements generic file system operations
 * as well as the .pak file format.
 *
 * =======================================================================
 */

#include <libgen.h>
#include <kos.h>

#include "header/common.h"
#include "header/glob.h"

#include "../client/sound/header/vorbis.h"

extern void DC_Debug(const char *fmt, ...);
extern void Mem_Check(const char *label);

#define MAX_HANDLES 512
#define MAX_MODS 32
#define MAX_PAKS 100



typedef struct
{
	char name[MAX_QPATH];
	fsMode_t mode;
	FILE *file;           /* Only one will be used. */
} fsHandle_t;

typedef struct fsLink_s
{
	char *from;
	char *to;
	int length;
	struct fsLink_s *next;
} fsLink_t;

typedef struct
{
	char name[MAX_QPATH];
	int size;
	int offset;
} fsPackFile_t;

typedef struct
{
	char name[MAX_OSPATH];
	int numFiles;
	FILE *pak;
	qboolean isProtectedPak;
	fsPackFile_t *files;
} fsPack_t;

typedef struct fsSearchPath_s
{
	char path[MAX_OSPATH]; /* Only one used. */
	fsPack_t *pack; /* (path or pack) */
	struct fsSearchPath_s *next;
} fsSearchPath_t;

typedef enum
{
	PAK
} fsPackFormat_t;

typedef struct
{
	char *suffix;
	fsPackFormat_t format;
} fsPackTypes_t;

fsHandle_t *fs_handles = NULL;
fsLink_t *fs_links = NULL;
fsSearchPath_t *fs_searchPaths = NULL;
fsSearchPath_t *fs_baseSearchPaths = NULL;

/* Pack formats / suffixes. */
fsPackTypes_t fs_packtypes[] = {
	{"pak", PAK}
};

char datadir[MAX_OSPATH];
char fs_gamedir[MAX_OSPATH];
qboolean file_from_protected_pak;

cvar_t *fs_basedir;
cvar_t *fs_cddir;
cvar_t *fs_gamedirvar;
cvar_t *fs_debug;
cvar_t *fs_benchmark;

unsigned long fs_read_bytes;
unsigned long fs_read_ms;
unsigned long fs_open_ms;
unsigned long fs_seek_ms;

static void FS_CheckAutoLog(void)
{
	static int last_stats_time = 0;
	int now;

	if (!fs_benchmark || fs_benchmark->value < 2.0f)
	{
		return;
	}

	now = Sys_Milliseconds();

	if (now - last_stats_time > 1000)
	{
		last_stats_time = now;

		DC_Debug("FS_STATS: Open %lums | Seek %lums | Read %lums (%lu bytes)\n",
			fs_open_ms, fs_seek_ms, fs_read_ms, fs_read_bytes);

		fs_open_ms = 0;
		fs_seek_ms = 0;
		fs_read_ms = 0;
		fs_read_bytes = 0;
	}
}

static void FS_OptimizeFile(FILE *f)
{
	if (f)
	{
		// 32KB buffer to reduce syscall/read overhead significantly
		// Critical for Dreamcast/Flycast performance
		setvbuf(f, NULL, _IOFBF, 32768);
	}
}

fsHandle_t *FS_GetFileByHandle(fileHandle_t f);

// --------

// Raw search path, the actual search
// bath is build from this one.
typedef struct fsRawPath_s {
	char path[MAX_OSPATH];
	qboolean create;
	struct fsRawPath_s *next;
} fsRawPath_t;

fsRawPath_t *fs_rawPath;

// --------



// --------

/*
 * All of Quake's data access is through a hierchal file system, but the
 * contents of the file system can be transparently merged from several
 * sources.
 *
 * The "base directory" is the path to the directory holding the quake.exe and
 * all game directories.  The sys_* files pass this to host_init in
 * quakeparms_t->basedir.  This can be overridden with the "-basedir" command
 * line parm to allow code debugging in a different directory.  The base
 * directory is only used during filesystem initialization.
 *
 * The "game directory" is the first tree on the search path and directory that
 * all generated files (savegames, screenshots, demos, config files) will be
 * saved to.  This can be overridden with the "-game" command line parameter.
 * The game directory can never be changed while quake is executing.  This is
 * a precacution against having a malicious server instruct clients to write
 * files over areas they shouldn't.
 *
 */

static int
FS_FileLength(FILE *f)
{
	int pos; /* Current position. */
	int end; /* End of file. */

	pos = ftell(f);
	if (pos < 0)
	{
		Com_Printf("%s: refusing to ftell\n", __func__);
		return -1;
	}

	if (fs_benchmark && fs_benchmark->value)
	{
		int start = Sys_Milliseconds();
		if (fseek(f, 0, SEEK_END))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
		fs_seek_ms += (Sys_Milliseconds() - start);
	}
	else
	{
		if (fseek(f, 0, SEEK_END))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
	}

	end = ftell(f);

	if (fs_benchmark && fs_benchmark->value)
	{
		int start = Sys_Milliseconds();
		if (fseek(f, pos, SEEK_SET))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
		fs_seek_ms += (Sys_Milliseconds() - start);
	}
	else
	{
		if (fseek(f, pos, SEEK_SET))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
	}

	return end;
}

/*
 * Creates any directories needed to store the given filename.
 */
void
FS_CreatePath(const char *path)
{
	char *cur; /* Current '/'. */
	char *old; /* Old '/'. */
	char dir_path[MAX_OSPATH];

	FS_DPrintf("%s(%s)\n", __func__, path);

	if (strstr(path, "..") != NULL)
	{
		Com_Printf("WARNING: refusing to create relative path '%s'.\n", path);
		return;
	}

	Q_strlcpy(dir_path, path, sizeof(dir_path));

	cur = old = dir_path;

	while (cur != NULL)
	{
		if ((cur - old) > 1)
		{
			*cur = '\0';
			Sys_Mkdir(dir_path);
			*cur = '/';
		}

		old = cur;
		cur = strchr(old + 1, '/');
	}
}

void
FS_DPrintf(const char *format, ...)
{
	char msg[1024];
	va_list argPtr;

	if (fs_debug->value != 1)
	{
		return;
	}

	va_start(argPtr, format);
	vsnprintf(msg, sizeof(msg), format, argPtr);
	va_end(argPtr);

	Com_Printf("%s", msg);
}

const char *
FS_Gamedir(void)
{
	return fs_gamedir;
}

/*
 * Finds a free fileHandle_t.
 */
static fsHandle_t *
FS_HandleForFile(const char *path, fileHandle_t *f)
{
	int i;
	fsHandle_t *handle;

	handle = fs_handles;

	for (i = 0; i < MAX_HANDLES; i++, handle++)
	{
		if (handle->file == NULL)
		{
			Q_strlcpy(handle->name, path, sizeof(handle->name));
			*f = i + 1;
			return handle;
		}
	}

	/* Failed. */
	Com_Error(ERR_DROP, "%s: none free", __func__);

	return NULL;
}

/*
 * Returns a fsHandle_t * for the given fileHandle_t.
 */
fsHandle_t *
FS_GetFileByHandle(fileHandle_t f)
{
	if ((f < 0) || (f > MAX_HANDLES))
	{
		Com_Error(ERR_DROP, "%s: out of range", __func__);
		return NULL;
	}

	if (f == 0)
	{
		f++;
	}

	return &fs_handles[f - 1];
}

/*
 * Other dll's can't just call fclose() on files returned by FS_FOpenFile.
 */
void
FS_FCloseFile(fileHandle_t f)
{
	fsHandle_t *handle;

	handle = FS_GetFileByHandle(f);

	if (handle->file)
	{
		fclose(handle->file);
	}
	else
	{
		Mem_Zero(handle, sizeof(*handle));
		return;
	}

	Mem_Zero(handle, sizeof(*handle));
}

static int
FS_SortPackCompare(const void *p1, const void *p2)
{
	fsPackFile_t *file1, *file2;

	file1 = (fsPackFile_t*)p1;
	file2 = (fsPackFile_t*)p2;
	return Q_stricmp(file1->name, file2->name);
}

static void
FS_SortPack(fsPack_t *pak)
{
	qsort(pak->files, pak->numFiles, sizeof(fsPackFile_t), FS_SortPackCompare);
}

static int
FS_PackQuickSearch(const fsPack_t *pak, const char *name)
{
	int start, end;

	start = 0;
	end = pak->numFiles - 1;

	while (start <= end)
	{
		int i, res;

		i = start + (end - start) / 2;

		res = Q_stricmp(pak->files[i].name, name);
		if (res == 0)
		{
			return i;
		}
		else if (res < 0)
		{
			start = i + 1;
		}
		else
		{
			end = i - 1;
		}
	}

	return -1;
}

/*
 * Finds the file in the search path. Returns filesize and an open FILE *. Used
 * for streaming data out of either a pak file or a seperate file.
 */
int
FS_FOpenFile(const char *rawname, fileHandle_t *f, qboolean gamedir_only)
{
	char path[MAX_OSPATH], lwrName[MAX_OSPATH];
	fsHandle_t *handle;
	fsPack_t *pack;
	fsSearchPath_t *search;
	int input, output;

	FS_CheckAutoLog();

	// Remove self references and empty dirs from the requested path.
	// ZIPs and PAKs don't support them, but they may be hardcoded in
	// some custom maps or models.
	char name[MAX_OSPATH] = {0};
	size_t namelen = strlen(rawname);
	if (namelen > sizeof(name) - 1)
	{
		Com_Printf("%s: used unexpectly long name: %s\n", __func__, rawname);
		return -1;
	}

	for (input = 0, output = 0; input < namelen; input++)
	{
		// Remove self reference.
		if (rawname[input] == '.')
		{
			if (output > 0)
			{
				// Inside the path.
				if (name[output - 1] == '/' && rawname[input + 1] == '/')
				{
					input++;
					continue;
				}
			}
			else
			{
				// At the beginning. Note: This is save because the Quake II
				// VFS doesn't have a current working dir. Paths are always
				// absolute.
				if (rawname[input + 1] == '/')
				{
					continue;
				}
			}
		}

		// Empty dir.
		if (rawname[input] == '/')
		{
			if (rawname[input + 1] == '/')
			{
				continue;
			}
		}

		// Paths starting with a /. I'm not sure if this is
		// a problem. It shouldn't hurt to remove the leading
		// slash, though.
		if (rawname[input] == '/' && output == 0)
		{
			continue;
		}

		name[output] = rawname[input];
		output++;
	}

	file_from_protected_pak = false;
	handle = FS_HandleForFile(name, f);
	Q_strlcpy(handle->name, name, sizeof(handle->name));
	handle->mode = FS_READ;

	/* Search through the path, one element at a time. */
	for (search = fs_searchPaths; search; search = search->next)
	{
		if (gamedir_only)
		{
			if (strstr(search->path, FS_Gamedir()) == NULL)
			{
				continue;
			}
		}

		// Evil hack for maps.lst and players/
		// TODO: A flag to ignore paks would be better
		if ((strcmp(fs_gamedirvar->string, "") == 0) && search->pack)
		{
			if ((!strcmp(name, "maps.lst")) || (!strncmp(name, "players/", 8)))
			{
				if (FS_FileInGamedir(name))
				{
					continue;
				}
			}
		}

		/* Search inside a pack file. */
		if (search->pack)
		{
			int i;

			pack = search->pack;
			i = FS_PackQuickSearch(pack, handle->name);

			if (i >= 0)
			{
				/* Found it! */
				if (fs_debug->value)
				{
					Com_Printf("%s: '%s' (found in '%s').\n",
						__func__, handle->name, pack->name);
				}

				// save the name with *correct case* in the handle
				// (relevant for savegames, when starting map with wrong case but it's still found
				//  because it's from pak, but save/bla/MAPname.sav/sv2 will have wrong case and can't be found then)
				Q_strlcpy(handle->name, pack->files[i].name, sizeof(handle->name));

				if (pack->pak)
				{
					/* PAK */
					if (pack->isProtectedPak)
					{
						file_from_protected_pak = true;
					}

					if (fs_benchmark && fs_benchmark->value)
					{
						int start = Sys_Milliseconds();
						handle->file = Q_fopen(pack->name, "rb");
						fs_open_ms += (Sys_Milliseconds() - start);
					}
					else
					{
						handle->file = Q_fopen(pack->name, "rb");
					}

					if (handle->file)
					{
						FS_OptimizeFile(handle->file);

						if (fs_benchmark && fs_benchmark->value)
						{
							int start = Sys_Milliseconds();
							fseek(handle->file, pack->files[i].offset, SEEK_SET);
							fs_seek_ms += (Sys_Milliseconds() - start);
						}
						else
						{
							fseek(handle->file, pack->files[i].offset, SEEK_SET);
						}

						long pos = ftell(handle->file);

						if (fs_debug->value){
							DC_Debug("FS_FOpenFile: %s in %s, fileptr=%p, offset=%u, ftell=%ld, size=%d\n", handle->name, pack->name, handle->file, (unsigned int)pack->files[i].offset, pos, pack->files[i].size);
						}

						return pack->files[i].size;
					}
				}

				Com_Error(ERR_FATAL, "Couldn't reopen '%s'", pack->name);
				return 0;
			}
		}
		else
		{
			/* Search in a directory tree. */
			Com_sprintf(path, sizeof(path), "%s/%s", search->path, handle->name);

			if (fs_benchmark && fs_benchmark->value)
			{
				int start = Sys_Milliseconds();
				handle->file = Q_fopen(path, "rb");
				fs_open_ms += (Sys_Milliseconds() - start);
			}
			else
			{
				handle->file = Q_fopen(path, "rb");
			}

			if (!handle->file)
			{
				Com_sprintf(lwrName, sizeof(lwrName), "%s", handle->name);
				Q_strlwr(lwrName);
				Com_sprintf(path, sizeof(path), "%s/%s", search->path, lwrName);
				if (fs_benchmark && fs_benchmark->value)
				{
					int start = Sys_Milliseconds();
					handle->file = Q_fopen(path, "rb");
					fs_open_ms += (Sys_Milliseconds() - start);
				}
				else
				{
					handle->file = Q_fopen(path, "rb");
				}
			}

			if (handle->file)
			{
				FS_OptimizeFile(handle->file);

				if (fs_debug->value)
				{
					Com_Printf("%s: '%s' (found in '%s').\n",
						__func__, handle->name, search->path);
				}

				return FS_FileLength(handle->file);
			}
		}
	}
	if (fs_debug->value)
	{
		Com_Printf("%s: couldn't find '%s'.\n", __func__, handle->name);
	}

	/* Couldn't open, so free the handle. */
	Mem_Zero(handle, sizeof(*handle));
	*f = 0;
	return -1;
}

/*
 * Properly handles partial reads.
 */
int
FS_Read(void *buffer, int size, fileHandle_t f)
{
	byte *buf = (byte *)buffer;
	int r;
	int remaining = size;
	fsHandle_t *handle;
	int start_time = 0;

	if (size <= 0)
	{
		return 0;
	}

	handle = FS_GetFileByHandle(f);

	if (!handle || !handle->file)
	{
		return 0;
	}

	// Performance metrics: Once per call at start
	if (fs_benchmark && fs_benchmark->value)
	{
		start_time = Sys_Milliseconds();
	}

	// Debug log: No ftell() inside loop
	if (fs_debug && fs_debug->value)
	{
		DC_Debug("FS_Read: '%s', size %d\n", handle->name, size);
	}

	// Loop for partial reads handling
	while (remaining > 0)
	{
		// Let fread handle the full size at once. KOS already handles buffering/sectors.
		r = fread(buf, 1, remaining, handle->file);

		if (r > 0)
		{
			remaining -= r;
			buf += r;
		}
		else
		{
			// Check for EOF or actual error
			if (feof(handle->file))
			{
				break; 
			}
			
			// Critical read error
			Com_Error(ERR_FATAL, "FS_Read: Error in '%s' (Read %d/%d)", handle->name, size - remaining, size);
		}
	}

	// Accumulate metrics after complete read
	if (fs_benchmark && fs_benchmark->value)
	{
		fs_read_ms += (Sys_Milliseconds() - start_time);
		fs_read_bytes += (size - remaining);
	}

	FS_CheckAutoLog();

	return size - remaining;
}

/*
 * Properly handles partial reads of size up to count times. No error if it
 * can't read.
 */
int
FS_FRead(void *buffer, int size, int count, fileHandle_t f)
{
	return FS_Read(buffer, size * count, f);
}

/*
 * Filename are reletive to the quake search path. A null buffer will just
 * return the file length without loading.
 */
int
FS_LoadFile(const char *path, void **buffer)
{
	byte *buf; /* Buffer. */
	int size; /* File size. */
	fileHandle_t f; /* File handle. */

	buf = NULL;
	size = FS_FOpenFile(path, &f, false);

	if (size <= 0)
	{
		if (size == 0)
		{
			/* empty file, close before exit*/
			FS_FCloseFile(f);
		}

		if (buffer)
		{
			*buffer = NULL;
		}

		return size;
	}

	if (buffer == NULL)
	{
		FS_FCloseFile(f);
		return size;
	}

	buf = Z_TagMalloc(size, TAG_FILESYSTEM);
	*buffer = buf;

	FS_Read(buf, size, f);
	FS_FCloseFile(f);

	return size;
}

void
FS_FreeFile(void *buffer)
{
	if (buffer == NULL)
	{
		FS_DPrintf("FS_FreeFile: NULL buffer.\n");
		return;
	}

	Z_Free(buffer);
}

static fsRawPath_t *
FS_FreeRawPaths(fsRawPath_t *start, fsRawPath_t *end)
{
	fsRawPath_t *cur = start;
	fsRawPath_t *next;

	while (cur != end)
	{
		next = cur->next;
		Z_Free(cur);
		cur = next;
	}

	return cur;
}

static fsSearchPath_t *
FS_FreeSearchPaths(fsSearchPath_t *start, fsSearchPath_t *end)
{
	fsSearchPath_t *cur = start;
	fsSearchPath_t *next;

	while (cur != end)
	{
		if (cur->pack)
		{
			if (cur->pack->pak)
			{
				fclose(cur->pack->pak);
			}



			Z_Free(cur->pack->files);
			Z_Free(cur->pack);
		}

		next = cur->next;
		Z_Free(cur);
		cur = next;
	}

	return cur;
}

/*
 * Takes an explicit (not game tree related) path to a pak file.
 *
 * Loads the header and directory, adding the files at the beginning of the
 * list so they override previous pack files.
 */
static fsPack_t *
FS_LoadPAK(const char *packPath)
{
	
	if (fs_debug->value)
	{
		DC_Debug("FS_LoadPAK: Opening %s...\n", packPath);
	}

	int i; /* Loop counter. */
	int numFiles; /* Number of files in PAK. */
	FILE *handle; /* File handle. */
	fsPackFile_t *files; /* List of files in PAK. */
	fsPack_t *pack; /* PAK file. */
	dpackheader_t header; /* PAK file header. */
	dpackfile_t *info = NULL; /* PAK info. */

	handle = Q_fopen(packPath, "rb");

	if (handle == NULL)
	{
		return NULL;
	}

	fread(&header, 1, sizeof(dpackheader_t), handle);

	if (LittleLong(header.ident) != IDPAKHEADER)
	{
		fclose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is not a pack file", __func__, packPath);
		return NULL;
	}

	header.dirofs = LittleLong(header.dirofs);
	header.dirlen = LittleLong(header.dirlen);

	numFiles = header.dirlen / sizeof(dpackfile_t);

	if ((numFiles == 0) || (header.dirlen < 0) || (header.dirofs < 0))
	{
		fclose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is too short.",
			__func__, packPath);
		return NULL;
	}

	if (numFiles > MAX_FILES_IN_PACK)
	{
		Com_Printf("%s: '%s' has %i > %i files\n",
			__func__, packPath, numFiles, MAX_FILES_IN_PACK);
	}

	info = Z_TagMalloc(header.dirlen, TAG_FILESYSTEM);
	if (!info)
	{
		fclose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is to big for read %d",
				__func__, packPath, header.dirlen);
		return NULL;
	}

	files = Z_TagMalloc(numFiles * sizeof(fsPackFile_t), TAG_FILESYSTEM);

	fseek(handle, header.dirofs, SEEK_SET);
	fread(info, 1, header.dirlen, handle);

	/* Parse the directory. */
	for (i = 0; i < numFiles; i++)
	{
		Q_strlcpy(files[i].name, info[i].name,
			Q_min(sizeof(files[i].name), sizeof(files[i].name)));
		files[i].offset = LittleLong(info[i].filepos);
		files[i].size = LittleLong(info[i].filelen);
	}
	Z_Free(info);

	pack = Z_TagMalloc(sizeof(fsPack_t), TAG_FILESYSTEM);
	Q_strlcpy(pack->name, packPath, sizeof(pack->name));
	pack->pak = handle;

	pack->numFiles = numFiles;
	pack->files = files;

	//DC_Debug("Added packfile '%s' (%i files), pakptr=%p.\n", pack->name, numFiles, pack->pak);
	Com_Printf("Added packfile '%s' (%i files).\n", pack->name, numFiles);

	return pack;
}

/*
 * Takes an explicit (not game tree related) path to a pack file.
 *
 * Loads the header and directory, adding the files at the beginning of the list
 * so they override previous pack files.
 */


/*
 * Allows enumerating all of the directories in the search path.
 */
const char *
FS_NextPath(const char *prevPath)
{
	char *prev;
	fsSearchPath_t *search;

	if (prevPath == NULL)
	{
		return fs_gamedir;
	}

	prev = fs_gamedir;

	for (search = fs_searchPaths; search; search = search->next)
	{
		if (search->pack != NULL)
		{
			continue;
		}

		if (prevPath == prev)
		{
			return search->path;
		}

		prev = search->path;
	}

	return NULL;
}

static void
FS_Path_f(void)
{
	int i;
	int totalFiles = 0;
	fsSearchPath_t *search;
	fsHandle_t *handle;
	fsLink_t *link;

	Com_Printf("Current search path:\n");

	for (search = fs_searchPaths; search; search = search->next)
	{
		if (search->pack != NULL)
		{
			Com_Printf("%s (%i files)\n", search->pack->name,
					search->pack->numFiles);
			totalFiles += search->pack->numFiles;
		}
		else
		{
			Com_Printf("%s\n", search->path);
		}
	}

	Com_Printf("\n");

	Com_Printf("Raw search paths:\n");
	for (fsRawPath_t* raw = fs_rawPath; raw != NULL; raw = raw->next)
	{
		Com_Printf("%s\n", raw->path);
	}

	Com_Printf("\n");

	for (i = 0, handle = fs_handles; i < MAX_HANDLES; i++, handle++)
	{
		if (handle->file != NULL)
		{
			Com_Printf("Handle %i: '%s'.\n", i + 1, handle->name);
		}
	}

	for (i = 0, link = fs_links; link; i++, link = link->next)
	{
		Com_Printf("Link %i: '%s' -> '%s'.\n", i, link->from, link->to);
	}

	Com_Printf("----------------------\n");

	Com_Printf("%i files in PAK files.\n", totalFiles);
}

/*
 * Creates a filelink_t.
 */
static void
FS_Link_f(void)
{
	fsLink_t *l, **prev;

	if (Cmd_Argc() != 3)
	{
		Com_Printf("USAGE: link <from> <to>\n");
		return;
	}

	/* See if the link already exists. */
	prev = &fs_links;

	for (l = fs_links; l != NULL; l = l->next)
	{
		if (strcmp(l->from, Cmd_Argv(1)) == 0)
		{
			Z_Free(l->to);

			if (strlen(Cmd_Argv(2)) == 0)
			{
				/* Delete it. */
				*prev = l->next;
				Z_Free(l->from);
				Z_Free(l);
				return;
			}

			l->to = CopyString(Cmd_Argv(2));
			return;
		}

		prev = &l->next;
	}

	/* Create a new link. */
	l = Z_TagMalloc(sizeof(*l), TAG_FILESYSTEM);
	l->next = fs_links;
	fs_links = l;
	l->from = CopyString(Cmd_Argv(1));
	l->length = strlen(l->from);
	l->to = CopyString(Cmd_Argv(2));
}

/*
 * Create a list of files that match a criteria.
 */
char **
FS_ListFiles(const char *findname, int *numfiles,
		unsigned musthave, unsigned canthave)
{
	char **list; /* List of files. */
	char *s; /* Next file in list. */
	int nfiles; /* Number of files in list. */

	/* Initialize variables. */
	list = NULL;
	nfiles = 0;

	/* Count the number of matches. */
	s = Sys_FindFirst(findname, musthave, canthave);

	while (s != NULL)
	{
		if (s[strlen(s) - 1] != '.')
		{
			nfiles++;
		}

		s = Sys_FindNext(musthave, canthave);
	}

	Sys_FindClose();

	/* Check if there are matches. */
	if (nfiles == 0)
	{
		return NULL;
	}

	nfiles++; /* Add space for a guard. */
	*numfiles = nfiles;

	/* Allocate the list. */
	list = Z_TagCalloc(nfiles * sizeof(char *), TAG_FILESYSTEM);
	if (!list)
	{
		/* unaware about YQ2_ATTR_NORETURN_FUNCPTR? */
		return NULL;
	}

	/* Fill the list. */
	s = Sys_FindFirst(findname, musthave, canthave);
	nfiles = 0;

	while (s)
	{
		if (s[strlen(s) - 1] != '.')
		{
			list[nfiles] = CopyString(s);
			nfiles++;
		}

		s = Sys_FindNext(musthave, canthave);
	}

	Sys_FindClose();

	return list;
}

/*
 * Compare file attributes (musthave and canthave) in packed files. If
 * "output" is not NULL, "size" is greater than zero and the file matches the
 * attributes then a copy of the matching string will be placed there (with
 * SFF_SUBDIR it changes).
 */
static qboolean
ComparePackFiles(const char *findname, const char *name, unsigned musthave,
		unsigned canthave, char *output, int size)
{
	qboolean retval;
	char *ptr;
	char buffer[MAX_OSPATH];

	Q_strlcpy(buffer, name, sizeof(buffer));

	if ((canthave & SFF_SUBDIR) && (name[strlen(name) - 1] == '/'))
	{
		return false;
	}

	if (musthave & SFF_SUBDIR)
	{
		if ((ptr = strrchr(buffer, '/')) != NULL)
		{
			*ptr = '\0';
		}
		else
		{
			return false;
		}
	}

	if ((musthave & SFF_HIDDEN) || (canthave & SFF_HIDDEN))
	{
		if ((ptr = strrchr(buffer, '/')) == NULL)
		{
			ptr = buffer;
		}

		if (((musthave & SFF_HIDDEN) && (ptr[1] != '.')) ||
			((canthave & SFF_HIDDEN) && (ptr[1] == '.')))
		{
			return false;
		}
	}

	if (canthave & SFF_RDONLY)
	{
		return false;
	}

	retval = glob_match((char *)findname, buffer);

	if (retval && (output != NULL))
	{
		Q_strlcpy(output, buffer, size);
	}

	return retval;
}

/*
 * Create a list of files that match a criteria.
 * Searchs are relative to the game directory and use all the search paths
 * including .pak and .pk3 files.
 */
char **
FS_ListFiles2(const char *findname, int *numfiles,
		unsigned musthave, unsigned canthave)
{
	fsSearchPath_t *search; /* Search path. */
	int i, j; /* Loop counters. */
	int nfiles; /* Number of files found. */
	int tmpnfiles; /* Temp number of files. */
	char **tmplist; /* Temporary list of files. */
	char **list; /* List of files found. */
	char path[MAX_OSPATH]; /* Temporary path. */

	nfiles = 0;
	list = Z_TagMalloc(sizeof(char *), TAG_FILESYSTEM);
	if (!list)
	{
		/* unaware about YQ2_ATTR_NORETURN_FUNCPTR? */
		return NULL;
	}

	for (search = fs_searchPaths; search != NULL; search = search->next)
	{
		if (search->pack != NULL)
		{
			char **tmp;

			if (canthave & SFF_INPACK)
			{
				continue;
			}

			for (i = 0, j = 0; i < search->pack->numFiles; i++)
			{
				if (ComparePackFiles(findname, search->pack->files[i].name,
							musthave, canthave, NULL, 0))
				{
					j++;
				}
			}

			if (j == 0)
			{
				continue;
			}

			nfiles += j;
			tmp = Z_TagRealloc(list, nfiles * sizeof(char *), TAG_FILESYSTEM);
			if (!tmp)
			{
				Z_Free(list);
				YQ2_COM_CHECK_OOM(tmp, "realloc()", (size_t)nfiles*sizeof(char*))
				/* unaware about YQ2_ATTR_NORETURN_FUNCPTR? */
				return NULL;
			}

			list = tmp;

			for (i = 0, j = nfiles - j; i < search->pack->numFiles; i++)
			{
				if (ComparePackFiles(findname, search->pack->files[i].name,
							musthave, canthave, path, sizeof(path)))
				{
					list[j] = Z_TagMalloc(strlen(path) + 1, TAG_FILESYSTEM);
					Q_strlcpy(list[j], path, strlen(path) + 1);
					j++;
				}
			}
		}

		if (musthave & SFF_INPACK)
		{
			continue;
		}

		Com_sprintf(path, sizeof(path), "%s/%s", search->path, findname);
		tmplist = FS_ListFiles(path, &tmpnfiles, musthave, canthave);

		if (tmplist != NULL)
		{
			char **tmp;

			tmpnfiles--;
			nfiles += tmpnfiles;
			tmp = Z_TagRealloc(list, nfiles * sizeof(char *), TAG_FILESYSTEM);
			if (!tmp)
			{
				FS_FreeList(tmplist, tmpnfiles + 1);
				Z_Free(list);
				YQ2_COM_CHECK_OOM(tmp, "2nd realloc()", (size_t)nfiles*sizeof(char*))
				/* unaware about YQ2_ATTR_NORETURN_FUNCPTR? */
				return NULL;
			}

			list = tmp;

			for (i = 0, j = nfiles - tmpnfiles; i < tmpnfiles; i++, j++)
			{
				size_t pathlen = strlen(search->path);
				list[j] = Z_TagMalloc(strlen(tmplist[i] + pathlen + 1) + 1, TAG_FILESYSTEM);
				Q_strlcpy(list[j], tmplist[i] + pathlen + 1, strlen(tmplist[i] + pathlen + 1) + 1);
			}

			FS_FreeList(tmplist, tmpnfiles + 1);
		}
	}

	/* Delete duplicates. */
	tmpnfiles = 0;

	for (i = 0; i < nfiles; i++)
	{
		if (list[i] == NULL)
		{
			continue;
		}

		for (j = i + 1; j < nfiles; j++)
		{
			if ((list[j] != NULL) &&
				(strcmp(list[i], list[j]) == 0))
			{
				Z_Free(list[j]);
				list[j] = NULL;
				tmpnfiles++;
			}
		}
	}

	if (tmpnfiles > 0)
	{
		nfiles -= tmpnfiles;
		tmplist = Z_TagMalloc(nfiles * sizeof(char *), TAG_FILESYSTEM);
		if (!tmplist)
		{
			Z_Free(list);
			return NULL;
		}

		for (i = 0, j = 0; i < nfiles + tmpnfiles; i++)
		{
			if (list[i] != NULL)
			{
				tmplist[j++] = list[i];
			}
		}

		Z_Free(list);
		list = tmplist;
	}

	/* Add a guard. */
	if (nfiles > 0)
	{
		char **tmp;

		nfiles++;
		tmp = Z_TagRealloc(list, nfiles * sizeof(char *), TAG_FILESYSTEM);
		if (!tmp)
		{
			Z_Free(list);
			YQ2_COM_CHECK_OOM(tmp, "3rd realloc()", (size_t)nfiles*sizeof(char*))
			/* unaware about YQ2_ATTR_NORETURN_FUNCPTR? */
			return NULL;
		}

		list = tmp;
		list[nfiles - 1] = NULL;
	}

	else
	{
		Z_Free(list);
		list = NULL;
	}

	*numfiles = nfiles;

	return list;
}

/*
 * Free list of files created by FS_ListFiles().
 */
void
FS_FreeList(char **list, int nfiles)
{
	int i;

	if (!list)
	{
		return;
	}

	for (i = 0; i < nfiles - 1; i++)
	{
		Z_Free(list[i]);
	}

	Z_Free(list);
}

/*
 * Comparator for mod sorting
 */
static int
Q_sort_modcmp(const void *p1, const void *p2)
{
	static const char *first_mods[] = {BASEDIRNAME, "xatrix", "rogue", "ctf"};
	static const unsigned short int first_mods_qty = 4;

	const char * s1 = * (char * const *)p1;
	const char * s2 = * (char * const *)p2;

	for (unsigned short int i = 0; i < first_mods_qty; i++)
	{
		if (!Q_stricmp(first_mods[i], s1))
		{
			return -1;
		}
		if (!Q_stricmp(first_mods[i], s2))
		{
			return 1;
		}
	}
	return Q_stricmp(s1, s2);
}

/*
 * Combs all Raw search paths to find game dirs containing PAK files.
 * Returns an alphabetized array of unique relative dir names.
 */
char**
FS_ListMods(int *nummods)
{
	int nmods = 0, numdirchildren, numpacksinchilddir;
	size_t searchpathlength;
	char findnamepattern[MAX_OSPATH], modname[MAX_QPATH], searchpath[MAX_OSPATH];
	char **dirchildren, **packsinchilddir, **modnames;

	modnames = Z_TagMalloc((MAX_QPATH + 1) * (MAX_MODS + 1), TAG_FILESYSTEM);
	if (!modnames)
	{
		return NULL;
	}

	Mem_Set(modnames, 0, (MAX_QPATH + 1) * (MAX_MODS + 1));

	// iterate over all Raw paths
	for (fsRawPath_t *search = fs_rawPath; search; search = search->next)
	{
		searchpathlength = strlen(search->path);
		if(!searchpathlength)
		{
			continue;
		}

		// make sure this Raw path ends with a '/' otherwise FS_ListFiles will open its parent dir
		if(search->path[searchpathlength - 1] != '/')
		{
			Com_sprintf(searchpath, sizeof(searchpath), "%s/*", search->path);
		}
		else
		{
			Com_sprintf(searchpath, sizeof(searchpath), "%s*", search->path);
		}

		dirchildren = FS_ListFiles(searchpath, &numdirchildren, 0, 0);

		if (dirchildren == NULL)
		{
			continue;
		}

		// iterate over the children of this Raw path (unless we've already got enough mods)
		for (int i = 0; i < numdirchildren && nmods < MAX_MODS; i++)
		{
			if(dirchildren[i] == NULL)
			{
				continue;
			}

			numpacksinchilddir = 0;

			// iterate over supported pack types
			for (int j = 0; j < ARRLEN(fs_packtypes); j++)
			{
				Com_sprintf(findnamepattern, sizeof(findnamepattern), "%s/*.%s", dirchildren[i], fs_packtypes[j].suffix);

				packsinchilddir = FS_ListFiles(findnamepattern, &numpacksinchilddir, 0, 0);
					FS_FreeList(packsinchilddir, numpacksinchilddir);

					// if this dir has some pack files, add it if not already in the list
					if (numpacksinchilddir > 0)
					{
						qboolean matchfound = false;

						Com_sprintf(modname, sizeof(modname), "%s", strrchr(dirchildren[i], '/') + 1);

						for (int k = 0; k < nmods; k++)
						{
							if (strcmp(modname, modnames[k]) == 0)
							{
								matchfound = true;
								break;
							}
						}

						if (!matchfound)
						{
							modnames[nmods] = Z_TagMalloc(strlen(modname) + 1, TAG_FILESYSTEM);
							if (!modnames[nmods])
							{
								break;
							}

							Q_strlcpy(modnames[nmods], modname, strlen(modname) + 1);

							nmods++;
						}

						break;
				}
			}
		}

		FS_FreeList(dirchildren, numdirchildren);
	}

	modnames[nmods] = 0;

	qsort(modnames, nmods, sizeof(modnames[0]), Q_sort_modcmp);

	*nummods = nmods;
	return modnames;
}

/*
 * Directory listing.
 */
static void
FS_Dir_f(void)
{
	char **dirnames; /* File list. */
	char findname[1024]; /* File search path and pattern. */
	const char *path = NULL; /* Search path. */
	char *lastsep;
	char wildcard[1024] = "*.*"; /* File pattern. */
	int i; /* Loop counter. */
	int ndirs; /* Number of files in list. */

	/* Check for pattern in arguments. */
	if (Cmd_Argc() != 1)
	{
		Q_strlcpy(wildcard, Cmd_Argv(1), sizeof(wildcard));
	}

	/* Scan search paths and list files. */
	while ((path = FS_NextPath(path)) != NULL)
	{
		Com_sprintf(findname, sizeof(findname), "%s/%s", path, wildcard);
		Com_Printf("Directory of '%s'.\n", findname);
		Com_Printf("----\n");

		if ((dirnames = FS_ListFiles(findname, &ndirs, 0, 0)) != 0)
		{
			for (i = 0; i < ndirs - 1; i++)
			{
				lastsep = strrchr(dirnames[i], '/');
				if (lastsep)
				{
					Com_Printf("%s\n", lastsep + 1);
				}
				else
				{
					Com_Printf("%s\n", dirnames[i]);
				}
			}

			FS_FreeList(dirnames, ndirs);
		}

		Com_Printf("\n");
	}
}

// --------

/*
 * This function returns true if a real file (e.g. not something
 * in a pak, something in the file system itself) exists in the
 * current gamedir.
 */
qboolean
FS_FileInGamedir(const char *file)
{
	const char *path;

	/* now run through the search paths */
	path = NULL;

	while (1)
	{
		char name[MAX_OSPATH];
		FILE *fd;

		path = FS_NextPath(path);

		if (!path)
		{
			return false;     /* couldn't find one anywhere */
		}

		Com_sprintf(name, MAX_OSPATH, "%s/%s", path, file);

		if ((fd = Q_fopen(name, "rb")) != NULL)
		{
			fclose(fd);
			return true;
		}
	}

	return false;
}

/*
 * This function loads the given .pak File from the
 * fs_gamedir. There's no need to load from other dirs since
 * fs_gamedir is the only dir written to at runtime.
 */
qboolean
FS_AddPAKFromGamedir(const char *pak)
{
	char path[MAX_OSPATH];

	Com_sprintf(path, sizeof(path), "%s/%s", fs_gamedir, pak);

	// Check of the file really exists.
	FILE *fd;

	if ((fd = Q_fopen(path, "rb")) == NULL)
	{
		assert(fd && "FS_AddPAKfromGamedir() called with nonexisting file");;
	}
	else
	{
		fclose(fd);
	}

	// Depending on filetype we must load it as .pak.
	for (int i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		// Not the current filetype, next one please.
		if (strncmp(pak + strlen(pak) - strlen(fs_packtypes[i].suffix), fs_packtypes[i].suffix, strlen(fs_packtypes[i].suffix)))
		{
			continue;
		}

		fsPack_t *pakfile = NULL;

		if (fs_packtypes[i].format == PAK)
		{
			pakfile = FS_LoadPAK(path);
		}

		if (pakfile == NULL)
		{
			// Couldn't load it.
			return false;
		}
		else
		{
			fsSearchPath_t *search;

			FS_SortPack(pakfile);

			// allocate search path
			search = Z_TagMalloc(sizeof(fsSearchPath_t), TAG_FILESYSTEM);
			search->pack = pakfile;
			search->next = fs_searchPaths;
			fs_searchPaths = search;

			return true;
		}
	}

	// Apparently we didn't load anything.

	return false;
}

const char*
FS_GetNextRawPath(const char* lastRawPath)
{
	assert(fs_rawPath != NULL && "Don't call this if before FS_InitFilesystem()");

	if (lastRawPath == NULL)
	{
		return fs_rawPath->path;
	}

	for (fsRawPath_t* rp = fs_rawPath; rp != NULL; rp = rp->next)
	{
		if (rp->path == lastRawPath)
		{
			return (rp->next != NULL) ? rp->next->path : NULL;
		}
	}

	return NULL;
}



static void
FS_AddDirToSearchPath(char *dir, qboolean create) {
	char *file;
	char **list;
	char path[MAX_OSPATH];
	char *tmp;
	int i, j, k;
	int nfiles;
	fsPack_t *pack = NULL;
	fsSearchPath_t *search;
	qboolean nextpak;
	size_t len = strlen(dir);

	// The directory must not end with an /. It would
	// f*ck up the logic in other parts of the game...
	if (dir[len - 1] == '/' || dir[len - 1] == '\\')
	{
		dir[len - 1] = '\0';
	}

	// Set the current directory as game directory. This
	// is somewhat fragile since the game directory MUST
	// be the last directory added to the search path.
	Q_strlcpy(fs_gamedir, dir, sizeof(fs_gamedir));

	if (create)
	{
		FS_CreatePath(fs_gamedir);
	}

	// Add the directory itself.
	search = Z_TagMalloc(sizeof(fsSearchPath_t), TAG_FILESYSTEM);
	Q_strlcpy(search->path, dir, sizeof(search->path));
	search->next = fs_searchPaths;
	fs_searchPaths = search;

	// Numbered paks contain the official game data, they
	// need to be added first and are marked protected.
	// Files from protected paks are never offered for
	// download.
	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		for (j = 0; j < MAX_PAKS; j++)
		{
			Com_sprintf(path, sizeof(path), "%s/pak%d.%s", dir, j, fs_packtypes[i].suffix);

			if (fs_packtypes[i].format == PAK)
			{
				pack = FS_LoadPAK(path);

				if (pack)
				{
					pack->isProtectedPak = true;
				}
			}

			if (pack == NULL)
			{
				continue;
			}

			FS_SortPack(pack);

			search = Z_TagMalloc(sizeof(fsSearchPath_t), TAG_FILESYSTEM);
			search->pack = pack;
			search->next = fs_searchPaths;
			fs_searchPaths = search;
		}
	}

	// All other pak files are added after the numbered paks.
	// They aren't sorted in any way, but added in the same
	// sequence as they're returned by FS_ListFiles. This is
	// fragile and file system dependend. We cannot change
	// this, since it might break existing installations.
	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		Com_sprintf(path, sizeof(path), "%s/*.%s", dir, fs_packtypes[i].suffix);

		// Nothing here, next pak type please.
		if ((list = FS_ListFiles(path, &nfiles, 0, 0)) == NULL)
		{
			continue;
		}

		for (j = 0; j < nfiles - 1; j++)
		{
			// Sort out numbered paks. This is as inefficient as
			// it can be, but it doesn't matter. This is done only
			// once at client or game startup.
			nextpak = false;

			for (k = 0; k < MAX_PAKS; k++)
			{
				// basename() may alter the given string.
				// We need to work around that...
				tmp = Z_TagMalloc(strlen(list[j]) + 1, TAG_FILESYSTEM);
				Q_strlcpy(tmp, list[j], strlen(list[j]) + 1);
				file = basename(tmp);

				Com_sprintf(path, sizeof(path), "pak%d.%s", k, fs_packtypes[i].suffix);

				if (Q_strcasecmp(path, file) == 0)
				{
					nextpak = true;
					Z_Free(tmp);
					break;
				}

				Z_Free(tmp);
			}

			if (nextpak)
			{
				continue;
			}

			if (fs_packtypes[i].format == PAK)
			{
				pack = FS_LoadPAK(list[j]);
			}

			if (pack == NULL)
			{
				continue;
			}

			FS_SortPack(pack);

			pack->isProtectedPak = false;

			search = Z_TagMalloc(sizeof(fsSearchPath_t), TAG_FILESYSTEM);
			search->pack = pack;
			search->next = fs_searchPaths;
			fs_searchPaths = search;
		}

		FS_FreeList(list, nfiles);
	}
}

static void
FS_BuildGenericSearchPath(void)
{
	// We may not use the va() function from shared.c
	// since it's buffersize is 1024 while most OS have
	// a maximum path size of 4096...
	char path[MAX_OSPATH];

	fsRawPath_t *search = fs_rawPath;

	while (search != NULL) {
		Com_sprintf(path, sizeof(path), "%s/%s", search->path, BASEDIRNAME);
		DC_Debug("FS_BuildGenericSearchPath: Adding dir: %s\n", path);
		FS_AddDirToSearchPath(path, search->create);

		search = search->next;
	}

	// Until here we've added the generic directories to the
	// search path. Save the current head node so we can
	// distinguish generic and specialized directories.
	fs_baseSearchPaths = fs_searchPaths;

	// We need to create the game directory.
	Sys_Mkdir(fs_gamedir);

	// We need to create the screenshot directory since the
	// render dll doesn't link the filesystem stuff.
	Com_sprintf(path, sizeof(path), "%s/scrnshot", fs_gamedir);
	Sys_Mkdir(path);
}

// filesystem.c is used by the client and the server,
// it includes common.h only. Not the client not the
// server header. The game reset logic messes with
// client state, so we need some forwar declarations
// here.
// Variables
extern qboolean menu_startdemoloop;

// Functions
void CL_WriteConfiguration(void);

void
FS_BuildGameSpecificSearchPath(const char *dir)
{
	// We may not use the va() function from shared.c
	// since it's buffersize is 1024 while most OS have
	// a maximum path size of 4096...
	char path[MAX_OSPATH] = {0};
	int i;
	fsRawPath_t *search;

	// Write the config. Otherwise changes made by the
	// current mod are lost.
	CL_WriteConfiguration();

	// empty string means baseq2
	if(dir[0] == '\0')
	{
		dir = BASEDIRNAME;
	}

	// This is against PEBCAK. The user may give us paths like
	// xatrix/ or even /home/stupid/quake2/xatrix.
	if (!strcmp(dir, ".") || strstr(dir, "..") || strstr(dir, "/") || strstr(dir, "\\"))
	{
		Com_Printf("Gamedir should be a single filename, not a path.\n");
		return;
	}

	// We may already have specialised directories in our search
	// path. This can happen if the server changes the mod. Let's
	// remove them.
	fs_searchPaths = FS_FreeSearchPaths(fs_searchPaths, fs_baseSearchPaths);

	/* Close open files for game dir. */
	for (i = 0; i < MAX_HANDLES; i++)
	{
		if (strstr(fs_handles[i].name, dir) && (fs_handles[i].file != NULL))
		{
			FS_FCloseFile(i);
		}
	}

	// Enforce a renderer and sound backend restart to
	// purge all internal caches. This is rather hacky
	// but Quake II doesn't have a better mechanism...
	Cbuf_AddText("vid_restart\nsnd_restart\n");


	// The game was reset to baseq2. Nothing to do here.
	if (Q_stricmp(dir, BASEDIRNAME) == 0) {
		Cvar_FullSet("gamedir", "", CVAR_SERVERINFO | CVAR_NOSET);
		Cvar_FullSet("game", "", CVAR_LATCH | CVAR_SERVERINFO);

		// fs_gamedir must be reset to the last
		// dir of the generic search path.
		Com_sprintf(path, sizeof(path), "%s/%s", fs_rawPath->path, BASEDIRNAME);
		Q_strlcpy(fs_gamedir, path, sizeof(fs_gamedir));
	} else {
		Cvar_FullSet("gamedir", dir, CVAR_SERVERINFO | CVAR_NOSET);
		search = fs_rawPath;

		while (search != NULL) {
			Com_sprintf(path, sizeof(path), "%s/%s", search->path, dir);
			FS_AddDirToSearchPath(path, search->create);

			search = search->next;
		}
	}

	// Create the game directory.
	Sys_Mkdir(fs_gamedir);

	// We need to create the screenshot directory since the
	// render dll doesn't link the filesystem stuff.
	Com_sprintf(path, sizeof(path), "%s/scrnshot", fs_gamedir);
	Sys_Mkdir(path);

	// the gamedir has changed, so read in the corresponding configs
	Qcommon_ExecConfigs(false);

	// This function is called whenever the game cvar changes =>
	// the player wants to switch to another mod. In that case the
	// list of music tracks needs to be loaded again (=> tracks
	// are possibly from the new mod dir)
	OGG_InitTrackList();

	// ...and the current list of maps in the "start network server" menu is
	// cleared so that it will be re-initialized when the menu is accessed
	CleanCachedMapsList();

	// Start the demoloop, if requested. This is kind of hacky: Normaly the
	// demo loop would be started by the menu, after changeing the 'game'
	// cvar. However, the demo loop is implemented by aliases. Since the
	// game isn't changed right after the cvar is set (but when the control
	// flow enters this function) the aliases evaulate to the wrong game.
	// Work around that by injection the demo loop into the command buffer
	// here, right after the game was changed. Do it only when the game was
	// changed though the menu, otherwise we might break into the demo loop
	// after we've received a latched cvar from the server.
	if (menu_startdemoloop)
	{
		Cbuf_AddText("d1\n");
		menu_startdemoloop = false;
	}
}

// returns the filename used to open f, but (if opened from pack) in correct case
// returns NULL if f is no valid handle
const char* FS_GetFilenameForHandle(fileHandle_t f)
{
	fsHandle_t* fsh = FS_GetFileByHandle(f);
	if(fsh)
	{
		return fsh->name;
	}
	return NULL;
}

// --------

static void FS_AddDirToRawPath (const char *rawdir, qboolean create, qboolean required) {
	char dir[MAX_OSPATH] = {0};

	// Get the realpath.
	if (!Sys_Realpath(rawdir, dir, sizeof(dir)))
	{
		if (required)
		{
			Com_Error(ERR_FATAL, "Couldn't add required directory %s to search path\n", rawdir);
		}

		return;
	}

	// Convert backslashes to forward slashes.
	Q_replacebackslash(dir);

	// Make sure that the dir doesn't end with a slash.
	for (size_t s = strlen(dir) - 1; s > 0; s--)
	{
		if (dir[s] == '/')
		{
			dir[s] = '\0';
		}
		else
		{
			break;
		}
	}

	// Bail out if the dir was already added.
	for (fsRawPath_t *search = fs_rawPath; search; search = search->next)
	{
		if (strcmp(search->path, dir) == 0)
		{
			return;
		}
	}

	// Add the directory.
	fsRawPath_t *search = Z_TagMalloc(sizeof(fsRawPath_t), TAG_FILESYSTEM);
	Q_strlcpy(search->path, dir, sizeof(search->path));
	search->create = create;
	search->next = fs_rawPath;
	fs_rawPath = search;
}


static void
FS_BuildRawPath(void)
{
	// Add $HOME/.yq2, MUST be the last dir! Required,
	// otherwise the config cannot be written.
	if (!is_portable) {
		const char *homedir = Sys_GetHomeDir();

		if (homedir != NULL) {
			FS_AddDirToRawPath(homedir, true, true);
		}
	}

	// Add binary dir. Required, because the renderer
	// libraries are loaded from it.
	const char *binarydir = Sys_GetBinaryDir();

	if(binarydir[0] != '\0')
	{
		FS_AddDirToRawPath(binarydir, false, true);
	}

	// Add data dir. Required, when the user gives us
	// a data dir he expects it in a working state.
	DC_Debug("FS_BuildRawPath: Adding datadir: %s\n", datadir);
	FS_AddDirToRawPath(datadir, false, true);

	// Add SYSTEMDIR. Optional, the user may have a
	// binary compiled with SYSTEMWIDE (installed from
	// packages), but no systemwide game data.


	// The CD must be the last directory of the path,
	// otherwise we cannot be sure that the game won't
	// stream the videos from the CD. Required, if the
	// user sets a CD path, he expects data getting
	// read from the CD.
	if (fs_cddir->string[0] != '\0') {
		DC_Debug("FS_BuildRawPath: Adding cddir: %s\n", fs_cddir->string);
		FS_AddDirToRawPath(fs_cddir->string, false, true);
	}
	DC_Debug("FS_BuildRawPath: Done.\n");
}

// --------

void FS_Stats_f(void)
{
	DC_Debug("FileSystem Stats:\n");
	DC_Debug("  Read Bytes: %lu\n", fs_read_bytes);
	DC_Debug("  Read Time: %lu ms\n", fs_read_ms);
	DC_Debug("  Open Time: %lu ms\n", fs_open_ms);
	DC_Debug("  Seek Time: %lu ms\n", fs_seek_ms);

	if (Cmd_Argc() > 1 && Q_stricmp(Cmd_Argv(1), "reset") == 0)
	{
		fs_read_bytes = 0;
		fs_read_ms = 0;
		fs_open_ms = 0;
		fs_seek_ms = 0;
		Com_Printf("Stats reset.\n");
	}
}

void
FS_InitFilesystem(void)
{
	if (!fs_handles)
	{
		DC_Debug("FS_InitFilesystem: Allocating %d handles (%db) from globals_island\n", 
				 MAX_HANDLES, (int)(MAX_HANDLES * sizeof(fsHandle_t)));
		fs_handles = Mem_IslandAlloc(globals_island, MAX_HANDLES * sizeof(fsHandle_t));
		if (!fs_handles)
			Sys_Error("FS_InitFilesystem: Failed to allocate fs_handles from globals_island");
		Mem_Zero(fs_handles, MAX_HANDLES * sizeof(fsHandle_t));
	}

	// Register FS commands.
	Cmd_AddCommand("path", FS_Path_f);
	Cmd_AddCommand("link", FS_Link_f);
	Cmd_AddCommand("dir", FS_Dir_f);
	Cmd_AddCommand("fs_stats", FS_Stats_f);

	// Register cvars
	fs_basedir = Cvar_Get("basedir", ".", CVAR_NOSET);
	fs_cddir = Cvar_Get("cddir", "/cd", CVAR_NOSET);
	fs_gamedirvar = Cvar_Get("game", "", CVAR_LATCH | CVAR_SERVERINFO);
	fs_debug = Cvar_Get("fs_debug", "0", 0);
	fs_benchmark = Cvar_Get("fs_benchmark", "0", 0);

	// SAFETY: Explicitly zero BSS globals which appear to be uninitialized/corrupted on DC
	Mem_Set(datadir, 0, sizeof(datadir));
	Mem_Set(fs_gamedir, 0, sizeof(fs_gamedir));

	// Deprecation warning, can be removed at a later time.
	if (strcmp(fs_basedir->string, ".") != 0)
	{
		Com_Printf("+set basedir is deprecated, use -datadir instead\n");
		Q_strlcpy(datadir, fs_basedir->string, sizeof(datadir));
	}
	else if (strlen(datadir) == 0)
	{
		Q_strlcpy(datadir, ".", sizeof(datadir));
	}

	// Build search path
	DC_Debug("FS_InitFilesystem: Calling FS_BuildRawPath...\n");
	FS_BuildRawPath();
	DC_Debug("FS_InitFilesystem: Calling FS_BuildGenericSearchPath...\n");
	FS_BuildGenericSearchPath();
	DC_Debug("FS_InitFilesystem: FS_BuildGenericSearchPath done.\n");

	if (fs_gamedirvar->string[0] != '\0')
	{
		// DC_Debug("FS_InitFilesystem: Building game specific search path for %s...\n", fs_gamedirvar->string);
		FS_BuildGameSpecificSearchPath(fs_gamedirvar->string);
	}
	else
	{
		// no mod, but we still need to get the list of OGG tracks for background music
		OGG_InitTrackList();
	}

	// Debug output
	Com_Printf("Using '%s' for writing.\n", fs_gamedir);
}


void
FS_ShutdownFilesystem(void)
{
	fs_searchPaths = FS_FreeSearchPaths(fs_searchPaths, NULL);
	fs_rawPath = FS_FreeRawPaths(fs_rawPath, NULL);

	fs_baseSearchPaths = NULL;
}
