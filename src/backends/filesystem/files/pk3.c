#include "../header/local.h"
#include "../../../common/header/common.h"
#include "../unzip/unzip.h"

fsPack_t *
FS_LoadPK3(const char *packPath)
{
	int i = 0;
	int numFiles;
	int status;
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

	numFiles = global.number_entry;

	if (numFiles <= 0)
	{
		unzClose(handle);
		Com_Error(ERR_FATAL, "%s: '%s' has %i files",
				__func__, packPath, numFiles);
		return NULL;
	}

	files = Z_TagMalloc(numFiles * sizeof(fsPackFile_t), TAG_FILESYSTEM);
	if (!files) {
		unzClose(handle);
		Com_Printf("%s: out of memory for %s (numFiles=%d)\n", __func__, packPath, numFiles);
		return NULL;
	}

	status = unzGoToFirstFile(handle);

	while (status == UNZ_OK)
	{
		char fileName[MAX_QPATH] = {0};

		unzGetCurrentFileInfo(handle, &info, fileName, sizeof(fileName),
				NULL, 0, NULL, 0);
		Q_strlcpy(files[i].name, fileName, sizeof(files[i].name));
		files[i].offset = -1;
		files[i].size = info.uncompressed_size;
		i++;
		status = unzGoToNextFile(handle);
	}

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

	Com_Printf("Added packfile '%s' (%i files).\n", pack->name, numFiles);

	return pack;
}
