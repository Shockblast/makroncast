/*
 * Quake II Unified Memory & Buffer Wrapper
 * 
 * This file maps Quake II's internal memory management calls
 * to the ramcast library API and provides Sizebuf logic.
 */

#ifndef Q_MEMORY_H
#define Q_MEMORY_H

#include <ramcast/ramcast.h>
#include <stdbool.h>
#include <string.h>
#include <stdint.h>

/*
 * Memory Tags (Quake II Specific)
 * These are shifted to avoid collision with ramcast internal tags (0-1024).
 */
#define TAG_NONE			RC_TAG_NONE
#define TAG_UI				(RC_TAG_USER_BASE + 1)
#define TAG_MODEL			(RC_TAG_USER_BASE + 2)
#define TAG_MAP				(RC_TAG_USER_BASE + 3)
#define TAG_TEXTURE			(RC_TAG_USER_BASE + 4)
#define TAG_FILESYSTEM		(RC_TAG_USER_BASE + 5)
#define TAG_RENDER_STATIC	(RC_TAG_USER_BASE + 6)
#define TAG_FRAMEBUFFER		(RC_TAG_USER_BASE + 7)
#define TAG_RENDER_TEMP		(RC_TAG_USER_BASE + 8)
#define TAG_SURFACE_CACHE	(RC_TAG_USER_BASE + 9)
#define TAG_CINEMATIC		(RC_TAG_USER_BASE + 10)
#define TAG_SOUND			(RC_TAG_USER_BASE + 11)
#define TAG_CMD				(RC_TAG_USER_BASE + 12)
#define TAG_CVAR			(RC_TAG_USER_BASE + 13)
#define TAG_LIBS			(RC_TAG_USER_BASE + 14)
#define TAG_CLIENT			(RC_TAG_USER_BASE + 15)
#define TAG_TEMP			(RC_TAG_USER_BASE + 16)
#define TAG_VAR				(RC_TAG_USER_BASE + 17)
#define TAG_GAME			(RC_TAG_USER_BASE + 18)
#define TAG_LEVEL			(RC_TAG_USER_BASE + 19)
#define TAG_GLOBALS			(RC_TAG_USER_BASE + 20)
#define TAG_SYSTEM			(RC_TAG_USER_BASE + 21)

/*
 * Global Memory Islands (Direct Access)
 */
extern mem_island_t sys_island;				/* System/FS Cache */
extern mem_island_t map_island;			/* Map/BSP (Sequential) */
extern mem_island_t renderer_island;		/* Truly Persistent (Colormaps, Tables) */
extern mem_island_t framebuffer_island;		/* Per-Resolution (FB, Z-Buffer) */
extern mem_island_t renderer_temp_island;	/* Per-Map/Temp Renderer Buffers */
extern mem_island_t surface_cache_island;	/* Dedicated for Surface Cache */
extern mem_island_t texture_island;			/* Per-Map Textures (Skins, Walls) */
extern mem_island_t ui_island;				/* Persistent UI Textures (Pics) */
extern mem_island_t cinematic_island;		/* RoQ Video Buffers */
extern mem_island_t sound_island;			/* Sound/SFX Cache */
extern mem_island_t model_island;			/* Alias/Map Models */
extern mem_island_t client_island;			/* Client-side state */
extern mem_island_t libs_island;			/* External/Linked libraries */
extern mem_island_t cvar_island;			/* Console Variables */
extern mem_island_t cmd_island;				/* Console Commands */
extern mem_island_t var_island;				/* Generic Variables */
extern mem_island_t game_island;			/* Game Module Persist (Edicts, etc) */
extern mem_island_t level_island;			/* Level Transient Data */
extern mem_island_t temp_island;			/* Global Transient/Fallback Island */
extern mem_island_t managed_island;			/* Main Game Heap */
extern mem_island_t stack_island;			/* Dedicated for Thread Stack */
extern mem_island_t globals_island;			/* Persistent Globals (BSS Relocation) */

/*
 * Z_Malloc / Z_TagMalloc Wrappers
 */
#define Z_Malloc(size)					Mem_Alloc(size)
#define Z_Calloc(size)					Mem_Calloc(1, size)
#define Z_TagMalloc(size, tag)			Mem_AllocTagged(size, tag)
#define Z_TagCalloc(size, tag)			Mem_Calloc(1, size)
#define Z_Free(ptr)					 	Mem_Free(ptr)
#define Z_Realloc(ptr, size)			Mem_Realloc(ptr, size)
#define Z_TagRealloc(ptr, size, tag)	Mem_Realloc(ptr, size)
#define Z_FreeTags(tag)					Mem_FreeTag(tag)

/*
 * Hunk Wrappers (Optimized for Dreamcast Sequential Islands)
 */
#define Hunk_Begin(maxsize)				Mem_IslandAlloc(map_island, 8)
#define Hunk_BeginTag(maxsize, tag)		Mem_AllocTagged(maxsize, tag)
#define Hunk_Alloc(size)				Mem_IslandAlloc(map_island, (size + 31) & ~31)
#define Hunk_TagAlloc(size, tag)		Mem_AllocTagged(size, tag)
#define Hunk_Free(buf)					/* Freeing handled by Mem_ClearIsland on map change */
#define Hunk_End()						0

/*
 * Statistics
 */
#define Z_Stats_f()						Mem_Stats()
#define Mem_Check(msg)					Mem_Stats() // Map to stats for now

/*
 * Sizebuf Logic (Game Side)
 */
typedef struct sizebuf_s {
	qboolean	allowoverflow;
	qboolean	overflowed;
	byte	*data;
	int		maxsize;
	int		cursize;
	int		readcount;
	qboolean read_error;
} sizebuf_t;

static inline void SZ_Init(sizebuf_t *buf, byte *data, int length) {
	Mem_Zero(buf, sizeof(*buf));
	buf->data = data;
	buf->maxsize = length;
}

static inline void SZ_Clear(sizebuf_t *buf) {
	buf->cursize = 0;
	buf->overflowed = false;
}

static inline void *SZ_GetSpace(sizebuf_t *buf, int length) {
	void *data;

	if (buf->cursize + length > buf->maxsize) {
		if (!buf->allowoverflow) {
			// In Quake 2, this usually calls Com_Error
			// Since we can't easily include common.h here (circular),
			// we rely on the caller or use a fallback.
			return NULL; 
		}
		SZ_Clear(buf);
		buf->overflowed = true;
	}

	data = buf->data + buf->cursize;
	buf->cursize += length;
	return data;
}

static inline void SZ_Write(sizebuf_t *buf, const void *data, int length) {
	if (buf->cursize + length > buf->maxsize) {
		buf->overflowed = true;
		return;
	}

	Mem_Copy(buf->data + buf->cursize, data, length);
	buf->cursize += length;
}

static inline void SZ_Print(sizebuf_t *buf, const char *data) {
	int len = data ? (int)strlen(data) : 0;
	
	if (buf->cursize > 0 && buf->data[buf->cursize - 1] == 0) {
		buf->cursize--;
	}

	if (buf->cursize + len + 1 > buf->maxsize) {
		buf->overflowed = true;
		return;
	}

	Mem_Copy(buf->data + buf->cursize, data, len + 1);
	buf->cursize += len + 1;
}

#endif /* Q_MEMORY_H */
