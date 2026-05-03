/*
 * Makroncast - memory.h
 * 
 * [Native Makroncast Module]
 * 
 * Quake II Unified Memory & Buffer Wrapper for Makroncast.
 * Maps Quake II's internal memory management calls to the ramcast 
 * library API and provides optimized Sizebuf logic for the SH-4.
 */

#ifndef Q_MEMORY_H
#define Q_MEMORY_H

// Prevent Yamagi's zone.h from being included to avoid conflicts.
// We provide all necessary Z_* wrappers below.
#define CO_ZONE_H

#include "shared.h"
#include <ramcast.h>
#include <stdbool.h>
#include <string.h>
#include <stdint.h>

/*
 * Memory Tags (Quake II Specific)
 * These are shifted to avoid collision with ramcast internal tags (0-1024).
 * 
 * Note: TAG_GAME and TAG_LEVEL are defined to match Yamagi Quake II's 
 * legacy values (765/766) to avoid redefinition warnings in game headers.
 * They are intercepted in Z_TagMalloc/Z_FreeTags and mapped to ramcast tags.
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
#define TAG_RENDERER		(RC_TAG_USER_BASE + 22) /* Renderer Global Tables */
#define TAG_CINEMATIC		(RC_TAG_USER_BASE + 10)
#define TAG_SOUND			(RC_TAG_USER_BASE + 11)
#define TAG_CMD				(RC_TAG_USER_BASE + 12)
#define TAG_CVAR			(RC_TAG_USER_BASE + 13)
#define TAG_LIBS			(RC_TAG_USER_BASE + 14)
#define TAG_CLIENT			(RC_TAG_USER_BASE + 15)
#define TAG_TEMP			(RC_TAG_USER_BASE + 16)
#define TAG_VAR				(RC_TAG_USER_BASE + 17)

/* Legacy Tag Interception */
#define TAG_GAME			765
#define TAG_LEVEL			766

#define MK_TAG_GAME			(RC_TAG_USER_BASE + 18)
#define MK_TAG_LEVEL		(RC_TAG_USER_BASE + 19)

#define TAG_GLOBALS			(RC_TAG_USER_BASE + 20)
#define TAG_SYSTEM			(RC_TAG_USER_BASE + 21)

/*
 * Global Memory Islands (Direct Access)
 */
extern mem_island_t sys_island;				/* System/FS Cache */
extern mem_island_t stack_island;			/* Dedicated for Thread Stack */
extern mem_island_t globals_island;			/* Persistent Globals (BSS Relocation) */
extern mem_island_t hunk_island;            /* The Hunk (Map Data) */

/*
 * Z_Malloc / Z_TagMalloc Wrappers
 * Direct mapping to ramcast managed heap.
 * We use static inline functions to match Yamagi signatures (unsigned short tags).
 */
static inline void Z_Init(void) { }
static inline void Z_Free(void *ptr) { Mem_Free(ptr); }
static inline void Z_FreeTags(unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	Mem_FreeTag((int)tag); 
}
static inline void *Z_Malloc(size_t size) { return Mem_Calloc(1, size); }
static inline void *Z_TagMalloc(size_t size, unsigned short tag) { 
	if (tag == 765) tag = MK_TAG_GAME;
	else if (tag == 766) tag = MK_TAG_LEVEL;
	return Mem_AllocTagged(size, (int)tag); 
}
static inline void *Z_Realloc(void *ptr, size_t size) { return Mem_Realloc(ptr, size); }
static inline void *Z_TagRealloc(void *ptr, size_t size, unsigned short tag) { return Mem_Realloc(ptr, size); }
static inline size_t Z_BlockSize(void *ptr) { (void)ptr; return 0; }
static inline void Z_Stats_f(void) { Mem_Stats(); }

/* Legacy / Compat macros */
#define Z_Calloc(size)					Mem_Calloc(1, size)
#define Z_TagCalloc(size, tag)			Mem_Calloc(1, size)

/*
 * Standard C Memory Wrappers (Redirect to ramcast for centralized control)
 */
#undef malloc
#undef calloc
#undef free
#undef realloc
#undef memset
#undef memcpy
#undef memmove

#define malloc(s)       Mem_Alloc(s)
#define calloc(n,s)     Mem_Calloc(n,s)
#define free(p)         Mem_Free(p)
#define realloc(p,s)    Mem_Realloc(p,s)
#define memset(d,v,c)   Mem_Set(d,v,c)
#define memcpy(d,s,c)   Mem_Copy(d,s,c)
#define memmove(d,s,c)  Mem_Move(d,s,c)
#define strdup(s)       Mem_StrDup(s)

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
void Mem_Check(const char *msg);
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
