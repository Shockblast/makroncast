/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the Free
 * Software Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 *
 * =======================================================================
 *
 * Engine-visible VMU slot access. Shared forwarder: validates nothing
 * platform-specific, just routes to the IO_VMU* backend. Port/unit/slot
 * ranges are enforced by the backend that owns the hardware (or sim).
 *
 * =======================================================================
 */

#include "header/local.h"
#include "header/filesystem.h"

int
FS_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen)
{
	return IO_VMURead(port, unit, gamedir, slot, buf, cap, outlen,
		err, errlen);
}

int
FS_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen)
{
	return IO_VMUWrite(port, unit, gamedir, slot, buf, len, blocks,
		err, errlen);
}

int
FS_VMUWipeAutos(int port, int unit, const char *gamedir,
	char *err, size_t errlen)
{
	return IO_VMUWipeAutos(port, unit, gamedir, err, errlen);
}

int
FS_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen)
{
	return IO_VMUDelete(port, unit, gamedir, slot, err, errlen);
}

int
FS_VMUList(int port, int unit, const char *gamedir,
	char names[][16], int cap)
{
	return IO_VMUList(port, unit, gamedir, names, cap);
}

int
FS_VMUTopologyChanged(void)
{
	return IO_VMUTopologyChanged();
}

int
FS_VMUCardStatus(int port, int unit, int *freeblocks)
{
	return IO_VMUCardStatus(port, unit, freeblocks);
}
