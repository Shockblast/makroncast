/*
 * Makroncast - wrappers.c
 *
 * Linker --wrap stubs for standard C memory functions.
 * Third-party malloc/free/calloc/realloc/memalign calls are redirected
 * to ramcast (TAG_LIBS) for unified accounting.
 *
 * Routing uses the MEM_Owns/MEM_IsIslandPtr/MEM_IsReady bridge
 * (ramcast Mem_Owns/Mem_IsManaged/Mem_IsReady): no ramcast internals
 * are peeked at here. Before ramcast init (e.g. KOS _start) we fall
 * through to the real allocator. Any pointer outside the ramcast pool
 * always goes to the real allocator; island (bump) pointers are no-ops
 * on free; everything else owned goes to Mem_Free (which validates
 * internally). Owned pointers NEVER reach the real free: handing a
 * ramcast address to KOS dlmalloc would corrupt its heap.
 */
#include "header/common.h"

/* Cinema arena: while a blocking ROQ plays, large third-party mallocs
 * (libdreamroq decode frames: 2 x stride*texh*2, 512 KB at 320x240) are
 * served from the hunk bump allocator instead of the managed heap. The
 * DC heap is 2.5 MB and after map traffic rarely holds a contiguous
 * 256 KB run, so every movie after the first died with ROQ_NO_MEMORY.
 * The hunk is nearly empty during cinematic servers and every server
 * spawn clears it, so the abandoned blocks are reclaimed there. Island
 * pointers are already no-ops in __wrap_free, so the lib's
 * end-of-playback free() is safe. Hunk_Alloc aligns to 32 bytes, which
 * covers the lib's uint32_t frame accesses. */
static int cinema_arena = 0;

/* Decode frames are large for any sane movie (256 KB each at 320x240);
 * incidental mallocs during playback are bytes/few KB. A mid-movie menu
 * asset landing here is harmless: same pressure as the cinema ring. */
#define CINEMA_ARENA_MIN (16u * 1024u)
/* Keep 1 MB of hunk air when diverting: a tight hunk means a real map is
 * still resident, so the normal malloc path (clean NULL -> rc=6 skip)
 * applies instead of a fatal Hunk_Alloc. */
#define CINEMA_HUNK_MARGIN (1024u * 1024u)

void
MEM_CinemaArena(qboolean on)
{
	cinema_arena = on ? 1 : 0;
}

void *__wrap_malloc(size_t size) {
	if (!MEM_IsReady()) {
		extern void *__real_malloc(size_t);
		return __real_malloc(size);
	}
	if (cinema_arena && size >= CINEMA_ARENA_MIN && hunk_island &&
	    MEM_GetIslandFree(TAG_MAP) >= size + CINEMA_HUNK_MARGIN) {
		void *p = Hunk_Alloc(size);

		if (p)
			return p;
	}
	return Mem_AllocTagged(size, TAG_LIBS);
}

void __wrap_free(void *ptr) {
	if (!ptr)
		return;
	if (!MEM_Owns(ptr)) {
		extern void __real_free(void *);
		__real_free(ptr);
		return;
	}
	/* Island allocations use bump allocator - no per-block free. */
	if (MEM_IsIslandPtr(ptr)) {
		return;
	}
	Mem_Free(ptr);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
	if (!MEM_IsReady()) {
		extern void *__real_calloc(size_t, size_t);
		return __real_calloc(nmemb, size);
	}
	/* Same arena as malloc: libdreamroq allocates its decode frames via
	 * calloc (fork) or malloc (reference) depending on the build; both
	 * must divert or the movie still dies with ROQ_NO_MEMORY. Hunk_Alloc
	 * zeroes, so calloc semantics hold. */
	if (cinema_arena && hunk_island && nmemb != 0) {
		size_t total = nmemb * size;

		if (total / nmemb == size && total >= CINEMA_ARENA_MIN &&
		    MEM_GetIslandFree(TAG_MAP) >= total + CINEMA_HUNK_MARGIN) {
			void *p = Hunk_Alloc(total);

			if (p)
				return p;
		}
	}
	return Mem_CallocTagged(nmemb, size, TAG_LIBS);
}

void *__wrap_realloc(void *ptr, size_t size) {
	if (!ptr) {
		/* realloc(NULL, size) = malloc(size) */
		if (!MEM_IsReady()) {
			extern void *__real_malloc(size_t);
			return __real_malloc(size);
		}
		return Mem_AllocTagged(size, TAG_LIBS);
	}
	if (!MEM_Owns(ptr)) {
		extern void *__real_realloc(void *, size_t);
		return __real_realloc(ptr, size);
	}
	return Mem_Realloc(ptr, size);
}

void *__wrap_memalign(size_t alignment, size_t size) {
	if (!MEM_IsReady()) {
		extern void *__real_memalign(size_t, size_t);
		return __real_memalign(alignment, size);
	}
	/* GLdc allocates its texture conversion buffers and the growing vertex
	 * lists via memalign(32, ...). These were landing in the raw sbrk heap
	 * (which is tiny in the ramcast layout) and exhausted it during map
	 * load. ramcast managed-heap blocks are 32-byte aligned, so satisfy the
	 * common 32-byte requests there. Anything asking for more alignment
	 * falls back to the real allocator (margin, above the pool). */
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
