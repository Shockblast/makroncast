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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Server entity handling. Just encodes the entties of a client side
 * frame into network / local communication packages and sends them to
 * the appropriate clients.
 *
 * =======================================================================
 */

#include <stdint.h>
#include <string.h>

#include "header/server.h"

static byte *fatpvs;
static mem_buffer_t fatpvs_buf = NULL;

/* Called from Mem_InvalidateHunkBuffers() on every hunk clear. fatpvs is a
   map-scoped scratch buffer (TAG_MAP) living in hunk_island; it is created
   lazily in SV_FatPVS, so after the island is wiped the handle must be
   nulled to force re-creation on the next call. */
void SV_ResetFatPVSBuffer(void)
{
	fatpvs_buf = NULL;
}

static void SV_EmitPacketEntities(client_frame_t *from, client_frame_t *to, sizebuf_t *msg);
static void SV_WritePlayerstateToClient(client_frame_t *from, client_frame_t *to, sizebuf_t *msg);

/*
 * Writes a delta update of an entity_state_t list to the message.
 */
static void
SV_EmitPacketEntities(client_frame_t *from, client_frame_t *to, sizebuf_t *msg)
{
	entity_state_t *oldent, *newent;
	int oldindex, newindex;
	int from_num_entities;
	int oldnum, newnum, bits, idx;
	int maxc;

	maxc = (int)maxclients->value;

	MSG_WriteByte(msg, svc_packetentities);

	if (!from)
	{
		from_num_entities = 0;
	}
	else
	{
		from_num_entities = from->num_entities;
	}

	newindex = 0;
	oldindex = 0;
	newent = NULL;
	oldent = NULL;

	while (newindex < to->num_entities || oldindex < from_num_entities)
	{
		if (msg->cursize > MAX_MSGLEN - 150)
		{
			break;
		}

		if (newindex >= to->num_entities)
		{
			newnum = 99999;
		}
		else
		{
			/* first_entity is wrapped and the per-frame entity count is
			   <= MAX_EDICTS <= num_client_entities, so one subtract is
			   enough. Avoids signed % (__sdivsi3 on SH-4) per entity. */
			idx = to->first_entity + newindex;
			if (idx >= svs.num_client_entities)
			{
				idx -= svs.num_client_entities;
			}
			newent = &svs.client_entities[idx];
			newnum = newent->number;
		}

		if (oldindex >= from_num_entities)
		{
			oldnum = 99999;
		}
		else
		{
			idx = from->first_entity + oldindex;
			if (idx >= svs.num_client_entities)
			{
				idx -= svs.num_client_entities;
			}
			oldent = &svs.client_entities[idx];
			oldnum = oldent->number;
		}

		if (newnum == oldnum)
		{
			MSG_WriteDeltaEntity(oldent, newent, msg,
					false, newent->number <= maxc);
			oldindex++;
			newindex++;
			continue;
		}

		if (newnum < oldnum)
		{
			MSG_WriteDeltaEntity(
				(newnum < sv.numbaselines) ? &sv.baselines[newnum] : NULL,
				newent, msg, true, true);
			newindex++;
			continue;
		}

		if (newnum > oldnum)
		{
			bits = U_REMOVE;

			if (oldnum >= 256)
			{
				bits |= U_NUMBER16 | U_MOREBITS1;
			}

			MSG_WriteByte(msg, bits & 255);

			if (bits & 0x0000ff00)
			{
				MSG_WriteByte(msg, (bits >> 8) & 255);
			}

			if (bits & U_NUMBER16)
			{
				MSG_WriteShort(msg, oldnum);
			}
			else
			{
				MSG_WriteByte(msg, oldnum);
			}

			oldindex++;
			continue;
		}
	}

	MSG_WriteShort(msg, 0);
}

static void
SV_WritePlayerstateToClient(client_frame_t *from, client_frame_t *to,
		sizebuf_t *msg)
{
	int i;
	int pflags;
	player_state_t *ps, *ops;
	player_state_t dummy;
	unsigned int statbits;

	ps = &to->ps;

	if (!from)
	{
		Mem_Zero(&dummy, sizeof(dummy));
		ops = &dummy;
	}
	else
	{
		ops = &from->ps;
	}

	pflags = 0;

	if (ps->pmove.pm_type != ops->pmove.pm_type)
		pflags |= PS_M_TYPE;

	if ((ps->pmove.origin[0] != ops->pmove.origin[0]) ||
		(ps->pmove.origin[1] != ops->pmove.origin[1]) ||
		(ps->pmove.origin[2] != ops->pmove.origin[2]))
		pflags |= PS_M_ORIGIN;

	if ((ps->pmove.velocity[0] != ops->pmove.velocity[0]) ||
		(ps->pmove.velocity[1] != ops->pmove.velocity[1]) ||
		(ps->pmove.velocity[2] != ops->pmove.velocity[2]))
		pflags |= PS_M_VELOCITY;

	if (ps->pmove.pm_time != ops->pmove.pm_time)
		pflags |= PS_M_TIME;

	if (ps->pmove.pm_flags != ops->pmove.pm_flags)
		pflags |= PS_M_FLAGS;

	if (ps->pmove.gravity != ops->pmove.gravity)
		pflags |= PS_M_GRAVITY;

	if ((ps->pmove.delta_angles[0] != ops->pmove.delta_angles[0]) ||
		(ps->pmove.delta_angles[1] != ops->pmove.delta_angles[1]) ||
		(ps->pmove.delta_angles[2] != ops->pmove.delta_angles[2]))
		pflags |= PS_M_DELTA_ANGLES;

	if ((ps->viewoffset[0] != ops->viewoffset[0]) ||
		(ps->viewoffset[1] != ops->viewoffset[1]) ||
		(ps->viewoffset[2] != ops->viewoffset[2]))
		pflags |= PS_VIEWOFFSET;

	if ((ps->viewangles[0] != ops->viewangles[0]) ||
		(ps->viewangles[1] != ops->viewangles[1]) ||
		(ps->viewangles[2] != ops->viewangles[2]))
		pflags |= PS_VIEWANGLES;

	if ((ps->kick_angles[0] != ops->kick_angles[0]) ||
		(ps->kick_angles[1] != ops->kick_angles[1]) ||
		(ps->kick_angles[2] != ops->kick_angles[2]))
		pflags |= PS_KICKANGLES;

	if ((ps->blend[0] != ops->blend[0]) ||
		(ps->blend[1] != ops->blend[1]) ||
		(ps->blend[2] != ops->blend[2]) ||
		(ps->blend[3] != ops->blend[3]))
		pflags |= PS_BLEND;

	if (ps->fov != ops->fov)
		pflags |= PS_FOV;

	if (ps->rdflags != ops->rdflags)
		pflags |= PS_RDFLAGS;

	if ((ps->gunframe != ops->gunframe) ||
		(ps->gunoffset[0] != ops->gunoffset[0]) ||
		(ps->gunoffset[1] != ops->gunoffset[1]) ||
		(ps->gunoffset[2] != ops->gunoffset[2]) ||
		(ps->gunangles[0] != ops->gunangles[0]) ||
		(ps->gunangles[1] != ops->gunangles[1]) ||
		(ps->gunangles[2] != ops->gunangles[2]))
		pflags |= PS_WEAPONFRAME;

	if (ps->gunindex != ops->gunindex)
		pflags |= PS_WEAPONINDEX;

	MSG_WriteByte(msg, svc_playerinfo);
	MSG_WriteShort(msg, pflags);

	if (pflags & PS_M_TYPE)
		MSG_WriteByte(msg, ps->pmove.pm_type);

	if (pflags & PS_M_ORIGIN)
	{
		MSG_WriteShort(msg, ps->pmove.origin[0]);
		MSG_WriteShort(msg, ps->pmove.origin[1]);
		MSG_WriteShort(msg, ps->pmove.origin[2]);
	}

	if (pflags & PS_M_VELOCITY)
	{
		MSG_WriteShort(msg, ps->pmove.velocity[0]);
		MSG_WriteShort(msg, ps->pmove.velocity[1]);
		MSG_WriteShort(msg, ps->pmove.velocity[2]);
	}

	if (pflags & PS_M_TIME)
		MSG_WriteByte(msg, ps->pmove.pm_time);

	if (pflags & PS_M_FLAGS)
		MSG_WriteByte(msg, ps->pmove.pm_flags);

	if (pflags & PS_M_GRAVITY)
		MSG_WriteShort(msg, ps->pmove.gravity);

	if (pflags & PS_M_DELTA_ANGLES)
	{
		MSG_WriteShort(msg, ps->pmove.delta_angles[0]);
		MSG_WriteShort(msg, ps->pmove.delta_angles[1]);
		MSG_WriteShort(msg, ps->pmove.delta_angles[2]);
	}

	if (pflags & PS_VIEWOFFSET)
	{
		MSG_WriteChar(msg, ps->viewoffset[0] * 4);
		MSG_WriteChar(msg, ps->viewoffset[1] * 4);
		MSG_WriteChar(msg, ps->viewoffset[2] * 4);
	}

	if (pflags & PS_VIEWANGLES)
	{
		MSG_WriteAngle16(msg, ps->viewangles[0]);
		MSG_WriteAngle16(msg, ps->viewangles[1]);
		MSG_WriteAngle16(msg, ps->viewangles[2]);
	}

	if (pflags & PS_KICKANGLES)
	{
		MSG_WriteChar(msg, ps->kick_angles[0] * 4);
		MSG_WriteChar(msg, ps->kick_angles[1] * 4);
		MSG_WriteChar(msg, ps->kick_angles[2] * 4);
	}

	if (pflags & PS_WEAPONINDEX)
		MSG_WriteByte(msg, ps->gunindex);

	if (pflags & PS_WEAPONFRAME)
	{
		MSG_WriteByte(msg, ps->gunframe);
		MSG_WriteChar(msg, ps->gunoffset[0] * 4);
		MSG_WriteChar(msg, ps->gunoffset[1] * 4);
		MSG_WriteChar(msg, ps->gunoffset[2] * 4);
		MSG_WriteChar(msg, ps->gunangles[0] * 4);
		MSG_WriteChar(msg, ps->gunangles[1] * 4);
		MSG_WriteChar(msg, ps->gunangles[2] * 4);
	}

	if (pflags & PS_BLEND)
	{
		MSG_WriteByte(msg, ps->blend[0] * 255);
		MSG_WriteByte(msg, ps->blend[1] * 255);
		MSG_WriteByte(msg, ps->blend[2] * 255);
		MSG_WriteByte(msg, ps->blend[3] * 255);
	}

	if (pflags & PS_FOV)
		MSG_WriteByte(msg, ps->fov);

	if (pflags & PS_RDFLAGS)
		MSG_WriteByte(msg, ps->rdflags);

	statbits = 0u;

	for (i = 0; i < MAX_STATS; i++)
	{
		if (ps->stats[i] != ops->stats[i])
			statbits |= 1u << i;
	}

	MSG_WriteLong(msg, (int)statbits);

	for (i = 0; i < MAX_STATS; i++)
	{
		if (statbits & (1u << i))
			MSG_WriteShort(msg, ps->stats[i]);
	}
}

void
SV_WriteFrameToClient(client_t *client, sizebuf_t *msg)
{
	client_frame_t *frame, *oldframe;
	int lastframe;

	frame = &client->frames[sv.framenum & UPDATE_MASK];

	if (client->lastframe <= 0)
	{
		oldframe = NULL;
		lastframe = -1;
	}
	else if (sv.framenum - client->lastframe >= (UPDATE_BACKUP - 3))
	{
		oldframe = NULL;
		lastframe = -1;
	}
	else
	{
		oldframe = &client->frames[client->lastframe & UPDATE_MASK];
		lastframe = client->lastframe;
	}

	MSG_WriteByte(msg, svc_frame);
	MSG_WriteLong(msg, sv.framenum);
	MSG_WriteLong(msg, lastframe);
	MSG_WriteByte(msg, client->surpressCount);
	client->surpressCount = 0;

	MSG_WriteByte(msg, frame->areabytes);
	SZ_Write(msg, frame->areabits, frame->areabytes);

	SV_WritePlayerstateToClient(oldframe, frame, msg);
	SV_EmitPacketEntities(oldframe, frame, msg);
}

/*
 * Optimized FatPVS calculation for Dreamcast.
 * Uses Sys_BitwiseOr for faster bitvector merging on SH-4.
 */
static void
SV_FatPVS(vec3_t org)
{
	int leafs[64];
	int i, j, count;
	int32_t numInt32s;
	byte *src;
	vec3_t mins, maxs;

	if (!fatpvs_buf) {
		fatpvs_buf = Mem_BufferCreate(hunk_island, "fatpvs", MAX_MAP_LEAFS / 8, TAG_MAP);
		fatpvs = Mem_BufferData(fatpvs_buf);
		Mem_Zero(fatpvs, MAX_MAP_LEAFS / 8);
	}

	for (i = 0; i < 3; i++)
	{
		mins[i] = org[i] - 8;
		maxs[i] = org[i] + 8;
	}

	count = CM_BoxLeafnums(mins, maxs, leafs, 64, NULL);

	if (count < 1)
	{
		Com_Error(ERR_FATAL, "SV_FatPVS: count < 1");
	}

	numInt32s = (CM_NumClusters() + 31) >> 5;

	for (i = 0; i < count; i++)
	{
		leafs[i] = CM_LeafCluster(leafs[i]);
	}

	CPU_Memcpy32(fatpvs, CM_ClusterPVS(leafs[0]), numInt32s << 2);

	for (i = 1; i < count; i++)
	{
		for (j = 0; j < i; j++)
		{
			if (leafs[i] == leafs[j])
				break;
		}

		if (j != i)
			continue;

		src = CM_ClusterPVS(leafs[i]);
		Sys_BitwiseOr((int32_t *)fatpvs, (int32_t *)src, numInt32s);
	}
}

void
SV_BuildClientFrame(client_t *client)
{
	int e, i;
	vec3_t org;
	edict_t *ent;
	edict_t *clent;
	client_frame_t *frame;
	entity_state_t *state;
	int l;
	int clientarea, clientcluster;
	int leafnum;
	byte *clientphs;
	byte *bitvector;
	qboolean clear_events;

	clientphs = NULL;

	/* With a single client and no server demo recording, events can be
	   cleared while walking the edicts here, avoiding the extra full
	   sweep in SV_PrepWorldFrame (edicts are ~600 B apart, so each sweep
	   costs a D-cache line per edict). */
	clear_events = ((int)maxclients->value == 1) && !svs.demofile &&
		(sv.state == ss_game);

	clent = CL_EDICT(client);

	if (!clent->client)
	{
		return;
	}

	frame = &client->frames[sv.framenum & UPDATE_MASK];
	frame->senttime = svs.realtime;

	for (i = 0; i < 3; i++)
	{
		org[i] = clent->client->ps.pmove.origin[i] * 0.125f +
				 clent->client->ps.viewoffset[i];
	}

	leafnum = CM_PointLeafnum(org);
	clientarea = CM_LeafArea(leafnum);
	clientcluster = CM_LeafCluster(leafnum);

	frame->areabytes = CM_WriteAreaBits(frame->areabits, clientarea);
	frame->ps = clent->client->ps;

	SV_FatPVS(org);

	frame->num_entities = 0;
	frame->first_entity = svs.next_client_entities;

	if (clear_events)
	{
		EDICT_NUM(0)->s.event = 0;
	}

	ent = EDICT_NUM(1);

	for (e = 1; e < num_edicts; e++, ent = (edict_t *)((byte *)ent + edict_size))
	{
		if (ent->svflags & SVF_NOCLIENT)
		{
			if (clear_events)
			{
				ent->s.event = 0;
			}
			continue;
		}

		if (!ent->s.modelindex && !ent->s.effects &&
			!ent->s.sound && !ent->s.event)
			continue;

		if (ent != clent)
		{
			/* Same area is always connected; skip the call for the
			   common case. */
			if ((ent->areanum != clientarea) &&
				!CM_AreasConnected(clientarea, ent->areanum))
			{
				if (!ent->areanum2 ||
					!CM_AreasConnected(clientarea, ent->areanum2))
				{
					if (clear_events)
					{
						ent->s.event = 0;
					}
					continue;
				}
			}

			if (ent->s.renderfx & RF_BEAM)
			{
				if (!clientphs)
				{
					clientphs = CM_ClusterPHS(clientcluster);
				}

				l = ent->clusternums[0];

				if (!(clientphs[l >> 3] & (1 << (l & 7))))
				{
					if (clear_events)
					{
						ent->s.event = 0;
					}
					continue;
				}
			}
			else
			{
				bitvector = fatpvs;

				if (ent->num_clusters == -1)
				{
					if (!CM_HeadnodeVisible(ent->headnode, bitvector))
					{
						if (clear_events)
						{
							ent->s.event = 0;
						}
						continue;
					}
				}
				else
				{
					for (i = 0; i < ent->num_clusters; i++)
					{
						l = ent->clusternums[i];

						if (bitvector[l >> 3] & (1 << (l & 7)))
							break;
					}

					if (i == ent->num_clusters)
					{
						if (clear_events)
						{
							ent->s.event = 0;
						}
						continue;
					}
				}

				if (!ent->s.modelindex)
				{
					vec3_t delta;

					VectorSubtract(org, ent->s.origin, delta);

					if (DotProduct(delta, delta) > 400.0f * 400.0f)
					{
						if (clear_events)
						{
							ent->s.event = 0;
						}
						continue;
					}
				}
			}
		}

		state = &svs.client_entities[svs.next_client_entities];

		if (ent->s.number != e)
		{
			Com_DPrintf("FIXING ENT->S.NUMBER!!!\n");
			ent->s.number = e;
		}

		*state = ent->s;

		if (ent->owner == clent)
			state->solid = 0;

		if (clear_events)
		{
			ent->s.event = 0;
		}

		svs.next_client_entities++;
		if (svs.next_client_entities >= svs.num_client_entities)
		{
			svs.next_client_entities = 0;
		}
		frame->num_entities++;
	}

	if (clear_events)
	{
		sv.events_cleared = true;
	}
}

void
SV_RecordDemoMessage(void)
{
	int e;
	edict_t *ent;
	entity_state_t nostate;
	sizebuf_t buf;
	int len;
	static mem_buffer_t demo_msg_buf_handle = NULL;

	if (!svs.demofile)
	{
		return;
	}

	if (!demo_msg_buf_handle)
		demo_msg_buf_handle = Mem_BufferCreateDynamic("sv_demo_msg", 32768, 0, TAG_TEMP);
	byte *buf_data = Mem_BufferData(demo_msg_buf_handle);

	Mem_Zero(&nostate, sizeof(nostate));
	SZ_Init(&buf, buf_data, 32768);

	MSG_WriteByte(&buf, svc_frame);
	MSG_WriteLong(&buf, sv.framenum);

	MSG_WriteByte(&buf, svc_packetentities);

	e = 1;
	ent = EDICT_NUM(e);

	while (e < num_edicts)
	{
		if (ent->inuse && ent->s.number &&
			(ent->s.modelindex || ent->s.effects ||
			 ent->s.sound || ent->s.event) &&
			!(ent->svflags & SVF_NOCLIENT))
		{
			MSG_WriteDeltaEntity(&nostate, &ent->s, &buf, false, true);
		}

		e++;
		ent = EDICT_NUM(e);
	}

	MSG_WriteShort(&buf, 0);

	SZ_Write(&buf, svs.demo_multicast.data, svs.demo_multicast.cursize);
	SZ_Clear(&svs.demo_multicast);

	len = LittleLong(buf.cursize);
	IO_FWrite(&len, 4, 1, svs.demofile);
	IO_FWrite(buf.data, buf.cursize, 1, svs.demofile);
}
