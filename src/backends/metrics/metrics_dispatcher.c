/*
 * Makroncast - metrics_dispatcher.c
 *
 * Per-frame metrics publishers. The bridge list lives in
 * metrics_bridges.inc (shared with cvars_stub.c) so adding a bridge only
 * requires editing that one list. Debug-only TU.
 */

#include "../../common/header/common.h"
#include "metrics_common.h"
#include "metrics_bridges.inc"

#define X(id, fn) void fn(void);
METRIC_BRIDGE_PUBLISH(X)
#undef X

void
Metrics_DispatchAll(void)
{
#define X(id, fn) fn();
	METRIC_BRIDGE_PUBLISH(X)
#undef X
}
