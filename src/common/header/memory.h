#ifndef DC_MEMORY_H
#define DC_MEMORY_H

#include <stddef.h>

struct sizebuf_s; /* Forward declaration */

/*
 * Memory limits in MB. 
 */
#ifdef DC_RAM_32MB
	#define MEM_TOTAL_SIZE_MB	32
	#define MEM_FAST_REGION_MB	26
	#define MEM_HUNK_REGION_MB	0
	#define HUNK_MAX_ALLOC_MB	4
#else
	#define MEM_TOTAL_SIZE_MB	16
	#define MEM_FAST_REGION_MB	10
	#define MEM_HUNK_REGION_MB	0
	#define HUNK_MAX_ALLOC_MB	4
#endif

typedef enum {
	MEM_TYPE_FAST,  /* Small, frequent allocations (replacement for Z_Malloc) */
	MEM_TYPE_HUNK   /* Large, persistent blocks (replacement for Hunk_Alloc) */
} mem_type_t;

/*
 * Memory Tags
 */
#define TAG_NONE			0
#define TAG_UI				1
#define TAG_MODEL			2
#define TAG_MAP				3
#define TAG_TEXTURE			4
#define TAG_FILESYSTEM		5
#define TAG_RENDERER		6
#define TAG_SOUND			7
#define TAG_CMD				8
#define TAG_CVAR			9
#define TAG_LIBS			10
#define TAG_CLIENT			11
#define TAG_TEMP			12

/*
 Memory tags from game module (local.h)
 Dont touch!
*/
#define TAG_GAME			765 /* persists until DLL unload */
#define TAG_LEVEL			766 /* persists until level change */

/*
 * UNIFIED MEMORY API
 * Centralized memory management for Makroncast.
 */

/* Initialize the memory manager. Must be called at startup. */
void Mem_Init(void);

/* Generic Allocation (Tag 0) - Replaces malloc */
YQ2_ATTR_MALLOC void *Mem_Alloc(size_t size);

/* Tagged Allocation - Replaces Z_TagMalloc */
YQ2_ATTR_MALLOC void *Mem_AllocTagged(size_t size, int tag);

/* Free Memory - Replaces free/Z_Free */
void Mem_Free(void *ptr);

/* Calloc - Replaces calloc */
YQ2_ATTR_MALLOC void *Mem_Calloc(size_t n, size_t size);

/* Realloc - Replaces realloc */
YQ2_ATTR_MALLOC void *Mem_Realloc(void *ptr, size_t size);

/* String Duplication - Replaces strdup */
YQ2_ATTR_MALLOC char *Mem_StrDup(const char *str);

/* String Duplication with Tag */
YQ2_ATTR_MALLOC char *Mem_StrDupTagged(const char *str, int tag);

/* Optimized Memory Operations (LibFastMem Wrappers) */
void Mem_Set(void *dest, int val, size_t count);
void Mem_Copy(void *dest, const void *src, size_t count);
void Mem_Move(void *dest, const void *src, size_t count);

/* Inline wrapper for zeroing memory */
static inline void Mem_Zero(void *dest, size_t size) {
	Mem_Set(dest, 0, size);
}

/* Statistics */
void Mem_Stats(void);
size_t Mem_GetTotalUsed(void);
size_t Mem_GetUsedByTag(int tag);
void Mem_FreeTag(int tag);

/* Legacy/Compatibility Wrappers (Deprecated but kept for transition) */
#define Z_Malloc(size)              Mem_Alloc(size)
#define Z_Calloc(size)              Mem_Calloc(1, size)
#define Z_TagMalloc(size, tag)      Mem_AllocTagged(size, tag)
#define Z_TagCalloc(size, tag)      Mem_Calloc(1, size) /* Tags lost in calloc for now unless we wrap */
#define Z_Free(ptr)                 Mem_Free(ptr)
#define Z_Realloc(ptr, size)        Mem_Realloc(ptr, size)
#define Z_TagRealloc(ptr, size, tag) Mem_Realloc(ptr, size)
#define Z_FreeTags(tag)             Mem_FreeTag(tag)

void Z_Stats_f(void);

/* Hunk Wrappers (Redirect to FastMem) */
YQ2_ATTR_MALLOC void *Hunk_Alloc(int size);
YQ2_ATTR_MALLOC void *Hunk_TagAlloc(int size, int tag);
void Hunk_Free(void *buf);
int Hunk_End(void);
YQ2_ATTR_MALLOC void *Hunk_Begin(int maxsize);

/* Sizebuf */
void SZ_Init(struct sizebuf_s *buf, unsigned char *data, int length);
void SZ_Clear(struct sizebuf_s *buf);
void *SZ_GetSpace(struct sizebuf_s *buf, int length);
void SZ_Write(struct sizebuf_s *buf, const void *data, int length);
void SZ_Print(struct sizebuf_s *buf, const char *data);

#endif /* DC_MEMORY_H */

