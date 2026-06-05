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
/* ramcast globals — set during Mem_Init, needed for cross-heap detection */
extern uint8_t *mem_pool;
extern size_t mem_pool_total;
extern void *fast_head;
extern uint8_t *managed_heap_end;

static inline qboolean ptr_in_ramcast(const void *ptr) {
	return mem_pool && (const uint8_t *)ptr >= mem_pool
		&& (const uint8_t *)ptr < mem_pool + mem_pool_total;
}

static inline qboolean ptr_in_island(const void *ptr) {
	if (!mem_pool || !fast_head || !managed_heap_end)
		return false;
	if (!ptr_in_ramcast(ptr))
		return false;

	/* ptr is in the ramcast pool but outside the managed heap → island */
	return (const uint8_t *)ptr < (const uint8_t *)fast_head
		|| (const uint8_t *)ptr >= managed_heap_end;
}
#endif

void *__wrap_malloc(size_t size) {
#ifdef PLATFORM_DC
	if (!mem_pool) {
		extern void *__real_malloc(size_t);
		return __real_malloc(size);
	}
#endif
	return Mem_Alloc(size);
}

void __wrap_free(void *ptr) {
#ifdef PLATFORM_DC
	if (!ptr_in_ramcast(ptr)) {
		extern void __real_free(void *);
		__real_free(ptr);
		return;
	}
	/* Island allocations use bump allocator — no per-block free. */
	if (ptr_in_island(ptr)) {
		return;
	}
#endif
	Mem_Free(ptr);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
#ifdef PLATFORM_DC
	if (!mem_pool) {
		extern void *__real_calloc(size_t, size_t);
		return __real_calloc(nmemb, size);
	}
#endif
	return Mem_Calloc(nmemb, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
#ifdef PLATFORM_DC
	if (!ptr) {
		/* realloc(NULL, size) = malloc(size) */
		if (!mem_pool) {
			extern void *__real_malloc(size_t);
			return __real_malloc(size);
		}
		return Mem_Alloc(size);
	}
	if (!mem_pool || !ptr_in_ramcast(ptr)) {
		extern void *__real_realloc(void *, size_t);
		return __real_realloc(ptr, size);
	}
#endif
	return Mem_Realloc(ptr, size);
}
