/*
 * Makroncast - cmdparser.c
 *
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 *
 * Command text buffers allocated from StaticPool instead of BSS.
 */

#include "header/common.h"
#include "../backends/bridge_ram.h"

#define Cbuf_Init Cbuf_Init_Original
#define cmd_text_buf yq_cmd_text_buf
#define defer_text_buf yq_defer_text_buf

#include "../../yquake2/src/common/cmdparser.c"

#undef Cbuf_Init
#undef cmd_text_buf
#undef defer_text_buf

#define CMD_BUF_SIZE 8192

static char *defer_text_buf;

void Cbuf_Init(void)
{
	if (!cmd_text.data) {
		cmd_text.data = Mem_IslandAlloc(globals_island, CMD_BUF_SIZE);
		memset(cmd_text.data, 0, CMD_BUF_SIZE);
		cmd_text.maxsize = CMD_BUF_SIZE;
		cmd_text.cursize = 0;
	}
	if (!defer_text_buf) {
		defer_text_buf = Mem_IslandAlloc(globals_island, CMD_BUF_SIZE);
		memset(defer_text_buf, 0, CMD_BUF_SIZE);
	}
	defer_text_buf[0] = 0;
}
