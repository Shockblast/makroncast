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
 * as well as the .pak file format and support for .pk3 files.
 *
 * =======================================================================
 */

/*
 * Makroncast - local.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef FILESYSTEM_LOCAL_H
#define FILESYSTEM_LOCAL_H

#include "../../../common/header/common.h"
#ifdef PLATFORM_PC
#include "../unzip/unzip.h"
#endif

#ifdef PLATFORM_DC
#define MAX_HANDLES 128	/* DC: pak search paths + a few open files; 512 is the PC download-era margin (was 38 KiB of BSS) */
#else
#define MAX_HANDLES 512
#endif
#define MAX_MODS 32
#define MAX_PAKS 100

#define IDPAKHEADER (('K' << 24) + ('C' << 16) + ('A' << 8) + 'P')
#define MAX_FILES_IN_PACK 65536

typedef struct
{
	char name[MAX_QPATH];
	fsMode_t mode;
	FILE *file;
#ifdef PLATFORM_PC
	unzFile *zip;
#endif
	int base_offset; /* PAK member start in pack file; 0 for loose files */
	int file_size;   /* PAK member/file size for SEEK_END on PAK members */
	int file_pos;    /* logical read offset inside a PAK member */
	qboolean pack_shared; /* file aliases fsPack_t.pak; do not close */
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
	uint32_t name_ofs; /* offset into fsPack_t.names */
	int size;
	int offset;
} fsPackFile_t;

typedef struct
{
	char name[MAX_OSPATH];
	int numFiles;
	FILE *pak;
#ifdef PLATFORM_PC
	unzFile *pk3;
#endif
	qboolean isProtectedPak;
	fsPackFile_t *files;
	char *names;       /* NUL-terminated names, allocated with files */
} fsPack_t;

static inline const char *
FS_PackName(const fsPack_t *pack, int i)
{
	return pack->names + pack->files[i].name_ofs;
}

typedef struct fsSearchPath_s
{
	char path[MAX_OSPATH];
	fsPack_t *pack;
	struct fsSearchPath_s *next;
} fsSearchPath_t;

typedef enum
{
	PAK,
#ifdef PLATFORM_PC
	PK3
#endif
} fsPackFormat_t;

typedef struct
{
	char *suffix;
	fsPackFormat_t format;
} fsPackTypes_t;

extern fsHandle_t fs_handles[MAX_HANDLES];
extern fsLink_t *fs_links;
extern fsSearchPath_t *fs_searchPaths;
extern fsSearchPath_t *fs_baseSearchPaths;
extern fsPackTypes_t fs_packtypes[];
extern char datadir[MAX_OSPATH];
extern char fs_gamedir[MAX_OSPATH];
extern qboolean file_from_protected_pak;
extern cvar_t *fs_basedir;
extern cvar_t *fs_cddir;
extern cvar_t *fs_gamedirvar;
extern cvar_t *fs_debug;

typedef struct fsRawPath_s
{
	char path[MAX_OSPATH];
	qboolean create;
	struct fsRawPath_s *next;
} fsRawPath_t;

extern fsRawPath_t *fs_rawPath;

fsHandle_t *FS_GetFileByHandle(fileHandle_t f);

/* Pack loading (implemented in files/pak.c / files/pk3.c) */
fsPack_t *FS_LoadPAK(const char *pakname);
#ifdef PLATFORM_PC
fsPack_t *FS_LoadPK3(const char *pakname);
#endif

#endif /* FILESYSTEM_LOCAL_H */