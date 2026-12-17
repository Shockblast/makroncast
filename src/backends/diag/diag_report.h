/*
 * Makroncast - diag_report.h
 *
 * Report type registry + line-streaming sink on top of a storage vtable.
 * No engine/Quake headers; the adapter supplies the SD storage callbacks.
 */
#ifndef MK_DIAG_REPORT_H
#define MK_DIAG_REPORT_H

#include "diag.h"

#define DIAG_REPORT_PATH_MAX 256
#define DIAG_REPORT_MAX_TYPES 16

enum
{
	DIAG_REPORT_OK = 0,
	DIAG_REPORT_ERR_INVALID,
	DIAG_REPORT_ERR_UNKNOWN_TYPE,
	DIAG_REPORT_ERR_OPEN,
	DIAG_REPORT_ERR_WRITE,
	DIAG_REPORT_ERR_CLOSE,
	DIAG_REPORT_ERR_TRUNCATED
};

typedef struct
{
	const char *id;          /* full text prefix (MKMETR, MKFRZ, ...) */
	const char *description;
	size_t max_bytes;        /* 0 = unlimited */
} diag_report_type_t;

typedef struct
{
	void *user;
	void *(*open_slot)(void *user, const char *id, char *path,
			size_t pathlen, int *status, int *err);
	void *(*open_fixed)(void *user, const char *path,
			int *status, int *err);
	int (*write)(void *handle, const char *data, size_t len,
			int *status, int *err);
	int (*close)(void *handle, int *status, int *err);
	const char *(*status_name)(int status);
	const char *(*err_name)(int err);
} diag_report_storage_t;

typedef struct
{
	int open;
	int ok;
	int status;
	int err;
	int write_error;
	int truncated;
	size_t written;
	size_t max_bytes;
	char path[DIAG_REPORT_PATH_MAX];
	void *handle;
	const diag_report_type_t *type;
	const diag_report_storage_t *storage;
} diag_report_file_t;

void DiagReport_Init(const diag_report_storage_t *storage);
int DiagReport_Register(const diag_report_type_t *type);
const diag_report_type_t *DiagReport_Find(const char *id);
int DiagReport_OpenSlot(const char *id, diag_report_file_t *out);
int DiagReport_OpenFixed(const char *path, diag_report_file_t *out);
int DiagReport_Write(diag_report_file_t *f, const char *line);
int DiagReport_WriteRaw(diag_report_file_t *f, const char *data, size_t len);
int DiagReport_Emit(diag_report_file_t *f, const char *line);
int DiagReport_Close(diag_report_file_t *f);
void DiagReport_PrintResult(const char *who, const diag_report_file_t *f);

#endif /* MK_DIAG_REPORT_H */
