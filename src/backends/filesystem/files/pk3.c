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
 * Makroncast - pk3.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../header/local.h"
#include "../../../common/header/common.h"
#include "../unzip/unzip.h"

fsPack_t *
FS_LoadPK3(const char *packPath)
{
	int i = 0;
	int numFiles;
	int status;
	size_t names_len = 0;
	size_t name_len;
	uint32_t name_ofs;
	char *names;
	fsPackFile_t *files;
	fsPack_t *pack;
	unzFile *handle;
	unz_file_info info;
	unz_global_info global;

	handle = unzOpen(packPath);

	if (handle == NULL)
	{
		return NULL;
	}

	if (unzGetGlobalInfo(handle, &global) != UNZ_OK)
	{
		unzClose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is not a pack file", __func__, packPath);
		return NULL;
	}

	if ((global.number_entry == 0) ||
		(global.number_entry > MAX_FILES_IN_PACK))
	{
		unzClose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' has an invalid file count",
				__func__, packPath);
		return NULL;
	}
	numFiles = (int)global.number_entry;

	status = unzGoToFirstFile(handle);
	while (status == UNZ_OK)
	{
		char fileName[MAX_QPATH] = {0};

		unzGetCurrentFileInfo(handle, &info, fileName, sizeof(fileName),
				NULL, 0, NULL, 0);
		name_len = 0;
		while ((name_len < sizeof(fileName)) && (fileName[name_len] != '\0'))
		{
			name_len++;
		}
		names_len += name_len + 1;
		status = unzGoToNextFile(handle);
	}

	files = Z_TagMalloc(numFiles * sizeof(fsPackFile_t) + names_len,
		TAG_FILESYSTEM);
	if (!files) {
		unzClose(handle);
		Com_Printf("%s: out of memory for %s (numFiles=%d)\n", __func__, packPath, numFiles);
		return NULL;
	}
	names = (char *)(files + numFiles);
	name_ofs = 0;

	status = unzGoToFirstFile(handle);
	i = 0;
	while ((status == UNZ_OK) && (i < numFiles))
	{
		char fileName[MAX_QPATH] = {0};

		if (unzGetCurrentFileInfo(handle, &info, fileName, sizeof(fileName),
				NULL, 0, NULL, 0) != UNZ_OK)
		{
			break;
		}
		name_len = 0;
		while ((name_len < sizeof(fileName)) && (fileName[name_len] != '\0'))
		{
			name_len++;
		}
		if (name_len == 0)
		{
			break;
		}
		files[i].name_ofs = name_ofs;
		memcpy(names + name_ofs, fileName, name_len);
		names[name_ofs + name_len] = '\0';
		name_ofs += (uint32_t)(name_len + 1);
		files[i].offset = -1;
		files[i].size = info.uncompressed_size;
		i++;
		status = unzGoToNextFile(handle);
	}
	if (i == 0)
	{
		unzClose(handle);
		Z_Free(files);
		Com_Error(ERR_FATAL, "%s: '%s' has no readable entries",
				__func__, packPath);
		return NULL;
	}
	numFiles = i;

	pack = Z_TagMalloc(sizeof(fsPack_t), TAG_FILESYSTEM);
	if (!pack) {
		unzClose(handle);
		Com_Printf("%s: out of memory for pack struct %s\n", __func__, packPath);
		Z_Free(files);
		return NULL;
	}
	Q_strlcpy(pack->name, packPath, sizeof(pack->name));
	pack->pak = NULL;
	pack->pk3 = handle;
	pack->numFiles = numFiles;
	pack->files = files;
	pack->names = names;

	Com_Printf("Added packfile '%s' (%i files).\n", pack->name, numFiles);

	return pack;
}
