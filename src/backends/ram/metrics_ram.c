/*
 * Makroncast - metrics_ram.c
 *
 * [Native Makroncast Module]
 *
 * RAM bridge: publishes memory gauges through the metrics subsystem.
 * Invoked once per frame from Metrics_DispatchAll (metrics_dispatcher.c).
 *
 * Gauge naming convention: <TOPIC>_<Sub>_<Detail>
 *   RAM_Pool_Total       total bytes used across all islands + managed heap
 *   RAM_Managed_Used     bytes used by the first-fit managed heap
 *   RAM_Managed_Cap      capacity of the managed heap
 *   RAM_TAG_<Tag>        bytes used by a specific allocation tag
 *   RAM_KOS_Used         (DC only) KOS-reported system RAM used
 *   RAM_ELF_Overhead     (DC only) KOS RAM minus managed capacity
 *
 * Per-bridge enable: cl_metrics_ram (0/1). When 0, no gauges are published
 * and the memory overlay shows nothing for the RAM category.
 *
 * NOTE: this file is debug-only (linked via BRIDGE_METRICS_OBJS_ when
 * MODE=debug). The cl_metrics_ram cvar pointer lives in cvars_stub.c and
 * is always linked, so the early-return is safe in release too.
 *
 * NOTE on includes: the forced-include rule in Makefile:37 is overridden
 * for backends/ram/ (Makefile:268), so we include common.h explicitly here.
 * Include path is just "common.h" (not "header/common.h") because
 * WRAP_INC in objs_common.mk:9 already adds -I$(MAKRONCAST_SRC)/common/header.
 * No need to include bridge_ram.h: header/memory.h already includes it
 * transitively.
 *
 * NOTE: RAM_TAG_Cv-Cmd preserves the behaviour of the original
 * cl_memory.c:75 (sum of TAG_CVAR + TAG_CMD into a single gauge). The
 * wart is pre-existing; this implementation does not introduce it.
 * Splitting into two separate gauges (RAM_TAG_Cv + RAM_TAG_Cmd) is left
 * for follow-up.
 */

#include "common.h"
#include "../backends/metrics/metrics_common.h"
#include "memory.h"

#ifdef PLATFORM_DC
#include <kos.h>
extern size_t KOS_GetSystemUsedRam(void);
#endif

void Bridge_RAM_PublishMetrics(void) {
	if (!cl_metrics_ram || !cl_metrics_ram->value) return;

	Metrics_SetGauge("RAM_Pool_Total",     (double)Mem_GetTotalUsed());
	Metrics_SetGauge("RAM_Managed_Used",   (double)Mem_GetIslandUsed(RAM_TAG_NONE));
	Metrics_SetGauge("RAM_Managed_Cap",    (double)Mem_GetIslandCapacity(RAM_TAG_NONE));

	Metrics_SetGauge("RAM_TAG_R-Static",   (double)Mem_GetUsedByTag(TAG_RENDER_STATIC));
	Metrics_SetGauge("RAM_TAG_R-Vid-FB",   (double)Mem_GetUsedByTag(TAG_FRAMEBUFFER));
	Metrics_SetGauge("RAM_TAG_Tex",        (double)Mem_GetUsedByTag(TAG_TEXTURE));
	Metrics_SetGauge("RAM_TAG_Mdl",        (double)Mem_GetUsedByTag(TAG_MODEL));
	Metrics_SetGauge("RAM_TAG_Maps",       (double)Mem_GetUsedByTag(TAG_MAP));
	Metrics_SetGauge("RAM_TAG_Snd-Cache",  (double)Mem_GetUsedByTag(TAG_SOUND));
	Metrics_SetGauge("RAM_TAG_UI",         (double)Mem_GetUsedByTag(TAG_UI));
	Metrics_SetGauge("RAM_TAG_FS",         (double)Mem_GetUsedByTag(TAG_FILESYSTEM));
	Metrics_SetGauge("RAM_TAG_Client",     (double)Mem_GetUsedByTag(TAG_CLIENT));
	Metrics_SetGauge("RAM_TAG_Cin",        (double)Mem_GetUsedByTag(TAG_CINEMATIC));
	Metrics_SetGauge("RAM_TAG_Libs",       (double)Mem_GetUsedByTag(TAG_LIBS));
	Metrics_SetGauge("RAM_TAG_Cv-Cmd",     (double)(Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD)));

#ifdef PLATFORM_DC
	{
		size_t kos = KOS_GetSystemUsedRam();
		size_t managed_cap = Mem_GetIslandCapacity(RAM_TAG_NONE);
		Metrics_SetGauge("RAM_KOS_Used",     (double)kos);
		Metrics_SetGauge("RAM_ELF_Overhead", (double)(kos > managed_cap ? kos - managed_cap : 0));
	}
#endif
}
