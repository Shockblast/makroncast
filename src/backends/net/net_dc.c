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
 * Low level network code, based upon the BSD socket api.
 *
 * =======================================================================
 */

/*
 * Makroncast - net_dc.c
 *
 * Adaptation for KallistiOS (Dreamcast) using KOS sockets.
 * IPv4 UDP + loopback only.
 *
 * IMPORTANT: KOS_INIT_FLAGS deliberately omits INIT_NET (see main_dc.c).
 * At boot that avoids BBA/LAN/W5500 probing (which can hang emulators and
 * touch SCIF while a DreamShell SD adapter may be on it) and the blocking
 * DHCP wait. Instead the KOS network stack is initialized lazily, on a
 * background thread, the first time multiplayer is requested (NET_Config
 * true / net_up). Sockets are opened by the main thread once the stack is
 * ready; until then only loopback traffic is available.
 */

#include <kos.h>
#include <kos/net.h>
#include <kos/thread.h>
#include <dc/net/broadband_adapter.h>
#include <dc/net/lan_adapter.h>
#include <dc/net/w5500_adapter.h>
#include <ppp/ppp.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#include "../../common/header/common.h"
#include "../../common/header/memory.h"
#include "../filesystem/header/filesystem.h"

#ifndef INADDR_LOOPBACK
#define INADDR_LOOPBACK 0x7f000001
#endif

netadr_t net_local_adr;

#define LOOPBACK 0x7f000001
#define MAX_LOOPBACK 4

typedef struct {
	byte data[MAX_MSGLEN];
	int datalen;
} loopmsg_t;

typedef struct {
	loopmsg_t msgs[MAX_LOOPBACK];
	int get, send;
} loopback_t;

/* Kept in BSS like the PC backend: 2 x 5.6 KB = 11 KB out of the
 * StaticPool (Global), where the 32 KB loose-SD directory index needs
 * room. The hunk still has ~400 KB of headroom on power2. */
static loopback_t loopbacks[2];
int ip_sockets[2];
char *multicast_interface = NULL;

static cvar_t *net_driver;
static cvar_t *net_modem_number;
static cvar_t *net_modem_blind;
static cvar_t *net_ppp_user;
static cvar_t *net_ppp_pass;
static cvar_t *net_ppp_baud;

typedef enum {
	NET_DC_INIT_NONE = 0,
	NET_DC_INIT_RUNNING,
	NET_DC_INIT_READY,
	NET_DC_INIT_FAILED
} net_dc_init_state_t;

/* Capture cvar values on the main thread before spawning the init thread:
 * cvars can be reallocated from the menu/console while networking comes up. */
typedef struct {
	char driver[16];
	char modem_number[64];
	char ppp_user[32];
	char ppp_pass[32];
	int modem_blind;
	int ppp_baud;
} net_init_cfg_t;

static net_init_cfg_t net_init_cfg;
static volatile int net_init_state = NET_DC_INIT_NONE;
static volatile qboolean net_init_done = false;
static qboolean net_wanted = false;
static qboolean net_stack_ready = false;
static qboolean net_open_tried = false;
static qboolean net_fail_logged = false;
static qboolean net_dev_registered = false;
static kthread_t *net_init_thd = NULL;
static void *net_init_stack = NULL;
static char net_status_msg[128];
static char net_driver_used[16];
static int net_modem_rate = 0;

#define NET_INIT_STACK (16 * 1024)

char *NET_ErrorString(void);
int NET_Socket(char *net_interface, int port, netsrc_t type);
void NET_OpenIP(void);
static void NET_StartInit(void);
static void NET_Maintenance(void);
static void NET_ReapInitThread(void);
static void NET_Up_f(void);
static void NET_Info_f(void);

/* ------------------------------------------------------------------ */
/* Address helpers                                                      */
/* ------------------------------------------------------------------ */

void NetadrToSockadr(netadr_t *a, struct sockaddr_in *s) {
	Mem_Zero(s, sizeof(*s));

	s->sin_family = AF_INET;
	s->sin_port = a->port;

	if (a->type == NA_BROADCAST) {
		s->sin_addr.s_addr = 0xffffffff;
	} else if (a->type == NA_IP) {
		Mem_Copy(&s->sin_addr.s_addr, a->ip, 4);
	} else if (a->type == NA_LOOPBACK) {
		s->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	}
}

void SockadrToNetadr(struct sockaddr_in *s, netadr_t *a) {
	Mem_Zero(a, sizeof(*a));
	a->type = NA_IP;
	Mem_Copy(a->ip, &s->sin_addr.s_addr, 4);
	a->port = s->sin_port;
}

/* Update net_local_adr from the live KOS device (after DHCP/IPCP). */
static void
NET_UpdateLocalAdr(void)
{
	Mem_Zero(&net_local_adr, sizeof(net_local_adr));
	net_local_adr.port = htons(PORT_SERVER);

	if (net_default_dev &&
	    (net_default_dev->ip_addr[0] || net_default_dev->ip_addr[1] ||
	     net_default_dev->ip_addr[2] || net_default_dev->ip_addr[3]))
	{
		net_local_adr.type = NA_IP;
		Mem_Copy(net_local_adr.ip, net_default_dev->ip_addr, 4);
	}
	else
	{
		net_local_adr.type = NA_LOOPBACK;
	}
}

static qboolean
NET_IsDeviceIP(const byte *ip)
{
	if (!net_default_dev)
	{
		return false;
	}

	if (net_default_dev->ip_addr[0] == 0 &&
	    net_default_dev->ip_addr[1] == 0 &&
	    net_default_dev->ip_addr[2] == 0 &&
	    net_default_dev->ip_addr[3] == 0)
	{
		return false;
	}

	return net_default_dev->ip_addr[0] == ip[0] &&
	       net_default_dev->ip_addr[1] == ip[1] &&
	       net_default_dev->ip_addr[2] == ip[2] &&
	       net_default_dev->ip_addr[3] == ip[3];
}

/* ------------------------------------------------------------------ */
/* NET_* public address/string API                                      */
/* ------------------------------------------------------------------ */

void NET_Init(void) {
	Mem_Zero(loopbacks, sizeof(loopbacks));

	/* Initialize local address as Loopback until the stack is up. */
	Mem_Zero(&net_local_adr, sizeof(net_local_adr));
	net_local_adr.type = NA_LOOPBACK;
	net_local_adr.port = htons(PORT_SERVER);

	/* Cvars are registered after config.cfg is executed; KOS/Cvar_Get keeps
	 * any value already set by the config (default_string updated). */
	net_driver       = Cvar_Get("net_driver", "auto", CVAR_ARCHIVE);
	net_modem_number = Cvar_Get("net_modem_number", "", CVAR_ARCHIVE);
	net_modem_blind  = Cvar_Get("net_modem_blind", "0", CVAR_ARCHIVE);
	net_ppp_user     = Cvar_Get("net_ppp_user", "", CVAR_ARCHIVE);
	net_ppp_pass     = Cvar_Get("net_ppp_pass", "", CVAR_ARCHIVE);
	net_ppp_baud     = Cvar_Get("net_ppp_baud", "115200", CVAR_ARCHIVE);

	Cmd_AddCommand("net_up", NET_Up_f);
	Cmd_AddCommand("netinfo", NET_Info_f);
}

qboolean NET_CompareAdr(netadr_t a, netadr_t b) {
	if (a.type != b.type) return false;
	if (a.type == NA_LOOPBACK) return true;
	if (a.type == NA_IP) {
		if ((a.ip[0] == b.ip[0]) && (a.ip[1] == b.ip[1]) &&
			(a.ip[2] == b.ip[2]) && (a.ip[3] == b.ip[3]) && (a.port == b.port))
			return true;
	}
	return false;
}

qboolean NET_CompareBaseAdr(netadr_t a, netadr_t b) {
	if (a.type != b.type) return false;
	if (a.type == NA_LOOPBACK) return true;
	if (a.type == NA_IP) {
		if ((a.ip[0] == b.ip[0]) && (a.ip[1] == b.ip[1]) &&
			(a.ip[2] == b.ip[2]) && (a.ip[3] == b.ip[3]))
			return true;
	}
	return false;
}

char *NET_BaseAdrToString(netadr_t a) {
	static char s[32];
	switch (a.type) {
		case NA_IP:
			Com_sprintf(s, sizeof(s), "%i.%i.%i.%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3]);
			break;
		case NA_LOOPBACK:
			Com_sprintf(s, sizeof(s), "127.0.0.1");
			break;
		case NA_BROADCAST:
			Com_sprintf(s, sizeof(s), "255.255.255.255");
			break;
		default:
			Com_sprintf(s, sizeof(s), "invalid IP address family type");
			break;
	}
	return s;
}

char *NET_AdrToString(netadr_t a) {
	static char s[40];
	const char *base = NET_BaseAdrToString(a);
	Com_sprintf(s, sizeof(s), "%s:%d", base, ntohs(a.port));
	return s;
}

/* Parse "host[:port]". Numeric IPv4 and localhost are resolved without
 * touching the network; hostnames use KOS getaddrinfo()/DNS once the stack
 * is up (KOS getaddrinfo is synchronous and may take ~2s on DNS timeout). */
qboolean NET_StringToSockaddr(const char *s, struct sockaddr_in *sadr) {
	char copy[128];
	char *addrs;
	char *ports;
	char *colon;
	int port = 0;
	struct addrinfo hints;
	struct addrinfo *res;
	struct sockaddr_in *sin;
	int err;

	if (!s || !sadr) return false;
	Q_strlcpy(copy, s, sizeof(copy));
	addrs = copy;
	ports = NULL;
	colon = strchr(copy, ':');
	if (colon) {
		*colon = '\0';
		ports = colon + 1;
		port = atoi(ports);
	}
	if (port < 0 || port > 65535 || !addrs[0]) return false;
	if (colon && !ports[0]) return false;

	Mem_Zero(sadr, sizeof(*sadr));
	sadr->sin_family = AF_INET;
	if (!strcmp(addrs, "localhost")) {
		sadr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		sadr->sin_port = htons(port);
		return true;
	}
	if (inet_aton(addrs, &sadr->sin_addr)) {
		sadr->sin_port = htons(port);
		return true;
	}

	if (!net_stack_ready) return false;

	Mem_Zero(&hints, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	err = getaddrinfo(addrs, NULL, &hints, &res);
	if (err != 0 || !res) return false;

	if (res->ai_addr && res->ai_addrlen >= sizeof(struct sockaddr_in) &&
	    res->ai_family == AF_INET) {
		sin = (struct sockaddr_in *)res->ai_addr;
		Mem_Zero(sadr, sizeof(*sadr));
		sadr->sin_family = AF_INET;
		sadr->sin_addr = sin->sin_addr;
		sadr->sin_port = htons(port);
		freeaddrinfo(res);
		return true;
	}
	freeaddrinfo(res);
	return false;
}

qboolean NET_StringToAdr(const char *s, netadr_t *a) {
	struct sockaddr_in sadr;
	int p;
	if (!s || !a) return false;
	Mem_Zero(a, sizeof(*a));
	if (!strcmp(s, "localhost")) {
		a->type = NA_LOOPBACK;
		return true;
	}
	if (!strncmp(s, "localhost", 9) && s[9] == ':') {
		p = atoi(s + 10);
		if (p <= 0 || p > 65535) return false;
		a->type = NA_LOOPBACK;
		a->port = htons(p);
		return true;
	}
	if (!NET_StringToSockaddr(s, &sadr)) return false;
	SockadrToNetadr(&sadr, a);
	return true;
}

qboolean NET_IsLocalAddress(netadr_t adr) {
	if (adr.type == NA_LOOPBACK)
		return true;
	if (adr.type == NA_IP) {
		if (adr.ip[0] == 127 && adr.ip[1] == 0 && adr.ip[2] == 0 && adr.ip[3] == 1)
			return true;
		/* Check for 0.0.0.0 too */
		if (adr.ip[0] == 0 && adr.ip[1] == 0 && adr.ip[2] == 0 && adr.ip[3] == 0)
			return true;
		if (NET_IsDeviceIP(adr.ip))
			return true;
	}
	return NET_CompareAdr(adr, net_local_adr);
}

qboolean NET_GetLoopPacket(netsrc_t sock, netadr_t *net_from, sizebuf_t *net_message) {
	int i;
	loopback_t *loop = &loopbacks[sock];
	if (loop->send - loop->get > MAX_LOOPBACK) loop->get = loop->send - MAX_LOOPBACK;
	if (loop->get >= loop->send) return false;
	i = loop->get & (MAX_LOOPBACK - 1);
	loop->get++;
	if (loop->msgs[i].datalen > net_message->maxsize) {
		return false;
	}
	Mem_Copy(net_message->data, loop->msgs[i].data, loop->msgs[i].datalen);
	net_message->cursize = loop->msgs[i].datalen;
	
	Mem_Zero(net_from, sizeof(*net_from));
	net_from->type = NA_LOOPBACK;
	
	return true;
}

void NET_SendLoopPacket(netsrc_t sock, int length, void *data, netadr_t to) {
	int i;
	loopback_t *loop = &loopbacks[sock ^ 1];
	if (length < 0 || length > MAX_MSGLEN) {
		return;
	}
	i = loop->send & (MAX_LOOPBACK - 1);
	loop->send++;
	Mem_Copy(loop->msgs[i].data, data, length);
	loop->msgs[i].datalen = length;
}

qboolean NET_GetPacket(netsrc_t sock, netadr_t *net_from, sizebuf_t *net_message) {
	int ret;
	int err;
	struct sockaddr_in from;
	socklen_t fromlen;
	int net_socket;

	NET_Maintenance();

	if (NET_GetLoopPacket(sock, net_from, net_message)) return true;
	net_socket = ip_sockets[sock];
	if (!net_socket) return false;
	fromlen = sizeof(from);
	/* Use MSG_DONTWAIT to prevent blocking since we couldn't set non-blocking mode via ioctl */
	ret = recvfrom(net_socket, net_message->data, net_message->maxsize, MSG_DONTWAIT, (struct sockaddr *)&from, &fromlen);
	if (ret == -1) {
		err = errno;
		if (err != EWOULDBLOCK && err != EAGAIN)
			Com_DPrintf("NET_GetPacket: recvfrom: %s\n", NET_ErrorString());
		return false;
	}
	SockadrToNetadr(&from, net_from);
	if (ret == net_message->maxsize) {
		Com_Printf("Oversize packet from %s\n", NET_AdrToString(*net_from));
		return false;
	}
	net_message->cursize = ret;
	return true;
}

void NET_SendPacket(netsrc_t sock, int length, void *data, netadr_t to) {
	int ret;
	struct sockaddr_in addr;
	int net_socket;
	int addr_size = sizeof(addr);

	NET_Maintenance();

	switch (to.type) {
		case NA_LOOPBACK:
			NET_SendLoopPacket(sock, length, data, to);
			return;
		case NA_BROADCAST:
		case NA_IP:
			net_socket = ip_sockets[sock];
			if (!net_socket) return;
			break;
		case NA_IP6:
		case NA_MULTICAST6:
		case NA_IPX:
		case NA_BROADCAST_IPX:
			/* Unsupported on DC: Q2's server browser unconditionally sends
			 * IPv6 multicast and IPX probes (CL_PingServers_f). Ignore them
			 * instead of aborting the game with ERR_FATAL. */
			return;
		default:
			Com_DPrintf("NET_SendPacket: bad address type %d\n", (int)to.type);
			return;
	}
	NetadrToSockadr(&to, (struct sockaddr_in *)&addr);
	ret = sendto(net_socket, data, length, 0, (struct sockaddr *)&addr, addr_size);
	if (ret == -1) {
		Com_DPrintf("NET_SendPacket ERROR: %s to %s\n", NET_ErrorString(), NET_AdrToString(to));
	}
}

void NET_OpenIP(void) {
	cvar_t *port, *ip;
	if (!net_stack_ready)
		return;
	port = Cvar_Get("port", va("%i", PORT_SERVER), CVAR_NOSET);
	ip = Cvar_Get("ip", "localhost", CVAR_NOSET);
	if (!ip_sockets[NS_SERVER]) {
		ip_sockets[NS_SERVER] = NET_Socket(ip->string, (int)port->value, NS_SERVER);
	}
	if (!ip_sockets[NS_CLIENT]) {
		ip_sockets[NS_CLIENT] = NET_Socket(ip->string, PORT_ANY, NS_CLIENT);
	}
}

void NET_Config(qboolean multiplayer) {
	int i;
	if (!multiplayer) {
		net_wanted = false;
		net_open_tried = false;
		for (i = 0; i < 2; i++) {
			if (ip_sockets[i]) {
				close(ip_sockets[i]);
				ip_sockets[i] = 0;
			}
		}
		return;
	}

	net_wanted = true;
	NET_Maintenance();

	if (net_init_state == NET_DC_INIT_NONE) {
		NET_StartInit();
	} else if (net_init_state == NET_DC_INIT_READY) {
		if (!net_open_tried &&
		    (!ip_sockets[NS_SERVER] || !ip_sockets[NS_CLIENT])) {
			net_open_tried = true;
			NET_OpenIP();
		}
	} else if (net_init_state == NET_DC_INIT_FAILED) {
		if (!net_fail_logged) {
			Com_Printf("NET: network unavailable (%s)\n", net_status_msg);
			net_fail_logged = true;
		}
	}
}

int NET_Socket(char *net_interface, int port, netsrc_t type) {
	int newsocket = 0;
	struct sockaddr_in addr;

	if (port != PORT_ANY && (port < 0 || port > 65535)) {
		Com_Printf("NET_Socket: invalid port %d\n", port);
		return 0;
	}

	Mem_Zero(&addr, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port == PORT_ANY ? 0 : port);

	if (!net_interface || !net_interface[0] || !Q_stricmp(net_interface, "localhost")) {
		addr.sin_addr.s_addr = htonl(INADDR_ANY);
	} else {
		addr.sin_addr.s_addr = inet_addr(net_interface);
		if (addr.sin_addr.s_addr == INADDR_NONE) return 0;
	}

	newsocket = socket(AF_INET, SOCK_DGRAM, 0);
	if (newsocket < 0) {
		Com_Printf("NET_Socket: socket error: %s\n", NET_ErrorString());
		return 0;
	}

	/* KOS UDP does not implement SO_BROADCAST/SO_REUSEADDR (setsockopt
	 * returns ENOPROTOOPT) and has no multi-socket port sharing; broadcast
	 * is handled by KOS net_ipv4_send for 255.255.255.255/device broadcast. */

	Com_Printf("NET_Socket: binding to %s:%d (raw:%04X)\n",
			   net_interface ? net_interface : "ANY", port, ntohs(addr.sin_port));

	if (bind(newsocket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		Com_Printf("NET_Socket: bind error on port %d: %s\n", port, NET_ErrorString());
		close(newsocket);
		return 0;
	}

	return newsocket;
}

void NET_Shutdown(void) {
	int i;
	NET_Config(false);
	for (i = 0; i < 2; i++) {
		ip_sockets[i] = 0;
	}
}

char *NET_ErrorString(void) {
	return strerror(errno);
}

void NET_Sleep(int msec) {
	struct timeval timeout;
	fd_set fdset;

	NET_Maintenance();

	if (!dedicated || !dedicated->value)
		return; /* only dedicated servers park the main loop here */
	if (!ip_sockets[NS_SERVER])
		return;
	FD_ZERO(&fdset);
	FD_SET(ip_sockets[NS_SERVER], &fdset);
	timeout.tv_sec = msec / 1000;
	timeout.tv_usec = (msec % 1000) * 1000;
	select(ip_sockets[NS_SERVER] + 1, &fdset, NULL, NULL, &timeout);
}

/* ------------------------------------------------------------------ */
/* Lazy KOS network stack initialization                                */
/* ------------------------------------------------------------------ */

static int
NET_DC_InitPPP(const char *kind)
{
	const char *number;
	const char *user;
	const char *pass;
	int blind;
#ifndef WITH_SERIAL
	int baud = 0;
#endif
	int rate = 0;

	/* Validate configuration/conflicts before registering ppp_if so a bad
	 * setting can be fixed in the menu and retried without a reboot. */
	if (!Q_stricmp(kind, "modem")) {
		number = net_init_cfg.modem_number;
		if (!number[0]) {
			Q_strlcpy(net_status_msg, "net_modem_number is empty", sizeof(net_status_msg));
			return -1;
		}
		blind = net_init_cfg.modem_blind;
	} else {
		/* Serial PPP: SCIF is shared with a SCIF SD adapter and with
		 * WITH_SERIAL dbgio output; refuse rather than corrupting either. */
#ifdef WITH_SERIAL
		Q_strlcpy(net_status_msg, "serial PPP conflicts with WITH_SERIAL=yes",
			sizeof(net_status_msg));
		return -1;
#else
		if (FS_DC_IsSDOnSCIF()) {
			Q_strlcpy(net_status_msg, "serial PPP conflicts with SD on SCIF",
				sizeof(net_status_msg));
			return -1;
		}
		number = NULL;
		blind = 0;
		baud = net_init_cfg.ppp_baud;
		if (baud <= 0)
			baud = 115200;
#endif
	}

	if (ppp_init() < 0) {
		Q_strlcpy(net_status_msg, "ppp_init failed", sizeof(net_status_msg));
		return -1;
	}
	net_dev_registered = true;
	net_modem_rate = 0;

	if (!Q_stricmp(kind, "modem")) {
		if (ppp_modem_init(number, blind, &rate) < 0) {
			Q_strlcpy(net_status_msg, "modem dial failed", sizeof(net_status_msg));
			return -1;
		}
		net_modem_rate = rate;
		Q_strlcpy(net_driver_used, "modem", sizeof(net_driver_used));
	} else {
#ifndef WITH_SERIAL
		if (ppp_scif_init(baud) < 0) {
			Q_strlcpy(net_status_msg, "ppp_scif_init failed", sizeof(net_status_msg));
			return -1;
		}
		Q_strlcpy(net_driver_used, "scif", sizeof(net_driver_used));
#endif
	}

	user = net_init_cfg.ppp_user;
	pass = net_init_cfg.ppp_pass;
	if (user[0] || pass[0]) {
		if (ppp_set_login(user, pass) < 0) {
			Q_strlcpy(net_status_msg, "ppp_set_login failed", sizeof(net_status_msg));
			return -1;
		}
	}

	if (ppp_connect() < 0) {
		Q_strlcpy(net_status_msg, "ppp_connect failed", sizeof(net_status_msg));
		return -1;
	}

	/* IPCP must have assigned an IPv4 address before net_init(), otherwise
	 * net_init() would start a 60s DHCP broadcast over the PPP link. */
	if (!net_default_dev ||
	    (net_default_dev->ip_addr[0] == 0 &&
	     net_default_dev->ip_addr[1] == 0 &&
	     net_default_dev->ip_addr[2] == 0 &&
	     net_default_dev->ip_addr[3] == 0)) {
		Q_strlcpy(net_status_msg, "PPP link up but no IPv4 address (IPCP)",
			sizeof(net_status_msg));
		return -1;
	}

	if (net_init(0) < 0 && !net_default_dev) {
		Q_strlcpy(net_status_msg, "net_init failed after PPP", sizeof(net_status_msg));
		return -1;
	}
	Q_strlcpy(net_status_msg, "ok", sizeof(net_status_msg));
	return 0;
}

static int
NET_DC_RegisterEth(const char *drv)
{
	qboolean is_auto = (!Q_stricmp(drv, "auto"));

	if (is_auto) {
		/* BBA GAPS probing on emulators without a BBA can hang/crash;
		 * keep emulators opt-in via an explicit net_driver value. */
		if (FS_DC_IsEmulator()) {
			Q_strlcpy(net_status_msg,
				"emulator: hardware probe skipped (set net_driver)",
				sizeof(net_status_msg));
			return -1;
		}
		if (bba_init() == 0) {
			Q_strlcpy(net_driver_used, "bba", sizeof(net_driver_used));
			net_dev_registered = true;
			return 0;
		}
		if (la_init() == 0) {
			Q_strlcpy(net_driver_used, "lan", sizeof(net_driver_used));
			net_dev_registered = true;
			return 0;
		}
		if (FS_DC_IsSDOnSCIF()) {
			Q_strlcpy(net_status_msg,
				"W5500 probe skipped: SD mounted on SCIF",
				sizeof(net_status_msg));
			return -1;
		}
		if (w5500_adapter_init(NULL, true) == 0) {
			Q_strlcpy(net_driver_used, "w5500", sizeof(net_driver_used));
			net_dev_registered = true;
			return 0;
		}
		Q_strlcpy(net_status_msg, "no BBA/LAN/W5500 detected", sizeof(net_status_msg));
		return -1;
	}

	if (!Q_stricmp(drv, "bba")) {
		if (bba_init() != 0) {
			Q_strlcpy(net_status_msg, "BBA not detected", sizeof(net_status_msg));
			return -1;
		}
		Q_strlcpy(net_driver_used, "bba", sizeof(net_driver_used));
		net_dev_registered = true;
		return 0;
	}
	if (!Q_stricmp(drv, "lan")) {
		if (la_init() != 0) {
			Q_strlcpy(net_status_msg, "LAN adapter not detected", sizeof(net_status_msg));
			return -1;
		}
		Q_strlcpy(net_driver_used, "lan", sizeof(net_driver_used));
		net_dev_registered = true;
		return 0;
	}
	if (!Q_stricmp(drv, "w5500")) {
		if (FS_DC_IsSDOnSCIF()) {
			Q_strlcpy(net_status_msg,
				"W5500 probe skipped: SD mounted on SCIF",
				sizeof(net_status_msg));
			return -1;
		}
		if (w5500_adapter_init(NULL, true) != 0) {
			Q_strlcpy(net_status_msg, "W5500 not detected", sizeof(net_status_msg));
			return -1;
		}
		Q_strlcpy(net_driver_used, "w5500", sizeof(net_driver_used));
		net_dev_registered = true;
		return 0;
	}

	Q_strlcpy(net_status_msg, "unknown net_driver value", sizeof(net_status_msg));
	return -1;
}

static int
NET_DC_DoInit(void)
{
	const char *drv = net_init_cfg.driver;
	int rc;

	net_status_msg[0] = '\0';
	net_driver_used[0] = '\0';
	net_dev_registered = false;
	net_modem_rate = 0;

	if (!drv[0] || !Q_stricmp(drv, "none")) {
		Q_strlcpy(net_status_msg, "network disabled (net_driver none)",
			sizeof(net_status_msg));
		return -1;
	}

	if (!Q_stricmp(drv, "modem") || !Q_stricmp(drv, "scif"))
		return NET_DC_InitPPP(drv);

	if (NET_DC_RegisterEth(drv) != 0)
		return -1;

	rc = net_init(0);
	if (rc < 0 && !net_default_dev) {
		Q_strlcpy(net_status_msg, "net_init failed (device start/link)",
			sizeof(net_status_msg));
		return -1;
	}
	if (rc < 0) {
		Q_strlcpy(net_status_msg, "network up, DHCP pending",
			sizeof(net_status_msg));
	} else {
		Q_strlcpy(net_status_msg, "ok", sizeof(net_status_msg));
	}
	return 0;
}

static void *
NET_InitThread(void *param)
{
	int rc;

	(void)param;
	CPU_SetupFPU();

	rc = NET_DC_DoInit();
	if (rc == 0)
		net_init_state = NET_DC_INIT_READY;
	else
		net_init_state = NET_DC_INIT_FAILED;
	net_init_done = true;
	return NULL;
}

static void
NET_StartInit(void)
{
	kthread_attr_t tattr;

	if (net_init_state == NET_DC_INIT_RUNNING ||
	    net_init_state == NET_DC_INIT_READY)
		return;

	if (net_init_thd) {
		if (!net_init_done)
			return;
		/* Failed attempt: reap/free the previous thread first. */
		NET_ReapInitThread();
	}

	/* Snapshot cvars for the worker thread (see net_init_cfg comment). */
	Q_strlcpy(net_init_cfg.driver, net_driver ? net_driver->string : "auto",
		sizeof(net_init_cfg.driver));
	Q_strlcpy(net_init_cfg.modem_number,
		net_modem_number ? net_modem_number->string : "",
		sizeof(net_init_cfg.modem_number));
	Q_strlcpy(net_init_cfg.ppp_user,
		net_ppp_user ? net_ppp_user->string : "",
		sizeof(net_init_cfg.ppp_user));
	Q_strlcpy(net_init_cfg.ppp_pass,
		net_ppp_pass ? net_ppp_pass->string : "",
		sizeof(net_init_cfg.ppp_pass));
	net_init_cfg.modem_blind = (net_modem_blind && net_modem_blind->value) ? 1 : 0;
	net_init_cfg.ppp_baud = net_ppp_baud ? (int)net_ppp_baud->value : 115200;

	net_init_stack = Mem_AllocTagged(NET_INIT_STACK, TAG_SYSTEM);
	if (!net_init_stack) {
		Q_strlcpy(net_status_msg, "no memory for network init stack",
			sizeof(net_status_msg));
		net_init_state = NET_DC_INIT_FAILED;
		net_fail_logged = true;
		Com_Printf("NET: %s\n", net_status_msg);
		return;
	}

	memset(&tattr, 0, sizeof(tattr));
	tattr.create_detached = 0;
	tattr.stack_size = NET_INIT_STACK;
	tattr.stack_ptr  = net_init_stack;
	tattr.prio       = PRIO_DEFAULT;
	tattr.label      = "net-init";

	net_init_done = false;
	net_init_state = NET_DC_INIT_RUNNING;
	net_status_msg[0] = '\0';
	net_driver_used[0] = '\0';
	net_fail_logged = false;
	net_dev_registered = false;

	net_init_thd = thd_create_ex(&tattr, NET_InitThread, NULL);
	if (!net_init_thd) {
		Mem_Free(net_init_stack);
		net_init_stack = NULL;
		Q_strlcpy(net_status_msg, "init thread unavailable", sizeof(net_status_msg));
		net_init_state = NET_DC_INIT_FAILED;
		Com_Printf("NET: %s\n", net_status_msg);
	}
}

static void
NET_ReapInitThread(void)
{
	void *rv = NULL;

	if (!net_init_thd || !net_init_done)
		return;

	thd_join(net_init_thd, &rv);
	net_init_thd = NULL;
	if (net_init_stack) {
		Mem_Free(net_init_stack);
		net_init_stack = NULL;
	}

	if (net_init_state == NET_DC_INIT_READY) {
		net_stack_ready = true;
		net_open_tried = false;
		NET_UpdateLocalAdr();
		if (net_default_dev) {
			Com_Printf("NET: ready (%s) ip=%u.%u.%u.%u\n",
				net_driver_used,
				net_default_dev->ip_addr[0], net_default_dev->ip_addr[1],
				net_default_dev->ip_addr[2], net_default_dev->ip_addr[3]);
		} else {
			Com_Printf("NET: ready (%s)\n", net_driver_used);
		}
		if (net_status_msg[0] && strcmp(net_status_msg, "ok") != 0)
			Com_Printf("NET: %s\n", net_status_msg);
	} else if (net_init_state == NET_DC_INIT_FAILED) {
		Com_Printf("NET: initialization failed: %s\n", net_status_msg);
		net_fail_logged = true;
	}
}

static void
NET_Maintenance(void)
{
	if (net_init_thd && net_init_done)
		NET_ReapInitThread();

	if (net_stack_ready) {
		/* Pick up a DHCP/IPCP address assigned after the init thread
		 * reported ready. */
		if (net_local_adr.type != NA_IP && net_default_dev &&
		    (net_default_dev->ip_addr[0] || net_default_dev->ip_addr[1] ||
		     net_default_dev->ip_addr[2] || net_default_dev->ip_addr[3]))
			NET_UpdateLocalAdr();
	}

	if (net_wanted && net_stack_ready && !net_open_tried &&
	    (!ip_sockets[NS_SERVER] || !ip_sockets[NS_CLIENT])) {
		net_open_tried = true;
		NET_OpenIP();
	}
}

static void
NET_Up_f(void)
{
	const char *drv;

	NET_Maintenance();

	if (net_init_state == NET_DC_INIT_RUNNING) {
		Com_Printf("NET: initialization already running\n");
		return;
	}
	if (net_init_state == NET_DC_INIT_READY) {
		Com_Printf("NET: already up (%s); reboot to change adapter\n",
			net_driver_used);
		return;
	}
	if (net_init_state == NET_DC_INIT_FAILED) {
		if (net_dev_registered) {
			Com_Printf("NET: previous attempt registered a device; reboot to retry\n");
			return;
		}
		net_init_state = NET_DC_INIT_NONE;
		net_init_done = false;
	}

	drv = net_driver ? net_driver->string : "auto";
	net_wanted = true;
	NET_StartInit();
	if (net_init_state == NET_DC_INIT_RUNNING)
		Com_Printf("NET: starting initialization (driver=%s)\n", drv);
	else
		Com_Printf("NET: failed to start initialization (%s)\n", net_status_msg);
}

static void
NET_Info_f(void)
{
	const char *state;
	netif_t *dev;

	NET_Maintenance();

	switch (net_init_state) {
		case NET_DC_INIT_RUNNING: state = "starting"; break;
		case NET_DC_INIT_READY:   state = "ready"; break;
		case NET_DC_INIT_FAILED:  state = "failed"; break;
		default:                  state = "idle"; break;
	}

	Com_Printf("NET: state=%s requested=%s used=%s\n", state,
		net_driver ? net_driver->string : "?", net_driver_used);
	if (net_status_msg[0])
		Com_Printf("NET: status=%s\n", net_status_msg);
	Com_Printf("NET: sockets client=%d server=%d wanted=%d ready=%d\n",
		ip_sockets[NS_CLIENT], ip_sockets[NS_SERVER],
		net_wanted ? 1 : 0, net_stack_ready ? 1 : 0);

	dev = net_default_dev;
	if (dev) {
		Com_Printf("NET: dev=%s ip=%u.%u.%u.%u mask=%u.%u.%u.%u gw=%u.%u.%u.%u dns=%u.%u.%u.%u\n",
			dev->name ? dev->name : "?",
			dev->ip_addr[0], dev->ip_addr[1], dev->ip_addr[2], dev->ip_addr[3],
			dev->netmask[0], dev->netmask[1], dev->netmask[2], dev->netmask[3],
			dev->gateway[0], dev->gateway[1], dev->gateway[2], dev->gateway[3],
			dev->dns[0], dev->dns[1], dev->dns[2], dev->dns[3]);
	}
	if (net_modem_rate > 0)
		Com_Printf("NET: modem rate=%d bps\n", net_modem_rate);
}
