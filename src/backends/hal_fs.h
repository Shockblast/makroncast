#ifndef BRIDGE_FS_H
#define BRIDGE_FS_H

#include <stdio.h>

/*
 * Filesystem Backend Interface (Bridge)
 * Implemented by platform backends (fs_dc.c, fs_pc.c)
 */

FILE*  IO_FOpen(const char *path, const char *mode);
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream);
int    IO_FSeek(FILE *stream, long offset, int whence);
long   IO_FTell(FILE *stream);
int    IO_FClose(FILE *stream);

/*
 * VMU slot raw I/O (Dreamcast memory cards; simulated as plain files
 * elsewhere). port/unit select the card (maple ports a-d, units 1-2);
 * slot is a short alphanumeric name ("S0"-"S9" manual slots,
 * "A00"-"A38" per-map trail, "AUTO", "SYS"); the backend anchors it
 * as MKQ2_<slot>. The payload is raw MKV1 bytes; the VMS container
 * is a backend detail. gamedir anchors the simulated storage on
 * platforms without cards. Returns 0 on success, -1 with
 * err/errlen set.
 * blocks (may be NULL) reports card blocks consumed by a write.
 */
int IO_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen);
int IO_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen);
int IO_VMUWipeAutos(int port, int unit, const char *gamedir,
	char *err, size_t errlen);
int IO_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen);
/* List MKQ2_* slot files on the card/sim (names only, no payload).
   Returns file count (<= cap) or -1 on error. */
int IO_VMUList(int port, int unit, const char *gamedir,
	char names[][16], int cap);
/* 1 once per maple topology change (clears flag); 0 otherwise. */
int IO_VMUTopologyChanged(void);

/* Card census for IO_VMUCardStatus (freeblocks valid on OK only). */
typedef enum {
	IO_VMU_NODEV,	/* no device at port/unit */
	IO_VMU_NOTCARD,	/* device is not a memory card */
	IO_VMU_FATERR,	/* card present, filesystem unreadable */
	IO_VMU_OK	/* card ready */
} io_vmustatus_t;

int IO_VMUCardStatus(int port, int unit, int *freeblocks);

#endif /* BRIDGE_FS_H */
