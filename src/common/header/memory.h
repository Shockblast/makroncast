/*
 * Makroncast - memory.h
 * 
 * [Native Makroncast Module]
 * 
 * Quake II Unified Memory & Buffer Wrapper for Makroncast.
 * Maps Quake II's internal memory management calls to the bridge_ram
 * backend (ram_pc on PC, ram_dc on Dreamcast) and provides optimized
 * Sizebuf logic for the SH-4.
 */

#ifndef Q_MEMORY_H
#define Q_MEMORY_H

// Prevent Yamagi's zone.h from being included to avoid conflicts.
// We provide all necessary Z_* wrappers below.
#define CO_ZONE_H

#include "shared.h"
#include "../../backends/bridge_ram.h"
#include <stdbool.h>
#include <string.h>
#include <stdint.h>

/*
 * Forwarding macros — route all legacy Mem_* calls through the bridge.
 * Only the backend implementation files (ram/ram_*.c) link directly to ramcast.
 */
#define Mem_Init                    Bridge_RAM_Init
#define Mem_InitManagedHeap         Bridge_RAM_InitManagedHeap
#define Mem_SetStackSafetyMargin    Bridge_RAM_SetStackSafetyMargin
#define Mem_GetTotalRAM             Bridge_RAM_GetTotalRAM
#define Mem_InitIslands             Bridge_RAM_InitIslands

#define Mem_Alloc                   Bridge_RAM_Alloc
#define Mem_Calloc                  Bridge_RAM_Calloc
#define Mem_Realloc                 Bridge_RAM_Realloc
#define Mem_Free                    Bridge_RAM_Free
#define Mem_StrDup                  Bridge_RAM_StrDup

#define Mem_AllocTagged             Bridge_RAM_AllocTagged
#define Mem_FreeTag                 Bridge_RAM_FreeTag
#define Mem_EraseTag                Bridge_RAM_EraseTag
#define Mem_GetUsedByTag            Bridge_RAM_GetUsedByTag

#define Mem_CreateIsland            Bridge_RAM_CreateIsland
#define Mem_CreateSequentialIsland  Bridge_RAM_CreateSequentialIsland
#define Mem_IslandAlloc             Bridge_RAM_IslandAlloc
#define Mem_ClearIsland             Bridge_RAM_ClearIsland
#define Mem_EraseIsland             Bridge_RAM_EraseIsland
#define Mem_DestroyIsland           Bridge_RAM_DestroyIsland
#define Mem_SetFallback             Bridge_RAM_SetFallback

#define Mem_GetIslandUsed           Bridge_RAM_GetIslandUsed
#define Mem_GetIslandCapacity       Bridge_RAM_GetIslandCapacity
#define Mem_GetIslandFree           Bridge_RAM_GetIslandFree
#define Mem_GetTotalUsed            Bridge_RAM_GetTotalUsed

#define Mem_AllocAdaptive           Bridge_RAM_AllocAdaptive
#define Mem_CheckGuards             Bridge_RAM_CheckGuards
#define Mem_CheckAllGuards          Bridge_RAM_CheckAllGuards
#define Mem_AnalyzeFragmentation    Bridge_RAM_AnalyzeFragmentation

#define Mem_Set                     Bridge_RAM_Set
#define Mem_Set8                    Bridge_RAM_Set8
#define Mem_Set16                   Bridge_RAM_Set16
#define Mem_Set32                   Bridge_RAM_Set32
#define Mem_Copy                    Bridge_RAM_Copy
#define Mem_Move                    Bridge_RAM_Move
#define Mem_Zero                    Bridge_RAM_Zero
#define Mem_ZeroSQ                  Bridge_RAM_ZeroSQ
#define Mem_CopySQ                  Bridge_RAM_CopySQ
#define Mem_CopyVRAM                Bridge_RAM_CopyVRAM
#define Mem_Upload8to16             Bridge_RAM_Upload8to16

#define Mem_Stats                   Bridge_RAM_Stats
#define Mem_DumpMap                 Bridge_RAM_DumpMap
#define Mem_DumpTag                 Bridge_RAM_DumpTag
#define mem_format_size             Bridge_RAM_FormatSize
#define Mem_SetPrintFunc            Bridge_RAM_SetPrintFunc

/*
 * Memory Tags (Quake II Specific)
 * These are shifted to avoid collision with ramcast internal tags (0-1024).
 * 
 * Note: TAG_GAME and TAG_LEVEL are defined to match Yamagi Quake II's 
 * legacy values (765/766) to avoid redefinition warnings in game headers.
 * They are intercepted in Z_TagMalloc/Z_FreeTags and mapped to bridge tags.
 */
#define TAG_NONE			RAM_TAG_NONE
#define TAG_UI				(RAM_TAG_USER_BASE + 1)
#define TAG_MODEL			(RAM_TAG_USER_BASE + 2)
#define TAG_MAP				(RAM_TAG_USER_BASE + 3)
#define TAG_TEXTURE			(RAM_TAG_USER_BASE + 4)
#define TAG_FILESYSTEM		(RAM_TAG_USER_BASE + 5)
#define TAG_RENDER_STATIC	(RAM_TAG_USER_BASE + 6)
#define TAG_FRAMEBUFFER		(RAM_TAG_USER_BASE + 7)
#define TAG_RENDER_TEMP		(RAM_TAG_USER_BASE + 8)
#define TAG_SURFACE_CACHE	(RAM_TAG_USER_BASE + 9)
#define TAG_RENDERER		(RAM_TAG_USER_BASE + 22) /* Renderer Global Tables */
#define TAG_CINEMATIC		(RAM_TAG_USER_BASE + 10)
#define TAG_SOUND			(RAM_TAG_USER_BASE + 11)
#define TAG_CMD				(RAM_TAG_USER_BASE + 12)
#define TAG_CVAR			(RAM_TAG_USER_BASE + 13)
#define TAG_LIBS			(RAM_TAG_USER_BASE + 14)
#define TAG_CLIENT			(RAM_TAG_USER_BASE + 15)
#define TAG_TEMP			(RAM_TAG_USER_BASE + 16)
#define TAG_VAR				(RAM_TAG_USER_BASE + 17)

/* Legacy Tag Interception */
#define TAG_GAME			765
#define TAG_LEVEL			766

#define MK_TAG_GAME			(RAM_TAG_USER_BASE + 18)
#define MK_TAG_LEVEL		(RAM_TAG_USER_BASE + 19)

#define TAG_GLOBALS			(RAM_TAG_USER_BASE + 20)
#define TAG_SYSTEM			(RAM_TAG_USER_BASE + 21)

/*
 * Global Memory Islands (Direct Access)
 */
extern mem_island_t sys_island;				/* System/FS Cache */
extern mem_island_t globals_island;			/* Persistent Globals (BSS Relocation) */
extern mem_island_t hunk_island;            /* The Hunk (Map Data) */

/*
 * Z_Malloc / Z_TagMalloc Wrappers
 * Direct mapping to bridge backend managed heap.
 */
static inline void Z_Init(void) { }
static inline void Z_Free(void *ptr) { Bridge_RAM_Free(ptr); }
static inline void Z_FreeTags(unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	Bridge_RAM_FreeTag((int)tag); 
}
static inline void *Z_Malloc(size_t size) { return Bridge_RAM_Calloc(1, size); }
static inline void *Z_TagMalloc(size_t size, unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	return Bridge_RAM_AllocTagged(size, (int)tag); 
}
static inline void *Z_Realloc(void *ptr, size_t size) { return Bridge_RAM_Realloc(ptr, size); }
static inline void *Z_TagRealloc(void *ptr, size_t size, unsigned short tag) { return Bridge_RAM_Realloc(ptr, size); }
static inline size_t Z_BlockSize(void *ptr) { (void)ptr; return 0; }
static inline void Z_Stats_f(void) { Bridge_RAM_Stats(); }

/* Legacy / Compat macros */
#define Z_Calloc(size)					Bridge_RAM_Calloc(1, size)
#define Z_TagCalloc(size, tag)			Bridge_RAM_Calloc(1, size)

/*
 * Standard C memory functions are redirected to ramcast via
 * linker --wrap (see WRAP_LDFLAGS in objs.mk). This ensures
 * malloc/free/calloc/realloc from ALL code (minizip, unzip, Quake, KOS)
 * goes through ramcast for unified memory management.
 */

/*
 * Hunk Wrappers (Optimized for Dreamcast Sequential Islands)
 */
void *Hunk_Begin_f(size_t maxsize);
void *Hunk_Alloc_f(size_t size);
size_t Hunk_End_f(void);
 
 #define Hunk_Begin(maxsize)				Hunk_Begin_f(maxsize)
 #define Hunk_BeginTag(maxsize, tag)		Hunk_Begin_f(maxsize) 
 
 /* We align the size to 32 bytes to ensure the NEXT allocation in the island is also aligned */
 #define HUNK_ALIGN_SIZE(x)				ALIGN_UP(x, 32)
 
 #define Hunk_Alloc(size)				Hunk_Alloc_f(size)
 #define Hunk_TagAlloc(size, tag)		Hunk_Alloc_f(size)
#define Hunk_Free(ptr)					((void)(ptr))
#define Hunk_End()						Hunk_End_f()

/*
 * Statistics
 */
#define Mem_Check   Bridge_RAM_Check
void Mem_Analyze_f(void);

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
} sizebuf_t;

static inline void SZ_Init(sizebuf_t *buf, byte *data, int length) {
	Bridge_RAM_Zero(buf, sizeof(*buf));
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

	Bridge_RAM_Copy(buf->data + buf->cursize, data, length);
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

	Bridge_RAM_Copy(buf->data + buf->cursize, data, len + 1);
	buf->cursize += len + 1;
}

#endif /* Q_MEMORY_H */
