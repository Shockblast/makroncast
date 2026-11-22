/*
 * Makroncast - wrappers.c
 *
 * Cinema-arena policy for third-party allocations.
 *
 * The generic linker --wrap interceptors (malloc/free/calloc/realloc/
 * memalign routing via MEM_Owns/MEM_IsIslandPtr/MEM_IsReady) live in
 * libramcast_wrap_* (ramcast repo, src/wrap/ramcast_wrap.c). Link with
 * WRAP_LDFLAGS (objs_common.mk) plus -lramcast_wrap_{pc,pc32,dc}.
 * This TU only registers Makroncast policy: TAG_LIBS plus the ROQ
 * cinema-arena fallback. Call MEM_WrapInit() once after MEM_InitIslands().
 */
#include "header/common.h"

#include <ramcast/wrap.h>

/* Cinema arena: while a blocking ROQ plays, large third-party mallocs
 * (libdreamroq decode frames: 2 x stride*texh*2, 512 KB at 320x240) are
 * served from the hunk bump allocator instead of the managed heap. The
 * DC heap is 2.5 MB and after map traffic rarely holds a contiguous
 * 256 KB run, so every movie after the first died with ROQ_NO_MEMORY.
 * The hunk is nearly empty during cinematic servers and every server
 * spawn clears it, so the abandoned blocks are reclaimed there. Island
 * pointers are already no-ops in __wrap_free, so the lib's
 * end-of-playback free() is safe. Hunk_Alloc aligns to 32 bytes and
 * zeroes, which covers the lib's uint32_t frame accesses and the calloc
 * path (zero flag) alike. */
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

/* Embedder fallback for libramcast_wrap (see ramcast/wrap.h): divert large
 * cinema allocations to the hunk, decline (NULL) otherwise. Declared
 * static: registered once via MEM_WrapInit, no other TU touches it. */
static void *
WRAP_CinemaFallback(size_t size, size_t align, int zero, void *ctx)
{
	(void)align;
	(void)ctx;
	(void)zero; /* Hunk_Alloc zeroes, so the calloc path is covered. */
	if (!cinema_arena || size < CINEMA_ARENA_MIN || !hunk_island)
		return NULL;
	if (MEM_GetIslandFree(TAG_MAP) < size + CINEMA_HUNK_MARGIN)
		return NULL;
	return Hunk_Alloc(size);
}

/* Register Makroncast wrap policy. Call once after MEM_InitIslands(). */
void
MEM_WrapInit(void)
{
	Mem_WrapSetTag(TAG_LIBS);
	Mem_WrapSetFallback(WRAP_CinemaFallback, NULL);
}

/*
 * Weak stubs for ramcast debug companion functions.
 * The strong versions live in libramcast_debug_*.a (linked with
 * --whole-archive). The base lib defines NO weak for these four, so
 * release builds need them here to avoid undefined references.
 * (Mem_DebugSnapshot and the ramcast_debug_* hooks already have weak
 * stubs in the base lib; Cmd_CheckIntegrity is Makroncast-local.)
 */
__attribute__((weak)) void Mem_DebugCheck(void) {}
__attribute__((weak)) void Mem_DebugCanaryReport(void) {}
__attribute__((weak)) void Mem_DebugLeakReport(void) {}
__attribute__((weak)) void Mem_DebugCrashDump(void) {}

__attribute__((weak)) void Cmd_CheckIntegrity(void) {}
