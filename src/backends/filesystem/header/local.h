#ifndef FILESYSTEM_LOCAL_H
#define FILESYSTEM_LOCAL_H

#include "../../../common/header/common.h"
#include "../unzip/unzip.h"

#ifdef PLATFORM_DC
#define MAX_HANDLES 128	/* DC: pak search paths + a few open files; 512 is the PC download-era margin (was 38 KiB of BSS) */
#else
#define MAX_HANDLES 512
#endif
#define MAX_MODS 32
#define MAX_PAKS 100

#define IDPAKHEADER (('K' << 24) + ('C' << 16) + ('A' << 8) + 'P')
#define MAX_FILES_IN_PACK 4096

typedef struct
{
	char name[MAX_QPATH];
	fsMode_t mode;
	FILE *file;
	unzFile *zip;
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
	unzFile *pk3;
	qboolean isProtectedPak;
	fsPackFile_t *files;
} fsPack_t;

typedef struct fsSearchPath_s
{
	char path[MAX_OSPATH];
	fsPack_t *pack;
	struct fsSearchPath_s *next;
} fsSearchPath_t;

typedef enum
{
	PAK,
	PK3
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
fsPack_t *FS_LoadPK3(const char *pakname);

#endif /* FILESYSTEM_LOCAL_H */