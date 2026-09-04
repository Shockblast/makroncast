/*
 * Makroncast - wrappers.c
 *
 * Linker --wrap stubs for standard C memory functions.
 * All malloc/free/calloc/realloc calls are redirected to ramcast.
 *
 * IMPORTANT: Before ramcast is fully initialized (e.g. during KOS _start),
 * the managed heap doesn't exist yet. In that window we fall through to
 * the real malloc to keep KOS internal init from crashing.
 */
#include "header/common.h"

#ifdef PLATFORM_DC
/* ramcast globals - set during Mem_Init, needed for cross-heap detection.
 * ramcast_block_t is forward-declared as an opaque type: we only use it
 * as a pointer for address comparisons, never dereference it. The actual
 * struct definition lives in ramcast's private internal/types.h. */
struct ramcast_block_s;
typedef struct ramcast_block_s ramcast_block_t;

extern uint8_t            *ramcast_pool;
extern size_t              ramcast_pool_total;
extern ramcast_block_t    *ramcast_fast_head;
extern uint8_t            *ramcast_managed_heap_end;

static inline qboolean ptr_in_ramcast(const void *ptr) {
	return ramcast_pool && (const uint8_t *)ptr >= ramcast_pool
		&& (const uint8_t *)ptr < ramcast_pool + ramcast_pool_total;
}

static inline qboolean ptr_in_island(const void *ptr) {
	if (!ramcast_pool || !ramcast_fast_head || !ramcast_managed_heap_end)
		return false;
	if (!ptr_in_ramcast(ptr))
		return false;

	/* ptr is in the ramcast pool but outside the managed heap → island.
	 * ramcast_fast_head is ramcast_block_t*; cast to uint8_t* for the
	 * address comparison (the heap starts at the block descriptor address). */
	return (const uint8_t *)ptr < (const uint8_t *)ramcast_fast_head
		|| (const uint8_t *)ptr >= ramcast_managed_heap_end;
}
#endif

void *__wrap_malloc(size_t size) {
#ifdef PLATFORM_DC
	if (!ramcast_pool) {
		extern void *__real_malloc(size_t);
		return __real_malloc(size);
	}
#endif
	return Mem_AllocTagged(size, TAG_LIBS);
}

void __wrap_free(void *ptr) {
#ifdef PLATFORM_DC
	if (!ptr)
		return;
	if (!ptr_in_ramcast(ptr)) {
		extern void __real_free(void *);
		__real_free(ptr);
		return;
	}
	/* Island allocations use bump allocator - no per-block free. */
	if (ptr_in_island(ptr)) {
		return;
	}
	/* Pointer is inside the ramcast pool address range but is NOT a
	 * managed heap block (e.g. a raw sbrk allocation made by a wrapped
	 * library via memalign/malloc, like GLdc's texture conversion
	 * buffers). Mem_BlockSize() returns 0 for non-managed pointers.
	 * Routing these to Mem_Free() would corrupt/leak the raw sbrk heap,
	 * so hand them back to the real allocator instead. */
	if (MEM_BlockSize(ptr) == 0) {
		extern void __real_free(void *);
		__real_free(ptr);
		return;
	}
#endif
	Mem_Free(ptr);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
#ifdef PLATFORM_DC
	if (!ramcast_pool) {
		extern void *__real_calloc(size_t, size_t);
		return __real_calloc(nmemb, size);
	}
#endif
	return Mem_CallocTagged(nmemb, size, TAG_LIBS);
}

void *__wrap_realloc(void *ptr, size_t size) {
#ifdef PLATFORM_DC
	if (!ptr) {
		/* realloc(NULL, size) = malloc(size) */
		if (!ramcast_pool) {
			extern void *__real_malloc(size_t);
			return __real_malloc(size);
		}
		return Mem_AllocTagged(size, TAG_LIBS);
	}
	if (!ramcast_pool || !ptr_in_ramcast(ptr)) {
		extern void *__real_realloc(void *, size_t);
		return __real_realloc(ptr, size);
	}
#endif
	return Mem_Realloc(ptr, size);
}

void *__wrap_memalign(size_t alignment, size_t size) {
#ifdef PLATFORM_DC
	if (!ramcast_pool) {
		extern void *__real_memalign(size_t, size_t);
		return __real_memalign(alignment, size);
	}
#endif
	/* GLdc allocates its texture conversion buffers and the growing vertex
	 * lists via memalign(32, ...). These were landing in the raw sbrk heap
	 * (which is tiny in the ramcast layout) and exhausted it during map
	 * load. ramcast managed-heap blocks are 32-byte aligned, so satisfy the
	 * common 32-byte requests there. Anything asking for more alignment
	 * falls back to the real allocator. */
	if (alignment <= 32) {
		return Mem_AllocTagged(size, TAG_LIBS);
	}
	extern void *__real_memalign(size_t, size_t);
	return __real_memalign(alignment, size);
}

/*
 * Weak stubs for ramcast debug companion functions.
 * Overridden by libramcast_debug_*.a when linked with --whole-archive.
 */
__attribute__((weak)) void Mem_DebugCheck(void) {}
__attribute__((weak)) void Mem_DebugCanaryReport(void) {}
__attribute__((weak)) void Mem_DebugLeakReport(void) {}
__attribute__((weak)) void Mem_DebugCrashDump(void) {}

__attribute__((weak)) void Cmd_CheckIntegrity(void) {}
