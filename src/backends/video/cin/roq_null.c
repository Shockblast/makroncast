#include "../../../common/header/common.h"
#include "header/local.h"

static qboolean null_open(const char *name) { return false; }
static void null_close(void) {}
static byte *null_read_frame(byte *target) { return NULL; }

qboolean SCR_PlayRoq(const char *arg, const char *dot) { return false; }

cin_decoder_t cin_decoder_roq = {
	"roq", "null",
	null_open, null_close,
	null_read_frame, NULL, NULL,
	0, 0, 0, 0, 0, 0, 0, 0
};
