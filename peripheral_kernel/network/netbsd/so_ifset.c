/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	so_ifset.c
 *	Changing the interfaces, addresses and routes of the NetBSD stack
 *	for the Linux compatibility layer (include/ts/soinfo.h, design
 *	9.2.4, 5.10.15).
 *
 *	Each change is made from outside the rump kernel through its system
 *	calls, as NetBSD's own ifconfig and route make it: the interface
 *	ioctls (SIOCAIFADDR, SIOCDIFADDR, SIOCAIFADDR_IN6, SIOCDIFADDR_IN6,
 *	SIOCGIFFLAGS, SIOCSIFFLAGS, SIOCSIFMTU) on a socket of the family,
 *	and RTM_ADD or RTM_DELETE written to a routing socket. The records
 *	the calls take are those of NetBSD 11 on a 64 bit machine, mirrored
 *	here; their sizes are in the numbers of the ioctls and are checked
 *	when this is compiled.
 *
 *	Nothing here is written to the network's settings: a change lasts
 *	until the stack is told otherwise (the settings taken again, DHCP,
 *	the routers) or the machine starts again, as on Linux. Every change
 *	made is told as a change of the network (knl_so_netchg), as the
 *	settings' are.
 *
 *	An error is answered as an error code, and the errno of it, as
 *	sodef.h numbers it, is left for knl_so_errno.
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include "tstdlib.h"
#include "rumpglue.h"
#include "so_nb.h"
#include <ts/soinfo.h>

IMPORT void	knl_so_netchg( void );

/* ---------------------------------------------------------------- NetBSD's numbers */

#define NB_AF_INET		2
#define NB_AF_LINK		18
#define NB_AF_INET6		24
#define NB_PF_ROUTE		34
#define NB_SOCK_DGRAM		2
#define NB_SOCK_RAW		3

#define NB_IFF_UP		0x0001
#define NB_ND6_INFINITE		0xffffffffU

#define NB_RTM_VERSION		4
#define NB_RTM_ADD		0x1
#define NB_RTM_DELETE		0x2
#define NB_RTF_UP		0x1
#define NB_RTF_GATEWAY		0x2
#define NB_RTF_HOST		0x4
#define NB_RTF_REJECT		0x8
#define NB_RTF_STATIC		0x800
#define NB_RTF_BLACKHOLE	0x1000
#define NB_RTA_DST		0x1
#define NB_RTA_GATEWAY		0x2
#define NB_RTA_NETMASK		0x4
#define NB_RTA_IFP		0x10

#define NB_EINVAL		22
#define NB_ENXIO		6

/* struct sockaddr_in, struct sockaddr_in6, struct sockaddr_dl */
typedef struct {
	UB	len, family;
	UH	port;
	UB	addr[4];
	UB	zero[8];
} NB_SIN;

typedef struct {
	UB	len, family;
	UH	port;
	UW	flowinfo;
	UB	addr[16];
	UW	scope;
} NB_SIN6;

typedef struct {
	UB	len, family;
	UH	index;
	UB	type, nlen, alen, slen;
	UB	data[24];
} NB_SDL;

/* struct ifreq: the name and a union as large as struct sockaddr_storage */
typedef struct {
	char	name[16];
	union {
		NB_SIN	addr;
		H	flags;
		INT	mtu;
		UB	space[128];
	} u;
} __attribute__((aligned(8))) NB_IFREQ;

/* struct ifaliasreq (in_aliasreq): the address, the broadcast address, the mask */
typedef struct {
	char	name[16];
	NB_SIN	addr, brd, mask;
} NB_IFRA;

/* struct in6_addrlifetime */
typedef struct {
	D	expire, preferred;
	UW	vltime, pltime;
} NB_LIFE6;

/* struct in6_aliasreq */
typedef struct {
	char	name[16];
	NB_SIN6	addr, dst, mask;
	INT	flags;
	NB_LIFE6 life;
} __attribute__((aligned(8))) NB_IFRA6;

/* struct in6_ifreq: the name and a union as large as struct icmp6_ifstat (34 counters) */
typedef struct {
	char	name[16];
	union {
		NB_SIN6	addr;
		UD	stat[34];
	} u;
} __attribute__((aligned(8))) NB_IFREQ6;

/* struct rt_msghdr with its struct rt_metrics (so_info.c reads the same) */
typedef struct {
	UH	msglen;
	UB	version, type;
	UH	index, pad;
	INT	flags;
	INT	addrs;
	INT	pid, seq, err, use, inits, pad2;
	UD	locks, mtu, hopcount, recvpipe, sendpipe, ssthresh, rtt, rttvar;
	D	expire, pksent;
} __attribute__((aligned(8))) NB_RTM;

typedef char nb_sin_size[( sizeof(NB_SIN) == 16 ) ? 1 : -1];
typedef char nb_sin6_size[( sizeof(NB_SIN6) == 28 ) ? 1 : -1];
typedef char nb_sdl_size[( sizeof(NB_SDL) == 32 ) ? 1 : -1];
typedef char nb_ifreq_size[( sizeof(NB_IFREQ) == 144 ) ? 1 : -1];
typedef char nb_ifra_size[( sizeof(NB_IFRA) == 64 ) ? 1 : -1];
typedef char nb_ifra6_size[( sizeof(NB_IFRA6) == 128 ) ? 1 : -1];
typedef char nb_ifreq6_size[( sizeof(NB_IFREQ6) == 288 ) ? 1 : -1];
typedef char nb_rtm_size[( sizeof(NB_RTM) == 120 ) ? 1 : -1];

/* _IOW('i', n, t) and _IOWR of NetBSD: the length of t in bits 16 .. 28 */
#define NB_IOW(n, len)	( 0x80000000UL | ( (UD)( (len) & 0x1fff ) << 16 ) | ( 'i' << 8 ) | (n) )
#define NB_IOWR(n, len)	( 0xc0000000UL | ( (UD)( (len) & 0x1fff ) << 16 ) | ( 'i' << 8 ) | (n) )

#define NB_SIOCSIFFLAGS		NB_IOW(16, sizeof(NB_IFREQ))
#define NB_SIOCGIFFLAGS		NB_IOWR(17, sizeof(NB_IFREQ))
#define NB_SIOCDIFADDR		NB_IOW(25, sizeof(NB_IFREQ))
#define NB_SIOCAIFADDR		NB_IOW(26, sizeof(NB_IFRA))
#define NB_SIOCSIFMTU		NB_IOW(127, sizeof(NB_IFREQ))
#define NB_SIOCDIFADDR_IN6	NB_IOW(25, sizeof(NB_IFREQ6))
#define NB_SIOCAIFADDR_IN6	NB_IOW(107, sizeof(NB_IFRA6))

#define A(x)	((D)(UBINT)(x))

/* ---------------------------------------------------------------- calls of the rump kernel */

/* A socket of the rump kernel's own, for the ioctls or the routing table: its descriptor, or -errno */
LOCAL INT nb_socket( INT domain, INT type )
{
	D	a[3], fd = -1;
	INT	e;

	a[0] = domain; a[1] = type; a[2] = 0;
	e = knl_so_nb_call(NB_SYS___socket30, a, 3, &fd);
	return ( e != 0 ) ? -e : (INT)fd;
}

LOCAL void nb_close( INT fd )
{
	D	a[1];

	a[0] = fd;
	(void)knl_so_nb_call(NB_SYS_close, a, 1, NULL);
}

/* An ioctl on a socket of domain made for it: 0 or NetBSD's errno */
LOCAL INT nb_ioctl( INT domain, UD cmd, void *arg )
{
	D	a[3];
	INT	fd, e;

	fd = nb_socket(domain, NB_SOCK_DGRAM);
	if ( fd < 0 ) return -fd;
	a[0] = fd; a[1] = (D)cmd; a[2] = A(arg);
	e = knl_so_nb_call(NB_SYS_ioctl, a, 3, NULL);
	nb_close(fd);
	return e;
}

/* The stack's name of interface index into name (16 bytes): 0, or NetBSD's errno */
LOCAL INT if_name( INT index, char *name )
{
	knl_memset(name, 0, 16);
	if ( !knl_so_nb_up() ) return NB_ENXIO;
	if ( knl_so_lxname(index, name) < E_OK ) return NB_ENXIO;	/* one Linux programs do not see */
	knl_memset(name, 0, 16);
	if ( rump_tsnet_ifname(index, name) != 0 ) return NB_ENXIO;
	name[15] = 0;
	return 0;
}

/* The result of a change: the stack told of it when it was made */
LOCAL ER done( INT e )
{
	if ( e == 0 ) knl_so_netchg();
	return knl_so_nb_er(e);
}

LOCAL void sin_set( NB_SIN *s, CONST UB *a )
{
	knl_memset(s, 0, sizeof(*s));
	s->len = sizeof(*s);
	s->family = NB_AF_INET;
	if ( a != NULL ) knl_memcpy(s->addr, a, 4);
}

LOCAL BOOL linklocal6( CONST UB *a )
{
	return (BOOL)( a[0] == 0xfe && ( a[1] & 0xc0 ) == 0x80 );
}

/* An IPv6 address of interface index: a link-local one carries its zone, as NetBSD's programs give it */
LOCAL void sin6_set( NB_SIN6 *s, CONST UB *a, INT index )
{
	knl_memset(s, 0, sizeof(*s));
	s->len = sizeof(*s);
	s->family = NB_AF_INET6;
	if ( a != NULL ) {
		knl_memcpy(s->addr, a, 16);
		if ( linklocal6(a) ) s->scope = (UW)index;
	}
}

/* The mask of prefix length plen, of n bytes, into m */
LOCAL void mask_of( INT plen, UB *m, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		m[i] = ( plen >= 8 ) ? 0xff : (UB)( 0xff00 >> plen );
		plen = ( plen > 8 ) ? plen - 8 : 0;
	}
}

/* ---------------------------------------------------------------- addresses */

EXPORT ER knl_so_addr_add( INT index, INT family, CONST UB *addr, INT plen, CONST UB *brd,
			   UINT vltime, UINT pltime )
{
	char	nm[16];
	INT	e;
	UB	m[16];

	e = if_name(index, nm);
	if ( e != 0 ) return knl_so_nb_er(e);
	if ( family == AF_INET ) {
		NB_IFRA	r;

		if ( plen < 0 || plen > 32 ) return knl_so_nb_er(NB_EINVAL);
		knl_memset(&r, 0, sizeof(r));
		knl_memcpy(r.name, nm, 16);
		sin_set(&r.addr, addr);
		mask_of(plen, m, 4);
		sin_set(&r.mask, m);
		if ( brd != NULL ) sin_set(&r.brd, brd);
		return done(nb_ioctl(NB_AF_INET, NB_SIOCAIFADDR, &r));
	}
	if ( family == AF_INET6 ) {
		NB_IFRA6 r;

		if ( plen < 0 || plen > 128 ) return knl_so_nb_er(NB_EINVAL);
		knl_memset(&r, 0, sizeof(r));
		knl_memcpy(r.name, nm, 16);
		sin6_set(&r.addr, addr, index);
		mask_of(plen, m, 16);
		sin6_set(&r.mask, m, 0);
		r.mask.scope = 0;
		r.life.vltime = ( vltime != 0 ) ? vltime : NB_ND6_INFINITE;
		r.life.pltime = ( pltime != 0 ) ? pltime : NB_ND6_INFINITE;
		return done(nb_ioctl(NB_AF_INET6, NB_SIOCAIFADDR_IN6, &r));
	}
	return knl_so_nb_er(NB_EINVAL);
}

EXPORT ER knl_so_addr_del( INT index, INT family, CONST UB *addr )
{
	char	nm[16];
	INT	e;

	e = if_name(index, nm);
	if ( e != 0 ) return knl_so_nb_er(e);
	if ( family == AF_INET ) {
		NB_IFREQ r;

		knl_memset(&r, 0, sizeof(r));
		knl_memcpy(r.name, nm, 16);
		sin_set(&r.u.addr, addr);
		return done(nb_ioctl(NB_AF_INET, NB_SIOCDIFADDR, &r));
	}
	if ( family == AF_INET6 ) {
		NB_IFREQ6 r;

		knl_memset(&r, 0, sizeof(r));
		knl_memcpy(r.name, nm, 16);
		sin6_set(&r.u.addr, addr, index);
		return done(nb_ioctl(NB_AF_INET6, NB_SIOCDIFADDR_IN6, &r));
	}
	return knl_so_nb_er(NB_EINVAL);
}

/* ---------------------------------------------------------------- the interface */

EXPORT ER knl_so_link_up( INT index, BOOL up )
{
	NB_IFREQ r;
	INT	e;
	char	nm[16];

	e = if_name(index, nm);
	if ( e != 0 ) return knl_so_nb_er(e);
	knl_memset(&r, 0, sizeof(r));
	knl_memcpy(r.name, nm, 16);
	e = nb_ioctl(NB_AF_INET, NB_SIOCGIFFLAGS, &r);
	if ( e != 0 ) return knl_so_nb_er(e);
	if ( ( ( r.u.flags & NB_IFF_UP ) != 0 ) == ( up != FALSE ) ) return E_OK;	/* already so */
	if ( up ) r.u.flags |= NB_IFF_UP; else r.u.flags &= ~NB_IFF_UP;
	return done(nb_ioctl(NB_AF_INET, NB_SIOCSIFFLAGS, &r));
}

EXPORT ER knl_so_link_mtu( INT index, INT mtu )
{
	NB_IFREQ r;
	INT	e;
	char	nm[16];

	e = if_name(index, nm);
	if ( e != 0 ) return knl_so_nb_er(e);
	knl_memset(&r, 0, sizeof(r));
	knl_memcpy(r.name, nm, 16);
	r.u.mtu = mtu;
	return done(nb_ioctl(NB_AF_INET, NB_SIOCSIFMTU, &r));
}

/* ---------------------------------------------------------------- routes */

/* A sockaddr put after p, rounded to 8 bytes as the routing socket lays them; the new end */
LOCAL UB *sa_put( UB *p, CONST void *sa, INT len )
{
	knl_memcpy(p, sa, (SZ)len);
	return p + ( ( ( len - 1 ) | 7 ) + 1 );
}

/*
 * A route added or taken away: r's family, destination and prefix
 * length, its gateway (SO_RT_GATEWAY), the interface it goes out of
 * (index, 0 any), a route that throws away (SO_RT_BLACKHOLE) or answers
 * unreachable (SO_RT_REJECT). A route without a gateway leads to hosts
 * on the interface's link.
 */
EXPORT ER knl_so_route_chg( INT op, CONST T_SOROUTE *r )
{
	UB	msg[sizeof(NB_RTM) + 4 * 32], *p, m[16];
	NB_RTM	*h = (NB_RTM *)msg;
	INT	fd, e, alen;
	D	a[3], rv = 0;
	BOOL	v4 = (BOOL)( r->family == AF_INET );
	char	nm[16];

	if ( !knl_so_nb_up() ) return knl_so_nb_er(NB_ENXIO);
	if ( ( r->family != AF_INET && r->family != AF_INET6 ) || ( op != SO_RTOP_ADD && op != SO_RTOP_DEL ) ) {
		return knl_so_nb_er(NB_EINVAL);
	}
	alen = v4 ? 4 : 16;
	if ( r->plen < 0 || r->plen > alen * 8 ) return knl_so_nb_er(NB_EINVAL);
	if ( r->index != 0 && ( e = if_name(r->index, nm) ) != 0 ) return knl_so_nb_er(e);
	knl_memset(msg, 0, sizeof(msg));
	h->version = NB_RTM_VERSION;
	h->type = ( op == SO_RTOP_ADD ) ? NB_RTM_ADD : NB_RTM_DELETE;
	h->index = (UH)r->index;
	h->flags = NB_RTF_UP | NB_RTF_STATIC;
	if ( r->plen == alen * 8 ) h->flags |= NB_RTF_HOST;
	if ( r->flags & SO_RT_BLACKHOLE ) h->flags |= NB_RTF_BLACKHOLE;
	if ( r->flags & SO_RT_REJECT ) h->flags |= NB_RTF_REJECT;
	h->seq = 1;
	p = msg + sizeof(NB_RTM);

	/* the destination */
	if ( v4 ) {
		NB_SIN	s;

		sin_set(&s, r->dst);
		p = sa_put(p, &s, sizeof(s));
	} else {
		NB_SIN6	s;

		sin6_set(&s, r->dst, r->index);
		p = sa_put(p, &s, sizeof(s));
	}
	h->addrs = NB_RTA_DST;

	/*
	 * The gateway: the router's address; the loopback for a route that
	 * throws away or refuses, as NetBSD's route takes one; the interface
	 * itself for a route to its link. A deletion names none: the
	 * destination and mask choose the route.
	 */
	if ( op == SO_RTOP_ADD ) {
		if ( ( r->flags & SO_RT_GATEWAY ) != 0 || ( r->flags & ( SO_RT_BLACKHOLE | SO_RT_REJECT ) ) != 0 ) {
			UB	lo[16];

			knl_memset(lo, 0, sizeof(lo));
			if ( v4 ) {
				lo[0] = 127;
				lo[3] = 1;
			} else {
				lo[15] = 1;
			}
			if ( r->flags & SO_RT_GATEWAY ) h->flags |= NB_RTF_GATEWAY;
			if ( v4 ) {
				NB_SIN	s;

				sin_set(&s, ( r->flags & SO_RT_GATEWAY ) ? r->gw : lo);
				p = sa_put(p, &s, sizeof(s));
			} else {
				NB_SIN6	s;

				sin6_set(&s, ( r->flags & SO_RT_GATEWAY ) ? r->gw : lo, r->index);
				p = sa_put(p, &s, sizeof(s));
			}
		} else {
			NB_SDL	s;

			if ( r->index == 0 ) return knl_so_nb_er(NB_EINVAL);	/* a link, but of which interface */
			knl_memset(&s, 0, sizeof(s));
			s.len = sizeof(s);
			s.family = NB_AF_LINK;
			s.index = (UH)r->index;
			p = sa_put(p, &s, sizeof(s));
		}
		h->addrs |= NB_RTA_GATEWAY;
	}

	/* the mask, but for a route to one host */
	if ( ( h->flags & NB_RTF_HOST ) == 0 ) {
		mask_of(r->plen, m, alen);
		if ( v4 ) {
			NB_SIN	s;

			sin_set(&s, m);
			p = sa_put(p, &s, sizeof(s));
		} else {
			NB_SIN6	s;

			sin6_set(&s, m, 0);
			s.scope = 0;
			p = sa_put(p, &s, sizeof(s));
		}
		h->addrs |= NB_RTA_NETMASK;
	}

	/* the interface named */
	if ( r->index != 0 && op == SO_RTOP_ADD ) {
		NB_SDL	s;

		knl_memset(&s, 0, sizeof(s));
		s.len = sizeof(s);
		s.family = NB_AF_LINK;
		s.index = (UH)r->index;
		p = sa_put(p, &s, sizeof(s));
		h->addrs |= NB_RTA_IFP;
	}
	h->msglen = (UH)( p - msg );

	fd = nb_socket(NB_PF_ROUTE, NB_SOCK_RAW);
	if ( fd < 0 ) return knl_so_nb_er(-fd);
	a[0] = fd; a[1] = A(msg); a[2] = h->msglen;
	e = knl_so_nb_call(NB_SYS_write, a, 3, &rv);
	nb_close(fd);
	return done(e);
}
