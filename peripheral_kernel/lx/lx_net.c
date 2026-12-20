/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_net.c
 *	The network as a Linux program sees it (design 5.10.13, 5.10.15):
 *	rtnetlink, the ioctls of the interfaces and the files of /proc/net.
 *
 *	All three answer from what the stack has at the time of the call
 *	(include/ts/soinfo.h): the interfaces with the names Linux programs
 *	see (eth0 or wlan0, lo), their addresses, the routes, the neighbours
 *	and the sockets. Nothing is kept here but the answers a netlink
 *	socket has not read yet.
 *
 *	A netlink socket (AF_NETLINK) answers each request the moment it is
 *	sent: the answers go to the socket's queue as datagrams of at most
 *	NL_DGRAM bytes, each holding whole messages, a dump ended by
 *	NLMSG_DONE, an error or an acknowledgement as NLMSG_ERROR.
 *
 *	NETLINK_ROUTE answers RTM_GETLINK, RTM_GETADDR, RTM_GETROUTE (a
 *	dump, or the route to one address) and RTM_GETNEIGH, and makes the
 *	changes of RTM_NEWADDR, RTM_DELADDR, RTM_NEWROUTE, RTM_DELROUTE and
 *	RTM_NEWLINK (up or down, the MTU) in the stack (so_ifset.c). Only
 *	an administrator changes anything: the others are refused with
 *	EPERM, as Linux refuses a process without CAP_NET_ADMIN. A change
 *	lasts until the stack is told otherwise or the machine starts
 *	again; the network's settings are not written, as ip on Linux
 *	writes no file. The groups a socket binds to are taken but nothing
 *	is sent to them.
 *
 *	NETLINK_SOCK_DIAG answers SOCK_DIAG_BY_FAMILY: the TCP, UDP and raw
 *	sockets of IPv4 and IPv6 (inet_diag) as /proc/net/tcp shows them,
 *	every socket of the stack with the inode of the Linux socket over
 *	it, and the AF_UNIX sockets of this layer (unix_diag).
 *
 *	The ioctls of the interfaces read them, and an administrator's set
 *	the address, mask, broadcast address, flags and MTU, and add and
 *	delete routes (SIOCADDRT, SIOCDELRT), as ifconfig and route of
 *	BusyBox use them.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <tm/tmonitor.h>
#include <ts/so.h>
#include <ts/soinfo.h>

/* The stack's answers; absent (lwIP) they are not there, and there is nothing to show */
IMPORT INT	knl_so_links( T_SOLINK **p_list ) __attribute__((weak));
IMPORT INT	knl_so_ifaddrs( T_SOIFADDR **p_list ) __attribute__((weak));
IMPORT INT	knl_so_routes( INT family, T_SOROUTE **p_list ) __attribute__((weak));
IMPORT INT	knl_so_neighs( INT family, T_SONEIGH **p_list ) __attribute__((weak));
IMPORT INT	knl_so_pcbs( INT family, INT proto, T_SOPCB **p_list ) __attribute__((weak));
IMPORT ER	knl_so_addr_add( INT index, INT family, CONST UB *addr, INT plen, CONST UB *brd,
				 UINT vltime, UINT pltime ) __attribute__((weak));
IMPORT ER	knl_so_addr_del( INT index, INT family, CONST UB *addr ) __attribute__((weak));
IMPORT ER	knl_so_link_up( INT index, BOOL up ) __attribute__((weak));
IMPORT ER	knl_so_link_mtu( INT index, INT mtu ) __attribute__((weak));
IMPORT ER	knl_so_route_chg( INT op, CONST T_SOROUTE *r ) __attribute__((weak));
IMPORT INT	knl_so_tcp_stats( UD *v, INT n ) __attribute__((weak));
IMPORT INT	knl_so_count( INT *p_room ) __attribute__((weak));

#define LX_ENOBUFS	105
#define LX_EADDRINUSE	98
#define LX_EADDRNOTAVAIL 99
#define LX_ECONNREFUSED	111
#define LX_ENETUNREACH	101

/* ---------------------------------------------------------------- what the stack has */

LOCAL INT links_of( T_SOLINK **p )	{ *p = NULL; return ( knl_so_links != NULL ) ? knl_so_links(p) : 0; }
LOCAL INT addrs_of( T_SOIFADDR **p )	{ *p = NULL; return ( knl_so_ifaddrs != NULL ) ? knl_so_ifaddrs(p) : 0; }
LOCAL INT routes_of( INT f, T_SOROUTE **p ) { *p = NULL; return ( knl_so_routes != NULL ) ? knl_so_routes(f, p) : 0; }
LOCAL INT neighs_of( INT f, T_SONEIGH **p ) { *p = NULL; return ( knl_so_neighs != NULL ) ? knl_so_neighs(f, p) : 0; }
LOCAL INT pcbs_of( INT f, INT pr, T_SOPCB **p ) { *p = NULL; return ( knl_so_pcbs != NULL ) ? knl_so_pcbs(f, pr, p) : 0; }

LOCAL void lfree( void *p )
{
	if ( p != NULL ) Kfree(p);
}

/* The interface of index in l (n of them), NULL for none */
LOCAL T_SOLINK *link_at( T_SOLINK *l, INT n, INT index )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( l[i].index == index ) return &l[i];
	}
	return NULL;
}

LOCAL T_SOLINK *link_named( T_SOLINK *l, INT n, CONST char *name )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( knl_strcmp(l[i].name, name) == 0 ) return &l[i];
	}
	return NULL;
}

/* Whether the calling process acts for an administrator */
LOCAL BOOL admin( void )
{
	return knl_ob_is_admin(knl_ob_crd_of(ts_get_pid()));
}

/* Linux's scope of an address: host, link or universe (RT_SCOPE_*) */
LOCAL UB addr_scope( INT family, CONST UB *a )
{
	INT	i;

	if ( family == AF_INET ) return ( a[0] == 127 ) ? 254 : 0;
	for ( i = 0; i < 15 && a[i] == 0; i++ ) ;
	if ( i == 15 && a[15] == 1 ) return 254;		/* ::1 */
	if ( a[0] == 0xfe && ( a[1] & 0xc0 ) == 0x80 ) return 253;
	return 0;
}

/* ---------------------------------------------------------------- netlink: the messages */

#define NL_DGRAM	4096		/* the most bytes of a datagram of answers */
#define NL_QMAX		( 256 * 1024 )	/* the most bytes waiting to be read */

#define NLMSG_NOOP	1
#define NLMSG_ERROR	2
#define NLMSG_DONE	3
#define NLM_F_REQUEST	0x01
#define NLM_F_MULTI	0x02
#define NLM_F_ACK	0x04
#define NLM_F_DUMP	0x300
#define NLM_F_CAPPED	0x100

#define RTM_NEWLINK	16
#define RTM_GETLINK	18
#define RTM_NEWADDR	20
#define RTM_GETADDR	22
#define RTM_NEWROUTE	24
#define RTM_GETROUTE	26
#define RTM_NEWNEIGH	28
#define RTM_GETNEIGH	30

#define IFLA_ADDRESS	1
#define IFLA_BROADCAST	2
#define IFLA_IFNAME	3
#define IFLA_MTU	4
#define IFLA_STATS	7
#define IFLA_TXQLEN	13
#define IFLA_OPERSTATE	16
#define IFLA_LINKMODE	17
#define IFLA_STATS64	23

#define IFA_ADDRESS	1
#define IFA_LOCAL	2
#define IFA_LABEL	3
#define IFA_BROADCAST	4
#define IFA_CACHEINFO	6
#define IFA_FLAGS	8

#define RTA_DST		1
#define RTA_OIF		4
#define RTA_GATEWAY	5
#define RTA_PREFSRC	7
#define RTA_TABLE	15

#define NDA_DST		1
#define NDA_LLADDR	2

typedef struct {
	UW	len;
	UH	type, flags;
	UW	seq, pid;
} NLHDR;

/* The answers being made: messages one after another */
typedef struct {
	UB	*p;
	INT	len, cap;
	BOOL	bad;			/* no room could be had */
	UW	seq, pid;		/* of the request answered */
} NLV;

LOCAL void *v_more( NLV *v, INT k )
{
	UB	*q;
	INT	c;

	if ( v->bad ) return NULL;
	if ( v->len + k > v->cap ) {
		c = ( v->cap > 0 ) ? v->cap * 2 : 2048;
		while ( c < v->len + k ) c *= 2;
		q = (UB *)Kmalloc((SZ)c);
		if ( q == NULL ) {
			v->bad = TRUE;
			return NULL;
		}
		if ( v->p != NULL ) {
			knl_memcpy(q, v->p, (SZ)v->len);
			Kfree(v->p);
		}
		v->p = q;
		v->cap = c;
	}
	q = v->p + v->len;
	knl_memset(q, 0, (SZ)k);
	v->len += k;
	return q;
}

#define AL4(n)	( ( (n) + 3 ) & ~3 )

/* A message begun: its header, then the fixed part (len bytes of fix); where it starts */
LOCAL INT m_begin( NLV *v, UH type, UH flags, CONST void *fix, INT len )
{
	INT	at = v->len;
	NLHDR	*h = (NLHDR *)v_more(v, (INT)sizeof(NLHDR));
	UB	*q;

	if ( h == NULL ) return at;
	h->type = type;
	h->flags = flags;
	h->seq = v->seq;
	h->pid = v->pid;
	q = (UB *)v_more(v, AL4(len));
	if ( q != NULL && len > 0 ) knl_memcpy(q, fix, (SZ)len);
	return at;
}

LOCAL void m_attr( NLV *v, UH type, CONST void *data, INT len )
{
	UB	*q = (UB *)v_more(v, AL4(4 + len));

	if ( q == NULL ) return;
	*(UH *)q = (UH)( 4 + len );
	*(UH *)( q + 2 ) = type;
	if ( len > 0 ) knl_memcpy(q + 4, data, (SZ)len);
}

LOCAL void m_u32( NLV *v, UH type, UW x )	{ m_attr(v, type, &x, 4); }
LOCAL void m_u8( NLV *v, UH type, UB x )	{ m_attr(v, type, &x, 1); }

LOCAL void m_end( NLV *v, INT at )
{
	if ( !v->bad ) ( (NLHDR *)( v->p + at ) )->len = (UW)( v->len - at );
}

/* NLMSG_ERROR answering request h: err 0 an acknowledgement; the request's header alone goes back */
LOCAL void m_error( NLV *v, CONST NLHDR *h, INT err )
{
	struct {
		INT	error;
		NLHDR	req;
	} e;
	INT	at;

	e.error = err;
	e.req = *h;
	at = m_begin(v, NLMSG_ERROR, NLM_F_CAPPED, &e, (INT)sizeof(e));	/* the request's header alone follows */
	m_end(v, at);
}

LOCAL void m_done( NLV *v )
{
	INT	z = 0, at = m_begin(v, NLMSG_DONE, NLM_F_MULTI, &z, 4);

	m_end(v, at);
}

/* ---------------------------------------------------------------- netlink: the answers */

/* Linux's operational state: UP 6, DOWN 2, UNKNOWN 0 */
LOCAL UB operstate( CONST T_SOLINK *k )
{
	if ( ( k->flags & SO_LIF_UP ) == 0 || k->link == SO_LINK_DOWN ) return 2;
	return ( k->link == SO_LINK_UP ) ? 6 : 0;
}

LOCAL void link_msg( NLV *v, CONST T_SOLINK *k, UH flags )
{
	struct {
		UB	family, pad;
		UH	type;
		INT	index;
		UW	flags, change;
	} ifi;
	UD	s64[24];
	UW	s32[24];
	INT	at, i;

	knl_memset(&ifi, 0, sizeof(ifi));
	ifi.type = (UH)k->hwtype;
	ifi.index = k->index;
	ifi.flags = k->flags;
	at = m_begin(v, RTM_NEWLINK, flags, &ifi, (INT)sizeof(ifi));
	m_attr(v, IFLA_IFNAME, k->name, (INT)knl_strlen(k->name) + 1);
	if ( k->qlen >= 0 ) m_u32(v, IFLA_TXQLEN, (UW)k->qlen);
	m_u8(v, IFLA_OPERSTATE, operstate(k));
	m_u8(v, IFLA_LINKMODE, 0);
	m_u32(v, IFLA_MTU, (UW)k->mtu);
	if ( k->alen > 0 ) {
		m_attr(v, IFLA_ADDRESS, k->addr, k->alen);
		m_attr(v, IFLA_BROADCAST, k->brd, k->alen);
	}
	knl_memset(s64, 0, sizeof(s64));
	s64[0] = k->rx_packets;
	s64[1] = k->tx_packets;
	s64[2] = k->rx_bytes;
	s64[3] = k->tx_bytes;
	s64[4] = k->rx_errors;
	s64[5] = k->tx_errors;
	s64[6] = k->rx_dropped;
	s64[7] = k->tx_dropped;
	s64[8] = k->rx_mcast;
	s64[9] = k->collisions;
	for ( i = 0; i < 24; i++ ) s32[i] = (UW)s64[i];
	m_attr(v, IFLA_STATS, s32, (INT)sizeof(s32));
	m_attr(v, IFLA_STATS64, s64, (INT)sizeof(s64));
	m_end(v, at);
}

/* Linux's IFA_F_* of an address */
#define IFA_F_TEMPORARY		0x01
#define IFA_F_DADFAILED		0x08
#define IFA_F_DEPRECATED	0x20
#define IFA_F_TENTATIVE		0x40
#define IFA_F_PERMANENT		0x80

/* Whether the address came from the network (DHCP, the routers) rather than the settings */
LOCAL BOOL addr_dynamic( CONST T_SOIFADDR *a, CONST T_SOLINK *k )
{
	if ( a->family == AF_INET6 ) {
		return (BOOL)( ( a->flags & ( SO_IF6_AUTOCONF | SO_IF6_TEMPORARY ) ) != 0 || a->vltime != SO_IFA_FOREVER );
	}
	if ( k == NULL || ( k->flags & SO_LIF_LOOPBACK ) != 0 || !so_dhcp_on() ) return FALSE;
	{
		/* DHCP's is the card's first address; one an administrator added beside it is permanent */
		UW	first = 0;

		if ( so_getifaddr(&first, NULL, NULL) < E_OK ) return FALSE;
		return (BOOL)( a->addr[0] == (UB)first && a->addr[1] == (UB)( first >> 8 )
			    && a->addr[2] == (UB)( first >> 16 ) && a->addr[3] == (UB)( first >> 24 ) );
	}
}

LOCAL void addr_msg( NLV *v, CONST T_SOIFADDR *a, CONST T_SOLINK *k )
{
	struct {
		UB	family, plen, flags, scope;
		UW	index;
	} ifa;
	UW	ci[4], f = 0;
	INT	at, alen = ( a->family == AF_INET ) ? 4 : 16;
	BOOL	p2p;

	if ( a->family == AF_INET6 ) {
		if ( a->flags & SO_IF6_TEMPORARY )	f |= IFA_F_TEMPORARY;
		if ( a->flags & SO_IF6_DUPLICATED )	f |= IFA_F_DADFAILED;
		if ( a->flags & SO_IF6_DEPRECATED )	f |= IFA_F_DEPRECATED;
		if ( a->flags & SO_IF6_TENTATIVE )	f |= IFA_F_TENTATIVE;
	}
	if ( !addr_dynamic(a, k) ) f |= IFA_F_PERMANENT;
	ifa.family = (UB)a->family;
	ifa.plen = (UB)a->plen;
	ifa.flags = (UB)f;
	ifa.scope = addr_scope(a->family, a->addr);
	ifa.index = (UW)a->index;
	at = m_begin(v, RTM_NEWADDR, NLM_F_MULTI, &ifa, (INT)sizeof(ifa));
	/*
	 * The stack's second address is the broadcast address of an
	 * interface of IFF_BROADCAST and the peer's of a point-to-point
	 * one: Linux's IFA_BROADCAST, or its IFA_ADDRESS beside IFA_LOCAL
	 */
	p2p = (BOOL)( k != NULL && ( k->flags & SO_LIF_POINTOPOINT ) && a->hasbrd );
	m_attr(v, IFA_ADDRESS, p2p ? a->brd : a->addr, alen);
	if ( a->family == AF_INET ) {
		m_attr(v, IFA_LOCAL, a->addr, alen);
		if ( k != NULL ) m_attr(v, IFA_LABEL, k->name, (INT)knl_strlen(k->name) + 1);
		if ( a->hasbrd && k != NULL && ( k->flags & SO_LIF_BROADCAST ) ) m_attr(v, IFA_BROADCAST, a->brd, alen);
	}
	ci[0] = a->pltime;
	ci[1] = a->vltime;
	ci[2] = ci[3] = 0;			/* when it was made, updated: not kept by the stack */
	m_attr(v, IFA_CACHEINFO, ci, (INT)sizeof(ci));
	m_u32(v, IFA_FLAGS, f);
	m_end(v, at);
}

#define RT_TABLE_MAIN	254
#define RT_TABLE_LOCAL	255
#define RTN_UNICAST	1
#define RTN_LOCAL	2
#define RTN_BROADCAST	3
#define RTN_MULTICAST	5
#define RTN_BLACKHOLE	6
#define RTN_UNREACHABLE	7
#define RTPROT_REDIRECT	1
#define RTPROT_KERNEL	2
#define RTPROT_STATIC	4
#define RTPROT_RA	9
#define RTPROT_DHCP	16

LOCAL BOOL multicast( INT family, CONST UB *a )
{
	return (BOOL)( ( family == AF_INET ) ? ( ( a[0] & 0xf0 ) == 0xe0 ) : ( a[0] == 0xff ) );
}

/*
 * The table of a route, Linux's: the local one for this machine's own
 * addresses, the loopback, multicast. A route that throws away or
 * refuses goes out of the loopback in the stack, yet is the main
 * table's, as Linux keeps one made by ip route add blackhole
 */
LOCAL UB route_table( CONST T_SOROUTE *r, CONST T_SOLINK *k )
{
	if ( ( r->flags & ( SO_RT_LOCAL | SO_RT_BROADCAST ) ) == 0 && ( r->flags & ( SO_RT_BLACKHOLE | SO_RT_REJECT ) ) != 0 ) {
		return RT_TABLE_MAIN;
	}
	if ( ( r->flags & ( SO_RT_LOCAL | SO_RT_BROADCAST ) ) != 0 || multicast(r->family, r->dst)
	  || ( k != NULL && ( k->flags & SO_LIF_LOOPBACK ) != 0 ) ) {
		return RT_TABLE_LOCAL;
	}
	return RT_TABLE_MAIN;
}

LOCAL UB route_type( CONST T_SOROUTE *r )
{
	if ( r->flags & SO_RT_LOCAL )		return RTN_LOCAL;
	if ( r->flags & SO_RT_BROADCAST )	return RTN_BROADCAST;
	if ( multicast(r->family, r->dst) )	return RTN_MULTICAST;
	if ( r->flags & SO_RT_BLACKHOLE )	return RTN_BLACKHOLE;
	if ( r->flags & SO_RT_REJECT )		return RTN_UNREACHABLE;
	return RTN_UNICAST;
}

/* Who made the route: the stack for a link of its own, DHCP or the routers for a default route they gave */
LOCAL UB route_proto( CONST T_SOROUTE *r, CONST T_SOLINK *k )
{
	if ( r->flags & SO_RT_DYNAMIC ) return RTPROT_REDIRECT;
	if ( ( r->flags & SO_RT_GATEWAY ) == 0 && ( r->flags & SO_RT_STATIC ) == 0 ) return RTPROT_KERNEL;
	if ( ( r->flags & SO_RT_GATEWAY ) != 0 && r->plen == 0 && k != NULL && ( k->flags & SO_LIF_LOOPBACK ) == 0 ) {
		if ( r->family == AF_INET && so_dhcp_on() ) return RTPROT_DHCP;
		if ( r->family == AF_INET6 && ( so_getip6() & SO_IP6_MODE ) == SO_IP6_AUTO ) return RTPROT_RA;
	}
	return RTPROT_STATIC;
}

LOCAL void route_msg( NLV *v, CONST T_SOROUTE *r, CONST T_SOLINK *k, UH flags, CONST UB *dst, INT plen )
{
	struct {
		UB	family, dlen, slen, tos, table, proto, scope, type;
		UW	flags;
	} rtm;
	INT	at, alen = ( r->family == AF_INET ) ? 4 : 16;
	UB	type = route_type(r);

	knl_memset(&rtm, 0, sizeof(rtm));
	rtm.family = (UB)r->family;
	rtm.dlen = (UB)plen;
	rtm.table = route_table(r, k);
	rtm.proto = route_proto(r, k);
	rtm.type = type;
	rtm.scope = ( type == RTN_LOCAL ) ? 254
		  : ( ( r->flags & SO_RT_GATEWAY ) != 0 || type == RTN_BLACKHOLE || type == RTN_UNREACHABLE ) ? 0 : 253;
	if ( dst != r->dst ) rtm.flags = 0x200;		/* RTM_F_CLONED: the route to one address */
	at = m_begin(v, RTM_NEWROUTE, flags, &rtm, (INT)sizeof(rtm));
	m_u32(v, RTA_TABLE, rtm.table);
	if ( plen > 0 ) m_attr(v, RTA_DST, dst, alen);
	if ( ( r->flags & SO_RT_GATEWAY ) == 0 && type == RTN_UNICAST && r->hassrc ) m_attr(v, RTA_PREFSRC, r->src, alen);
	if ( type == RTN_BLACKHOLE || type == RTN_UNREACHABLE ) {
		m_end(v, at);			/* no gateway nor device: nothing goes out */
		return;
	}
	if ( r->flags & SO_RT_GATEWAY ) m_attr(v, RTA_GATEWAY, r->gw, alen);
	if ( k != NULL ) m_u32(v, RTA_OIF, (UW)k->index);
	m_end(v, at);
}

#define NUD_INCOMPLETE	0x01
#define NUD_REACHABLE	0x02
#define NUD_PERMANENT	0x80
#define NTF_PROXY	0x08

LOCAL void neigh_msg( NLV *v, CONST T_SONEIGH *e )
{
	struct {
		UB	family, pad1;
		UH	pad2;
		INT	index;
		UH	state;
		UB	flags, type;
	} nd;
	INT	at;

	knl_memset(&nd, 0, sizeof(nd));
	nd.family = (UB)e->family;
	nd.index = e->index;
	nd.state = ( e->flags & SO_NB_STATIC ) ? NUD_PERMANENT : ( e->flags & SO_NB_VALID ) ? NUD_REACHABLE : NUD_INCOMPLETE;
	nd.flags = ( e->flags & SO_NB_PROXY ) ? NTF_PROXY : 0;
	nd.type = RTN_UNICAST;
	at = m_begin(v, RTM_NEWNEIGH, NLM_F_MULTI, &nd, (INT)sizeof(nd));
	m_attr(v, NDA_DST, e->addr, ( e->family == AF_INET ) ? 4 : 16);
	if ( e->flags & SO_NB_VALID ) m_attr(v, NDA_LLADDR, e->ll, e->alen);
	m_end(v, at);
}

/* The family a dump asks for (the first byte of what follows the header), 0 all */
LOCAL INT req_family( CONST NLHDR *h )
{
	return ( h->len > sizeof(NLHDR) ) ? ( (CONST UB *)( h + 1 ) )[0] : 0;
}

/* The attribute type of the request (after fixlen bytes of its fixed part), NULL for none; its length in *p_len */
LOCAL CONST UB *req_attr( CONST NLHDR *h, INT fixlen, UH type, INT *p_len )
{
	CONST UB	*p = (CONST UB *)( h + 1 ) + AL4(fixlen), *end = (CONST UB *)h + h->len;
	UH		l;

	while ( p + 4 <= end ) {
		l = *(CONST UH *)p;
		if ( l < 4 || p + l > end ) break;
		if ( *(CONST UH *)( p + 2 ) == type ) {
			*p_len = l - 4;
			return p + 4;
		}
		p += AL4(l);
	}
	return NULL;
}

LOCAL void do_getlink( NLV *v, CONST NLHDR *h )
{
	T_SOLINK	*l, *k = NULL;
	CONST UB	*nm;
	char		name[SO_LXNAME_MAX];
	INT		n, i, len, index = 0;

	n = links_of(&l);
	if ( n < 0 ) n = 0;
	if ( ( h->flags & NLM_F_DUMP ) == NLM_F_DUMP ) {
		for ( i = 0; i < n; i++ ) link_msg(v, &l[i], NLM_F_MULTI);
		m_done(v);
		lfree(l);
		return;
	}
	if ( h->len >= sizeof(NLHDR) + 16 ) index = ( (CONST INT *)( h + 1 ) )[1];
	if ( index > 0 ) {
		k = link_at(l, n, index);
	} else if ( ( nm = req_attr(h, 16, IFLA_IFNAME, &len) ) != NULL && len > 0 && len < SO_LXNAME_MAX + 1 ) {
		knl_memset(name, 0, sizeof(name));
		knl_memcpy(name, nm, (SZ)( ( len < SO_LXNAME_MAX ) ? len : SO_LXNAME_MAX - 1 ));
		k = link_named(l, n, name);
	}
	if ( k == NULL ) {
		m_error(v, h, -LX_ENODEV);
	} else {
		link_msg(v, k, 0);
		if ( h->flags & NLM_F_ACK ) m_error(v, h, 0);
	}
	lfree(l);
}

LOCAL void do_getaddr( NLV *v, CONST NLHDR *h )
{
	T_SOIFADDR	*a;
	T_SOLINK	*l;
	INT		na, nl, i, fam = req_family(h);

	if ( ( h->flags & NLM_F_DUMP ) != NLM_F_DUMP ) {
		m_error(v, h, -LX_EOPNOTSUPP);
		return;
	}
	nl = links_of(&l);
	if ( nl < 0 ) nl = 0;
	na = addrs_of(&a);
	for ( i = 0; i < na; i++ ) {
		if ( fam == 0 || fam == a[i].family ) addr_msg(v, &a[i], link_at(l, nl, a[i].index));
	}
	m_done(v);
	lfree(a);
	lfree(l);
}

/* The longest prefix of the main table of family that holds dst, -1 for none */
LOCAL INT route_for( T_SOROUTE *r, INT n, T_SOLINK *l, INT nl, CONST UB *dst )
{
	INT	i, b, best = -1;
	BOOL	in;

	for ( i = 0; i < n; i++ ) {
		if ( route_table(&r[i], link_at(l, nl, r[i].index)) != RT_TABLE_MAIN ) continue;
		in = TRUE;
		for ( b = 0; b < r[i].plen && in; b++ ) {
			in = (BOOL)( ( ( dst[b / 8] ^ r[i].dst[b / 8] ) & ( 0x80 >> ( b % 8 ) ) ) == 0 );
		}
		if ( in && ( best < 0 || r[i].plen > r[best].plen ) ) best = i;
	}
	return best;
}

LOCAL void do_getroute( NLV *v, CONST NLHDR *h )
{
	T_SOROUTE	*r;
	T_SOLINK	*l;
	CONST UB	*d;
	UB		dst[16];
	INT		fams[2] = { AF_INET, AF_INET6 }, nl, nr, i, j, len, fam = req_family(h), best;

	nl = links_of(&l);
	if ( nl < 0 ) nl = 0;
	if ( ( h->flags & NLM_F_DUMP ) == NLM_F_DUMP ) {
		for ( j = 0; j < 2; j++ ) {
			if ( fam != 0 && fam != fams[j] ) continue;
			nr = routes_of(fams[j], &r);
			for ( i = 0; i < nr; i++ ) {
				route_msg(v, &r[i], link_at(l, nl, r[i].index), NLM_F_MULTI, r[i].dst, r[i].plen);
			}
			lfree(r);
		}
		m_done(v);
		lfree(l);
		return;
	}
	/* the route to one address (ip route get) */
	d = req_attr(h, 12, RTA_DST, &len);
	if ( ( fam != AF_INET && fam != AF_INET6 ) || d == NULL || len != ( ( fam == AF_INET ) ? 4 : 16 ) ) {
		m_error(v, h, -LX_EINVAL);
		lfree(l);
		return;
	}
	knl_memset(dst, 0, sizeof(dst));
	knl_memcpy(dst, d, (SZ)len);
	nr = routes_of(fam, &r);
	best = ( nr > 0 ) ? route_for(r, nr, l, nl, dst) : -1;
	if ( best < 0 ) {
		m_error(v, h, -101);			/* ENETUNREACH */
	} else {
		route_msg(v, &r[best], link_at(l, nl, r[best].index), 0, dst, len * 8);
		if ( h->flags & NLM_F_ACK ) m_error(v, h, 0);
	}
	lfree(r);
	lfree(l);
}

LOCAL void do_getneigh( NLV *v, CONST NLHDR *h )
{
	T_SONEIGH	*e;
	INT		fams[2] = { AF_INET, AF_INET6 }, n, i, j, fam = req_family(h);

	if ( ( h->flags & NLM_F_DUMP ) != NLM_F_DUMP ) {
		m_error(v, h, -LX_EOPNOTSUPP);
		return;
	}
	for ( j = 0; j < 2; j++ ) {
		if ( fam != 0 && fam != fams[j] ) continue;
		n = neighs_of(fams[j], &e);
		for ( i = 0; i < n; i++ ) neigh_msg(v, &e[i]);
		lfree(e);
	}
	m_done(v);
}

/* ---------------------------------------------------------------- netlink: the changes */

#define RTM_DELLINK	17
#define RTM_SETLINK	19
#define RTM_DELADDR	21
#define RTM_DELROUTE	25

#define NLM_F_REPLACE	0x100
#define NLM_F_EXCL	0x200
#define NLM_F_CREATE	0x400

#define RTA_MULTIPATH	9
#define RTA_VIA		18

#define RTN_PROHIBIT	8

#define IFLA_MASTER	10
#define IFLA_LINKINFO	18
#define IFLA_NET_NS_PID	19
#define IFLA_NET_NS_FD	28
#define IFLA_PROP_LIST	52
#define IFLA_ALT_IFNAME	53

/* The flags of an interface Linux lets be changed that the stack is not asked to change */
#define LIF_NOCHG	( SO_LIF_DEBUG | 0x0020 | SO_LIF_NOARP | SO_LIF_PROMISC | SO_LIF_ALLMULTI \
			| SO_LIF_MULTICAST | 0x8000 )

IMPORT INT	knl_so_errno( void ) __attribute__((weak));

LOCAL INT alen_of( INT family )
{
	return ( family == AF_INET ) ? 4 : 16;
}

LOCAL BOOL same( CONST UB *a, CONST UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether the bits of a (n bytes) after the first plen are all 0 */
LOCAL BOOL masked( CONST UB *a, INT plen, INT n )
{
	INT	b;

	for ( b = plen; b < n * 8; b++ ) {
		if ( a[b / 8] & ( 0x80 >> ( b % 8 ) ) ) return FALSE;
	}
	return TRUE;
}

/* The errno of a change the stack refused with er: the one it left, else the nearest to er */
LOCAL BINT chg_err( ER er )
{
	INT	e;

	if ( er >= E_OK ) return 0;
	e = ( knl_so_errno != NULL ) ? knl_so_errno() : 0;
	if ( e > 0 ) return -(BINT)e;
	switch ( er ) {
	  case E_NOSPT:	return -LX_EOPNOTSUPP;
	  case E_PAR:	return -LX_EINVAL;
	  case E_NOMEM:	return -LX_ENOMEM;
	  case E_OBJ:	return -LX_ENODEV;
	  default:	return knl_lx_errno(er);
	}
}

/* Whether interface index is one Linux programs see */
LOCAL BOOL link_there( INT index )
{
	T_SOLINK	*l;
	INT		n = links_of(&l);
	BOOL		r = (BOOL)( n > 0 && link_at(l, n, index) != NULL );

	lfree(l);
	return r;
}

/* The address of family on interface index among a (n of them), NULL for none */
LOCAL T_SOIFADDR *addr_find( T_SOIFADDR *a, INT n, INT index, INT family, CONST UB *addr )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i].index == index && a[i].family == family && same(a[i].addr, addr, alen_of(family)) ) {
			return &a[i];
		}
	}
	return NULL;
}

/*
 * An address put on interface index, or changed (its prefix length,
 * broadcast address, lifetimes) when chg and it is there already: 0 or
 * -errno, EEXIST for one there already that is not to be changed
 */
LOCAL BINT addr_set( INT index, INT family, CONST UB *addr, INT plen, CONST UB *brd, UINT vl, UINT pl,
		     BOOL chg )
{
	T_SOIFADDR	*a;
	INT		n;
	BOOL		there;

	if ( knl_so_addr_add == NULL ) return -LX_EOPNOTSUPP;
	n = addrs_of(&a);
	there = (BOOL)( n > 0 && addr_find(a, n, index, family, addr) != NULL );
	lfree(a);
	if ( there && !chg ) return -LX_EEXIST;
	return chg_err(knl_so_addr_add(index, family, addr, plen, brd, vl, pl));
}

/* An address taken off interface index: 0 or -errno, EADDRNOTAVAIL for one not there */
LOCAL BINT addr_drop( INT index, INT family, CONST UB *addr )
{
	if ( knl_so_addr_del == NULL ) return -LX_EOPNOTSUPP;
	return chg_err(knl_so_addr_del(index, family, addr));
}

/* The answer to a change: its error, or the acknowledgement asked for */
LOCAL void m_ack( NLV *v, CONST NLHDR *h, BINT r )
{
	if ( r < 0 ) {
		m_error(v, h, (INT)r);
	} else if ( h->flags & NLM_F_ACK ) {
		m_error(v, h, 0);
	}
}

/*
 * RTM_NEWADDR, RTM_DELADDR: struct ifaddrmsg and IFA_LOCAL (else
 * IFA_ADDRESS), IFA_BROADCAST, IFA_CACHEINFO (the lifetimes of IPv6).
 * As Linux, an address there already is EEXIST unless the
 * request replaces (ip addr change, replace), and the one deleted must
 * have the prefix length asked for when IFA_ADDRESS names it.
 */
LOCAL void do_addr( NLV *v, CONST NLHDR *h, BOOL del )
{
	CONST UB	*fix = (CONST UB *)( h + 1 ), *loc, *adr, *brd, *ci;
	T_SOIFADDR	*a, *f;
	INT		na, len, llen = 0, alen, fam, plen, index;
	UINT		vl = 0, pl = 0;
	UB		addr[16];
	BINT		r;

	if ( h->len < sizeof(NLHDR) + 8 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	fam = fix[0];
	plen = fix[1];
	knl_memcpy(&index, fix + 4, 4);
	if ( fam != AF_INET && fam != AF_INET6 ) {
		m_error(v, h, -97);			/* EAFNOSUPPORT */
		return;
	}
	alen = alen_of(fam);
	if ( plen > alen * 8 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	if ( !link_there(index) ) {
		m_error(v, h, -LX_ENODEV);
		return;
	}
	loc = req_attr(h, 8, IFA_LOCAL, &llen);
	adr = req_attr(h, 8, IFA_ADDRESS, &len);
	if ( adr != NULL && len != alen ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	if ( loc == NULL ) {
		loc = adr;
		llen = len;
	}
	if ( loc == NULL || llen != alen ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	knl_memset(addr, 0, sizeof(addr));
	knl_memcpy(addr, loc, (SZ)alen);
	if ( del ) {
		na = addrs_of(&a);
		f = ( na > 0 ) ? addr_find(a, na, index, fam, addr) : NULL;
		r = ( f == NULL || ( adr != NULL && f->plen != plen ) ) ? -LX_EADDRNOTAVAIL : 0;
		lfree(a);
		if ( r == 0 ) r = addr_drop(index, fam, addr);
		m_ack(v, h, r);
		return;
	}
	brd = ( fam == AF_INET ) ? req_attr(h, 8, IFA_BROADCAST, &len) : NULL;
	if ( brd != NULL && len != 4 ) brd = NULL;
	if ( ( ci = req_attr(h, 8, IFA_CACHEINFO, &len) ) != NULL && len >= 8 ) {
		knl_memcpy(&pl, ci, 4);			/* ifa_prefered, ifa_valid */
		knl_memcpy(&vl, ci + 4, 4);
		if ( vl == 0 || pl > vl ) {
			m_error(v, h, -LX_EINVAL);
			return;
		}
	}
	/*
	 * IFA_F_NODAD (ip's nodad) is not kept: NetBSD takes no IN6_IFF_NODAD
	 * from outside the stack, so a new IPv6 address is checked for a
	 * duplicate on the link and tentative until then, as without nodad
	 */
	r = addr_set(index, fam, addr, plen, brd, vl, pl, (BOOL)( ( h->flags & NLM_F_REPLACE ) != 0 ));
	m_ack(v, h, r);
}

/* The route of the main table of r's family to r's destination and prefix length, copied to *p; FALSE none */
LOCAL BOOL route_find( CONST T_SOROUTE *want, T_SOROUTE *p )
{
	T_SOROUTE	*r;
	T_SOLINK	*l;
	INT		n, nl, i;
	BOOL		found = FALSE;

	nl = links_of(&l);
	if ( nl < 0 ) nl = 0;
	n = routes_of(want->family, &r);
	for ( i = 0; i < n; i++ ) {
		if ( r[i].plen != want->plen || !same(r[i].dst, want->dst, alen_of(want->family)) ) continue;
		if ( ( r[i].flags & ( SO_RT_LOCAL | SO_RT_BROADCAST ) ) != 0 ) continue;
		if ( route_table(&r[i], link_at(l, nl, r[i].index)) != RT_TABLE_MAIN ) continue;
		*p = r[i];
		found = TRUE;
		break;
	}
	lfree(r);
	lfree(l);
	return found;
}

/*
 * A route added or deleted (op SO_RTOP_*): 0 or -errno. To add one
 * where there is one to the same place is EEXIST, unless it replaces:
 * the one there is taken away first (and put back if the new one is
 * refused). The one deleted must go through the gateway and out of the
 * interface the request names, else ESRCH, as Linux answers.
 */
LOCAL BINT route_set( INT op, CONST T_SOROUTE *r, BOOL replace )
{
	T_SOROUTE	old;
	BOOL		there;
	BINT		e;
	INT		alen = alen_of(r->family);

	if ( knl_so_route_chg == NULL ) return -LX_EOPNOTSUPP;
	if ( !masked(r->dst, r->plen, alen) ) return -LX_EINVAL;
	there = route_find(r, &old);
	if ( op == SO_RTOP_DEL ) {
		if ( !there ) return -LX_ESRCH;
		if ( ( r->flags & SO_RT_GATEWAY ) != 0
		  && ( ( old.flags & SO_RT_GATEWAY ) == 0 || !same(old.gw, r->gw, alen) ) ) return -LX_ESRCH;
		if ( r->index != 0 && old.index != r->index ) return -LX_ESRCH;
		return chg_err(knl_so_route_chg(SO_RTOP_DEL, &old));
	}
	if ( r->index == 0 && ( r->flags & ( SO_RT_GATEWAY | SO_RT_BLACKHOLE | SO_RT_REJECT ) ) == 0 ) {
		return -LX_ENODEV;			/* to a link, but of no interface */
	}
	if ( there ) {
		if ( !replace ) return -LX_EEXIST;
		e = chg_err(knl_so_route_chg(SO_RTOP_DEL, &old));
		if ( e < 0 ) return e;
	}
	e = chg_err(knl_so_route_chg(SO_RTOP_ADD, r));
	if ( e < 0 && there ) (void)knl_so_route_chg(SO_RTOP_ADD, &old);
	return e;
}

/*
 * RTM_NEWROUTE, RTM_DELROUTE: struct rtmsg and RTA_DST, RTA_GATEWAY,
 * RTA_OIF, RTA_TABLE. The stack has one table, Linux's main: a route of
 * another table, by its source or its TOS, through several paths, or of
 * a kind other than unicast, blackhole, unreachable and prohibit is
 * EOPNOTSUPP. RTA_PRIORITY, RTA_PREFSRC and RTA_METRICS are taken but
 * not kept: the stack keeps no metric, and its source is the
 * interface's.
 */
LOCAL void do_route( NLV *v, CONST NLHDR *h, BOOL del )
{
	CONST UB	*fix = (CONST UB *)( h + 1 ), *d, *g, *o, *t;
	T_SOROUTE	rt;
	INT		len, alen, table;
	UB		type;

	if ( h->len < sizeof(NLHDR) + 12 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	knl_memset(&rt, 0, sizeof(rt));
	rt.family = fix[0];
	if ( rt.family != AF_INET && rt.family != AF_INET6 ) {
		m_error(v, h, -97);			/* EAFNOSUPPORT */
		return;
	}
	alen = alen_of(rt.family);
	rt.plen = fix[1];
	table = fix[4];
	type = fix[7];
	if ( ( t = req_attr(h, 12, RTA_TABLE, &len) ) != NULL && len == 4 ) knl_memcpy(&table, t, 4);
	if ( rt.plen > alen * 8 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	if ( ( table != 0 && table != RT_TABLE_MAIN ) || fix[2] != 0 || fix[3] != 0
	  || req_attr(h, 12, RTA_MULTIPATH, &len) != NULL || req_attr(h, 12, RTA_VIA, &len) != NULL ) {
		m_error(v, h, -LX_EOPNOTSUPP);
		return;
	}
	switch ( type ) {
	  case 0: case RTN_UNICAST:	break;
	  case RTN_BLACKHOLE:		rt.flags |= SO_RT_BLACKHOLE; break;
	  case RTN_UNREACHABLE:
	  case RTN_PROHIBIT:		rt.flags |= SO_RT_REJECT; break;
	  default:
		m_error(v, h, -LX_EOPNOTSUPP);
		return;
	}
	if ( del ) rt.flags = 0;			/* a deletion is of whatever kind is there */
	if ( ( d = req_attr(h, 12, RTA_DST, &len) ) != NULL ) {
		if ( len != alen ) {
			m_error(v, h, -LX_EINVAL);
			return;
		}
		knl_memcpy(rt.dst, d, (SZ)alen);
	} else if ( rt.plen != 0 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	if ( ( g = req_attr(h, 12, RTA_GATEWAY, &len) ) != NULL ) {
		if ( len != alen ) {
			m_error(v, h, -LX_EINVAL);
			return;
		}
		knl_memcpy(rt.gw, g, (SZ)alen);
		rt.flags |= SO_RT_GATEWAY;
	}
	if ( ( o = req_attr(h, 12, RTA_OIF, &len) ) != NULL && len == 4 ) {
		knl_memcpy(&rt.index, o, 4);
		if ( !link_there(rt.index) ) {
			m_error(v, h, -LX_ENODEV);
			return;
		}
	}
	m_ack(v, h, route_set(del ? SO_RTOP_DEL : SO_RTOP_ADD, &rt, (BOOL)( ( h->flags & NLM_F_REPLACE ) != 0
						  && ( h->flags & NLM_F_EXCL ) == 0 )));
}

/* The next attribute of a request after p (NULL: the first), after fixlen bytes of its fixed part; NULL none */
LOCAL CONST UB *attr_next( CONST NLHDR *h, INT fixlen, CONST UB *p, UH *p_type, INT *p_len )
{
	CONST UB	*end = (CONST UB *)h + h->len;
	UH		l;

	p = ( p == NULL ) ? (CONST UB *)( h + 1 ) + AL4(fixlen) : p + AL4(*(CONST UH *)p);
	if ( p + 4 > end ) return NULL;
	l = *(CONST UH *)p;
	if ( l < 4 || p + l > end ) return NULL;
	*p_type = *(CONST UH *)( p + 2 ) & 0x3fff;	/* NLA_F_NESTED, NLA_F_NET_BYTEORDER left out */
	*p_len = l - 4;
	return p;
}

/*
 * RTM_NEWLINK, RTM_SETLINK of an interface there: up or down
 * (ifi_flags under ifi_change, as Linux combines them) and IFLA_MTU.
 * Making an interface (NLM_F_CREATE of one not there), renaming one,
 * and its hardware address, queue, master or namespace are EOPNOTSUPP,
 * as are the flags other than IFF_UP the stack is not asked to change.
 */
LOCAL void do_link( NLV *v, CONST NLHDR *h )
{
	CONST UB	*fix = (CONST UB *)( h + 1 ), *p = NULL, *nm;
	T_SOLINK	*l, *k = NULL;
	char		name[SO_LXNAME_MAX];
	INT		n, index, len, mtu = 0;
	UINT		fl, ch, nf;
	UH		type;
	BINT		r = 0;

	if ( h->len < sizeof(NLHDR) + 16 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	knl_memcpy(&index, fix + 4, 4);
	knl_memcpy(&fl, fix + 8, 4);
	knl_memcpy(&ch, fix + 12, 4);
	n = links_of(&l);
	if ( n < 0 ) n = 0;
	nm = req_attr(h, 16, IFLA_IFNAME, &len);
	knl_memset(name, 0, sizeof(name));
	if ( nm != NULL && len > 0 ) knl_memcpy(name, nm, (SZ)( ( len < SO_LXNAME_MAX ) ? len : SO_LXNAME_MAX - 1 ));
	if ( index > 0 ) {
		k = link_at(l, n, index);
	} else if ( nm != NULL ) {
		k = link_named(l, n, name);
	}
	if ( k == NULL ) {
		r = ( h->flags & NLM_F_CREATE ) ? -LX_EOPNOTSUPP : -LX_ENODEV;
	} else if ( ( h->flags & ( NLM_F_CREATE | NLM_F_EXCL ) ) == ( NLM_F_CREATE | NLM_F_EXCL ) ) {
		r = -LX_EEXIST;				/* ip link add of a name there */
	}
	while ( r == 0 && ( p = attr_next(h, 16, p, &type, &len) ) != NULL ) {
		switch ( type ) {
		  case IFLA_IFNAME:
			if ( index > 0 && knl_strcmp(name, k->name) != 0 ) r = -LX_EOPNOTSUPP;	/* renamed */
			break;
		  case IFLA_MTU:
			if ( len != 4 ) r = -LX_EINVAL; else knl_memcpy(&mtu, p + 4, 4);
			break;
		  case IFLA_ADDRESS: case IFLA_BROADCAST: case IFLA_MASTER: case IFLA_TXQLEN:
		  case IFLA_LINKINFO: case IFLA_NET_NS_PID: case IFLA_NET_NS_FD: case IFLA_PROP_LIST:
		  case IFLA_ALT_IFNAME:
			r = -LX_EOPNOTSUPP;
			break;
		}
	}
	nf = k != NULL ? k->flags : 0;
	if ( r == 0 && ( fl != 0 || ch != 0 ) ) {
		nf = ( ch != 0 ) ? ( ( fl & ch ) | ( k->flags & ~ch ) ) : fl;
		if ( ( nf ^ k->flags ) & LIF_NOCHG ) r = -LX_EOPNOTSUPP;
	}
	if ( r == 0 && mtu != 0 && mtu != k->mtu ) {
		r = ( mtu < 0 ) ? -LX_EINVAL : ( knl_so_link_mtu == NULL ) ? -LX_EOPNOTSUPP
		  : chg_err(knl_so_link_mtu(k->index, mtu));
	}
	if ( r == 0 && ( ( nf ^ k->flags ) & SO_LIF_UP ) != 0 ) {
		r = ( knl_so_link_up == NULL ) ? -LX_EOPNOTSUPP
		  : chg_err(knl_so_link_up(k->index, (BOOL)( ( nf & SO_LIF_UP ) != 0 )));
	}
	lfree(l);
	m_ack(v, h, r);
}

LOCAL void diag_request( NLV *v, CONST NLHDR *h );

#define NETLINK_SOCK_DIAG	4

/* One request of a socket of protocol proto: its answers onto v */
LOCAL void nl_request( NLV *v, CONST NLHDR *h, INT proto )
{
	if ( ( h->flags & NLM_F_REQUEST ) == 0 || h->type < 16 ) return;	/* NLMSG_NOOP, answers: nothing to do */
	v->seq = h->seq;
	if ( proto == NETLINK_SOCK_DIAG ) {
		diag_request(v, h);
		return;
	}
	switch ( h->type ) {
	  case RTM_GETLINK:	do_getlink(v, h); return;
	  case RTM_GETADDR:	do_getaddr(v, h); return;
	  case RTM_GETROUTE:	do_getroute(v, h); return;
	  case RTM_GETNEIGH:	do_getneigh(v, h); return;
	}
	/* RTM_NEW*, RTM_DEL*, RTM_SET* (type % 4 != 2) change something: an administrator's alone */
	if ( ( h->type & 3 ) != 2 && !admin() ) {
		m_error(v, h, -LX_EPERM);
		return;
	}
	switch ( h->type ) {
	  case RTM_NEWADDR:	do_addr(v, h, FALSE); return;
	  case RTM_DELADDR:	do_addr(v, h, TRUE); return;
	  case RTM_NEWROUTE:	do_route(v, h, FALSE); return;
	  case RTM_DELROUTE:	do_route(v, h, TRUE); return;
	  case RTM_NEWLINK:
	  case RTM_SETLINK:	do_link(v, h); return;
	}
	m_error(v, h, -LX_EOPNOTSUPP);			/* a link deleted, neighbours, rules, a GET of what is not answered */
}

/* ---------------------------------------------------------------- netlink: the socket */

typedef struct nldg {
	struct nldg	*next;
	INT		len;
	UB		d[];
} NLDG;

struct lxnl {
	struct lxnl	*next;		/* on the list of every one, for the port numbers */
	INT		proto;
	UW		pid;		/* its port, 0 not bound yet */
	UW		groups;
	NLDG		*head, *tail;	/* the answers not read yet */
	INT		qbytes;
	BOOL		lost;		/* answers were dropped for want of room: ENOBUFS once */
	INT		rcvbuf, sndbuf;
	UW		opt[16];	/* SOL_NETLINK options as set, read back as they were */
};

LOCAL struct lxnl *nl_all = NULL;
LOCAL ID	nl_mtx = 0;
LOCAL UW	nl_auto = 0;

LOCAL void nl_lk( void )
{
	if ( __atomic_load_n(&nl_mtx, __ATOMIC_ACQUIRE) <= 0 ) {
		T_CMTX	cm;
		ID	id, none = 0;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		id = tk_cre_mtx(&cm);
		if ( id > 0 && !__atomic_compare_exchange_n(&nl_mtx, &none, id, FALSE,
							    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			(void)tk_del_mtx(id);
		}
	}
	(void)tk_loc_mtx(nl_mtx, TMO_FEVR);
}

LOCAL void nl_ulk( void )
{
	(void)tk_unl_mtx(nl_mtx);
}

#define NETLINK_ROUTE	0

/* A netlink socket of protocol proto (NETLINK_ROUTE, NETLINK_SOCK_DIAG): NULL with *p_err */
EXPORT struct lxnl *knl_lx_nl_new( INT proto, BINT *p_err )
{
	struct lxnl *nl;

	if ( proto != NETLINK_ROUTE && proto != NETLINK_SOCK_DIAG ) {
		*p_err = -93;				/* EPROTONOSUPPORT */
		return NULL;
	}
	nl = (struct lxnl *)Kmalloc(sizeof(*nl));
	if ( nl == NULL ) {
		*p_err = -LX_ENOMEM;
		return NULL;
	}
	knl_memset(nl, 0, sizeof(*nl));
	nl->proto = proto;
	nl->rcvbuf = nl->sndbuf = 212992;		/* what the queue may hold, as net.core.rmem_default says on Linux */
	nl_lk();
	nl->next = nl_all;
	nl_all = nl;
	nl_ulk();
	return nl;
}

EXPORT void knl_lx_nl_free( struct lxnl *nl )
{
	struct lxnl **pp;
	NLDG	*d;

	nl_lk();
	for ( pp = &nl_all; *pp != NULL; pp = &(*pp)->next ) {
		if ( *pp == nl ) {
			*pp = nl->next;
			break;
		}
	}
	nl_ulk();
	while ( ( d = nl->head ) != NULL ) {
		nl->head = d->next;
		Kfree(d);
	}
	Kfree(nl);
}

/* Whether port pid is another socket's (under the lock) */
LOCAL BOOL pid_taken( struct lxnl *me, UW pid )
{
	struct lxnl *p;

	for ( p = nl_all; p != NULL; p = p->next ) {
		if ( p != me && p->pid == pid ) return TRUE;
	}
	return FALSE;
}

/* A port given: the process's number for its first socket, as Linux gives it, else one counted down from -4096 */
LOCAL void nl_autobind( struct lxnl *nl )
{
	UW	pid;

	if ( nl->pid != 0 ) return;
	pid = (UW)ts_get_pid();
	while ( pid == 0 || pid_taken(nl, pid) ) pid = (UW)( -4096 - (INT)( nl_auto++ ) );
	nl->pid = pid;
}

/* bind: struct sockaddr_nl (family, pad, pid, groups) of len bytes in sa */
EXPORT BINT knl_lx_nl_bind( struct lxnl *nl, CONST UB *sa, UINT len )
{
	UW	pid, groups;
	BINT	r = 0;

	if ( len < 12 ) return -LX_EINVAL;
	knl_memcpy(&pid, sa + 4, 4);
	knl_memcpy(&groups, sa + 8, 4);
	nl_lk();
	if ( pid != 0 && nl->pid != 0 && nl->pid != pid ) {
		r = -LX_EINVAL;
	} else if ( pid != 0 && pid_taken(nl, pid) ) {
		r = -LX_EADDRINUSE;
	} else if ( pid != 0 ) {
		nl->pid = pid;
	} else {
		nl_autobind(nl);
	}
	if ( r == 0 ) nl->groups = groups;
	nl_ulk();
	return r;
}

/* getsockname: its struct sockaddr_nl into sa (12 bytes) */
EXPORT void knl_lx_nl_name( struct lxnl *nl, UB *sa )
{
	UH	fam = 16;

	knl_memset(sa, 0, 12);
	knl_memcpy(sa, &fam, 2);
	knl_memcpy(sa + 4, &nl->pid, 4);
	knl_memcpy(sa + 8, &nl->groups, 4);
}

/* The answers of v onto the queue, in datagrams of whole messages */
LOCAL void nl_queue( struct lxnl *nl, NLV *v )
{
	INT	at = 0, end, k;
	NLDG	*d;

	while ( at < v->len ) {
		for ( end = at; end < v->len; end += k ) {
			k = AL4((INT)( (NLHDR *)( v->p + end ) )->len);
			if ( k < (INT)sizeof(NLHDR) ) k = v->len - end;
			if ( end > at && end + k - at > NL_DGRAM ) break;
		}
		if ( nl->qbytes + ( end - at ) > NL_QMAX || nl->qbytes + ( end - at ) > nl->rcvbuf ) {
			nl->lost = TRUE;
			return;
		}
		d = (NLDG *)Kmalloc(sizeof(NLDG) + (SZ)( end - at ));
		if ( d == NULL ) {
			nl->lost = TRUE;
			return;
		}
		d->next = NULL;
		d->len = end - at;
		knl_memcpy(d->d, v->p + at, (SZ)d->len);
		if ( nl->tail != NULL ) nl->tail->next = d; else nl->head = d;
		nl->tail = d;
		nl->qbytes += d->len;
		at = end;
	}
}

/*
 * A datagram sent to the kernel (len bytes at buf, to port dst): each
 * request in it answered. The bytes taken, or -errno.
 */
EXPORT BINT knl_lx_nl_send( struct lxnl *nl, CONST UB *buf, SZ len, UW dst )
{
	NLV		v;
	CONST NLHDR	*h;
	SZ		at;

	if ( dst != 0 ) return -LX_ECONNREFUSED;	/* to another socket: none answers here */
	knl_memset(&v, 0, sizeof(v));
	nl_lk();
	nl_autobind(nl);
	v.pid = nl->pid;
	nl_ulk();
	for ( at = 0; at + (SZ)sizeof(NLHDR) <= len; at += AL4(h->len) ) {
		h = (CONST NLHDR *)( buf + at );
		if ( h->len < sizeof(NLHDR) || at + h->len > len ) break;
		nl_request(&v, h, nl->proto);
	}
	nl_lk();
	if ( v.bad ) {
		nl->lost = TRUE;
	} else if ( v.len > 0 ) {
		nl_queue(nl, &v);
	}
	nl_ulk();
	if ( v.p != NULL ) Kfree(v.p);
	return (BINT)len;
}

/*
 * The next datagram into buf (room bytes): the bytes it has (more than
 * room when cut: *p_trunc then), -EAGAIN for none, -ENOBUFS once after
 * answers were dropped. peek leaves it there.
 */
EXPORT BINT knl_lx_nl_recv( struct lxnl *nl, UB *buf, SZ room, BOOL peek, BOOL *p_trunc )
{
	NLDG	*d;
	BINT	r;

	*p_trunc = FALSE;
	nl_lk();
	if ( nl->lost ) {
		nl->lost = FALSE;
		nl_ulk();
		return -LX_ENOBUFS;
	}
	d = nl->head;
	if ( d == NULL ) {
		nl_ulk();
		return -LX_EAGAIN;
	}
	r = d->len;
	knl_memcpy(buf, d->d, (SZ)( ( d->len < room ) ? d->len : room ));
	*p_trunc = (BOOL)( d->len > room );
	if ( !peek ) {
		nl->head = d->next;
		if ( nl->head == NULL ) nl->tail = NULL;
		nl->qbytes -= d->len;
		Kfree(d);
	}
	nl_ulk();
	return r;
}

/* Whether a datagram (or an error) waits to be read */
EXPORT BOOL knl_lx_nl_ready( struct lxnl *nl )
{
	return (BOOL)( __atomic_load_n(&nl->head, __ATOMIC_ACQUIRE) != NULL || nl->lost );
}

/* The bytes of the next datagram (FIONREAD) */
EXPORT INT knl_lx_nl_next( struct lxnl *nl )
{
	INT	n;

	nl_lk();
	n = ( nl->head != NULL ) ? nl->head->len : 0;
	nl_ulk();
	return n;
}

#define LSOL_SOCKET	1
#define LSOL_NETLINK	270

/* setsockopt: the sizes of the buffers and the options of SOL_NETLINK, taken as said */
EXPORT BINT knl_lx_nl_setopt( struct lxnl *nl, INT level, INT name, INT val )
{
	if ( level == LSOL_SOCKET ) {
		switch ( name ) {
		  case 7: case 32:	nl->sndbuf = ( val > 0 ) ? val * 2 : 0; return 0;	/* SO_SNDBUF(FORCE): doubled, as Linux */
		  case 8: case 33:	nl->rcvbuf = ( val > 0 ) ? val * 2 : 0; return 0;	/* SO_RCVBUF(FORCE) */
		  case 2: case 16: case 15: return 0;		/* SO_REUSEADDR, SO_PASSCRED, SO_REUSEPORT */
		}
		return -92;					/* ENOPROTOOPT */
	}
	if ( level == LSOL_NETLINK && name > 0 && name < 16 ) {
		nl->opt[name] = (UW)val;
		return 0;
	}
	return -92;
}

EXPORT BINT knl_lx_nl_getopt( struct lxnl *nl, INT level, INT name, INT *p_val )
{
	if ( level == LSOL_SOCKET ) {
		switch ( name ) {
		  case 7:	*p_val = nl->sndbuf; return 0;
		  case 8:	*p_val = nl->rcvbuf; return 0;
		  case 4:	*p_val = 0; return 0;		/* SO_ERROR */
		  case 30:	*p_val = 0; return 0;		/* SO_ACCEPTCONN */
		}
		return -92;
	}
	if ( level == LSOL_NETLINK && name > 0 && name < 16 ) {
		*p_val = (INT)nl->opt[name];
		return 0;
	}
	return -92;
}

/* ---------------------------------------------------------------- the ioctls of the interfaces */

#define SIOCADDRT	0x890B
#define SIOCDELRT	0x890C
#define SIOCGIFNAME	0x8910
#define SIOCGIFCONF	0x8912
#define SIOCGIFFLAGS	0x8913
#define SIOCSIFFLAGS	0x8914
#define SIOCGIFADDR	0x8915
#define SIOCSIFADDR	0x8916
#define SIOCGIFDSTADDR	0x8917
#define SIOCSIFDSTADDR	0x8918
#define SIOCGIFBRDADDR	0x8919
#define SIOCSIFBRDADDR	0x891a
#define SIOCGIFNETMASK	0x891b
#define SIOCSIFNETMASK	0x891c
#define SIOCGIFMETRIC	0x891d
#define SIOCSIFMETRIC	0x891e
#define SIOCGIFMTU	0x8921
#define SIOCSIFMTU	0x8922
#define SIOCSIFNAME	0x8923
#define SIOCSIFHWADDR	0x8924
#define SIOCGIFHWADDR	0x8927
#define SIOCGIFINDEX	0x8933
#define SIOCDIFADDR	0x8936
#define SIOCGIFTXQLEN	0x8942
#define SIOCSIFTXQLEN	0x8943
#define SIOCETHTOOL	0x8946
#define SIOCGMIIPHY	0x8947
#define SIOCDARP	0x8953
#define SIOCGARP	0x8954
#define SIOCSARP	0x8955
#define SIOCGIFMAP	0x8970
#define SIOCSIFMAP	0x8971
#define SIOCGIWNAME	0x8B01

/* struct ifreq of a 64 bit process: the name, then a union of 24 bytes */
#define IFR_SIZE	40

/* An IPv4 address as Linux's struct sockaddr_in, into q (16 bytes) */
LOCAL void sin_put( UB *q, CONST UB *a )
{
	knl_memset(q, 0, 16);
	q[0] = 2;				/* AF_INET, 16 bits */
	if ( a != NULL ) knl_memcpy(q + 4, a, 4);
}

/* The IPv4 mask of prefix length plen into m (4 bytes) */
LOCAL void mask4( INT plen, UB *m )
{
	INT	i;

	for ( i = 0; i < 4; i++ ) {
		m[i] = ( plen >= 8 ) ? 0xff : (UB)( 0xff00 >> plen );
		plen = ( plen > 8 ) ? plen - 8 : 0;
	}
}

LOCAL BINT gifconf( UD arg )
{
	struct {
		INT	len, pad;
		UD	buf;
	} ifc;
	T_SOIFADDR	*a;
	T_SOLINK	*l, *k;
	UB		r[IFR_SIZE];
	INT		na, nl, i, at = 0;
	BINT		e = 0;

	if ( !knl_lx_cpin(&ifc, arg, sizeof(ifc)) ) return -LX_EFAULT;
	nl = links_of(&l);
	if ( nl < 0 ) nl = 0;
	na = addrs_of(&a);
	for ( i = 0; i < na && e == 0; i++ ) {
		if ( a[i].family != AF_INET || ( k = link_at(l, nl, a[i].index) ) == NULL ) continue;
		if ( ifc.buf != 0 ) {
			if ( at + IFR_SIZE > ifc.len ) break;
			knl_memset(r, 0, sizeof(r));
			knl_memcpy(r, k->name, (SZ)knl_strlen(k->name));
			sin_put(r + 16, a[i].addr);
			if ( !knl_lx_cpout(ifc.buf + (UD)at, r, IFR_SIZE) ) e = -LX_EFAULT;
		}
		at += IFR_SIZE;
	}
	lfree(a);
	lfree(l);
	if ( e < 0 ) return e;
	ifc.len = at;
	return knl_lx_cpout(arg, &ifc.len, sizeof(INT)) ? 0 : -LX_EFAULT;
}

/* The first IPv4 address of interface index, NULL for none */
LOCAL T_SOIFADDR *addr4_of( T_SOIFADDR *a, INT n, INT index )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i].family == AF_INET && a[i].index == index ) return &a[i];
	}
	return NULL;
}

/* The prefix length of an IPv4 mask (network byte order), -1 for one whose bits are not contiguous */
LOCAL INT mask_len( CONST UB *m )
{
	INT	b, n = 0;

	while ( n < 32 && ( m[n / 8] & ( 0x80 >> ( n % 8 ) ) ) ) n++;
	for ( b = n; b < 32; b++ ) {
		if ( m[b / 8] & ( 0x80 >> ( b % 8 ) ) ) return -1;
	}
	return n;
}

/* The prefix length Linux gives an IPv4 address set without a mask (its class's), -1 for a multicast one */
LOCAL INT abc_len( CONST UB *a )
{
	if ( ( a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0 )
	  || ( a[0] == 255 && a[1] == 255 && a[2] == 255 && a[3] == 255 ) ) return 0;
	if ( a[0] < 128 ) return 8;
	if ( a[0] < 192 ) return 16;
	if ( a[0] < 224 ) return 24;
	if ( a[0] < 240 ) return -1;
	return 32;
}

/* The broadcast address of addr with prefix length plen into b (4 bytes) */
LOCAL void brd_of( CONST UB *addr, INT plen, UB *b )
{
	UB	m[4];
	INT	i;

	mask4(plen, m);
	for ( i = 0; i < 4; i++ ) b[i] = (UB)( addr[i] | ~m[i] );
}

/*
 * SIOCSIFADDR, SIOCSIFNETMASK, SIOCSIFBRDADDR of an IPv4 socket on
 * interface k, as Linux has them for an interface's first address (its
 * label the interface's name): SIOCSIFADDR puts the address in the
 * place of the first one, with the mask of its class, or takes the
 * first one away for 0.0.0.0; the others change the first one's mask
 * (its broadcast address with it, when that was the mask's) or its
 * broadcast address
 */
LOCAL BINT if4_set( UD cmd, CONST T_SOLINK *k, CONST UB *r )
{
	T_SOIFADDR	*a, f;
	CONST UB	*na = r + 20;
	UB		b[4], ob[4];
	INT		n, plen;
	BOOL		has;
	BINT		e = 0;

	if ( ( r[16] | ( r[17] << 8 ) ) != AF_INET ) return -LX_EINVAL;
	n = addrs_of(&a);
	has = (BOOL)( n > 0 && addr4_of(a, n, k->index) != NULL );
	if ( has ) f = *addr4_of(a, n, k->index);
	lfree(a);
	switch ( cmd ) {
	  case SIOCSIFADDR:
		if ( na[0] == 0 && na[1] == 0 && na[2] == 0 && na[3] == 0 ) {
			return has ? addr_drop(k->index, AF_INET, f.addr) : 0;
		}
		if ( has && same(f.addr, na, 4) ) return 0;
		plen = abc_len(na);
		if ( plen < 0 ) return -LX_EINVAL;
		if ( k->flags & SO_LIF_POINTOPOINT ) plen = 32;
		brd_of(na, plen, b);
		if ( has ) e = addr_drop(k->index, AF_INET, f.addr);
		if ( e == 0 ) {
			e = addr_set(k->index, AF_INET, na, plen,
				     ( ( k->flags & SO_LIF_BROADCAST ) && plen < 31 ) ? b : NULL, 0, 0, FALSE);
		}
		return e;
	  case SIOCSIFNETMASK:
		if ( !has ) return -LX_EADDRNOTAVAIL;
		plen = mask_len(na);
		if ( plen < 0 ) return -LX_EINVAL;
		brd_of(f.addr, f.plen, ob);
		brd_of(f.addr, plen, b);
		return addr_set(k->index, AF_INET, f.addr, plen,
				( f.hasbrd && !same(f.brd, ob, 4) ) ? f.brd : ( k->flags & SO_LIF_BROADCAST ) ? b : NULL,
				0, 0, TRUE);
	  default:					/* SIOCSIFBRDADDR */
		if ( !has ) return -LX_EADDRNOTAVAIL;
		return addr_set(k->index, AF_INET, f.addr, f.plen, na, 0, 0, TRUE);
	}
}

/* SIOCSIFADDR, SIOCDIFADDR of an IPv6 socket: struct in6_ifreq (the address, the prefix length, the interface) */
LOCAL BINT if6_set( UD cmd, UD arg )
{
	struct {
		UB	addr[16];
		UW	plen;
		INT	index;
	} q;
	T_SOIFADDR	*a;
	INT		n;
	BOOL		has;

	if ( !knl_lx_cpin(&q, arg, sizeof(q)) ) return -LX_EFAULT;
	if ( q.plen > 128 ) return -LX_EINVAL;
	if ( !link_there(q.index) ) return -LX_ENODEV;
	if ( cmd == SIOCSIFADDR ) return addr_set(q.index, AF_INET6, q.addr, (INT)q.plen, NULL, 0, 0, FALSE);
	n = addrs_of(&a);
	has = (BOOL)( n > 0 && addr_find(a, n, q.index, AF_INET6, q.addr) != NULL );
	lfree(a);
	return has ? addr_drop(q.index, AF_INET6, q.addr) : -LX_EADDRNOTAVAIL;
}

/* The interface named at the user's address u (struct rtentry's rt_dev): its index into *p_index; 0 or -errno */
LOCAL BINT dev_index( UD u, INT *p_index )
{
	T_SOLINK	*l, *k;
	char		nm[SO_LXNAME_MAX];
	INT		i, n;

	knl_memset(nm, 0, sizeof(nm));
	for ( i = 0; i < SO_LXNAME_MAX - 1; i++ ) {
		if ( !knl_lx_cpin(nm + i, u + (UD)i, 1) ) return -LX_EFAULT;
		if ( nm[i] == ':' ) nm[i] = 0;		/* eth0:1, the label of an address, names eth0 */
		if ( nm[i] == 0 ) break;
	}
	nm[SO_LXNAME_MAX - 1] = 0;
	n = links_of(&l);
	k = ( n > 0 ) ? link_named(l, n, nm) : NULL;
	*p_index = ( k != NULL ) ? k->index : 0;
	lfree(l);
	return ( k != NULL ) ? 0 : -LX_ENODEV;
}

#define LRTF_GATEWAY	0x0002
#define LRTF_HOST	0x0004
#define LRTF_REJECT	0x0200

/*
 * SIOCADDRT, SIOCDELRT of an IPv4 socket: struct rtentry of a 64 bit
 * process (rt_dst at 8, rt_gateway at 24, rt_genmask at 40, rt_flags at
 * 56, rt_dev at 88). As Linux: a host route (RTF_HOST) has no mask, the
 * mask's bits are contiguous and the destination has none past them,
 * RTF_GATEWAY names the gateway and RTF_REJECT makes it unreachable.
 */
LOCAL BINT rt4_set( UD cmd, UD arg )
{
	UB		e[120];
	T_SOROUTE	rt;
	UH		fl;
	UD		dev;
	BINT		r;

	if ( !knl_lx_cpin(e, arg, sizeof(e)) ) return -LX_EFAULT;
	if ( ( e[8] | ( e[9] << 8 ) ) != AF_INET ) return -97;	/* EAFNOSUPPORT */
	knl_memcpy(&fl, e + 56, 2);
	knl_memcpy(&dev, e + 88, 8);
	knl_memset(&rt, 0, sizeof(rt));
	rt.family = AF_INET;
	knl_memcpy(rt.dst, e + 12, 4);
	if ( fl & LRTF_HOST ) {
		rt.plen = 32;
	} else if ( ( e[40] | ( e[41] << 8 ) ) == AF_INET ) {
		rt.plen = mask_len(e + 44);
		if ( rt.plen < 0 ) return -LX_EINVAL;
	} else if ( ( e[40] | ( e[41] << 8 ) ) == 0 ) {
		rt.plen = 0;
	} else {
		return -97;
	}
	if ( fl & LRTF_GATEWAY ) {
		if ( ( e[24] | ( e[25] << 8 ) ) != AF_INET ) return -LX_EINVAL;
		knl_memcpy(rt.gw, e + 28, 4);
		if ( rt.gw[0] == 0 && rt.gw[1] == 0 && rt.gw[2] == 0 && rt.gw[3] == 0 ) return -LX_EINVAL;
		rt.flags |= SO_RT_GATEWAY;
	}
	if ( fl & LRTF_REJECT ) rt.flags |= SO_RT_REJECT;
	if ( dev != 0 && ( r = dev_index(dev, &rt.index) ) < 0 ) return r;
	if ( cmd == SIOCDELRT ) rt.flags &= SO_RT_GATEWAY;
	return route_set(( cmd == SIOCADDRT ) ? SO_RTOP_ADD : SO_RTOP_DEL, &rt, FALSE);
}

/*
 * SIOCADDRT, SIOCDELRT of an IPv6 socket: struct in6_rtmsg (rtmsg_dst
 * at 0, rtmsg_gateway at 32, rtmsg_dst_len at 52, rtmsg_flags at 72,
 * rtmsg_ifindex at 76)
 */
LOCAL BINT rt6_set( UD cmd, UD arg )
{
	UB		e[80];
	T_SOROUTE	rt;
	UH		dlen;
	UW		fl;
	INT		index;

	if ( !knl_lx_cpin(e, arg, sizeof(e)) ) return -LX_EFAULT;
	knl_memcpy(&dlen, e + 52, 2);
	knl_memcpy(&fl, e + 72, 4);
	knl_memcpy(&index, e + 76, 4);
	if ( dlen > 128 ) return -LX_EINVAL;
	knl_memset(&rt, 0, sizeof(rt));
	rt.family = AF_INET6;
	rt.plen = dlen;
	knl_memcpy(rt.dst, e, 16);
	if ( fl & LRTF_GATEWAY ) {
		knl_memcpy(rt.gw, e + 32, 16);
		rt.flags |= SO_RT_GATEWAY;
	}
	if ( ( fl & LRTF_REJECT ) && cmd == SIOCADDRT ) rt.flags |= SO_RT_REJECT;
	if ( index != 0 ) {
		if ( !link_there(index) ) return -LX_ENODEV;
		rt.index = index;
	}
	return route_set(( cmd == SIOCADDRT ) ? SO_RTOP_ADD : SO_RTOP_DEL, &rt, FALSE);
}

/*
 * The ioctls that change the interfaces or the routes, of an
 * administrator (domain: the socket's family): the flags (IFF_UP
 * alone; the others the stack is not asked to change are EOPNOTSUPP),
 * the MTU, the IPv4 address with its mask and broadcast address, an
 * IPv6 address added or deleted, a route added or deleted. The rest
 * (the point-to-point address, the metric, the name, the hardware
 * address, the queue, the card's resources, the ARP table) are
 * EOPNOTSUPP.
 */
LOCAL BINT net_set( UD cmd, UD arg, INT domain )
{
	T_SOLINK	*l, *k;
	UB		r[IFR_SIZE];
	INT		n, x;
	UH		fl;
	BINT		e;

	switch ( cmd ) {
	  case SIOCADDRT: case SIOCDELRT:
		return ( domain == AF_INET6 ) ? rt6_set(cmd, arg) : rt4_set(cmd, arg);
	  case SIOCSIFADDR: case SIOCDIFADDR:
		if ( domain == AF_INET6 ) return if6_set(cmd, arg);
		if ( cmd == SIOCDIFADDR ) return -LX_EINVAL;
		break;
	  case SIOCSIFFLAGS: case SIOCSIFMTU: case SIOCSIFNETMASK: case SIOCSIFBRDADDR:
		break;
	  default:
		return -LX_EOPNOTSUPP;
	}
	if ( !knl_lx_cpin(r, arg, IFR_SIZE) ) return -LX_EFAULT;
	r[15] = 0;
	n = links_of(&l);
	if ( n < 0 ) n = 0;
	k = link_named(l, n, (CONST char *)r);
	if ( k == NULL ) {
		lfree(l);
		return -LX_ENODEV;
	}
	switch ( cmd ) {
	  case SIOCSIFFLAGS:
		knl_memcpy(&fl, r + 16, 2);
		if ( ( fl ^ k->flags ) & LIF_NOCHG ) {
			e = -LX_EOPNOTSUPP;
		} else if ( ( fl ^ k->flags ) & SO_LIF_UP ) {
			e = ( knl_so_link_up == NULL ) ? -LX_EOPNOTSUPP
			  : chg_err(knl_so_link_up(k->index, (BOOL)( ( fl & SO_LIF_UP ) != 0 )));
		} else {
			e = 0;
		}
		break;
	  case SIOCSIFMTU:
		knl_memcpy(&x, r + 16, 4);
		e = ( x <= 0 ) ? -LX_EINVAL : ( x == k->mtu ) ? 0 : ( knl_so_link_mtu == NULL ) ? -LX_EOPNOTSUPP
		  : chg_err(knl_so_link_mtu(k->index, x));
		break;
	  default:
		e = if4_set(cmd, k, r);
		break;
	}
	lfree(l);
	return e;
}

/*
 * An ioctl of the interfaces on a socket's descriptor (domain: the
 * socket's family): 0, -errno, or -ENOTTY for one that is none of them
 */
EXPORT BINT knl_lx_net_ioctl( UD cmd, UD arg, INT domain )
{
	T_SOLINK	*l = NULL, *k;
	T_SOIFADDR	*a = NULL, *f;
	UB		r[IFR_SIZE];
	INT		nl, na, x;
	BINT		e = 0;

	switch ( cmd ) {
	  case SIOCGIFCONF:
		return gifconf(arg);
	  case SIOCSIFFLAGS: case SIOCSIFADDR: case SIOCSIFDSTADDR: case SIOCSIFBRDADDR:
	  case SIOCSIFNETMASK: case SIOCSIFMETRIC: case SIOCSIFMTU: case SIOCSIFNAME:
	  case SIOCSIFHWADDR: case SIOCDIFADDR: case SIOCSIFTXQLEN: case SIOCSIFMAP:
	  case SIOCADDRT: case SIOCDELRT: case SIOCSARP: case SIOCDARP:
		return admin() ? net_set(cmd, arg, domain) : -LX_EPERM;
	  case SIOCETHTOOL: case SIOCGMIIPHY: case SIOCGARP: case SIOCGIWNAME:
		return -LX_EOPNOTSUPP;
	  case SIOCGIFNAME: case SIOCGIFFLAGS: case SIOCGIFADDR: case SIOCGIFDSTADDR:
	  case SIOCGIFBRDADDR: case SIOCGIFNETMASK: case SIOCGIFMETRIC: case SIOCGIFMTU:
	  case SIOCGIFHWADDR: case SIOCGIFINDEX: case SIOCGIFTXQLEN: case SIOCGIFMAP:
		break;
	  default:
		return -LX_ENOTTY;
	}
	if ( !knl_lx_cpin(r, arg, IFR_SIZE) ) return -LX_EFAULT;
	r[15] = 0;
	nl = links_of(&l);
	if ( nl < 0 ) nl = 0;
	if ( cmd == SIOCGIFNAME ) {
		knl_memcpy(&x, r + 16, 4);
		k = link_at(l, nl, x);
	} else {
		k = link_named(l, nl, (CONST char *)r);
	}
	if ( k == NULL ) {
		lfree(l);
		return -LX_ENODEV;
	}
	knl_memset(r + 16, 0, IFR_SIZE - 16);
	switch ( cmd ) {
	  case SIOCGIFNAME:
		knl_memset(r, 0, 16);
		knl_memcpy(r, k->name, (SZ)knl_strlen(k->name));
		knl_memcpy(r + 16, &k->index, 4);
		break;
	  case SIOCGIFINDEX:
		knl_memcpy(r + 16, &k->index, 4);
		break;
	  case SIOCGIFFLAGS: {
		UH	fl = (UH)( k->flags & 0xffff );

		knl_memcpy(r + 16, &fl, 2);
		break;
	  }
	  case SIOCGIFMETRIC:
		knl_memcpy(r + 16, &k->metric, 4);
		break;
	  case SIOCGIFMTU:
		knl_memcpy(r + 16, &k->mtu, 4);
		break;
	  case SIOCGIFTXQLEN:
		if ( k->qlen < 0 ) e = -LX_EOPNOTSUPP;
		else knl_memcpy(r + 16, &k->qlen, 4);
		break;
	  case SIOCGIFMAP:
		break;					/* no memory or ports of a card are shown */
	  case SIOCGIFHWADDR: {
		UH	t = (UH)k->hwtype;

		knl_memcpy(r + 16, &t, 2);
		knl_memcpy(r + 18, k->addr, (SZ)k->alen);
		break;
	  }
	  default:					/* the IPv4 address and what goes with it */
		na = addrs_of(&a);
		f = ( na > 0 ) ? addr4_of(a, na, k->index) : NULL;
		if ( f == NULL ) {
			e = -LX_EADDRNOTAVAIL;
		} else if ( cmd == SIOCGIFADDR ) {
			sin_put(r + 16, f->addr);
		} else if ( cmd == SIOCGIFDSTADDR ) {
			sin_put(r + 16, ( ( k->flags & SO_LIF_POINTOPOINT ) && f->hasbrd ) ? f->brd : f->addr);
		} else if ( cmd == SIOCGIFBRDADDR ) {
			sin_put(r + 16, ( f->hasbrd && ( k->flags & SO_LIF_BROADCAST ) ) ? f->brd : NULL);
		} else {
			UB	m[4];

			mask4(f->plen, m);
			sin_put(r + 16, m);
		}
		lfree(a);
		break;
	}
	lfree(l);
	if ( e < 0 ) return e;
	return knl_lx_cpout(arg, r, IFR_SIZE) ? 0 : -LX_EFAULT;
}

/* ---------------------------------------------------------------- /proc/net */

EXPORT CONST char *CONST knl_lx_net_name[LXN_N] = {
	"dev", "route", "tcp", "tcp6", "udp", "udp6", "raw", "raw6", "unix", "arp", "if_inet6", "ipv6_route",
	"sockstat", "sockstat6", "snmp"
};

/* A line made by tm_sprintf put after n */
#define LINE	256

LOCAL INT put_line( UB *t, INT n, INT max, CONST UB *line )
{
	return knl_oj_put(t, n, max, (CONST char *)line);
}

/* 4 bytes of an address as Linux prints them: the 32 bit word as it lies, in hex */
LOCAL UW le32( CONST UB *a )
{
	return (UW)a[0] | ( (UW)a[1] << 8 ) | ( (UW)a[2] << 16 ) | ( (UW)a[3] << 24 );
}

/* An address of a socket, IPv4 (8 digits) or IPv6 (32) */
LOCAL INT put_addr( UB *s, INT family, CONST UB *a, UINT port )
{
	if ( family == AF_INET ) return tm_sprintf(s, (UB *)"%08X:%04X", le32(a), port);
	return tm_sprintf(s, (UB *)"%08X%08X%08X%08X:%04X", le32(a), le32(a + 4), le32(a + 8), le32(a + 12), port);
}

/* An IPv6 address as 32 lower case digits */
LOCAL INT put_hex6( UB *s, CONST UB *a )
{
	INT	i, n = 0;

	for ( i = 0; i < 16; i++ ) n += tm_sprintf(s + n, (UB *)"%02x", a[i]);
	return n;
}

LOCAL INT dev_text( UB *t, INT max )
{
	T_SOLINK	*l;
	UB		s[LINE];
	INT		n, i, k = 0;

	k = knl_oj_put(t, k, max, "Inter-|   Receive                                                |  Transmit\n"
		       " face |bytes    packets errs drop fifo frame compressed multicast|"
		       "bytes    packets errs drop fifo colls carrier compressed\n");
	n = links_of(&l);
	for ( i = 0; i < n; i++ ) {
		tm_sprintf(s, (UB *)"%6s:%8lu %7lu %4lu %4lu %4lu %5lu %10lu %9lu ", l[i].name,
			   l[i].rx_bytes, l[i].rx_packets, l[i].rx_errors, l[i].rx_dropped, (UD)0, (UD)0, (UD)0,
			   l[i].rx_mcast);
		k = put_line(t, k, max, s);
		tm_sprintf(s, (UB *)"%8lu %7lu %4lu %4lu %4lu %5lu %7lu %10lu\n",
			   l[i].tx_bytes, l[i].tx_packets, l[i].tx_errors, l[i].tx_dropped, (UD)0, l[i].collisions,
			   (UD)0, (UD)0);
		k = put_line(t, k, max, s);
	}
	lfree(l);
	return k;
}

/* Linux's RTF_* of /proc/net/route */
LOCAL UINT rtf_linux( CONST T_SOROUTE *r )
{
	UINT	f = 0;

	if ( r->flags & SO_RT_UP )	f |= 0x0001;
	if ( r->flags & SO_RT_GATEWAY )	f |= 0x0002;
	if ( r->flags & SO_RT_HOST )	f |= 0x0004;
	if ( r->flags & SO_RT_DYNAMIC )	f |= 0x0010;
	if ( r->flags & SO_RT_MODIFIED ) f |= 0x0020;
	if ( r->flags & ( SO_RT_REJECT | SO_RT_BLACKHOLE ) ) f |= 0x0200;
	return f;
}

LOCAL INT route_text( UB *t, INT max )
{
	T_SOROUTE	*r;
	T_SOLINK	*l, *k;
	UB		s[LINE], m[4];
	INT		n, nl, i, j = 0;

	tm_sprintf(s, (UB *)"%-127s\n", "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT");
	j = put_line(t, j, max, s);
	nl = links_of(&l);
	n = routes_of(AF_INET, &r);
	for ( i = 0; i < n; i++ ) {
		k = link_at(l, nl, r[i].index);
		if ( k == NULL || route_table(&r[i], k) != RT_TABLE_MAIN ) continue;
		mask4(r[i].plen, m);
		tm_sprintf(s, (UB *)"%s\t%08X\t%08X\t%04X\t%d\t%u\t%d\t%08X\t%d\t%u\t%u", k->name, le32(r[i].dst),
			   ( r[i].flags & SO_RT_GATEWAY ) ? le32(r[i].gw) : 0, rtf_linux(&r[i]), 0, r[i].use, 0,
			   le32(m), (INT)r[i].mtu, 0, 0);
		{
			UB	p[LINE];

			tm_sprintf(p, (UB *)"%-127s\n", s);
			j = put_line(t, j, max, p);
		}
	}
	lfree(r);
	lfree(l);
	return j;
}

/* Linux's st of /proc/net/tcp for each of NetBSD's states */
LOCAL CONST UB tcp_st[11] = { 7, 10, 2, 3, 1, 8, 4, 11, 9, 5, 6 };

LOCAL UINT pcb_state( CONST T_SOPCB *p, INT proto );
LOCAL void pcb_who( CONST T_SOPCB *p, UD *p_ino, UINT *p_uid, INT *p_backlog );

LOCAL INT inet_text( INT family, INT proto, UB *t, INT max )
{
	T_SOPCB	*p;
	UB	s[LINE], la[48], fa[48];
	UD	ino;
	UINT	uid, st;
	INT	n, i, k = 0, backlog;

	k = knl_oj_put(t, k, max, ( family == AF_INET )
		? "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
		: "  sl  local_address                         remote_address                        st tx_queue "
		  "rx_queue tr tm->when retrnsmt   uid  timeout inode\n");
	n = pcbs_of(family, proto, &p);
	for ( i = 0; i < n; i++ ) {
		pcb_who(&p[i], &ino, &uid, &backlog);
		st = pcb_state(&p[i], proto);
		(void)put_addr(la, family, p[i].laddr, p[i].lport);
		(void)put_addr(fa, family, p[i].faddr, p[i].conn ? p[i].fport : 0);
		tm_sprintf(s, (UB *)"%4d: %s %s %02X %08X:%08X 00:00000000 00000000 %5u %8d %lu\n", i, la, fa, st,
			   (UINT)p[i].txq, (UINT)p[i].rxq, uid, 0, ino);
		k = put_line(t, k, max, s);
	}
	lfree(p);
	return k;
}

/* Linux's state (TCP_*) of a socket of the stack: TCP's own, else ESTABLISHED with a peer and CLOSE without */
LOCAL UINT pcb_state( CONST T_SOPCB *p, INT proto )
{
	if ( proto == IPPROTO_TCP ) return ( p->state >= 0 && p->state <= 10 ) ? tcp_st[p->state] : 7;
	return p->conn ? 1 : 7;
}

/* The numbers of a socket of the stack: the inode, user and backlog of the Linux socket over it, else its owner's user */
LOCAL void pcb_who( CONST T_SOPCB *p, UD *p_ino, UINT *p_uid, INT *p_backlog )
{
	*p_ino = 0;
	*p_uid = 0;
	*p_backlog = 0;
	if ( p->s < 0 || !knl_lx_sock_who(p->s, p_ino, p_uid, p_backlog) ) {
		*p_uid = ( p->owner > 0 ) ? knl_lx_uid(p->owner) : 0;
	}
}

/* ---------------------------------------------------------------- /proc/net/sockstat, sockstat6, snmp */

/* How many sockets of the stack of family and proto there are in each state of Linux (st[12]) */
LOCAL INT pcb_count( INT family, INT proto, INT *st )
{
	T_SOPCB	*p;
	INT	n, i;

	for ( i = 0; i < 12; i++ ) st[i] = 0;
	n = pcbs_of(family, proto, &p);
	for ( i = 0; i < n; i++ ) st[pcb_state(&p[i], proto)]++;
	lfree(p);
	return ( n > 0 ) ? n : 0;
}

LOCAL INT unix_count( void )
{
	T_LXUXDIAG	*l;
	INT		n = knl_lx_sock_unix_list(&l);

	lfree(l);
	return ( n > 0 ) ? n : 0;
}

/*
 * sockstat as Linux has it: inuse are the sockets with a place in the
 * tables (all but those closed and in TIME_WAIT), tw those in
 * TIME_WAIT, alloc every TCP socket but those. No memory is counted.
 */
LOCAL INT sockstat_text( BOOL v6, UB *t, INT max )
{
	UB	s[LINE];
	INT	t4[12], t6[12], u[12], r[12], n4, n6, nu, nr, k = 0;

	n4 = pcb_count(AF_INET, IPPROTO_TCP, t4);
	n6 = pcb_count(AF_INET6, IPPROTO_TCP, t6);
	nu = pcb_count(v6 ? AF_INET6 : AF_INET, IPPROTO_UDP, u);
	nr = pcb_count(v6 ? AF_INET6 : AF_INET, IPPROTO_RAW, r);
	if ( v6 ) {
		tm_sprintf(s, (UB *)"TCP6: inuse %d\nUDP6: inuse %d\nUDPLITE6: inuse 0\nRAW6: inuse %d\n"
			   "FRAG6: inuse 0 memory 0\n", n6 - t6[7] - t6[6], nu, nr);
		return put_line(t, k, max, s);
	}
	tm_sprintf(s, (UB *)"sockets: used %d\n", ( ( knl_so_count != NULL ) ? knl_so_count(NULL) : 0 ) + unix_count());
	k = put_line(t, k, max, s);
	tm_sprintf(s, (UB *)"TCP: inuse %d orphan 0 tw %d alloc %d mem 0\nUDP: inuse %d mem 0\nUDPLITE: inuse 0\n"
		   "RAW: inuse %d\nFRAG: inuse 0 memory 0\n", n4 - t4[7] - t4[6], t4[6] + t6[6],
		   n4 + n6 - t4[6] - t6[6], nu, nr);
	return put_line(t, k, max, s);
}

/* NetBSD's TCP_STAT_* the line of Tcp: is made of */
#define TS_CONNATTEMPT	0
#define TS_ACCEPTS	1
#define TS_DROPS	3
#define TS_CONNDROPS	4
#define TS_SNDTOTAL	18
#define TS_SNDREXMITPACK 21
#define TS_RCVTOTAL	28
#define TS_RCVBADSUM	31
#define TS_RCVBADOFF	32
#define TS_RCVSHORT	34
#define TS_N		35

/*
 * snmp: the counters of TCP as Linux names them, from the stack's
 * (net.inet.tcp.stats). The times of retransmission are NetBSD's (1 s
 * at least, 64 s at most); CurrEstab counts the connections
 * ESTABLISHED and CLOSE_WAIT, as Linux does. The stack has no count of
 * the resets it sent: OutRsts is 0.
 */
LOCAL INT snmp_text( UB *t, INT max )
{
	UB	s[LINE];
	UD	c[TS_N];
	INT	t4[12], t6[12], i, k;

	for ( i = 0; i < TS_N; i++ ) c[i] = 0;
	if ( knl_so_tcp_stats != NULL ) (void)knl_so_tcp_stats(c, TS_N);
	(void)pcb_count(AF_INET, IPPROTO_TCP, t4);
	(void)pcb_count(AF_INET6, IPPROTO_TCP, t6);
	k = knl_oj_put(t, 0, max, "Tcp: RtoAlgorithm RtoMin RtoMax MaxConn ActiveOpens PassiveOpens AttemptFails "
		       "EstabResets CurrEstab InSegs OutSegs RetransSegs InErrs OutRsts InCsumErrors\n");
	tm_sprintf(s, (UB *)"Tcp: 1 1000 64000 -1 %lu %lu %lu %lu %d %lu %lu %lu %lu 0 %lu\n",
		   c[TS_CONNATTEMPT], c[TS_ACCEPTS], c[TS_CONNDROPS], c[TS_DROPS],
		   t4[1] + t4[8] + t6[1] + t6[8], c[TS_RCVTOTAL], c[TS_SNDTOTAL], c[TS_SNDREXMITPACK],
		   c[TS_RCVBADSUM] + c[TS_RCVBADOFF] + c[TS_RCVSHORT], c[TS_RCVBADSUM]);
	return put_line(t, k, max, s);
}

/* ---------------------------------------------------------------- netlink: NETLINK_SOCK_DIAG */

#define SOCK_DIAG_BY_FAMILY	20
#define SOCK_DESTROY		21
#define LAF_UNIX		1

#define INET_DIAG_MEMINFO	1

#define UNIX_DIAG_NAME		0
#define UNIX_DIAG_PEER		2
#define UNIX_DIAG_ICONS		3
#define UNIX_DIAG_RQLEN		4
#define UNIX_DIAG_SHUTDOWN	6
#define UNIX_DIAG_UID		7
#define UDIAG_SHOW_NAME		0x01
#define UDIAG_SHOW_PEER		0x04
#define UDIAG_SHOW_ICONS	0x08
#define UDIAG_SHOW_RQLEN	0x10
#define UDIAG_SHOW_UID		0x40

LOCAL UH be16( UINT x )
{
	return (UH)( ( ( x & 0xff ) << 8 ) | ( ( x >> 8 ) & 0xff ) );
}

/*
 * inet_diag (struct inet_diag_req_v2): the sockets of the stack of the
 * family and protocol (TCP, UDP, raw) in the states asked for, each as
 * struct inet_diag_msg with the same numbers as /proc/net/tcp; a
 * listener's queue is its backlog, as Linux shows it. Without
 * NLM_F_DUMP, the one socket the request's struct inet_diag_sockid
 * names. UDP-Lite is answered with none; another protocol with ENOENT,
 * as Linux without its module.
 */
LOCAL void diag_inet( NLV *v, CONST NLHDR *h )
{
	CONST UB	*q = (CONST UB *)( h + 1 ), *id;
	T_SOPCB		*p;
	struct {
		UB	family, state, timer, retrans;
		UH	sport, dport;
		UB	src[16], dst[16];
		UW	ifx;
		UW	cookie[2];
		UW	expires, rqueue, wqueue, uid, inode;
	} m;
	UW		mi[4];
	INT		n, i, fam, proto, alen, at, backlog;
	UINT		states, st, ext, uid;
	UD		ino;
	BOOL		dump = (BOOL)( ( h->flags & NLM_F_DUMP ) == NLM_F_DUMP ), found = FALSE;

	if ( h->len < sizeof(NLHDR) + 56 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	fam = q[0];
	ext = q[2];
	knl_memcpy(&states, q + 4, 4);
	id = q + 8;				/* sport, dport, src[16], dst[16], if, cookie[2] */
	alen = alen_of(fam);
	switch ( q[1] ) {
	  case 6:	proto = IPPROTO_TCP; break;
	  case 17:	proto = IPPROTO_UDP; break;
	  case 255:	proto = IPPROTO_RAW; break;
	  case 136:					/* UDP-Lite: the stack has none */
		if ( dump ) m_done(v); else m_error(v, h, -LX_ENOENT);
		return;
	  default:
		m_error(v, h, -LX_ENOENT);
		return;
	}
	n = pcbs_of(fam, proto, &p);
	for ( i = 0; i < n; i++ ) {
		st = pcb_state(&p[i], proto);
		if ( ( states & ( 1U << st ) ) == 0 ) continue;
		knl_memset(&m, 0, sizeof(m));
		m.family = (UB)fam;
		m.state = (UB)st;
		m.sport = be16(p[i].lport);
		m.dport = p[i].conn ? be16(p[i].fport) : 0;
		knl_memcpy(m.src, p[i].laddr, (SZ)alen);
		if ( p[i].conn ) knl_memcpy(m.dst, p[i].faddr, (SZ)alen);
		if ( !dump && ( !same((CONST UB *)&m.sport, id, 4) || !same(m.src, id + 4, alen)
				|| !same(m.dst, id + 20, alen) ) ) continue;
		pcb_who(&p[i], &ino, &uid, &backlog);
		m.cookie[0] = ( ino != 0 ) ? (UW)ino : 0x80000000U | (UW)( ( p[i].s >= 0 ) ? p[i].s : i );
		if ( st == 10 ) {			/* LISTEN: the connections waiting, and how many may */
			m.rqueue = (UW)p[i].rxq;
			m.wqueue = (UW)backlog;
		} else {
			m.rqueue = (UW)p[i].rxq;
			m.wqueue = (UW)p[i].txq;
		}
		m.uid = uid;
		m.inode = (UW)ino;
		at = m_begin(v, SOCK_DIAG_BY_FAMILY, dump ? NLM_F_MULTI : 0, &m, (INT)sizeof(m));
		if ( ext & ( 1U << ( INET_DIAG_MEMINFO - 1 ) ) ) {
			mi[0] = (UW)p[i].rxq;		/* rmem, wmem, fmem, tmem */
			mi[1] = (UW)p[i].txq;
			mi[2] = 0;
			mi[3] = (UW)p[i].txq;
			m_attr(v, INET_DIAG_MEMINFO, mi, (INT)sizeof(mi));
		}
		m_end(v, at);
		found = TRUE;
		if ( !dump ) break;
	}
	lfree(p);
	if ( dump ) {
		m_done(v);
	} else if ( !found ) {
		m_error(v, h, -LX_ENOENT);
	} else if ( h->flags & NLM_F_ACK ) {
		m_error(v, h, 0);
	}
}

/*
 * unix_diag (struct unix_diag_req): this layer's AF_UNIX sockets in the
 * states asked for, as struct unix_diag_msg with what show asks of
 * their name, peer, queue and user; UNIX_DIAG_SHUTDOWN always, as
 * Linux. Without NLM_F_DUMP, the one of the inode asked for.
 */
LOCAL void diag_unix( NLV *v, CONST NLHDR *h )
{
	CONST UB	*q = (CONST UB *)( h + 1 );
	T_LXUXDIAG	*l;
	struct {
		UB	family, type, state, pad;
		UW	ino;
		UW	cookie[2];
	} m;
	UW		states, ino, show, rq[2];
	INT		n, i, at;
	BOOL		dump = (BOOL)( ( h->flags & NLM_F_DUMP ) == NLM_F_DUMP ), found = FALSE;

	if ( h->len < sizeof(NLHDR) + 24 ) {
		m_error(v, h, -LX_EINVAL);
		return;
	}
	knl_memcpy(&states, q + 4, 4);
	knl_memcpy(&ino, q + 8, 4);
	knl_memcpy(&show, q + 12, 4);
	n = knl_lx_sock_unix_list(&l);
	for ( i = 0; i < n; i++ ) {
		if ( ( states & ( 1U << l[i].state ) ) == 0 ) continue;
		if ( !dump && (UW)l[i].ino != ino ) continue;
		knl_memset(&m, 0, sizeof(m));
		m.family = LAF_UNIX;
		m.type = (UB)l[i].type;
		m.state = (UB)l[i].state;
		m.ino = (UW)l[i].ino;
		m.cookie[0] = (UW)l[i].ino;
		at = m_begin(v, SOCK_DIAG_BY_FAMILY, dump ? NLM_F_MULTI : 0, &m, (INT)sizeof(m));
		if ( ( show & UDIAG_SHOW_NAME ) && l[i].nlen > 0 ) m_attr(v, UNIX_DIAG_NAME, l[i].name, l[i].nlen);
		if ( ( show & UDIAG_SHOW_PEER ) && l[i].peer != 0 ) m_u32(v, UNIX_DIAG_PEER, (UW)l[i].peer);
		if ( ( show & UDIAG_SHOW_ICONS ) && l[i].state == 10 ) m_attr(v, UNIX_DIAG_ICONS, NULL, 0);
		if ( show & UDIAG_SHOW_RQLEN ) {
			rq[0] = (UW)l[i].rq;
			rq[1] = (UW)l[i].wq;
			m_attr(v, UNIX_DIAG_RQLEN, rq, (INT)sizeof(rq));
		}
		if ( show & UDIAG_SHOW_UID ) m_u32(v, UNIX_DIAG_UID, l[i].uid);
		m_u8(v, UNIX_DIAG_SHUTDOWN, l[i].rdshut ? 1 : 0);	/* RCV_SHUTDOWN */
		m_end(v, at);
		found = TRUE;
		if ( !dump ) break;
	}
	lfree(l);
	if ( dump ) {
		m_done(v);
	} else if ( !found ) {
		m_error(v, h, -LX_ENOENT);
	} else if ( h->flags & NLM_F_ACK ) {
		m_error(v, h, 0);
	}
}

/*
 * A request of NETLINK_SOCK_DIAG: SOCK_DIAG_BY_FAMILY of AF_INET,
 * AF_INET6 or AF_UNIX; another family is ENOENT, as Linux answers for
 * one whose module it has not. SOCK_DESTROY is refused (EPERM, else
 * EOPNOTSUPP, as Linux built without it).
 */
LOCAL void diag_request( NLV *v, CONST NLHDR *h )
{
	switch ( h->type ) {
	  case SOCK_DIAG_BY_FAMILY:
		switch ( req_family(h) ) {
		  case AF_INET:
		  case AF_INET6:	diag_inet(v, h); return;
		  case LAF_UNIX:	diag_unix(v, h); return;
		  default:		m_error(v, h, -LX_ENOENT); return;
		}
	  case SOCK_DESTROY:
		m_error(v, h, admin() ? -LX_EOPNOTSUPP : -LX_EPERM);
		return;
	  default:
		m_error(v, h, -LX_EINVAL);
		return;
	}
}

LOCAL INT arp_text( UB *t, INT max )
{
	T_SONEIGH	*e;
	T_SOLINK	*l, *k;
	UB		s[LINE], ip[20], hw[24];
	INT		n, nl, i, j = 0;
	UINT		fl;

	j = knl_oj_put(t, j, max, "IP address       HW type     Flags       HW address            Mask     Device\n");
	nl = links_of(&l);
	n = neighs_of(AF_INET, &e);
	for ( i = 0; i < n; i++ ) {
		k = link_at(l, nl, e[i].index);
		if ( k == NULL ) continue;
		tm_sprintf(ip, (UB *)"%d.%d.%d.%d", e[i].addr[0], e[i].addr[1], e[i].addr[2], e[i].addr[3]);
		tm_sprintf(hw, (UB *)"%02x:%02x:%02x:%02x:%02x:%02x", e[i].ll[0], e[i].ll[1], e[i].ll[2],
			   e[i].ll[3], e[i].ll[4], e[i].ll[5]);
		fl = 0;
		if ( e[i].flags & SO_NB_VALID )		fl |= 0x02;	/* ATF_COM */
		if ( e[i].flags & SO_NB_STATIC )	fl |= 0x04;	/* ATF_PERM */
		if ( e[i].flags & SO_NB_PROXY )		fl |= 0x08;	/* ATF_PUBL */
		tm_sprintf(s, (UB *)"%-16s 0x%-10x0x%-10x%-17s     *        %s\n", ip, k->hwtype, fl, hw, k->name);
		j = put_line(t, j, max, s);
	}
	lfree(e);
	lfree(l);
	return j;
}

LOCAL INT inet6_text( UB *t, INT max )
{
	T_SOIFADDR	*a;
	T_SOLINK	*l, *k;
	UB		s[LINE];
	INT		n, nl, i, j = 0, w;
	UINT		sc, f;

	nl = links_of(&l);
	n = addrs_of(&a);
	for ( i = 0; i < n; i++ ) {
		if ( a[i].family != AF_INET6 || ( k = link_at(l, nl, a[i].index) ) == NULL ) continue;
		sc = addr_scope(AF_INET6, a[i].addr);
		sc = ( sc == 254 ) ? 0x10 : ( sc == 253 ) ? 0x20 : 0x00;	/* IPV6_ADDR_LOOPBACK, LINKLOCAL */
		f = 0;
		if ( a[i].flags & SO_IF6_TEMPORARY )	f |= IFA_F_TEMPORARY;
		if ( a[i].flags & SO_IF6_DUPLICATED )	f |= IFA_F_DADFAILED;
		if ( a[i].flags & SO_IF6_DEPRECATED )	f |= IFA_F_DEPRECATED;
		if ( a[i].flags & SO_IF6_TENTATIVE )	f |= IFA_F_TENTATIVE;
		if ( !addr_dynamic(&a[i], k) )		f |= IFA_F_PERMANENT;
		w = put_hex6(s, a[i].addr);
		tm_sprintf(s + w, (UB *)" %02x %02x %02x %02x %8s\n", a[i].index, a[i].plen, sc, f & 0xff, k->name);
		j = put_line(t, j, max, s);
	}
	lfree(a);
	lfree(l);
	return j;
}

LOCAL INT route6_text( UB *t, INT max )
{
	LOCAL CONST UB	zero[16];
	T_SOROUTE	*r;
	T_SOLINK	*l, *k;
	UB		s[LINE];
	INT		n, nl, i, j = 0, w;

	nl = links_of(&l);
	n = routes_of(AF_INET6, &r);
	for ( i = 0; i < n; i++ ) {
		k = link_at(l, nl, r[i].index);
		if ( k == NULL ) continue;
		w = put_hex6(s, r[i].dst);
		w += tm_sprintf(s + w, (UB *)" %02x ", r[i].plen);
		w += put_hex6(s + w, zero);
		w += tm_sprintf(s + w, (UB *)" 00 ");
		w += put_hex6(s + w, ( r[i].flags & SO_RT_GATEWAY ) ? r[i].gw : zero);
		tm_sprintf(s + w, (UB *)" %08x %08x %08x %08x %8s\n", 0, 0, r[i].use, rtf_linux(&r[i]), k->name);
		j = put_line(t, j, max, s);
	}
	lfree(r);
	lfree(l);
	return j;
}

/* The text of /proc/net/<knl_lx_net_name[which]> (obprc.c) */
EXPORT INT knl_lx_net_text( UINT which, UB *t, INT max )
{
	switch ( which ) {
	  case LXN_DEV:		return dev_text(t, max);
	  case LXN_ROUTE:	return route_text(t, max);
	  case LXN_TCP:		return inet_text(AF_INET, IPPROTO_TCP, t, max);
	  case LXN_TCP6:	return inet_text(AF_INET6, IPPROTO_TCP, t, max);
	  case LXN_UDP:		return inet_text(AF_INET, IPPROTO_UDP, t, max);
	  case LXN_UDP6:	return inet_text(AF_INET6, IPPROTO_UDP, t, max);
	  case LXN_RAW:		return inet_text(AF_INET, IPPROTO_RAW, t, max);
	  case LXN_RAW6:	return inet_text(AF_INET6, IPPROTO_RAW, t, max);
	  case LXN_UNIX:
		return knl_lx_sock_unix_text(t, knl_oj_put(t, 0, max,
					     "Num       RefCount Protocol Flags    Type St Inode Path\n"), max);
	  case LXN_ARP:		return arp_text(t, max);
	  case LXN_IF_INET6:	return inet6_text(t, max);
	  case LXN_IPV6_ROUTE:	return route6_text(t, max);
	  case LXN_SOCKSTAT:	return sockstat_text(FALSE, t, max);
	  case LXN_SOCKSTAT6:	return sockstat_text(TRUE, t, max);
	  case LXN_SNMP:	return snmp_text(t, max);
	  default:		return E_NOEXS;
	}
}
