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
size_t IO_FWrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
int    IO_FSeek(FILE *stream, long offset, int whence);
long   IO_FTell(FILE *stream);
int    IO_FClose(FILE *stream);

/* SD diagnostic storage (fs_sd.c; PC stub returns unavailable). */
#define FS_SD_DIAG_DIR "/sd/quake2"

enum {
	FS_SD_OK = 0,
	FS_SD_ERR_UNAVAILABLE,
	FS_SD_ERR_NO_SLOT,
	FS_SD_ERR_OPEN,
	FS_SD_ERR_WRITE,
	FS_SD_ERR_CLOSE,
	FS_SD_ERR_SYNC,
	FS_SD_ERR_INVALID
};

typedef struct {
	FILE *fp;
	char path[80];
	int status;
	int err;
	size_t written;
} fs_sd_file_t;

typedef struct {
	int ok;
	int status;
	int err;
	char path[80];
	size_t written;
} fs_sd_result_t;

const char *FS_SD_StatusName(int status);
const char *FS_SD_ErrName(int err);

/* SD mount/adoption. FS_SD_Init: try to mount the SD card (SCI/SCIF).
 * FS_SD_Ensure: adopt an already-mounted SD / workdir under /sd or call
 * Init. Both return 1 if /sd is available, 0 otherwise. */
int FS_SD_Init(void);
int FS_SD_Ensure(void);

/* Trim libkosfat's FAT cluster cache (DC). No-op on PC. */
void FS_SD_TrimFATCache(void);

/* `sdinfo` data: cluster size in KiB and FAT cache size before/after. */
void FS_SD_GetInfo(unsigned *cluster_kb, int *old_entries, int *new_entries);

/* Writing: /sd/quake2/<name>NN.txt slot (00..99) or a fixed path. */
int FS_SD_OpenSlot(const char *name, fs_sd_file_t *f);
int FS_SD_OpenFixed(const char *path, fs_sd_file_t *f);
int FS_SD_Write(fs_sd_file_t *f, const char *data, size_t len);
int FS_SD_Close(fs_sd_file_t *f);

int FS_SD_SaveSlotText(const char *name, const char *text, size_t len,
		fs_sd_result_t *res);
int FS_SD_SaveFixedText(const char *path, const char *text, size_t len,
		fs_sd_result_t *res);

#endif /* FILESYSTEM_H */