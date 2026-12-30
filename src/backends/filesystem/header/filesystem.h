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
 * Makroncast - filesystem.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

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

#ifdef PLATFORM_DC
/* Dreamcast SD mount/adoption (fs_dc.c, always linked: Sys_GetWorkDir uses
 * it to locate /sd game data in release too). Not diagnostic storage. */
int FS_DC_MountSD(void);
void FS_DC_ProbeFATCache(void);
void FS_DC_GetSDInfo(unsigned *cluster_kb, int *old_entries, int *new_entries);
qboolean FS_DC_IsEmulator(void);
int FS_DC_GetSDMountInterface(void);
qboolean FS_DC_IsSDOnSCIF(void);
#endif

/* Debug-only diagnostic SD storage (fs_sd.c; compiled only in MODE=debug).
 * FS_SD_Ensure adopts an already-mounted SD / workdir under /sd or calls
 * FS_DC_MountSD. */
int FS_SD_Ensure(void);
/* Probe a path for diagnostic reports (stat-like: 0 if it exists). */
int FS_SD_ProbePath(const char *path, int *err);

/* Writing: /sd/quake2/<name>NN.txt slot (00..99) or a fixed path. */
int FS_SD_OpenSlot(const char *name, fs_sd_file_t *f);
int FS_SD_OpenFixed(const char *path, fs_sd_file_t *f);
int FS_SD_Write(fs_sd_file_t *f, const char *data, size_t len);
int FS_SD_Close(fs_sd_file_t *f);

int FS_SD_SaveSlotText(const char *name, const char *text, size_t len,
		fs_sd_result_t *res);
int FS_SD_SaveFixedText(const char *path, const char *text, size_t len,
		fs_sd_result_t *res);

/* VMU save storage (fs_vmu.c; PC sidecar in <gamedir>/save/<slot>/).
 * Saves only: independent from diagnostics. API lives here (no separate
 * fs_vmu.h header). */
#define FS_VMU_NAME_MAX 12
#define FS_VMU_PATH_MAX 256
#define FS_VMU_AUTO_SLOT "AUTO"
#define FS_VMU_SYS_SLOT "SYS"
#define FS_VMU_SYS_FILE "MKQ2_SYS"

enum {
	FS_VMU_OK = 0,
	FS_VMU_ERR_NO_CARD,
	FS_VMU_ERR_NO_SPACE,
	FS_VMU_ERR_WRITE,
	FS_VMU_ERR_READ,
	FS_VMU_ERR_BAD_SAVE,
	FS_VMU_ERR_OPEN,
	FS_VMU_ERR_NO_MEM,
	FS_VMU_ERR_BAD_SLOT,
	FS_VMU_ERR_RESERVED,
	FS_VMU_ERR_LIST,
	FS_VMU_ERR_INVALID,
	FS_VMU_ERR_NOT_FOUND
};

typedef struct {
	int status;
	int err;
	size_t blocks;             /* blocks required (write) / occupied (list) */
	char path[FS_VMU_PATH_MAX]; /* PC path or DC card filename */
} fs_vmu_result_t;

typedef struct {
	int status;                /* FS_VMU_OK or per-entry read/format error */
	const char *name;          /* DC card filename or PC slot */
	const uint8_t *data;       /* decoded payload; valid during callback only */
	size_t len;
	int blocks;
	int year;                  /* save card/file date/time (0 = unknown) */
	int month;
	int day;
	int hour;
	int min;
} fs_vmu_entry_t;

typedef void (*fs_vmu_list_cb_t)(void *user, const fs_vmu_entry_t *entry);

typedef struct {
	int status;                /* FS_VMU_OK or listing-level error */
	int files;                 /* directory entries (DC) / saves listed (PC) */
	int free_blocks;           /* DC free blocks; -1 on PC */
} fs_vmu_list_info_t;

/* Compact VMU directory snapshot for the menu (scan is asynchronous on DC:
   the worker thread fills a snapshot while the game keeps running). */
#define FS_VMU_SCAN_MAX 32

typedef struct {
	char name[16];
	int status;
	int blocks;
	int year;
	int month;
	int day;
	int hour;
	int min;
	int map_id;                /* MKVL current map id, -1 if not a save */
	int skill;
	int nmaps;
} fs_vmu_scan_entry_t;

typedef struct {
	int status;
	int files;
	int free_blocks;
	int count;
	int truncated;
	unsigned seq;
	fs_vmu_scan_entry_t entries[FS_VMU_SCAN_MAX];
} fs_vmu_scan_result_t;

typedef struct {
	fs_vmu_result_t res;
	int tag;
	char slot[16];
} fs_vmu_write_done_t;

const char *FS_VMU_StatusName(int status);
int FS_VMU_SlotSafe(const char *slot);
int FS_VMU_SlotReserved(const char *slot);
int FS_VMU_WriteFile(const char *slot, const char *label,
		const uint8_t *data, size_t len, fs_vmu_result_t *res);
int FS_VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen);
void FS_VMU_Free(void *data);
int FS_VMU_List(fs_vmu_list_cb_t cb, void *user, fs_vmu_list_info_t *info);

#ifdef PLATFORM_DC
/* VMU LCD screen: cooked bitmaps (.lcd = 8-byte "VLCD" header with u16 LE
 * width/height + 1bpp rows, row-major MSB-left top-left). ShowFile loads a
 * static 48x32 icon on demand, draws it on every attached VMU LCD and frees
 * it immediately; Clear blanks the screen. Update runs the gameplay/demo
 * cursor-frame atlas when gameplay_session/gameplay_show are true, otherwise
 * the default idle scrolling wordmark animation. GameplayStop frees the
 * gameplay atlas; the default scroll strip is loaded lazily once on demand. */
#define FS_VMU_LCD_W 48
#define FS_VMU_LCD_H 32
#define FS_VMU_LCD_BYTES 192
int FS_VMU_LCDShowFile(const char *path);
void FS_VMU_LCDClear(void);
void FS_VMU_LCDUpdate(qboolean gameplay_session, qboolean gameplay_show,
		int now_ms);
void FS_VMU_LCDGameplayStop(void);
#endif

/* Async/menu helpers (PC implementations are immediate/synchronous). */
void FS_VMU_ScanSync(fs_vmu_scan_result_t *out);
int FS_VMU_ScanAsync(void);
int FS_VMU_ScanPoll(fs_vmu_scan_result_t *out);
int FS_VMU_WriteFileAsync(const char *slot, const char *label,
		const uint8_t *data, size_t len, int tag);
int FS_VMU_DeleteFileAsync(const char *slot, int tag);
int FS_VMU_WritePoll(fs_vmu_write_done_t *done);
void FS_VMU_WaitWrites(void);

#endif /* FILESYSTEM_H */