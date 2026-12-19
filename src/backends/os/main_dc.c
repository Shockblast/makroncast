/*
 * Makroncast - main.c 
 *
 */

#include <kos.h>
#include <kos/dbgio.h>
#include <kos/thread.h>
#include <dc/scif.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/header/common.h"

/* Global Memory Islands are now defined in common/memory.c */

void Sys_DebugPrintf(const char *fmt, ...);
extern uint32_t _arch_mem_top;

/* ramcast internals for managed-heap verification (Step 3) */
struct                         ramcast_block_s;
extern uint8_t                *ramcast_pool;
extern size_t                  ramcast_pool_total;
extern struct ramcast_block_s *ramcast_fast_head;
extern uint8_t                *ramcast_managed_heap_end;

/* Game-thread stack region (owned by ram_main.c high-water tracker) */
extern void   *g_game_stack_base;
extern size_t  g_game_stack_size;

// Initialize KallistiOS flags in global scope to be visible at startup.
// We deliberately exclude INIT_NET: KOS would detect BBA/LAN/W5500 at boot
// (which can hang emulators without a broadband adapter, and the W5500 probe
// touches SCIF while a DreamShell SD adapter may use it) and then block in
// DHCP for up to 60s. net_dc.c initializes the KOS network stack lazily on a
// background thread the first time the user asks for multiplayer (or runs
// net_up); until then only loopback traffic is used.

/*
    KOS Initialization Flags (Source: kos/init.h & arch/init_flags.h)
    -----------------------------------------------------------------
    INIT_NONE          0x00000000  // Don't init optional things
    INIT_IRQ           0x00000001  // Enable IRQs at startup
    INIT_NET           0x00000002  // Enable built-in networking
    INIT_MALLOCSTATS   0x00000004  // Enable malloc statistics
    INIT_QUIET         0x00000008  // Disable dbgio
    INIT_EXPORT        0x00000010  // Export kernel symbols/dynamic libs

    INIT_FS_ROMDISK    0x00000020  // Enable support for romdisks
    INIT_FS_RAMDISK    0x00000040  // Enable support for ramdisk VFS
    INIT_FS_PTY        0x00000080  // Enable support for PTY VFS
    INIT_FS_NULL       0x00000100  // Enable support for /dev/null VFS
    INIT_FS_RND        0x00000200  // Enable support for /dev/urandom VFS
    INIT_NO_SHUTDOWN   0x00000400  // Disable hardware shutdown

    Arch Specific (Dreamcast)
    -------------------------
    INIT_CONTROLLER    0x00004000  // Enable Controller maple driver
    INIT_KEYBOARD      0x00008000  // Enable Keyboard maple driver
    INIT_MOUSE         0x00010000  // Enable Mouse maple driver
    INIT_LIGHTGUN      0x00020000  // Enable Lightgun maple driver
    INIT_VMU           0x00040000  // Enable VMU maple driver
    INIT_PURUPURU      0x00080000  // Enable Puru Puru maple driver
    INIT_SIP           0x00100000  // Enable Sound input maple driver
    INIT_DREAMEYE      0x00200000  // Enable DreamEye maple driver
    INIT_CDROM         0x01000000  // Enable CD-ROM support (fs_iso9660)
    
    INIT_MAPLE_ALL     (All Maple Drivers)
    INIT_DEFAULT_ARCH  (INIT_MAPLE_ALL | INIT_CDROM)
 */

KOS_INIT_FLAGS(
	INIT_IRQ |
	INIT_FS_ALL |
	INIT_CDROM |
	INIT_CONTROLLER |
	INIT_KEYBOARD |
	INIT_MOUSE |
	INIT_VMU
);

#include <dc/fs_dcload.h>

/* Debug output via write(1,...) - avoids newlib stdout init (which calls
   malloc, crashing when dlmalloc's BSS was zeroed after arch_exec).
   Compiled out unless WITH_SERIAL=yes in config.mk (see OS_DebugPrintf):
   on DreamShell / SD-adapter boots SCIF traffic can disturb the SD card. */
static void early_puts(const char *s) {
#ifdef WITH_SERIAL
	write(1, s, strlen(s));
#else
	(void)s;
#endif
}

static void early_fatal_error(const char *msg) {
	early_puts(msg);
	vid_set_mode(DM_640x480, PM_RGB565);
	vid_clear(120, 0, 0);
	bfont_set_encoding(BFONT_CODE_ISO8859_1);
	bfont_draw_str_vram_fmt(20, 50, 1, "*** MAKRONCAST BOOT FAILURE ***");
	bfont_draw_str_vram_fmt(20, 90, 1, "%s", msg);
	bfont_draw_str_vram_fmt(20, 150, 1, "Console halted. Reset Dreamcast.");
	while (1) {
		thd_sleep(1000);
	}
}

static void halt_execution(void) {
	Sys_DebugPrintf("DEBUG: Execution halted (atexit). Entering infinite loop to read logs.\n");
	while(1) { thd_sleep(1000); }
}

/* The engine runs entirely on this dedicated thread. The KOS kernel thread
   (main) has only THD_KERNEL_STACK_SIZE (64 KB), which the engine's map load
   (deep BSP/collision recursion) overruns ("Thread stack underrun"). Running
   the game on a thread with a larger custom stack (carved from the managed
   heap) avoids touching KOS. (A unified kernel-thread boot was A/B-tested
   on HW and rejected: PVR tile-square/lightmap/cinematic artifacts that
   this mode does not show, mechanism unfound in the KOS thread code.) */
static char *dc_argv[] = { "quake2", NULL };
static int  dc_argc = 1;

static void *
game_thread_main(void *param)
{
	(void)param;
	/* Configure SH-4 FPU (PR=0 single precision, SZ=0, DN=1) on the game thread.
	   KOS creates threads with its default context (PR=1 double precision),
	   which breaks SH-4 FTRV matrix transforms and causes 3D vertex glitches. */
	CPU_SetupFPU();
	Qcommon_Init(dc_argc, dc_argv);
	return NULL;
}

int main(int argc, char **argv)
{
	/* Serial backend (dbgio) selection. KOS routes newlib stdout (fd 1,
	 * i.e. every write(1,...): early_puts, OS_DebugPrintf) through dbgio,
	 * so picking "null" silences the Flycast terminal / serial cable too.
	 *
	 * Safe default: only select SCIF when dcload-serial is actually
	 * active. If no dcload-serial is present (e.g. DreamShell / SD
	 * adapter / retail), SCIF might be connected to an SD card adapter
	 * in SPI mode: re-initializing SCIF to UART mode destroys SD card
	 * communication.
	 *
	 * WITH_SERIAL=yes (config.mk) overrides the fallback to "scif" for
	 * plain boots (Flycast without dcload, HW with serial cable).
	 * Only enable it there: on a DreamShell/SD boot it carries the SD
	 * risk above. dcload-ip keeps its socket either way. */
#ifdef WITH_SERIAL
	if (dcload_type == DCLOAD_TYPE_IP) {
		dbgio_dev_select("fs_dclsocket");
	} else {
		dbgio_dev_select("scif");
	}
#else
	if (dcload_type == DCLOAD_TYPE_SER) {
		dbgio_dev_select("scif");
	} else if (dcload_type == DCLOAD_TYPE_IP) {
		dbgio_dev_select("fs_dclsocket");
	} else {
		dbgio_dev_select("null");
	}
#endif
	early_puts("=== Makroncast main() START ===\n");

	atexit(halt_execution);

	/* --- DYNAMIC RAM DETECTION ---
	 *
	 * Memory layout on Dreamcast (16 MB retail, measured):
	 *   0x8C000000 ───────────────────────  Start of RAM
	 *              │  ELF + KOS init  │  ~2.3 MB (code/data/BSS + kernel,
	 *              │                  │   drivers, maple, fs; all before sbrk(0))
	 *              ├─────────────────────┤  ← sbrk(0) after arch init
	 *              │  ramcast pool      │  ← reserved via sbrk(pool_size)
	 *              │  (audited)         │     pool_size = (_arch_mem_top - stack_margin) - sbrk(0)
	 *              │                  │     (minus RAMCAST_INTERNAL_KB carved off the top)
	 *              ├─────────────────────┤  ← _arch_mem_top - stack_margin
	 *              │  KOS heap margin   │  stack_margin = THD_KERNEL_STACK_SIZE + 64 + KOS_HEAP_HEADROOM
	 *              │                  │  KOS_HEAP_HEADROOM = KOS_HEADROOM_KB (config.mk,
	 *              │                  │  default 4096; PVR tested down to 1 KB)
	 *   0x8D000000 ───────────────────────  _arch_mem_top (16 MB)
	 *
	 * The pool is NOT total_ram. Ramcast's dc_mem_reserve() computes:
	 *   pool_size = (_arch_mem_top - stack_margin) - sbrk(0)
	 * and reserves it via sbrk(). This prevents KOS from growing its heap
	 * into ramcast's territory.
	 *
	 * total_ram is only used as a fallback if ramcast_pool_total == 0.
	 */
	size_t total_ram = (size_t)_arch_mem_top - 0x8c000000;
	early_puts("--- MEM_Init begin ---\n");

	/*
	 * Headroom above the ramcast pool for post-pool growth of KOS's own
	 * heap (mm_sbrk). In practice almost nothing lands there: malloc and
	 * memalign(<=32) are wrapped into ramcast (wrappers.c), and the PVR
	 * build uses neither SDL2 nor GLdc (the original 4 MB provision was
	 * for their texture conversion buffers and vertex lists). Measured
	 * via RAM_KOS_Used: ~90 KB total, all allocated during KOS init
	 * (below sbrk(0), outside this margin) and flat across map loads,
	 * so post-pool growth is ~0. PVR was tested working with the margin
	 * at 1 KB, and 0 KB crashes the moment anything allocates post-pool
	 * (proven: newlib dtoa's ~4 KB on the first %.2f print aborts boot;
	 * the audit is float-free now, but ANY runtime float print with 0
	 * headroom aborts the same way - keep 64+ for safety, 0 only to
	 * squeeze the last KB while measuring). SDL2/GLdc builds still
	 * want the 4096 default. Too small a margin shows up as
	 * ("Out of memory. Requested sbrk_base ...") at video/texture init.
	 */
#ifndef KOS_HEADROOM_KB
#define KOS_HEADROOM_KB 4096
#endif
#define KOS_HEAP_HEADROOM ((size_t)KOS_HEADROOM_KB * 1024)

	early_puts("--- MEM_InitIslands ... ---\n");
	if (MEM_InitIslands(total_ram, 0, THD_KERNEL_STACK_SIZE + 64 + KOS_HEAP_HEADROOM) != 0) {
		early_fatal_error("Could not create Memory Islands.");
		return -1;
	}
	early_puts("--- MEM_InitIslands OK ---\n");

	/* See whether the managed heap came up */
	early_puts("--- checking ramcast_fast_head ... ---\n");
	if (!ramcast_fast_head) {
		early_fatal_error("Managed heap not initialized!");
		return -1;
	}
	early_puts("--- Managed heap OK ---\n");

	/* Safety padding for legacy 1-based indexing */
	MEM_IslandAlloc(globals_island, 256);
	MEM_IslandAlloc(hunk_island, 256);

	/* No fs_cache reservation: the old 256 KB StaticPool reservation was
	   never referenced (a local pointer that went out of scope immediately),
	   and its removal lets the StaticPool shrink to 512 KB so the hunk gets
	   the space (power1 is tight on a 16 MB machine). The filesystem works
	   fine without it, as proven by the PC build. */

	early_puts("--- calling Qcommon_Init (game thread) ... ---\n");

	setbuf(stdout, NULL);
	setbuf(stderr, NULL);
	CPU_SetupFPU();

	/* Run the game on a dedicated thread with a larger stack than the KOS
	   kernel thread's 64 KB (which the engine overruns during map load).
	   32 KiB heap stack (was 128 -> 64 -> 48 -> 32, with a final
	   128 KiB exclusion test): HW peaks measured 13 menu / 14 base1 /
	   17 power2+give all / 21 unit1+train+cinematics KiB (2026-12-12,
	   post BSS-opt; the old 32 KiB peak was the 32 KiB Con_CheckResize
	   stack tbuf, since reduced to 8 KiB). Sizes 48, 64 and 128 KiB
	   all freeze identically inside SpawnEntities on train, ruling
	   stack depth out definitively; the hang is heap corruption
	   surfacing as an allocator/parse loop (see PLAN-bss §29).
	   MEM_GameStackOverflowed() stays as the safety net: checked
	   every frame, one-time ERROR within 1 KiB of the bottom. */
	const size_t game_stack_size = 32 * 1024;
	void *game_stack = Mem_Alloc(game_stack_size);
	uint32_t *stack_words;
	size_t stack_nwords;
	size_t stack_i;
	kthread_attr_t gattr;
	kthread_t *game;
	void *rv = NULL;

	if (!game_stack)
	{
		early_puts("CRITICAL ERROR: Could not allocate game thread stack.\n");
		return -1;
	}

	/* Pattern-fill for high-water measurement (ram_main.c scans
	   for the first non-pattern word from the bottom). */
	stack_words = (uint32_t *)game_stack;
	stack_nwords = game_stack_size / 4;
	for (stack_i = 0; stack_i < stack_nwords; stack_i++)
		stack_words[stack_i] = 0xA5A5A5A5u;
	g_game_stack_base = game_stack;
	g_game_stack_size = game_stack_size;

	memset(&gattr, 0, sizeof(gattr));
	gattr.create_detached = 0;
	gattr.stack_size = game_stack_size;
	gattr.stack_ptr  = game_stack;
	gattr.prio       = PRIO_DEFAULT;
	gattr.label      = "game";

	game = thd_create_ex(&gattr, game_thread_main, NULL);
	if (!game)
	{
		early_puts("CRITICAL ERROR: Could not create game thread.\n");
		return -1;
	}

	thd_join(game, &rv);

	early_puts("=== main() returned (UNEXPECTED) ===\n");

	return 0;
}

size_t KOS_GetSystemUsedRam(void)
{
	// Returns total memory allocated by malloc (system heap)
	struct mallinfo mi = mallinfo();
	return mi.uordblks;
}
