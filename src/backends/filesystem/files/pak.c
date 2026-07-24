#include "../header/local.h"
#include "../../../common/header/common.h"

fsPack_t *
FS_LoadPAK(const char *packPath)
{
	int i;
	int numFiles;
	FILE *handle;
	fsPackFile_t *files;
	fsPack_t *pack;
	dpackheader_t header;
	dpackfile_t *info = NULL;

	handle = IO_FOpen(packPath, "rb");

	if (handle == NULL)
	{
		return NULL;
	}

	IO_FRead(&header, 1, sizeof(dpackheader_t), handle);

	if (LittleLong(header.ident) != IDPAKHEADER)
	{
		IO_FClose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is not a pack file", __func__, packPath);
		return NULL;
	}

	header.dirofs = LittleLong(header.dirofs);
	header.dirlen = LittleLong(header.dirlen);

	numFiles = header.dirlen / sizeof(dpackfile_t);

	if ((numFiles == 0) || (header.dirlen < 0) || (header.dirofs < 0))
	{
		IO_FClose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' is too short.",
			__func__, packPath);
		return NULL;
	}

	if (numFiles > MAX_FILES_IN_PACK)
	{
		Com_Printf("%s: '%s' has %i > %i files\n",
			__func__, packPath, numFiles, MAX_FILES_IN_PACK);
	}

	info = malloc(header.dirlen);
	YQ2_COM_CHECK_OOM(info, "malloc()", header.dirlen)

	files = Z_TagMalloc(numFiles * sizeof(fsPackFile_t), TAG_FILESYSTEM);
	if (!files) {
		free(info);
		IO_FClose(handle);
		Com_Printf("%s: out of memory for %s (numFiles=%d)\n", __func__, packPath, numFiles);
		return NULL;
	}

	IO_FSeek(handle, header.dirofs, SEEK_SET);
	IO_FRead(info, 1, header.dirlen, handle);

	for (i = 0; i < numFiles; i++)
	{
		Q_strlcpy(files[i].name, info[i].name,
			Q_min(sizeof(files[i].name), sizeof(files[i].name)));
		files[i].offset = LittleLong(info[i].filepos);
		files[i].size = LittleLong(info[i].filelen);
	}
	free(info);

	pack = Z_TagMalloc(sizeof(fsPack_t), TAG_FILESYSTEM);
	if (!pack) {
		IO_FClose(handle);
		Com_Printf("%s: out of memory for pack struct %s\n", __func__, packPath);
		Z_Free(files);
		return NULL;
	}
	Q_strlcpy(pack->name, packPath, sizeof(pack->name));
	pack->pak = handle;
	pack->pk3 = NULL;
	pack->numFiles = numFiles;
	pack->files = files;

	Com_Printf("Added packfile '%s' (%i files).\n", pack->name, numFiles);

	return pack;
}
