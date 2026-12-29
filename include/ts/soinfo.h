/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	soinfo.h
 *	What the network stack has now, read for the Linux compatibility
 *	layer (design 9.9, 5.10.15)
 *
 *	The interfaces, their addresses, the routes, the neighbours and the
 *	sockets, each read from the stack at the time of the call
 *	(peripheral_kernel/network/netbsd/so_info.c): nothing is kept or
 *	made up here. Each list is a block of its own (*p_list, Kfree; NULL
 *	when there is none) and the call answers how many it holds, or an
 *	error code (E_OBJ: the stack is not running; E_NOSPT: a stack that
 *	cannot tell, lwIP).
 *
 *	An interface has the name Linux programs see (knl_so_lxname): the
 *	interface of the card is eth0, or wlan0 while the card in use is the
 *	Wi-Fi; the loopback is lo; the others keep the stack's names. The
 *	interfaces the stack keeps for itself (the radio under the card's
 *	interface, the simulator's access point) are not listed. Addresses
 *	are in network byte order; families are those of sodef.h (AF_INET,
 *	AF_INET6).
 */

#ifndef __TS_SOINFO_H__
#define __TS_SOINFO_H__

#include <ts/so.h>

/*
 * The stack's TCP counters (TCP_STAT_* of the NetBSD stack), up to n of
 * them in v: how many were put. Weak where it is called (#pragma weak):
 * the stack may not be in the build.
 */
IMPORT INT knl_so_tcp_stats( UD *v, INT n );

#define SO_LXNAME_MAX	16		/* IFNAMSIZ of Linux, the 0 included */

/* Interface flags, Linux's numbers (IFF_* of linux/if.h) */
#define SO_LIF_UP		0x0001
#define SO_LIF_BROADCAST	0x0002
#define SO_LIF_DEBUG		0x0004
#define SO_LIF_LOOPBACK		0x0008
#define SO_LIF_POINTOPOINT	0x0010
#define SO_LIF_RUNNING		0x0040
#define SO_LIF_NOARP		0x0080
#define SO_LIF_PROMISC		0x0100
#define SO_LIF_ALLMULTI		0x0200
#define SO_LIF_MULTICAST	0x1000
#define SO_LIF_LOWER_UP		0x10000

/* The kind of link, Linux's ARPHRD_* */
#define SO_LHW_ETHER		1
#define SO_LHW_LOOPBACK		772
#define SO_LHW_NONE		0xFFFE

/* The state of the link */
#define SO_LINK_UNKNOWN		0
#define SO_LINK_DOWN		1
#define SO_LINK_UP		2

typedef struct {
	INT	index;			/* the stack's interface index */
	char	name[SO_LXNAME_MAX];
	UINT	flags;			/* SO_LIF_* */
	UINT	hwtype;			/* SO_LHW_* */
	INT	link;			/* SO_LINK_* */
	INT	mtu;
	INT	metric;
	INT	alen;			/* bytes of addr (the hardware address), 0 none */
	UB	addr[8];
	UB	brd[8];			/* the link's broadcast address, alen bytes */
	INT	qlen;			/* the room of the queue to send, -1 unknown */
	UD	speed;			/* bit/s, 0 unknown */
	UD	rx_bytes, rx_packets, rx_errors, rx_dropped, rx_mcast;
	UD	tx_bytes, tx_packets, tx_errors, tx_dropped, collisions;
} T_SOLINK;

/* Flags of an address: SO_IF6_* of so.h for IPv6, and these */
#define SO_IFA_FOREVER	0xffffffffU	/* vltime, pltime without an end */

typedef struct {
	INT	index;			/* the interface */
	INT	family;			/* AF_INET or AF_INET6 */
	UB	addr[16];
	INT	plen;			/* the prefix length */
	BOOL	hasbrd;
	UB	brd[16];		/* the broadcast (or the other end's) address */
	UINT	flags;			/* SO_IF6_* */
	UINT	vltime, pltime;		/* seconds left, SO_IFA_FOREVER for none */
} T_SOIFADDR;

/* Flags of a route */
#define SO_RT_UP		0x0001
#define SO_RT_GATEWAY		0x0002
#define SO_RT_HOST		0x0004
#define SO_RT_REJECT		0x0008
#define SO_RT_DYNAMIC		0x0010
#define SO_RT_MODIFIED		0x0020
#define SO_RT_CONNECTED		0x0100	/* the hosts it leads to are on the link */
#define SO_RT_STATIC		0x0800	/* made by a call, not by the stack */
#define SO_RT_BLACKHOLE		0x1000
#define SO_RT_LOCAL		0x4000	/* an address of this machine */
#define SO_RT_BROADCAST		0x8000	/* a broadcast address */

typedef struct {
	INT	family;
	INT	index;			/* the interface it goes out of, 0 none */
	UB	dst[16];
	INT	plen;
	UB	gw[16];			/* SO_RT_GATEWAY */
	BOOL	hassrc;
	UB	src[16];		/* the address of the interface it uses */
	UINT	flags;			/* SO_RT_* */
	UINT	mtu;			/* 0: the interface's */
	UINT	use;			/* packets sent by it */
} T_SOROUTE;

#define SO_NB_VALID		0x0001	/* the link address is known */
#define SO_NB_STATIC		0x0002	/* set by hand, never ends */
#define SO_NB_PROXY		0x0004	/* answered for another machine */

typedef struct {
	INT	family;
	INT	index;
	UB	addr[16];
	INT	alen;
	UB	ll[8];			/* the link address, alen bytes */
	UINT	flags;			/* SO_NB_* */
	UD	expire;			/* when it ends, seconds of the clock since 1970, 0 none */
} T_SONEIGH;

/* A socket of the stack. state: TCP's, as SO_TCPS_* */
#define SO_TCPS_CLOSED		0
#define SO_TCPS_LISTEN		1
#define SO_TCPS_SYN_SENT	2
#define SO_TCPS_SYN_RECEIVED	3
#define SO_TCPS_ESTABLISHED	4
#define SO_TCPS_CLOSE_WAIT	5
#define SO_TCPS_FIN_WAIT_1	6
#define SO_TCPS_CLOSING		7
#define SO_TCPS_LAST_ACK	8
#define SO_TCPS_FIN_WAIT_2	9
#define SO_TCPS_TIME_WAIT	10

typedef struct {
	INT	family;
	INT	proto;			/* IPPROTO_TCP, IPPROTO_UDP, or the raw socket's */
	UB	laddr[16];
	UINT	lport;			/* host byte order */
	UB	faddr[16];
	UINT	fport;
	BOOL	conn;			/* it has a peer */
	INT	state;			/* SO_TCPS_* for TCP */
	UD	rxq, txq;		/* bytes in its buffers to be read, to be sent */
	INT	s;			/* the socket number (so_) it is, -1 one of the stack's own */
	ID	owner;			/* the owner of s (0: the kernel's) */
} T_SOPCB;

IMPORT INT  knl_so_lxname( INT index, char *name );	/* the name of interface index, or E_NOEXS */
IMPORT INT  knl_so_lxindex( CONST char *name );	/* the index of an interface named so, or E_NOEXS */
IMPORT INT  knl_so_links( T_SOLINK **p_list );
IMPORT INT  knl_so_ifaddrs( T_SOIFADDR **p_list );
IMPORT INT  knl_so_routes( INT family, T_SOROUTE **p_list );
IMPORT INT  knl_so_neighs( INT family, T_SONEIGH **p_list );
IMPORT INT  knl_so_pcbs( INT family, INT proto, T_SOPCB **p_list );	/* proto IPPROTO_TCP, _UDP or _RAW */

/*
 * Changes of what the stack has, for the Linux layer's ip, ifconfig and
 * route (peripheral_kernel/network/netbsd/so_ifset.c, design 9.2.4).
 * They last until the stack is told otherwise or the machine starts
 * again: the network's settings are not written. Each answers E_OK or
 * an error code, with the errno of it (sodef.h's numbers) left for
 * knl_so_errno. The caller checks that the process may change the
 * network.
 */
#define SO_RTOP_ADD	1
#define SO_RTOP_DEL	2

/* An address added to interface index (or changed: its mask, broadcast address); brd NULL the stack's */
IMPORT ER   knl_so_addr_add( INT index, INT family, CONST UB *addr, INT plen, CONST UB *brd,
			     UINT vltime, UINT pltime );
IMPORT ER   knl_so_addr_del( INT index, INT family, CONST UB *addr );
IMPORT ER   knl_so_link_up( INT index, BOOL up );		/* the interface up or down */
IMPORT ER   knl_so_link_mtu( INT index, INT mtu );
/* A route added or deleted: family, index (0 any), dst, plen, gw with SO_RT_GATEWAY, SO_RT_BLACKHOLE, SO_RT_REJECT */
IMPORT ER   knl_so_route_chg( INT op, CONST T_SOROUTE *r );

#endif /* __TS_SOINFO_H__ */
