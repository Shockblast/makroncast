#ifndef DC_MEMORY_H
#define DC_MEMORY_H

#include <stddef.h>

struct sizebuf_s; /* Forward declaration */

/*
 * Memory limits in MB. 
 * Dreamcast has 16MB Total RAM, 32MB on Dreamcast Modded.
 * We need to leave space for KOS, the heap, and other system needs.
 * Notes for 16MB:
 * - 7MB is used for KOS/Quake 2.
 * - 5MB for heap
 * - 4MB for hunk.
 * - Biggest map in Quake 2 campaign in size is 'space' with 3.7MB so 4MB is enough.
 * Notes for 32MB:
 * - 7MB is used for KOS/Quake 2.
 * - 15MB for heap
 * - 10MB for hunk.
 * - You can load bigger maps with 32MB but it's not recommended, so be careful.
 * Notes for HUNK_MAX_ALLOC_MB:
 * Limit for a single large block allocation (Hunk) to avoid accidental exhaustion
 */
 // hunk is not used anymore, it's just a wrapper for fast memory
#ifdef DC_RAM_32MB
    #define MEM_TOTAL_SIZE_MB  32
    #define MEM_FAST_REGION_MB  26
    #define MEM_HUNK_REGION_MB  0
    #define HUNK_MAX_ALLOC_MB  4
#else
    #define MEM_TOTAL_SIZE_MB  16
    #define MEM_FAST_REGION_MB  10
    #define MEM_HUNK_REGION_MB  0
    #define HUNK_MAX_ALLOC_MB  4
#endif

typedef enum {
    MEM_TYPE_FAST,  /* Small, frequent allocations (replacement for Z_Malloc) */
    MEM_TYPE_HUNK   /* Large, persistent blocks (replacement for Hunk_Alloc) */
} mem_type_t;

/*
 * Memory Tracking Switch
 * Define ENABLE_MEMORY_TRACKING in Makefile/config to enable the custom manager.
 * Otherwise, it maps directly to libc (malloc/calloc/free) for performance release.
 */
#ifdef ENABLE_MEMORY_TRACKING

    /*
     * Initializes the memory manager.
     * Must be called once at startup.
     */
    void Mem_Init(void);

    /*
     * Allocates memory of the specified type.
     * Returns 32-byte aligned, zeroed memory.
     */
    void *Mem_Alloc(mem_type_t type, size_t size);

    /*
     * Frees memory allocated with MEM_TYPE_FAST.
     * Memory allocated with MEM_TYPE_HUNK is managed linearly and 
     * usually freed in bulk (though specific implementations may vary).
     */
    void Mem_Free(void *ptr);

    /*
     * Prints memory usage statistics to the console.
     */
    void Mem_Stats(void);


    /*
     * Extended Memory Functions
     */
    void *Mem_AllocTagged(mem_type_t type, size_t size, int tag);
    void Mem_FreeTag(mem_type_t type, int tag);
    size_t Mem_GetUsedByTag(int tag);
    
    // Core Wrappers
    void *Z_TagMalloc(int size, int tag);
    void *Z_TagCalloc(int size, int tag);
    void *Z_TagRealloc(void *ptr, int size, int tag);
    void *Z_Malloc(int size); // Defaults to TAG_GAME
    void *Z_Calloc(int size);
    void *Z_Realloc(void *ptr, int size);
    void Z_Free(void *ptr);
    void Z_FreeTags(int tag);
    void *Hunk_TagAlloc(int size, int tag);

    /*
     * Memory usage statistics.
     */
    size_t Mem_GetFastUsed(void);
    size_t Mem_GetHunkUsed(void);
    size_t Mem_GetTotalUsed(void);
    size_t Mem_GetFastMax(void);
    size_t Mem_GetHunkMax(void);
    size_t Mem_GetTotalMax(void);

#else 

    /* === DIRECT LIBC MODE (Release/Performance) === */
    
    #include <stdlib.h>
    #include <string.h>

    #define Mem_Init()              ((void)0)
    
    // Z_Malloc in Q2 always zeroes memory, so we map to calloc
    #define Z_TagMalloc(sz, tag)    calloc(1, (sz)) 
    #define Z_TagCalloc(sz, tag)    calloc(1, (sz))
    #define Z_Malloc(sz)            calloc(1, (sz))
    #define Z_Calloc(sz)            calloc(1, (sz))
    
    #define Z_Free(ptr)             free(ptr)
    
    #define Z_Realloc(ptr, sz)      realloc(ptr, sz)
    #define Z_TagRealloc(ptr, sz, t) realloc(ptr, sz)
    
    // Stubs for tracking functions
    #define Mem_Stats()             ((void)0)
    #define Mem_GetUsedByTag(t)     (0)
    #define Z_FreeTags(t)           ((void)0) // Warning: This functionality is lost in direct mode!
    
    
    // Basic wrappers to keep API consistent
    static inline void *Mem_Alloc(mem_type_t type, size_t size) { return calloc(1, size); }
    static inline void Mem_Free(void *ptr) { free(ptr); }
    static inline void *Mem_AllocTagged(mem_type_t type, size_t size, int tag) { return calloc(1, size); }
    static inline void *Hunk_TagAlloc(int size, int tag) { return calloc(1, size); }

    static inline size_t Mem_GetFastUsed(void) { return 0; }
    static inline size_t Mem_GetHunkUsed(void) { return 0; }
    static inline size_t Mem_GetTotalUsed(void) { return 0; }
    static inline size_t Mem_GetFastMax(void) { return MEM_FAST_REGION_MB * 1024 * 1024; }
    static inline size_t Mem_GetHunkMax(void) { return MEM_HUNK_REGION_MB * 1024 * 1024; }
    static inline size_t Mem_GetTotalMax(void) { return MEM_TOTAL_SIZE_MB * 1024 * 1024; }

#endif


void SZ_Init(struct sizebuf_s *buf, unsigned char *data, int length);
void SZ_Clear(struct sizebuf_s *buf);
void *SZ_GetSpace(struct sizebuf_s *buf, int length);
void SZ_Write(struct sizebuf_s *buf, const void *data, int length);
void SZ_Print(struct sizebuf_s *buf, const char *data);

#endif /* DC_MEMORY_H */
