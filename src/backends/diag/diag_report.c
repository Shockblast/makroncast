/*
 * Makroncast - diag_report.c
 *
 * Report type registry + streaming sink/result formatting. Kept free of
 * Quake headers; storage (fs_sd), console emission and error names come
 * from the adapter callbacks.
 */

#include "diag_report.h"

#include <string.h>

static diag_report_storage_t report_storage;
static const diag_report_type_t *report_types[DIAG_REPORT_MAX_TYPES];
static int report_type_count;

static void
diag_copy_path(char *dst, size_t dstlen, const char *src)
{
	if (!dst || dstlen == 0)
	{
		return;
	}
	if (!src)
	{
		src = "";
	}
	strncpy(dst, src, dstlen - 1);
	dst[dstlen - 1] = '\0';
}

static void
diag_report_reset(diag_report_file_t *f)
{
	if (!f)
	{
		return;
	}
	memset(f, 0, sizeof(*f));
	f->status = -1;
	f->storage = &report_storage;
}

void
DiagReport_Init(const diag_report_storage_t *storage)
{
	if (storage)
	{
		report_storage = *storage;
	}
	else
	{
		memset(&report_storage, 0, sizeof(report_storage));
	}
}

int
DiagReport_Register(const diag_report_type_t *type)
{
	if (!type || !type->id || !type->id[0])
	{
		return 0;
	}
	if (DiagReport_Find(type->id))
	{
		return 1;
	}
	if (report_type_count >= DIAG_REPORT_MAX_TYPES)
	{
		return 0;
	}
	report_types[report_type_count++] = type;
	return 1;
}

const diag_report_type_t *
DiagReport_Find(const char *id)
{
	int i;

	if (!id)
	{
		return NULL;
	}
	for (i = 0; i < report_type_count; i++)
	{
		if (report_types[i] && !strcmp(report_types[i]->id, id))
		{
			return report_types[i];
		}
	}
	return NULL;
}

int
DiagReport_OpenSlot(const char *id, diag_report_file_t *out)
{
	const diag_report_type_t *type;
	void *handle;

	if (!out)
	{
		return 0;
	}
	diag_report_reset(out);
	type = DiagReport_Find(id);
	if (!type)
	{
		out->status = DIAG_REPORT_ERR_UNKNOWN_TYPE;
		return 0;
	}
	out->type = type;
	out->max_bytes = type->max_bytes;
	if (!report_storage.open_slot)
	{
		out->status = DIAG_REPORT_ERR_OPEN;
		return 0;
	}

	handle = report_storage.open_slot(report_storage.user, type->id,
		out->path, sizeof(out->path), &out->status, &out->err);
	if (!handle)
	{
		out->open = 0;
		out->ok = 0;
		return 0;
	}
	out->handle = handle;
	out->open = 1;
	return 1;
}

int
DiagReport_OpenFixed(const char *path, diag_report_file_t *out)
{
	void *handle;

	if (!out)
	{
		return 0;
	}
	diag_report_reset(out);
	diag_copy_path(out->path, sizeof(out->path), path);
	if (!path || !path[0] || !report_storage.open_fixed)
	{
		out->status = DIAG_REPORT_ERR_OPEN;
		return 0;
	}

	handle = report_storage.open_fixed(report_storage.user, path,
		&out->status, &out->err);
	if (!handle)
	{
		out->open = 0;
		out->ok = 0;
		return 0;
	}
	out->handle = handle;
	out->open = 1;
	return 1;
}

int
DiagReport_WriteRaw(diag_report_file_t *f, const char *data, size_t len)
{
	size_t chunk;

	if (!f || !f->open || !f->storage || !f->handle)
	{
		return 0;
	}
	if (!data || len == 0)
	{
		return 1;
	}
	if (f->write_error)
	{
		return 0;
	}
	if (f->truncated)
	{
		return 1;
	}

	chunk = len;
	if (f->max_bytes > 0)
	{
		if (f->written >= f->max_bytes)
		{
			f->truncated = 1;
			return 1;
		}
		if (f->written + chunk > f->max_bytes)
		{
			chunk = f->max_bytes - f->written;
			f->truncated = 1;
		}
	}
	if (!f->storage->write || !f->storage->write(f->handle, data, chunk,
		&f->status, &f->err))
	{
		f->write_error = 1;
		return 0;
	}
	f->written += chunk;
	return 1;
}

int
DiagReport_Write(diag_report_file_t *f, const char *line)
{
	if (!line)
	{
		return 0;
	}
	return DiagReport_WriteRaw(f, line, strlen(line));
}

int
DiagReport_Emit(diag_report_file_t *f, const char *line)
{
	int ok;

	Diag_Emit(line);
	ok = DiagReport_Write(f, line);
	return ok;
}

int
DiagReport_Close(diag_report_file_t *f)
{
	int ok;

	if (!f)
	{
		return 0;
	}
	ok = (f->status == 0) && !f->write_error;
	if (f->open)
	{
		if (f->storage && f->storage->close)
		{
			if (!f->storage->close(f->handle, &f->status, &f->err))
			{
				ok = 0;
			}
		}
		else
		{
			ok = 0;
		}
		f->open = 0;
		f->handle = NULL;
	}
	else
	{
		ok = 0;
	}
	if (f->write_error || f->truncated)
	{
		ok = 0;
	}
	f->ok = ok;
	return ok;
}

void
DiagReport_PrintResult(const char *who, const diag_report_file_t *f)
{
	const char *sname;
	const char *ename;
	const char *sep;

	if (!f)
	{
		return;
	}
	if (f->ok)
	{
		Diag_Printf("SD: wrote %s (%u KB)\n", f->path,
			(unsigned)(f->written / 1024));
		return;
	}

	sname = (f->storage && f->storage->status_name) ?
		f->storage->status_name(f->status) : "error";
	ename = (f->storage && f->storage->err_name) ?
		f->storage->err_name(f->err) : "errno";
	sep = f->path[0] ? " for " : "";
	if (f->err)
	{
		Diag_Printf("%s: SD %s%s%s (errno=%d %s)\n",
			who ? who : "report", sname, sep, f->path, f->err, ename);
	}
	else
	{
		Diag_Printf("%s: SD %s%s%s\n",
			who ? who : "report", sname, sep, f->path);
	}
}
