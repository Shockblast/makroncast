#ifndef FILESYSTEM_H
#define FILESYSTEM_H

#define SFF_INPACK 0x20

typedef int fileHandle_t;

typedef enum
{
	FS_READ,
	FS_WRITE,
	FS_APPEND
} fsMode_t;

typedef enum
{
	FS_SEEK_CUR,
	FS_SEEK_SET,
	FS_SEEK_END
} fsOrigin_t;

typedef enum
{
	FS_SEARCH_PATH_EXTENSION,
	FS_SEARCH_BY_FILTER,
	FS_SEARCH_FULL_PATH
} fsSearchType_t;

void FS_DPrintf(const char *format, ...);
int FS_FOpenFile(const char *name, fileHandle_t *f, qboolean gamedir_only);
void FS_FCloseFile(fileHandle_t f);
int FS_Read(void *buffer, int size, fileHandle_t f);
int FS_FRead(void *buffer, int size, int count, fileHandle_t f);
int FS_FSeek(fileHandle_t f, long offset, fsOrigin_t origin);

const char* FS_GetFilenameForHandle(fileHandle_t f);

char **FS_ListFiles(const char *findname, int *numfiles,
		unsigned musthave, unsigned canthave);
char **FS_ListFiles2(const char *findname, int *numfiles,
		unsigned musthave, unsigned canthave);
void FS_FreeList(char **list, int nfiles);

void FS_InitFilesystem(void);
void FS_ShutdownFilesystem(void);
void FS_BuildGameSpecificSearchPath(const char *dir);
const char *FS_Gamedir(void);
const char *FS_NextPath(const char *prevpath);
int FS_LoadFile(const char *path, void **buffer);
int FS_LoadFile2(const char *path, void **buffer, int pad);
int FS_LoadFileHunk(const char *path, void **buffer);
#define FS_FileExists(path) (FS_LoadFile2(path, NULL, 0) >= 0)
qboolean FS_FileInGamedir(const char *file);
qboolean FS_AddPAKFromGamedir(const char *pak);
const char* FS_GetNextRawPath(const char* lastRawPath);
char **FS_ListMods(int *nummods);

void FS_FreeFile(void *buffer);
void FS_CreatePath(const char *path);

/* Low-level I/O (implemented in fs_pc.c / fs_dc.c) */
FILE*  IO_FOpen(const char *path, const char *mode);
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream);
int    IO_FSeek(FILE *stream, long offset, int whence);
long   IO_FTell(FILE *stream);
int    IO_FClose(FILE *stream);

/* VMU slots (implemented in fs_pc.c / fs_dc.c, see hal_fs.h).
   Status codes (io_vmustatus_t) live in hal_fs.h. */
int IO_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen);
int IO_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen);
int IO_VMUWipeAutos(int port, int unit, const char *gamedir,
	char *err, size_t errlen);
int IO_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen);
int IO_VMUCardStatus(int port, int unit, int *freeblocks);
int IO_VMUList(int port, int unit, const char *gamedir,
	char names[][16], int cap);
/* 1 once per maple topology change (clears flag); 0 otherwise. */
int IO_VMUTopologyChanged(void);

/* Engine-visible VMU slots (fs_vmu.c, shared; forwards to IO_VMU*) */
int FS_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen);
int FS_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen);
int FS_VMUWipeAutos(int port, int unit, const char *gamedir,
	char *err, size_t errlen);
int FS_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen);
int FS_VMUList(int port, int unit, const char *gamedir,
	char names[][16], int cap);
int FS_VMUTopologyChanged(void);
int FS_VMUCardStatus(int port, int unit, int *freeblocks);

#endif /* FILESYSTEM_H */