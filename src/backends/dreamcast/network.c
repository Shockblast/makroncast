/*
 * Adaptación para KallistiOS (Dreamcast) usando solo kos/net.h
 * Soporte solo para IPv4 y loopback
 */
#include <kos/net.h>
#include "../../common/header/common.h"
#include <errno.h>
#include <sys/time.h>
#include <sys/select.h>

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

loopback_t loopbacks[2];
int ip_sockets[2];
char *multicast_interface = NULL;
char * NET_ErrorString(void);
int NET_Socket(char *net_interface, int port, netsrc_t type);

// Solo soporte IPv4 y loopback

// Estructura compatible con el estándar de 16 bytes.
// KOS usa 1 byte para family, pero el compilador añade 1 byte de padding.
// Usamos uint16_t para family para asegurar que el puerto esté en el offset 2.
typedef struct {
    uint16_t sin_family; // Offset 0-1 (KOS leerá el byte 0 como 1/AF_INET)
    uint16_t sin_port;   // Offset 2-3
    uint32_t sin_addr;   // Offset 4-7
    char     sin_zero[8]; // Offset 8-15
} qsockaddr_in;

void NetadrToSockadr(netadr_t *a, struct sockaddr_in *s) {
    qsockaddr_in *qs = (qsockaddr_in *)s;
    Mem_Set(qs, 0, sizeof(*qs));
    
    qs->sin_family = AF_INET; // 1 en KOS
    qs->sin_port = a->port;

    if (a->type == NA_BROADCAST) {
        qs->sin_addr = 0xffffffff;
    } else if (a->type == NA_IP) {
        Mem_Copy(&qs->sin_addr, a->ip, 4);
    } else if (a->type == NA_LOOPBACK) {
        qs->sin_addr = htonl(INADDR_LOOPBACK);
    }
}

void SockadrToNetadr(struct sockaddr_in *s, netadr_t *a) {
    qsockaddr_in *qs = (qsockaddr_in *)s;
    Mem_Set(a, 0, sizeof(*a));
    a->type = NA_IP;
    Mem_Copy(a->ip, &qs->sin_addr, 4);
    a->port = qs->sin_port;
}

void NET_Init() {
    /* Initialize local address as Loopback */
    Mem_Set(&net_local_adr, 0, sizeof(net_local_adr));
    net_local_adr.type = NA_LOOPBACK;
    net_local_adr.port = htons(PORT_SERVER);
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
        case NA_LOOPBACK:
            Com_sprintf(s, sizeof(s), "%i.%i.%i.%i", a.ip[0], a.ip[1], a.ip[2], a.ip[3]);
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

qboolean NET_StringToSockaddr(const char *s, struct sockaddr_in *sadr) {
    char copy[128];
    char *addrs, *ports = NULL, *colon;
    int port = 0;
    strcpy(copy, s);
    addrs = copy;
    colon = strchr(copy, ':');
    if (colon) {
        *colon = '\0';
        ports = colon + 1;
        port = atoi(ports);
    }
    Mem_Set(sadr, 0, sizeof(*sadr));
    sadr->sin_family = AF_INET;
    if (!strcmp(addrs, "localhost")) {
        sadr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else {
        sadr->sin_addr.s_addr = inet_addr(addrs);
        if (sadr->sin_addr.s_addr == INADDR_NONE) return false;
    }
    sadr->sin_port = htons(port);
    return true;
}

qboolean NET_StringToAdr(const char *s, netadr_t *a) {
    struct sockaddr_in sadr;
    Mem_Set(a, 0, sizeof(*a));
    if (!strcmp(s, "localhost")) {
        a->type = NA_LOOPBACK;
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
        // Check for 0.0.0.0 too
        if (adr.ip[0] == 0 && adr.ip[1] == 0 && adr.ip[2] == 0 && adr.ip[3] == 0)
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
    Mem_Copy(net_message->data, loop->msgs[i].data, loop->msgs[i].datalen);
    net_message->cursize = loop->msgs[i].datalen;
    
    Mem_Set(net_from, 0, sizeof(*net_from));
    net_from->type = NA_LOOPBACK;
    
    return true;
}

void NET_SendLoopPacket(netsrc_t sock, int length, void *data, netadr_t to) {
    int i;
    loopback_t *loop = &loopbacks[sock ^ 1];
    i = loop->send & (MAX_LOOPBACK - 1);
    loop->send++;
    Mem_Copy(loop->msgs[i].data, data, length);
    loop->msgs[i].datalen = length;
}

qboolean NET_GetPacket(netsrc_t sock, netadr_t *net_from, sizebuf_t *net_message) {
    int ret;
    qsockaddr_in from;
    socklen_t fromlen;
    int net_socket;
    if (NET_GetLoopPacket(sock, net_from, net_message)) return true;
    net_socket = ip_sockets[sock];
    if (!net_socket) return false;
    fromlen = sizeof(from);
    /* Use MSG_DONTWAIT to prevent blocking since we couldn't set non-blocking mode via ioctl */
    ret = recvfrom(net_socket, net_message->data, net_message->maxsize, MSG_DONTWAIT, (struct sockaddr *)&from, &fromlen);
    if (ret == -1) {
        /* In non-blocking mode, EWOULDBLOCK means no data available */
        return false;
    }
    if (ret >= net_message->maxsize) {
        /* Packet too large for buffer, skip it */
        return false;
    }
    net_message->cursize = ret;
    SockadrToNetadr((struct sockaddr_in *)&from, net_from);
    return true;
}

void NET_SendPacket(netsrc_t sock, int length, void *data, netadr_t to) {
    int ret;
    qsockaddr_in addr;
    int net_socket;
    int addr_size = sizeof(qsockaddr_in);
    switch (to.type) {
        case NA_LOOPBACK:
            NET_SendLoopPacket(sock, length, data, to);
            return;
        case NA_BROADCAST:
        case NA_IP:
            net_socket = ip_sockets[sock];
            if (!net_socket) return;
            break;
        default:
            Com_Error(ERR_FATAL, "NET_SendPacket: bad address type");
            return;
    }
    NetadrToSockadr(&to, (struct sockaddr_in *)&addr);
    ret = sendto(net_socket, data, length, 0, (struct sockaddr *)&addr, addr_size);
    if (ret == -1) {
        Com_Printf("NET_SendPacket ERROR: %s to %s\n", NET_ErrorString(), NET_AdrToString(to));
    }
}

void NET_OpenIP(void) {
    cvar_t *port, *ip;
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
    if (!multiplayer) {
        int i;
        for (i = 0; i < 2; i++) {
            if (ip_sockets[i]) {
                close(ip_sockets[i]);
                ip_sockets[i] = 0;
            }
        }
    } else {
        NET_OpenIP();
    }
}

int NET_Socket(char *net_interface, int port, netsrc_t type) {
    int newsocket = 0;
    qsockaddr_in addr;
    int opt = 1;

    Mem_Set(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port == PORT_ANY ? 0 : port);

    if (!net_interface || !net_interface[0] || !Q_stricmp(net_interface, "localhost")) {
        addr.sin_addr = INADDR_ANY;
    } else {
        addr.sin_addr = inet_addr(net_interface);
        if (addr.sin_addr == INADDR_NONE) return 0;
    }

    newsocket = socket(AF_INET, SOCK_DGRAM, 0);
    if (newsocket < 0) {
        Com_Printf("NET_Socket: socket error: %s\n", NET_ErrorString());
        return 0;
    }

    setsockopt(newsocket, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
    setsockopt(newsocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    Com_Printf("NET_Socket: binding to %s:%d (raw:%04X)\n", 
               net_interface ? net_interface : "ANY", port, addr.sin_port);

    if (bind(newsocket, (struct sockaddr *)&addr, sizeof(qsockaddr_in)) < 0) {
        Com_Printf("NET_Socket: bind error on port %d: %s\n", port, NET_ErrorString());
        close(newsocket);
        return 0;
    }

    return newsocket;
}

void NET_Shutdown(void) {
    NET_Config(false);
}

char *NET_ErrorString(void) {
    return strerror(errno);
}

void NET_Sleep(int msec) {
    struct timeval timeout;
    fd_set fdset;
    if (!ip_sockets[NS_SERVER]) return;
    FD_ZERO(&fdset);
    FD_SET(ip_sockets[NS_SERVER], &fdset);
    timeout.tv_sec = msec / 1000;
    timeout.tv_usec = (msec % 1000) * 1000;
    select(ip_sockets[NS_SERVER] + 1, &fdset, NULL, NULL, &timeout);
}

