/*
 * 
 * =======================================================================
 * 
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
 * as well as the .pak file format and support for .pk3 files.
 *
 * =======================================================================
 */

#include "header/local.h"
#include "header/filesystem.h"
#include "../../common/header/glob.h"
#include "../sound/music/music_main.h"

fsHandle_t fs_handles[MAX_HANDLES];
fsLink_t *fs_links = NULL;
fsSearchPath_t *fs_searchPaths = NULL;
fsSearchPath_t *fs_baseSearchPaths = NULL;

fsPackTypes_t fs_packtypes[] = {
	{"pak", PAK},
#ifdef PLATFORM_PC
	{"pk2", PK3},
	{"pk3", PK3},
	{"pkz", PK3},
	{"zip", PK3}
#endif
};

char datadir[MAX_OSPATH];
char fs_gamedir[MAX_OSPATH];
qboolean file_from_protected_pak;

cvar_t *fs_basedir;
cvar_t *fs_cddir;
cvar_t *fs_gamedirvar;
cvar_t *fs_debug;

fsRawPath_t *fs_rawPath;

/* Bounded retries for transient GD-ROM stalls (DMA-overlap storm during
 * precache, debugger halt mid-transfer): KOS returns 0 bytes without EOF
 * while the in-flight DMA completes. Genuine media errors persist past
 * the retries and still go FATAL below. */
#define FS_READ_RETRIES 3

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
#if ENABLE_METRICS
	uint64_t start;
#endif

	pos = IO_FTell(f);
	if (pos < 0)
	{
		Com_Printf("%s: refusing to ftell\n", __func__);
		return -1;
	}

#if ENABLE_METRICS
	if (Metrics_Enabled())
	{
		start = Sys_Microseconds();
		if (IO_FSeek(f, 0, SEEK_END))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
		Metrics_AccumulateTime("FS Seek Time", Sys_Microseconds() - start);
	}
	else
#endif
	{
		if (IO_FSeek(f, 0, SEEK_END))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
	}

	end = IO_FTell(f);

#if ENABLE_METRICS
	if (Metrics_Enabled())
	{
		start = Sys_Microseconds();
		if (IO_FSeek(f, pos, SEEK_SET))
		{
			Com_Printf("%s: seek failed", __func__);
			return -1;
		}
		Metrics_AccumulateTime("FS Seek Time", Sys_Microseconds() - start);
	}
	else
#endif
	{
		if (IO_FSeek(f, pos, SEEK_SET))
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
#ifdef PLATFORM_PC
		if ((handle->file == NULL) && (handle->zip == NULL))
#else
		if (handle->file == NULL)
#endif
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
	if (f == 0)
	{
		return NULL;
	}

	if ((f < 0) || (f > MAX_HANDLES))
	{
		Com_Error(ERR_DROP, "%s: out of range", __func__);
		return NULL;
	}

	return &fs_handles[f - 1];
}

/*
 * Other dll's can't just call IO_FClose() on files returned by FS_FOpenFile.
 */
void
FS_FCloseFile(fileHandle_t f)
{
	fsHandle_t *handle;

	handle = FS_GetFileByHandle(f);
	if (!handle)
	{
		return;
	}

	if (handle->file)
	{
		/* PAK members share the pack's already-open fd. */
		if (!handle->pack_shared)
		{
			IO_FClose(handle->file);
		}
	}
#ifdef PLATFORM_PC
	else if (handle->zip)
	{
		unzCloseCurrentFile(handle->zip);
		unzClose(handle->zip);
	}
#endif
	else
	{
		Mem_Zero(handle, sizeof(*handle));
		return;
	}

	Mem_Zero(handle, sizeof(*handle));
}

static const fsPack_t *fs_sort_pack;

static int
FS_SortPackCompare(const void *p1, const void *p2)
{
	const fsPackFile_t *file1 = (const fsPackFile_t *)p1;
	const fsPackFile_t *file2 = (const fsPackFile_t *)p2;
	int i1 = (int)(file1 - fs_sort_pack->files);
	int i2 = (int)(file2 - fs_sort_pack->files);

	return Q_stricmp(FS_PackName(fs_sort_pack, i1),
		FS_PackName(fs_sort_pack, i2));
}

static void
FS_SortPack(fsPack_t *pak)
{
	fs_sort_pack = pak;
	qsort(pak->files, pak->numFiles, sizeof(fsPackFile_t),
		FS_SortPackCompare);
	fs_sort_pack = NULL;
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

		res = Q_stricmp(FS_PackName(pak, i), name);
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
#if ENABLE_METRICS
	uint64_t start;
#endif

	/* Canonicalize "." and ".." segments up front. ZIPs/PAKs do not
	 * support relative segments and the cooked mirror/PAK uses canonical
	 * names, while stock MD2 skins carry paths such as
	 * "models/monsters/tank/../ctank/skin.pcx". Normalizing here gives
	 * pack lookup and loose-file lookup the same canonical key. */
	char name[MAX_OSPATH] = {0};
	size_t namelen = strlen(rawname);
	if (namelen > sizeof(name) - 1)
	{
		Com_Printf("%s: used unexpectly long name: %s\n", __func__, rawname);
		if (f)
		{
			*f = 0;
		}
		return -1;
	}

	COM_NormalizePath(rawname, name, sizeof(name), false);

	/* Paths starting with a /. Remove the leading slash: the search
	 * path is always prepended by the VFS. */
	if (name[0] == '/')
	{
		memmove(name, name + 1, strlen(name));
	}

	file_from_protected_pak = false;
	handle = FS_HandleForFile(name, f);
	Q_strlcpy(handle->name, name, sizeof(handle->name));
	handle->mode = FS_READ;
	handle->base_offset = 0;
	handle->file_size = 0;
	handle->file_pos = 0;
	handle->pack_shared = false;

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
				Q_strlcpy(handle->name, FS_PackName(pack, i), sizeof(handle->name));

				if (pack->pak)
				{
					/* PAK member: reuse the pack fd opened by FS_LoadPAK
					 * and track the member position in the handle. Reopening
					 * pack->name per asset makes libkosfat rescan the huge
					 * baseq2 directory (~4000 entries) on every open. */
					if (pack->isProtectedPak)
					{
						file_from_protected_pak = true;
					}

					handle->file = pack->pak;
					handle->base_offset = pack->files[i].offset;
					handle->file_size = pack->files[i].size;
					handle->file_pos = 0;
					handle->pack_shared = true;
					return pack->files[i].size;
				}
#ifdef PLATFORM_PC
				else if (pack->pk3)
				{
					/* PK3 */
					if (pack->isProtectedPak)
					{
						file_from_protected_pak = true;
					}

#ifdef _WIN32
					handle->zip = unzOpen2(pack->name, &zlib_file_api);
#else
					handle->zip = unzOpen(pack->name);
#endif

					if (handle->zip)
					{
						if (unzLocateFile(handle->zip, handle->name, 2) == UNZ_OK)
						{
							if (unzOpenCurrentFile(handle->zip) == UNZ_OK)
							{
								handle->base_offset = 0;
								handle->file_size = pack->files[i].size;
								return pack->files[i].size;
							}
						}

						unzClose(handle->zip);
					}
				}
#endif

				Com_Error(ERR_FATAL, "Couldn't reopen '%s'", pack->name);
				return 0;
			}
		}
		else
		{
			/* Search in a directory tree. */
			Com_sprintf(path, sizeof(path), "%s/%s", search->path, handle->name);

#if ENABLE_METRICS
			if (Metrics_Enabled())
			{
				start = Sys_Microseconds();
				handle->file = IO_FOpen(path, "rb");
				Metrics_AccumulateTime("FS Open Time", Sys_Microseconds() - start);
			}
			else
#endif
			{
				handle->file = IO_FOpen(path, "rb");
			}

			if (!handle->file)
			{
				Com_sprintf(lwrName, sizeof(lwrName), "%s", handle->name);
				Q_strlwr(lwrName);
				Com_sprintf(path, sizeof(path), "%s/%s", search->path, lwrName);
#if ENABLE_METRICS
				if (Metrics_Enabled())
				{
					start = Sys_Microseconds();
					handle->file = IO_FOpen(path, "rb");
					Metrics_AccumulateTime("FS Open Time", Sys_Microseconds() - start);
				}
				else
#endif
				{
					handle->file = IO_FOpen(path, "rb");
				}
			}

			if (handle->file)
			{
				int size;

				if (fs_debug->value)
				{
					Com_Printf("%s: '%s' (found in '%s').\n",
						__func__, handle->name, search->path);
				}

				size = FS_FileLength(handle->file);
				handle->file_size = (size > 0) ? size : 0;
				return size;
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
	int stalled = 0;
	fsHandle_t *handle;
#if ENABLE_METRICS
	uint64_t start_time = 0;
#endif

	if (size <= 0)
	{
		return 0;
	}

	handle = FS_GetFileByHandle(f);

#ifdef PLATFORM_PC
	if (!handle || (!handle->file && !handle->zip))
#else
	if (!handle || !handle->file)
#endif
	{
		return 0;
	}

	/* Performance metrics: Once per call at start */
#if ENABLE_METRICS
	if (Metrics_Enabled())
	{
		start_time = Sys_Microseconds();
	}
#endif

	// Loop for partial reads handling
	while (remaining > 0)
	{
		int want = remaining;

		if (handle->file)
		{
			if (handle->pack_shared)
			{
				int left = handle->file_size - handle->file_pos;
				if (left <= 0)
				{
					break;
				}
				if (want > left)
				{
					want = left;
				}
				IO_FSeek(handle->file,
					(long)handle->base_offset + (long)handle->file_pos,
					SEEK_SET);
			}
			r = IO_FRead(buf, 1, want, handle->file);
		}
#ifdef PLATFORM_PC
		else if (handle->zip)
		{
			r = unzReadCurrentFile(handle->zip, buf, remaining);
		}
#endif
		else
		{
			break;
		}

		if (r > 0)
		{
			if (handle->pack_shared)
			{
				handle->file_pos += r;
			}
			remaining -= r;
			buf += r;
			stalled = 0;
		}
		else
		{
			// Check for EOF or actual error
			if (handle->pack_shared)
			{
				break;
			}
#ifdef PLATFORM_PC
			if (handle->file && feof(handle->file))
			{
				break; 
			}
#endif
			
#ifdef PLATFORM_PC
			if (handle->zip && r == 0)
			{
				break;
			}
#endif

			/* No data and no EOF: transient stall, not a real error
			 * yet. Re-issue a few times; the pending DMA usually lands
			 * meanwhile. Progress resets the budget so a slow-but-alive
			 * drive never trips this. */
			if (++stalled <= FS_READ_RETRIES)
			{
				Com_DPrintf("FS_Read: stalled read %d/%d of '%s', retry %d\n",
					size - remaining, size, handle->name, stalled);
				continue;
			}

			// Critical read error
			Com_Error(ERR_FATAL, "FS_Read: Error in '%s' (Read %d/%d)", handle->name, size - remaining, size);
		}
	}

	// Accumulate metrics after complete read
#if ENABLE_METRICS
	if (Metrics_Enabled())
	{
		Metrics_AccumulateTime("FS Read Time", Sys_Microseconds() - start_time);
		Metrics_AccumulateCount("FS Read Bytes", (size - remaining));
	}
#endif

	return size - remaining;
}

/*
 * Properly handles partial reads of size up to count times. No error if it
 * can't read.
 */
int
FS_FRead(void *buffer, int size, int count, fileHandle_t f)
{
	qboolean tried = false;    /* Tried to read from a CD. */
	byte *buf;        /* Buffer. */
	int loops;         /* Loop indicator. */
	int r;         /* Number of bytes read. */
	int remaining;         /* Remaining bytes. */
	fsHandle_t *handle;  /* File handle. */

	handle = FS_GetFileByHandle(f);
	if (!handle)
	{
		return 0;
	}

	/* Read. */
	loops = count;
	buf = (byte *)buffer;

	while (loops)
	{
		/* Read in chunks. */
		remaining = size;

		while (remaining)
		{
			int want = remaining;

			if (handle->file)
			{
				if (handle->pack_shared)
				{
					int left = handle->file_size - handle->file_pos;
					if (left <= 0)
					{
						return size - remaining;
					}
					if (want > left)
					{
						want = left;
					}
					IO_FSeek(handle->file,
						(long)handle->base_offset + (long)handle->file_pos,
						SEEK_SET);
				}
				r = IO_FRead(buf, 1, want, handle->file);
			}
#ifdef PLATFORM_PC
			else if (handle->zip)
			{
				r = unzReadCurrentFile(handle->zip, buf, remaining);
			}
#endif
			else
			{
				return 0;
			}

			if (r == 0)
			{
				if (!tried)
				{
					/* Might tried to read from a CD. */
					tried = true;
				}
				else
				{
					/* Already tried once. */
					return size - remaining;
				}
			}
			else if (r == -1)
			{
				Com_Error(ERR_FATAL,
						"%s: -1 bytes read from '%s'",
						__func__, handle->name);
				return 0;
			}

			if (r > 0 && handle->pack_shared)
			{
				handle->file_pos += r;
			}
			remaining -= r;
			buf += r;
		}

		loops--;
	}

	return size;
}

/*
 * Reposition the read offset of an open handle.
 *
 * Raw files use their own FILE*. PAK members alias the pack's shared fd and
 * keep a member-relative offset in the handle (FS_Read seeks lazily before
 * reading). PK3 members are
 * decompressed through unzip; absolute SEEK_SET is emulated by reopening the
 * member and discarding `offset` bytes (defensive only - map files ship as
 * raw files / PAK members in the mirror and CDI).
 */
int
FS_FSeek(fileHandle_t f, long offset, fsOrigin_t origin)
{
	fsHandle_t *handle;
#ifdef PLATFORM_PC
	byte discard[4096];
	long remaining;
#endif

	handle = FS_GetFileByHandle(f);
	if (!handle)
	{
		return -1;
	}

	if (handle->file)
	{
		int whence;
		long target;

		/* PAK members share the pack fd: seek lazily and only track
		 * the member-relative position here. */
		if (handle->pack_shared)
		{
			switch (origin)
			{
			case FS_SEEK_SET:
				target = offset;
				break;
			case FS_SEEK_CUR:
				target = (long)handle->file_pos + offset;
				break;
			case FS_SEEK_END:
				target = (long)handle->file_size + offset;
				break;
			default:
				return -1;
			}

			if (target < 0 || target > handle->file_size)
			{
				return -1;
			}
			handle->file_pos = (int)target;
			return 0;
		}

		switch (origin)
		{
		case FS_SEEK_CUR:
			whence = SEEK_CUR;
			break;
		case FS_SEEK_END:
			whence = SEEK_END;
			break;
		case FS_SEEK_SET:
		default:
			whence = SEEK_SET;
			break;
		}

		return (IO_FSeek(handle->file, offset, whence) == 0) ? 0 : -1;
	}

#ifdef PLATFORM_PC
	if (handle->zip)
	{
		if ((origin != FS_SEEK_SET) || (offset < 0))
		{
			return -1;
		}

		if (unzCloseCurrentFile(handle->zip) != UNZ_OK)
		{
			return -1;
		}

		if (unzLocateFile(handle->zip, handle->name, 2) != UNZ_OK)
		{
			return -1;
		}

		if (unzOpenCurrentFile(handle->zip) != UNZ_OK)
		{
			return -1;
		}

		remaining = offset;

		while (remaining > 0)
		{
			int n = (remaining > (long)sizeof(discard)) ?
				(int)sizeof(discard) : (int)remaining;
			int r = unzReadCurrentFile(handle->zip, discard, n);

			if (r <= 0)
			{
				return -1;
			}

			remaining -= r;
		}

		return 0;
	}
#endif

	return -1;
}

/*
 * Filename are reletive to the quake search path. A null buffer will just
 * return the file length without loading.
 */
/* Transient-load scratch: fallback when the zone allocator cannot
 * satisfy a load buffer (external fragmentation after precache churn
 * leaves no hole >= ~14 KB despite free megabytes). Reserved once,
 * at the first zone load, while the heap is still intact -- a late
 * 128 KB request would fail for the same reason. Never freed.
 * Callers must consume the buffer synchronously before the next
 * FS_LoadFile (LoadPVR uploads, parsers advance): do NOT retain a
 * scratch-backed pointer. 128 KB covers the observed transient
 * class (skins/sounds/lists <= ~32 KB); larger loads keep zone. */
#define FS_LOAD_SCRATCH_SIZE (128 * 1024)
static byte *fs_load_scratch;
static mem_buffer_t fs_load_scratch_buf;
static qboolean fs_load_scratch_tried;

static void
FS_EnsureLoadScratch(void)
{
	if (!fs_load_scratch_tried)
	{
		fs_load_scratch_tried = true;
		/* Long-lived, never freed: park it in StaticPool first so the
		 * 128 KiB does not permanently reduce the scarce managed heap
		 * (map-load zone pressure). Fall back to zone if the island
		 * has no room. */
		fs_load_scratch_buf = Mem_BufferCreate(globals_island,
			"fs_load_scratch", FS_LOAD_SCRATCH_SIZE, TAG_FILESYSTEM);
		if (fs_load_scratch_buf)
			fs_load_scratch = (byte *)Mem_BufferData(fs_load_scratch_buf);
		if (!fs_load_scratch)
			fs_load_scratch = Z_Malloc(FS_LOAD_SCRATCH_SIZE);
	}
}

static int
FS_LoadFileInternal(const char *path, void **buffer, qboolean use_hunk, int pad)
{
	byte *buf; /* Buffer. */
	int size; /* File size. */
	fileHandle_t f; /* File handle. */
	const char *load_path; /* File actually opened (alt on fallback). */
	char load_path_buf[MAX_OSPATH];
	int got; /* Bytes actually read. */
	fileHandle_t rf; /* Retry handle. */

	buf = NULL;
	load_path = path;
	f = 0;
	size = FS_FOpenFile(path, &f, false);

	if (size <= 0)
	{
		if (size == 0 && f)
		{
			FS_FCloseFile(f);
			f = 0;
		}
		#ifdef PLATFORM_PC
		static const struct {
			const char *from;
			const char *to;
			qboolean can_load;
		} fallbacks[] = {
			{".wav",  ".adpcm",  false},
			{".pcx",  ".dds",    false},
			{".wal",  ".dds",    false},
			{".bsp",  ".mcbsp",   true},
#ifdef WITH_MCMD2
			{".md2",  ".mcmd2",   true},
#endif
		};
		#endif

		#ifdef PLATFORM_DC
		static const struct {
			const char *from;
			const char *to;
			qboolean can_load;
		} fallbacks[] = {
			{".wav",  ".adpcm",  false},
			{".pcx",  ".pvr",    false},
			{".wal",  ".pvr",    false},
			{".bsp",  ".mcbsp",   true},
#ifdef WITH_MCMD2
			{".md2",  ".mcmd2",   true},
#endif
		};
		#endif

		int len = strlen(path);
		for (int i = 0; i < (int)(sizeof(fallbacks) / sizeof(fallbacks[0])); i++)
		{
			int flen = strlen(fallbacks[i].from);
			if (len <= flen || strcmp(path + len - flen, fallbacks[i].from) != 0)
				continue;

#ifdef WITH_MCMD2
			/* r_mcmd2 0: MD2-only runtime, never substitute a container
			 * for a missing .md2 request (the cvar is registered before
			 * any model load; absent == disabled only in headless paths
			 * where no alias models are loaded anyway). */
			if (strcmp(fallbacks[i].to, ".mcmd2") == 0 &&
				Cvar_VariableValue("r_mcmd2") == 0.0f)
				continue;
#endif

			char alt_path[MAX_OSPATH];
			size_t tolen = strlen(fallbacks[i].to);
			if ((size_t)(len - flen) + tolen + 1 > sizeof(alt_path))
				continue;
			memcpy(alt_path, path, (size_t)(len - flen));
			memcpy(alt_path + len - flen, fallbacks[i].to, tolen + 1);
			f = 0;
			int new_size = FS_FOpenFile(alt_path, &f, false);

			if (new_size <= 0)
			{
				if (new_size == 0 && f)
					FS_FCloseFile(f);
				continue;
			}

			size = new_size;

			if (buffer == NULL)
			{
				FS_FCloseFile(f);
				return size;
			}

			if (fallbacks[i].can_load)
			{
				Q_strlcpy(load_path_buf, alt_path, sizeof(load_path_buf));
				load_path = load_path_buf;
				goto load_file;
			}

			FS_FCloseFile(f);
			size = -1;
			break;
		}

		if (buffer)
		{
			*buffer = NULL;
		}

		/* Load attempts only (buffer != NULL): silent -1 here hid
		 * real drops (present-on-disc files failing to load). */
		if (size < 0 && buffer)
		{
			Com_Printf("FS_LoadFile: open failed for '%s'\n", path);
		}

		return size;
	}

	if (buffer == NULL)
	{
		/* Pure existence/size probe (FS_FileExists): no bytes move,
		 * but the open + size probe + close still costs syscalls
		 * (and GD-ROM seeks) per call. Counted separately from
		 * real reads so the precache storm can be attributed. */
		Metrics_AccumulateCount("FS_Stat", 1);
		FS_FCloseFile(f);
		return size;
	}

load_file:

	/* use_hunk: allocate from the per-map hunk island so large map/model
	   file buffers do not fragment the small managed heap. The buffer is
	   reclaimed on the next hunk clear (map change); do NOT FS_FreeFile it.
	   pad: number of extra bytes allocated after the file content (used to
	   zero terminate text files, e.g. exec'ed configs). */
	if (use_hunk)
		buf = Hunk_Alloc(size + pad);
	else
	{
		FS_EnsureLoadScratch();
		buf = Z_Malloc(size + pad);
		if (!buf && (size + pad) <= FS_LOAD_SCRATCH_SIZE)
			buf = fs_load_scratch;   /* fragmented zone: serve from reserve */
	}

	if (!buf) {
		Com_Printf("FS_LoadFile: alloc %d failed for '%s' (%s)\n",
			size + pad, path, use_hunk ? "hunk" : "zone");
		FS_FCloseFile(f);
		if (buffer) *buffer = NULL;
		return -1;
	}

	if (pad > 0)
	{
		memset(buf + size, 0, pad);
	}

	*buffer = buf;

	got = FS_Read(buf, size, f);
	FS_FCloseFile(f);

	if (got != size)
	{
		/* Short GD-ROM read (DMA-overlap storm during precache, or a
		 * debugger halt mid-transfer): bytes past `got` are zeros, which
		 * surfaces downstream as bogus magic ("unknown fileid"). A fresh
		 * open resets the driver state, so reread once into the same
		 * buffer before giving up. */
		Com_DPrintf("FS_LoadFile: short read %d/%d of '%s', retrying\n",
			got, size, load_path);
		rf = 0;

		if (FS_FOpenFile(load_path, &rf, false) > 0)
		{
			got = FS_Read(buf, size, rf);
			FS_FCloseFile(rf);
		}

		if (got != size)
		{
			/* Persistent short read: fail like a missing file (the hunk
			 * block can't be freed; it is reclaimed on the next clear).
			 * Callers already handle NULL ("not found" DROP or graceful
			 * fallback), both clearer than a magic mismatch. */
			Com_Printf("FS_LoadFile: short read %d/%d persisted for '%s'\n",
				got, size, load_path);
			if (!use_hunk && buf != fs_load_scratch)
				Z_Free(buf);
			if (buffer)
				*buffer = NULL;

			return -1;
		}
	}

	return size;
}

int
FS_LoadFile(const char *path, void **buffer)
{
	return FS_LoadFileInternal(path, buffer, false, 1);
}

/*
 * Like FS_LoadFile(), but with a configurable number of pad bytes
 * allocated (and zeroed) after the file content. Pass 2 for text
 * files that may be processed in place (content + zero terminator
 * + alignment). Passing 0 avoids the terminator entirely.
 */
int
FS_LoadFile2(const char *path, void **buffer, int pad)
{
	return FS_LoadFileInternal(path, buffer, false, pad);
}

int
FS_LoadFileHunk(const char *path, void **buffer)
{
	return FS_LoadFileInternal(path, buffer, true, 0);
}

void
FS_FreeFile(void *buffer)
{
	if (buffer == NULL)
	{
		FS_DPrintf("FS_FreeFile: NULL buffer.\n");
		return;
	}

	if (buffer == fs_load_scratch)
		return;   /* transient-load reserve: never freed */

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
				int i;

				for (i = 0; i < MAX_HANDLES; i++)
				{
					if (fs_handles[i].file == cur->pack->pak)
					{
						Mem_Zero(&fs_handles[i],
							sizeof(fs_handles[i]));
					}
				}
				IO_FClose(cur->pack->pak);
			}

#ifdef PLATFORM_PC
			if (cur->pack->pk3)
			{
				unzClose(cur->pack->pk3);
			}
#endif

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

	for (i = 0; i < MAX_HANDLES; i++)
	{
		handle = &fs_handles[i];
#ifdef PLATFORM_PC
		if (handle->file != NULL || handle->zip != NULL)
#else
		if (handle->file != NULL)
#endif
		{
			Com_Printf("Handle %i: '%s'.\n", i + 1, handle->name);
		}
	}

	for (i = 0, link = fs_links; link; i++, link = link->next)
	{
		Com_Printf("Link %i: '%s' -> '%s'.\n", i, link->from, link->to);
	}

	Com_Printf("----------------------\n");

#ifdef PLATFORM_PC
	Com_Printf("%i files in PAK/PK2/PK3/ZIP files.\n", totalFiles);
#else
	Com_Printf("%i files in PAK files.\n", totalFiles);
#endif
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
	l = Z_Malloc(sizeof(*l));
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
	list = calloc(nfiles, sizeof(char *));
	YQ2_COM_CHECK_OOM(list, "calloc()", (size_t)nfiles * sizeof(char *))

	/* Fill the list. */
	s = Sys_FindFirst(findname, musthave, canthave);
	nfiles = 0;

	while (s)
	{
		if (s[strlen(s) - 1] != '.')
		{
			list[nfiles] = strdup(s);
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
	list = malloc(sizeof(char *));
	YQ2_COM_CHECK_OOM(list, "malloc()", sizeof(char *))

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
				if (ComparePackFiles(findname, FS_PackName(search->pack, i),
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
			tmp = realloc(list, nfiles * sizeof(char *));
			YQ2_COM_CHECK_OOM(tmp, "realloc()", (size_t)nfiles * sizeof(char *))

			list = tmp;

			for (i = 0, j = nfiles - j; i < search->pack->numFiles; i++)
			{
				if (ComparePackFiles(findname, FS_PackName(search->pack, i),
							musthave, canthave, path, sizeof(path)))
				{
					list[j++] = strdup(path);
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
			tmp = realloc(list, nfiles * sizeof(char *));
			YQ2_COM_CHECK_OOM(tmp, "realloc()", (size_t)nfiles * sizeof(char *))

			list = tmp;

			for (i = 0, j = nfiles - tmpnfiles; i < tmpnfiles; i++, j++)
			{
				list[j] = strdup(tmplist[i] + strlen(search->path) + 1);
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
				free(list[j]);
				list[j] = NULL;
				tmpnfiles++;
			}
		}
	}

	if (tmpnfiles > 0)
	{
		nfiles -= tmpnfiles;
		tmplist = malloc(nfiles * sizeof(char *));
		YQ2_COM_CHECK_OOM(tmplist, "malloc()", (size_t)nfiles * sizeof(char *))

		for (i = 0, j = 0; i < nfiles + tmpnfiles; i++)
		{
			if (list[i] != NULL)
			{
				tmplist[j++] = list[i];
			}
		}

		free(list);
		list = tmplist;
	}

	/* Add a guard. */
	if (nfiles > 0)
	{
		char **tmp;

		nfiles++;
		tmp = realloc(list, nfiles * sizeof(char *));
		YQ2_COM_CHECK_OOM(tmp, "realloc()", (size_t)nfiles * sizeof(char *))

		list = tmp;
		list[nfiles - 1] = NULL;
	}

	else
	{
		free(list);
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
		free(list[i]);
	}

	free(list);
}

/*
 * Comparator for mod sorting
 */
static int
Q_sort_modcmp(const void *p1, const void *p2)
{
	static const char *first_mods[] = {BASEDIRNAME, "xatrix", "rogue", "ctf"};
	static const unsigned short int first_mods_qty = ARRLEN(first_mods);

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
 * Combs all Raw search paths to find game dirs containing PAK/PK2/PK3 files.
 * Returns an alphabetized array of unique relative dir names.
 */
char**
FS_ListMods(int *nummods)
{
	int nmods = 0, numdirchildren, numpacksinchilddir;
	size_t searchpathlength;
	char findnamepattern[MAX_OSPATH], modname[MAX_QPATH], searchpath[MAX_OSPATH];
	char **dirchildren, **packsinchilddir, **modnames;

	modnames = malloc((MAX_QPATH + 1) * (MAX_MODS + 1));
	YQ2_COM_CHECK_OOM(modnames, "malloc()", (MAX_QPATH + 1) * (MAX_MODS + 1))
	Mem_Zero(modnames, (MAX_QPATH + 1) * (MAX_MODS + 1));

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

			// iterate over supported pack types, but ignore ZIP files (they cause false positives)
			for (int j = 0; j < ARRLEN(fs_packtypes); j++)
			{
				if (strcmp("zip", fs_packtypes[j].suffix) != 0)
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
							modnames[nmods] = malloc(strlen(modname) + 1);
							YQ2_COM_CHECK_OOM(modnames[nmods], "malloc()", strlen(modname) + 1)

							memcpy(modnames[nmods], modname,
								strlen(modname) + 1);

							nmods++;
						}

						break;
					}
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
static qboolean
FS_DirHasGlob(const char *wildcard)
{
	return strpbrk(wildcard, "*?[\\") != NULL;
}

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

		dirnames = FS_ListFiles(findname, &ndirs, 0, 0);

		if (!dirnames && !FS_DirHasGlob(wildcard))
		{
			/* Bare directory name (e.g. "dir sound"): list its
			 * contents instead of matching the name itself. */
			Com_sprintf(findname, sizeof(findname), "%s/%s/*", path, wildcard);
			dirnames = FS_ListFiles(findname, &ndirs, 0, 0);
		}

		Com_Printf("Directory of '%s'.\n", findname);
		Com_Printf("----\n");

		if (dirnames != 0)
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

		if ((fd = IO_FOpen(name, "rb")) != NULL)
		{
			IO_FClose(fd);
			return true;
		}
	}

	return false;
}

/*
 * This function loads the given .pak / .pk3 File from the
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

	if ((fd = IO_FOpen(path, "rb")) == NULL)
	{
		assert(fd && "FS_AddPAKfromGamedir() called with nonexisting file");;
	}
	else
	{
		IO_FClose(fd);
	}

	// Depending on filetype we must load it as .pak or .pk3.
	for (int i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		size_t paklen = strlen(pak);
		size_t suflen = strlen(fs_packtypes[i].suffix);

		// Not the current filetype, next one please.
		if (paklen < suflen ||
			strcmp(pak + paklen - suflen, fs_packtypes[i].suffix) != 0)
		{
			continue;
		}

		fsPack_t *pakfile = NULL;

		switch (fs_packtypes[i].format)
		{
			case PAK:
				pakfile = FS_LoadPAK(path);
				break;
#ifdef PLATFORM_PC
			case PK3:
				pakfile = FS_LoadPK3(path);
				break;
#endif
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

			// Add it.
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

static int
FS_NumberedPakIndex(const char *path, const char *suffix)
{
	const char *base = strrchr(path, '/');
	const char *p;
	char *end;
	long num;

	base = base ? base + 1 : path;
	if (strncmp(base, "pak", 3) != 0)
		return -1;
	p = base + 3;
	if (*p < '0' || *p > '9')
		return -1;
	num = strtol(p, &end, 10);
	if (end == p || *end != '.' || strcmp(end + 1, suffix) != 0 ||
		num < 0 || num >= MAX_PAKS)
		return -1;
	return (int)num;
}

static void
FS_AddDirToSearchPath(char *dir, qboolean create) {
	char **existing[ARRLEN(fs_packtypes)] = {0};
	int nexisting[ARRLEN(fs_packtypes)] = {0};
	int pak_num[MAX_PAKS];
	int pak_idx[MAX_PAKS];
	char path[MAX_OSPATH];
	int i, j, k, n;
	fsPack_t *pack = NULL;
	fsSearchPath_t *search;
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
	search->pack = NULL;
	search->next = fs_searchPaths;
	fs_searchPaths = search;

	// Numbered paks contain the official game data, they
	// need to be added first and are marked protected.
	// Files from protected paks are never offered for download.
	//
	// Scan-first approach: discover which pak files actually exist on disk
	// with a single opendir() per pak type, then only open the ones found.
	// This avoids up to MAX_PAKS * num_packtypes blind fopen() probes, which
	// is critical on Dreamcast where each failed probe over dcload/netfs costs
	// a full network timeout. On PC it also reduces startup syscall overhead.
	// Phase 1: scan directory once per pak extension.
	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		Com_sprintf(path, sizeof(path), "%s/*.%s", dir, fs_packtypes[i].suffix);
		existing[i] = FS_ListFiles(path, &nexisting[i], 0, 0);
	}

	// Phase 2: numbered paks (official data), loaded in ascending pak
	// number order so a later pak is pushed to the head and overrides
	// earlier ones. Only numbered paks are loaded/marked protected here;
	// unnumbered paks are handled once in phase 3.
	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		if (!existing[i])
		{
			continue;
		}

		n = 0;
		for (k = 0; k < nexisting[i] - 1 && n < MAX_PAKS; k++)
		{
			int num = FS_NumberedPakIndex(existing[i][k], fs_packtypes[i].suffix);
			if (num < 0)
			{
				continue;
			}
			j = n;
			while (j > 0 && pak_num[j - 1] > num)
			{
				pak_num[j] = pak_num[j - 1];
				pak_idx[j] = pak_idx[j - 1];
				j--;
			}
			pak_num[j] = num;
			pak_idx[j] = k;
			n++;
		}

		for (j = 0; j < n; j++)
		{
			const char *pakpath = existing[i][pak_idx[j]];

			switch (fs_packtypes[i].format)
			{
				case PAK:
					pack = FS_LoadPAK(pakpath);
					if (pack)
					{
						pack->isProtectedPak = true;
					}
					break;
#ifdef PLATFORM_PC
				case PK3:
					pack = FS_LoadPK3(pakpath);
					if (pack)
					{
						pack->isProtectedPak = false;
					}
					break;
#endif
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

	// Phase 3: all other (unnumbered) pak files, in the same
	// filesystem order FS_ListFiles returned them.
	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		if (!existing[i])
		{
			continue;
		}

		for (j = 0; j < nexisting[i] - 1; j++)
		{
			if (FS_NumberedPakIndex(existing[i][j], fs_packtypes[i].suffix) >= 0)
			{
				continue;
			}

			switch (fs_packtypes[i].format)
			{
				case PAK:
					pack = FS_LoadPAK(existing[i][j]);
					break;
#ifdef PLATFORM_PC
				case PK3:
					pack = FS_LoadPK3(existing[i][j]);
					break;
#endif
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
	}

	for (i = 0; i < ARRLEN(fs_packtypes); i++)
	{
		if (existing[i])
		{
			FS_FreeList(existing[i], nexisting[i]);
		}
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
#ifndef DEDICATED_ONLY
// Variables
extern qboolean menu_startdemoloop;

// Functions
void CL_WriteConfiguration(void);
#endif

void
FS_BuildGameSpecificSearchPath(const char *dir)
{
	// We may not use the va() function from shared.c
	// since it's buffersize is 1024 while most OS have
	// a maximum path size of 4096...
	char path[MAX_OSPATH] = {0};
	int i;
	fsRawPath_t *search;
	fsRawPath_t *last_raw;

#ifndef DEDICATED_ONLY
	// Write the config. Otherwise changes made by the
	// current mod are lost.
	CL_WriteConfiguration();
#endif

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

	/* The generic search path adds raw paths head-to-tail, and each
	 * FS_AddDirToSearchPath() overwrites fs_gamedir, so the final
	 * gamedir comes from the LAST raw path, not fs_rawPath (which can
	 * be cddir=/cd on DC). Walk to the tail once and use it both for
	 * the changed-check and for the baseq2 reset below. */
	last_raw = fs_rawPath;
	if (!last_raw)
	{
		return;
	}
	while (last_raw->next)
	{
		last_raw = last_raw->next;
	}

	// Skip if the gamedir hasn't actually changed
	if (fs_gamedir[0] != '\0')
	{
		char expected[MAX_OSPATH];
		Com_sprintf(expected, sizeof(expected), "%s/%s", last_raw->path, dir);
		if (Q_stricmp(expected, fs_gamedir) == 0)
		{
			return;
		}
	}

	// We may already have specialised directories in our search
	// path. This can happen if the server changes the mod. Let's
	// remove them.
	fs_searchPaths = FS_FreeSearchPaths(fs_searchPaths, fs_baseSearchPaths);

	/* Close open files for game dir. */
	for (i = 0; i < MAX_HANDLES; i++)
	{
#ifdef PLATFORM_PC
		if (strstr(fs_handles[i].name, dir) &&
			((fs_handles[i].file != NULL) || (fs_handles[i].zip != NULL)))
#else
		if (strstr(fs_handles[i].name, dir) && (fs_handles[i].file != NULL))
#endif
		{
			FS_FCloseFile(i + 1);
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
		Com_sprintf(path, sizeof(path), "%s/%s", last_raw->path, BASEDIRNAME);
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

#ifndef DEDICATED_ONLY
	// This function is called whenever the game cvar changes =>
	// the player wants to switch to another mod. In that case the
	// list of music tracks needs to be loaded again (=> tracks
	// are possibly from the new mod dir)
	Music_InitTrackList();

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
#endif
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
	// Home directory logic removed as it is not applicable for Dreamcast

#ifdef PLATFORM_PC
	// Add binary dir. Required, because the renderer
	// libraries are loaded from it.
	const char *binarydir = Sys_GetBinaryDir();

	if(binarydir[0] != '\0')
	{
		FS_AddDirToRawPath(binarydir, false, true);
	}
#elif defined(PLATFORM_DC)
	/* DC renderer is statically linked and cwd is unreliable (DreamShell
	 * launches from whatever directory the loader was in). Adding it as a
	 * raw path made it the LAST entry in FS_BuildGenericSearchPath, so
	 * fs_gamedir (and FS_Gamedir()) ended up as "./baseq2" instead of
	 * basedir/baseq2: qconsole.log/config writes failed silently. */
#endif

	// Add data dir. Required, when the user gives us
	// a data dir he expects it in a working state.
	//Sys_DebugPrintf("FS_BuildRawPath: Adding datadir: %s\n", datadir);
	FS_AddDirToRawPath(datadir, false, true);

	// The CD must be the last directory of the path,
	// otherwise we cannot be sure that the game won't
	// stream the videos from the CD. Required, if the
	// user sets a CD path, he expects data getting
	// read from the CD.
	if (fs_cddir->string[0] != '\0') {
		//Sys_DebugPrintf("FS_BuildRawPath: Adding cddir: %s\n", fs_cddir->string);
#ifdef PLATFORM_DC
		FS_AddDirToRawPath(fs_cddir->string, false, true);
#else
		FS_AddDirToRawPath(fs_cddir->string, false, false);
#endif
	}

	//Sys_DebugPrintf("FS_BuildRawPath: Done.\n");
}

/*
 * Initialized the filesystem.
 */
void
FS_InitFilesystem(void)
{
	// register commands
	Cmd_AddCommand("path", FS_Path_f);
	Cmd_AddCommand("link", FS_Link_f);
	Cmd_AddCommand("dir", FS_Dir_f);

	// register cvars
	char workdir[MAX_OSPATH];
	Sys_GetWorkDir(workdir, sizeof(workdir));
	fs_basedir = Cvar_Get("basedir", workdir, CVAR_NOSET);

#ifdef PLATFORM_DC
	// On Dreamcast, if host filesystem (/pc) is active, do not access CD-ROM to avoid GD-ROM BIOS hang.
	if (strcmp(workdir, "/pc") == 0) {
		fs_cddir = Cvar_Get("cddir", "", CVAR_NOSET);
	} else {
		fs_cddir = Cvar_Get("cddir", "/cd", CVAR_NOSET);
	}
#else
	fs_cddir = Cvar_Get("cddir", "", CVAR_NOSET);
#endif
	fs_gamedirvar = Cvar_Get("game", "", CVAR_LATCH | CVAR_SERVERINFO);
	fs_debug = Cvar_Get("fs_debug", "0", 0);

	// build search path
	Q_strlcpy(datadir, fs_basedir->string, sizeof(datadir));
	FS_BuildRawPath();
	
	// Finalize search paths (adds /baseq2, etc)
	FS_BuildGenericSearchPath();

	if (fs_gamedirvar->string[0] != '\0')
	{
		FS_BuildGameSpecificSearchPath(fs_gamedirvar->string);
	}
}

/*
 * Shut down the filesystem.
 */
void
FS_ShutdownFilesystem(void)
{
	fs_searchPaths = FS_FreeSearchPaths(fs_searchPaths, NULL);
	fs_rawPath = FS_FreeRawPaths(fs_rawPath, NULL);

	fs_baseSearchPaths = NULL;
}
