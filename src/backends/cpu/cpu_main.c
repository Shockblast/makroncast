#include "../bridge_cpu.h"
#include "../../common/header/common.h"

/*
 * Sys_InitCPU
 * Main entry point for CPU-specific initializations.
 */
void Sys_InitCPU(void)
{
	Bridge_CPU_SetupFPU();
}
