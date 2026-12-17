/*
 * Makroncast - diag.c
 *
 * Isolated diagnostic core (adapter callbacks + common context).
 */

#include "diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static diag_adapter_t diag_adapter;
static int diag_ready;

void
Diag_Init(const diag_adapter_t *adapter)
{
	if (adapter)
	{
		diag_adapter = *adapter;
	}
	else
	{
		memset(&diag_adapter, 0, sizeof(diag_adapter));
	}
	diag_ready = 1;
}

int
Diag_IsInitialized(void)
{
	return diag_ready;
}

void
Diag_Emit(const char *line)
{
	if (!line)
	{
		return;
	}
	if (diag_ready && diag_adapter.emit)
	{
		diag_adapter.emit(line);
	}
}

void
Diag_Printf(const char *fmt, ...)
{
	char buf[512];
	va_list ap;

	if (!fmt)
	{
		return;
	}
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	Diag_Emit(buf);
}

uint32_t
Diag_NowMs(void)
{
	if (diag_ready && diag_adapter.now_ms)
	{
		return diag_adapter.now_ms();
	}
	return 0;
}

int
Diag_GetContext(diag_context_t *ctx)
{
	if (!ctx)
	{
		return 0;
	}
	memset(ctx, 0, sizeof(*ctx));
	if (diag_ready && diag_adapter.context)
	{
		if (diag_adapter.context(ctx) && ctx->map[0])
		{
			return 1;
		}
	}
	if (!ctx->map[0])
	{
		strncpy(ctx->map, "?", sizeof(ctx->map) - 1);
		ctx->map[sizeof(ctx->map) - 1] = '\0';
	}
	return 0;
}
