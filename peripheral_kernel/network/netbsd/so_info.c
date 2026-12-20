/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	so_info.c
 *	What the NetBSD stack has now: its interfaces, addresses, routes,
 *	neighbours and sockets (include/ts/soinfo.h, design 9.9).
 *
 *	Everything is read from the stack at the time of the call, through
 *	its sysctl as NetBSD's own ifconfig, route, arp and netstat read it:
 *	the interfaces and their addresses with NET_RT_IFLIST, the routes
 *	with NET_RT_DUMP, the neighbours (ARP, NDP) with NET_RT_FLAGS and
 *	RTF_LLDATA, the sockets with the pcblist of each protocol, the queue
 *	to send with net.interfaces.<name>.sndq. Those of NetBSD's records
 *	the rump kernel lays out are mirrored here (if_msghdr, ifa_msghdr,
 *	rt_msghdr, kinfo_pcb, sysctlnode of NetBSD 11 on a 64 bit machine);
 *	a record of another version or length is passed over.
 *
 *	The names of the interfaces Linux programs see are made here alone
 *	(knl_so_lxname, knl_so_lxindex), so that the netlink answers, the
 *	ioctls and /proc/net of the Linux layer say the same.
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/dlog.h>
#include "tstdlib.h"
#include "rumpglue.h"
#include "so_nb.h"
#include <ts/soinfo.h>
#include "../../../device/net/netsel.h"

/* The card in use (netsel.c), in a build that can choose the Wi-Fi */
IMPORT INT	knl_netsel_card( void ) __attribute__((weak));

/* ---------------------------------------------------------------- NetBSD's numbers */

#define NB_CTL_NET		4
#define NB_CTL_QUERY		(-2)
#define NB_PF_ROUTE		34
#define NB_AF_INET		2
#define NB_AF_INET6		24
#define NB_AF_LINK		18
#define NB_IPPROTO_TCP		6
#define NB_IPPROTO_UDP		17
#define NB_IPPROTO_RAW		255
#define NB_NET_RT_DUMP		1
#define NB_NET_RT_FLAGS		2
#define NB_NET_RT_IFLIST	6
#define NB_RTM_VERSION		4
#define NB_RTM_GET		0x4
#define NB_RTM_IFINFO		0x14
#define NB_RTM_NEWADDR		0x16
#define NB_RTF_LLDATA		0x400
#define NB_RTF_ANNOUNCE		0x20000
#define NB_RTF_LOCAL		0x40000
#define NB_RTF_BROADCAST	0x80000
#define NB_RTAX_DST		0
#define NB_RTAX_GATEWAY		1
#define NB_RTAX_NETMASK		2
#define NB_RTAX_IFP		4
#define NB_RTAX_IFA		5
#define NB_RTAX_BRD		7
#define NB_RTAX_MAX		9
#define NB_SYSCTL_VERSION	0x01000000
#define NB_ENOMEM		12
#define NB_SOL_SOCKET		0xffff
#define NB_SO_TYPE		0x1008

#define NB_IFF_UP		0x0001
#define NB_IFF_BROADCAST	0x0002
#define NB_IFF_DEBUG		0x0004
#define NB_IFF_LOOPBACK		0x0008
#define NB_IFF_POINTOPOINT	0x0010
#define NB_IFF_NOARP		0x0080
#define NB_IFF_PROMISC		0x0100
#define NB_IFF_ALLMULTI		0x0200
#define NB_IFF_MULTICAST	0x8000

#define NB_IFT_ETHER		0x06
#define NB_IFT_LOOP		0x18
#define NB_IFT_IEEE80211	0x47

#define NB_LINK_STATE_DOWN	1
#define NB_LINK_STATE_UP	2

/* struct if_data */
typedef struct {
	UB	type, addrlen, hdrlen, pad;
	INT	link_state;
	UD	mtu, metric, baudrate;
	UD	ipackets, ierrors, opackets, oerrors, collisions;
	UD	ibytes, obytes, imcasts, omcasts, iqdrops, noproto;
	D	lastchange[2];
} NB_IFDATA;

/* struct if_msghdr (RTM_IFINFO), aligned to 64 bits as the kernel lays it */
typedef struct {
	UH	msglen;
	UB	version, type;
	INT	addrs;
	INT	flags;
	UH	index, pad;
	NB_IFDATA data;
} __attribute__((aligned(8))) NB_IFM;

/* struct ifa_msghdr (RTM_NEWADDR) */
typedef struct {
	UH	msglen;
	UB	version, type;
	UH	index, pad;
	INT	flags;
	INT	addrs;
	INT	pid;
	INT	addrflags;
	INT	metric;
} __attribute__((aligned(8))) NB_IFAM;

/* struct rt_msghdr with its struct rt_metrics */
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

/* struct kinfo_pcb */
typedef struct {
	UD	pcbaddr, ppcbaddr, sockaddr;
	UW	family, type, protocol, pflags;
	UW	sostate, prstate;
	W	tstate;
	UW	tflags;
	UD	rcvq, sndq;
	UB	src[264];
	UB	dst[264];
	UD	inode, vnode, conn, refs, nextref;
} NB_PCB;

/* struct sysctlnode */
typedef struct {
	UW	flags;
	W	num;
	char	name[32];
	UW	ver, rsvd;
	UD	un[2];
	UD	size, func, parent, desc;
} NB_SNODE;

typedef char nb_ifm_size[( sizeof(NB_IFM) == 152 ) ? 1 : -1];
typedef char nb_ifam_size[( sizeof(NB_IFAM) == 32 ) ? 1 : -1];
typedef char nb_rtm_size[( sizeof(NB_RTM) == 120 ) ? 1 : -1];
typedef char nb_pcb_size[( sizeof(NB_PCB) == 640 ) ? 1 : -1];
typedef char nb_snode_size[( sizeof(NB_SNODE) == 96 ) ? 1 : -1];

#define A(x)	((D)(UBINT)(x))

/* ---------------------------------------------------------------- sysctl */

LOCAL INT nb_sysctl( CONST INT *name, INT nlen, void *old, UD *p_oldlen, CONST void *newp, UD newlen )
{
	D	a[6];

	a[0] = A(name); a[1] = nlen; a[2] = A(old); a[3] = A(p_oldlen); a[4] = A(newp); a[5] = (D)newlen;
	return knl_so_nb_call(NB_SYS___sysctl, a, 6, NULL);
}

/*
 * The whole of what name answers, in a block of its own (*p_buf, Kfree):
 * its size asked first, then read with some room for what came meanwhile
 */
LOCAL ER nb_sysctl_all( CONST INT *name, INT nlen, UB **p_buf, UD *p_len )
{
	UB	*b;
	UD	len;
	INT	e, tries;

	*p_buf = NULL;
	*p_len = 0;
	for ( tries = 0; tries < 4; tries++ ) {
		len = 0;
		e = nb_sysctl(name, nlen, NULL, &len, NULL, 0);
		if ( e != 0 ) return knl_so_nb_er(e);
		len += len / 4 + 1024;
		b = (UB *)Kmalloc((SZ)len);
		if ( b == NULL ) return E_NOMEM;
		e = nb_sysctl(name, nlen, b, &len, NULL, 0);
		if ( e == 0 ) {
			*p_buf = b;
			*p_len = len;
			return E_OK;
		}
		Kfree(b);
		if ( e != NB_ENOMEM ) return knl_so_nb_er(e);
	}
	return E_NOMEM;
}

/* The number of the child of node mib (nlen numbers) named name, -1 for none */
LOCAL INT nb_child( CONST INT *mib, INT nlen, CONST char *name )
{
	INT	q[8];
	NB_SNODE qn, *l;
	UD	len = 0;
	INT	i, e, n, r = -1;

	if ( nlen >= 8 ) return -1;
	for ( i = 0; i < nlen; i++ ) q[i] = mib[i];
	q[nlen] = NB_CTL_QUERY;
	knl_memset(&qn, 0, sizeof(qn));
	qn.flags = NB_SYSCTL_VERSION;
	e = nb_sysctl(q, nlen + 1, NULL, &len, &qn, sizeof(qn));
	if ( e != 0 || len == 0 ) return -1;
	len += 8 * sizeof(NB_SNODE);
	l = (NB_SNODE *)Kmalloc((SZ)len);
	if ( l == NULL ) return -1;
	e = nb_sysctl(q, nlen + 1, l, &len, &qn, sizeof(qn));
	n = ( e == 0 ) ? (INT)( len / sizeof(NB_SNODE) ) : 0;
	for ( i = 0; i < n; i++ ) {
		l[i].name[31] = 0;
		if ( knl_strcmp(l[i].name, name) == 0 ) {
			r = l[i].num;
			break;
		}
	}
	Kfree(l);
	return r;
}

/* A number of node mib (an int or a quad, as it is), -1 for none */
LOCAL D nb_number( CONST INT *mib, INT nlen )
{
	UD	v = 0, len = sizeof(v);

	if ( nb_sysctl(mib, nlen, &v, &len, NULL, 0) != 0 ) return -1;
	return ( len == sizeof(UW) ) ? (D)(W)(UW)v : (D)v;
}

/* ---------------------------------------------------------------- names */

LOCAL BOOL has_head( CONST char *s, CONST char *head )
{
	while ( *head != 0 ) {
		if ( *s++ != *head++ ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL same16( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL card_wifi( void )
{
	return (BOOL)( knl_netsel_card != NULL && knl_netsel_card() == NETSEL_WIFI );
}

/* Interfaces the stack keeps for itself: the radio under the card's interface, the simulator's access point */
LOCAL BOOL if_hidden( CONST char *nb )
{
	return (BOOL)( has_head(nb, "bwfm") || has_head(nb, "wsimap") );
}

/* The name a Linux program sees for the stack's interface nb, into lx (SO_LXNAME_MAX) */
LOCAL void if_lxname( CONST char *nb, char *lx )
{
	INT	i;

	if ( knl_strcmp(nb, SO_IFNAME) == 0 ) {
		knl_strcpy(lx, card_wifi() ? "wlan0" : "eth0");
	} else if ( knl_strcmp(nb, "lo0") == 0 ) {
		knl_strcpy(lx, "lo");
	} else {
		for ( i = 0; i < SO_LXNAME_MAX - 1 && nb[i] != 0; i++ ) lx[i] = nb[i];
		lx[i] = 0;
	}
}

EXPORT INT knl_so_lxname( INT index, char *name )
{
	char	nb[16];

	if ( !knl_so_nb_up() || rump_tsnet_ifname(index, nb) != 0 ) return E_NOEXS;
	nb[15] = 0;
	if ( if_hidden(nb) ) return E_NOEXS;
	if_lxname(nb, name);
	return E_OK;
}

EXPORT INT knl_so_lxindex( CONST char *name )
{
	char	nb[16], lx[SO_LXNAME_MAX];
	INT	idx;

	if ( !knl_so_nb_up() || name == NULL ) return E_NOEXS;
	if ( knl_strcmp(name, "lo") == 0 ) {
		knl_strcpy(nb, "lo0");
	} else if ( knl_strcmp(name, card_wifi() ? "wlan0" : "eth0") == 0 ) {
		knl_strcpy(nb, SO_IFNAME);
	} else {
		if ( knl_strlen(name) >= (SZ)sizeof(nb) ) return E_NOEXS;
		knl_strcpy(nb, name);
	}
	if ( if_hidden(nb) ) return E_NOEXS;
	idx = rump_tsnet_ifindex(nb);
	if ( idx <= 0 ) return E_NOEXS;
	if_lxname(nb, lx);
	return ( knl_strcmp(lx, name) == 0 ) ? idx : E_NOEXS;	/* lo0, neta0 are not the Linux names */
}

/* ---------------------------------------------------------------- addresses in the records */

/* Where each address of a record is (addrs its RTA_ bits), NULL for one it has not */
LOCAL void sa_split( CONST UB *p, CONST UB *end, INT addrs, CONST UB *sa[NB_RTAX_MAX] )
{
	INT	i, len;

	for ( i = 0; i < NB_RTAX_MAX; i++ ) {
		sa[i] = NULL;
		if ( ( addrs & ( 1 << i ) ) == 0 ) continue;
		if ( p + 2 > end ) continue;
		sa[i] = p;
		len = p[0];
		p += ( len > 0 ) ? ( ( ( len - 1 ) | 7 ) + 1 ) : 8;
	}
}

/*
 * The address of a sockaddr of the stack into a (16 bytes): its family
 * (AF_INET, AF_INET6), or 0 for one of another. The interface the
 * stack keeps in bytes 2 and 3 of a link-local IPv6 address is taken
 * out, as NetBSD's own programs take it.
 */
LOCAL INT sa_addr( CONST UB *sa, UB *a )
{
	INT	len, n, i;

	knl_memset(a, 0, 16);
	if ( sa == NULL ) return 0;
	len = sa[0];
	if ( sa[1] == NB_AF_INET ) {
		n = len - 4;
		if ( n > 4 ) n = 4;
		for ( i = 0; i < n; i++ ) a[i] = sa[4 + i];
		return AF_INET;
	}
	if ( sa[1] == NB_AF_INET6 ) {
		n = len - 8;
		if ( n > 16 ) n = 16;
		for ( i = 0; i < n; i++ ) a[i] = sa[8 + i];
		if ( ( a[0] == 0xfe && ( a[1] & 0xc0 ) == 0x80 ) || ( a[0] == 0xff && ( a[1] & 0x0f ) == 0x02 ) ) {
			a[2] = a[3] = 0;
		}
		return AF_INET6;
	}
	return 0;
}

/* The prefix length of a mask of family fam (the record may cut off its zero bytes) */
LOCAL INT sa_plen( CONST UB *sa, INT fam )
{
	INT	off = ( fam == AF_INET ) ? 4 : 8, all = ( fam == AF_INET ) ? 32 : 128;
	INT	n, i, b = 0;
	UB	m;

	if ( sa == NULL ) return all;
	n = sa[0] - off;
	if ( n > all / 8 ) n = all / 8;
	for ( i = 0; i < n; i++ ) {
		m = sa[off + i];
		if ( m == 0xff ) {
			b += 8;
			continue;
		}
		while ( m & 0x80 ) {
			b++;
			m = (UB)( m << 1 );
		}
		break;
	}
	return b;
}

LOCAL UINT lif_flags( INT nb, INT link )
{
	UINT	f = 0;

	if ( nb & NB_IFF_UP )		f |= SO_LIF_UP;
	if ( nb & NB_IFF_BROADCAST )	f |= SO_LIF_BROADCAST;
	if ( nb & NB_IFF_DEBUG )	f |= SO_LIF_DEBUG;
	if ( nb & NB_IFF_LOOPBACK )	f |= SO_LIF_LOOPBACK;
	if ( nb & NB_IFF_POINTOPOINT )	f |= SO_LIF_POINTOPOINT;
	if ( nb & NB_IFF_NOARP )	f |= SO_LIF_NOARP;
	if ( nb & NB_IFF_PROMISC )	f |= SO_LIF_PROMISC;
	if ( nb & NB_IFF_ALLMULTI )	f |= SO_LIF_ALLMULTI;
	if ( nb & NB_IFF_MULTICAST )	f |= SO_LIF_MULTICAST;
	/* Linux's RUNNING and LOWER_UP: up, and its link not down (a link that says nothing, as the loopback, carries) */
	if ( ( nb & NB_IFF_UP ) && link != NB_LINK_STATE_DOWN ) f |= SO_LIF_RUNNING | SO_LIF_LOWER_UP;
	return f;
}

/* The queue to send of interface nb: its room and what it dropped (net.interfaces.<nb>.sndq) */
LOCAL void sndq_of( CONST char *nb, INT *p_qlen, UD *p_drops )
{
	INT	mib[6];
	D	v;

	*p_qlen = -1;
	*p_drops = 0;
	mib[0] = NB_CTL_NET;
	if ( ( mib[1] = nb_child(mib, 1, "interfaces") ) < 0 ) return;
	if ( ( mib[2] = nb_child(mib, 2, nb) ) < 0 ) return;
	if ( ( mib[3] = nb_child(mib, 3, "sndq") ) < 0 ) return;
	if ( ( mib[4] = nb_child(mib, 4, "maxlen") ) >= 0 && ( v = nb_number(mib, 5) ) >= 0 ) *p_qlen = (INT)v;
	if ( ( mib[4] = nb_child(mib, 4, "drops") ) >= 0 && ( v = nb_number(mib, 5) ) >= 0 ) *p_drops = (UD)v;
}

/* ---------------------------------------------------------------- interfaces and their addresses */

/* The stack's interface list (NET_RT_IFLIST of every family) */
LOCAL ER iflist( UB **p_buf, UD *p_len )
{
	INT	mib[6] = { NB_CTL_NET, NB_PF_ROUTE, 0, 0, NB_NET_RT_IFLIST, 0 };

	if ( !knl_so_nb_up() ) return E_OBJ;
	return nb_sysctl_all(mib, 6, p_buf, p_len);
}

/* Whether interface index is one a Linux program sees */
LOCAL BOOL if_shown( INT index )
{
	char	nb[16];

	if ( rump_tsnet_ifname(index, nb) != 0 ) return FALSE;
	nb[15] = 0;
	return (BOOL)!if_hidden(nb);
}

EXPORT INT knl_so_links( T_SOLINK **p_list )
{
	UB		*b, *p, *end;
	UD		len;
	CONST UB	*sa[NB_RTAX_MAX];
	T_SOLINK	*l, *k;
	CONST NB_IFM	*m;
	char		nb[16];
	INT		n = 0, cap = 0, i, nlen, alen;
	ER		er;

	*p_list = NULL;
	er = iflist(&b, &len);
	if ( er < E_OK ) return er;
	for ( p = b, end = b + len; p + 4 <= end && ( (NB_IFM *)p )->msglen > 0; p += ( (NB_IFM *)p )->msglen ) {
		if ( ( (NB_IFM *)p )->type == NB_RTM_IFINFO ) cap++;
	}
	l = ( cap > 0 ) ? (T_SOLINK *)Kmalloc(sizeof(T_SOLINK) * (SZ)cap) : NULL;
	if ( cap > 0 && l == NULL ) {
		Kfree(b);
		return E_NOMEM;
	}
	for ( p = b; p + 4 <= end && ( (NB_IFM *)p )->msglen > 0; p += ( (NB_IFM *)p )->msglen ) {
		m = (CONST NB_IFM *)p;
		if ( m->type != NB_RTM_IFINFO || m->version != NB_RTM_VERSION || m->msglen < sizeof(NB_IFM)
		  || p + m->msglen > end || n >= cap ) continue;
		sa_split(p + sizeof(NB_IFM), p + m->msglen, m->addrs, sa);
		if ( sa[NB_RTAX_IFP] == NULL || sa[NB_RTAX_IFP][1] != NB_AF_LINK ) continue;
		nlen = sa[NB_RTAX_IFP][5];
		alen = sa[NB_RTAX_IFP][6];
		if ( nlen > 15 ) nlen = 15;
		for ( i = 0; i < nlen; i++ ) nb[i] = (char)sa[NB_RTAX_IFP][8 + i];
		nb[nlen] = 0;
		if ( if_hidden(nb) ) continue;
		k = &l[n++];
		knl_memset(k, 0, sizeof(*k));
		k->index = m->index;
		if_lxname(nb, k->name);
		k->link = ( m->data.link_state == NB_LINK_STATE_UP ) ? SO_LINK_UP
			: ( m->data.link_state == NB_LINK_STATE_DOWN ) ? SO_LINK_DOWN : SO_LINK_UNKNOWN;
		k->flags = lif_flags(m->flags, m->data.link_state);
		k->hwtype = ( m->data.type == NB_IFT_ETHER || m->data.type == NB_IFT_IEEE80211 ) ? SO_LHW_ETHER
			  : ( m->data.type == NB_IFT_LOOP ) ? SO_LHW_LOOPBACK : SO_LHW_NONE;
		k->mtu = (INT)m->data.mtu;
		k->metric = (INT)m->data.metric;
		if ( alen > 8 ) alen = 0;
		k->alen = alen;
		for ( i = 0; i < alen; i++ ) k->addr[i] = sa[NB_RTAX_IFP][8 + sa[NB_RTAX_IFP][5] + i];
		if ( k->hwtype == SO_LHW_ETHER && ( m->flags & NB_IFF_BROADCAST ) ) {
			knl_memset(k->brd, 0xff, (SZ)alen);	/* Ethernet's broadcast address */
		}
		if ( k->hwtype == SO_LHW_LOOPBACK && alen == 0 ) {
			k->alen = 6;			/* Linux's loopback: an address of 6 zero bytes, its broadcast the same */
		}
		k->speed = m->data.baudrate;
		k->rx_bytes = m->data.ibytes;
		k->rx_packets = m->data.ipackets;
		k->rx_errors = m->data.ierrors;
		k->rx_dropped = m->data.iqdrops;
		k->rx_mcast = m->data.imcasts;
		k->tx_bytes = m->data.obytes;
		k->tx_packets = m->data.opackets;
		k->tx_errors = m->data.oerrors;
		k->collisions = m->data.collisions;
		sndq_of(nb, &k->qlen, &k->tx_dropped);
	}
	Kfree(b);
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		l = NULL;
	}
	*p_list = l;
	return n;
}

/* SO_IF6_* of NetBSD's IN6_IFF_* (the same bits) */
#define IF6_MASK	( SO_IF6_ANYCAST | SO_IF6_TENTATIVE | SO_IF6_DUPLICATED | SO_IF6_DETACHED \
			| SO_IF6_DEPRECATED | SO_IF6_AUTOCONF | SO_IF6_TEMPORARY )

EXPORT INT knl_so_ifaddrs( T_SOIFADDR **p_list )
{
	UB		*b, *p, *end;
	UD		len;
	CONST UB	*sa[NB_RTAX_MAX];
	T_SOIFADDR	*l, *k;
	CONST NB_IFAM	*m;
	T_SOIF6		*l6 = NULL;
	INT		n = 0, cap = 0, n6, i, card;
	ER		er;

	*p_list = NULL;
	er = iflist(&b, &len);
	if ( er < E_OK ) return er;
	for ( p = b, end = b + len; p + 4 <= end && ( (NB_IFAM *)p )->msglen > 0; p += ( (NB_IFAM *)p )->msglen ) {
		if ( ( (NB_IFAM *)p )->type == NB_RTM_NEWADDR ) cap++;
	}
	l = ( cap > 0 ) ? (T_SOIFADDR *)Kmalloc(sizeof(T_SOIFADDR) * (SZ)cap) : NULL;
	if ( cap > 0 && l == NULL ) {
		Kfree(b);
		return E_NOMEM;
	}
	/* the lifetimes of the card's IPv6 addresses, which the records do not carry */
	card = rump_tsnet_ifindex(SO_IFNAME);
	n6 = ( card > 0 ) ? knl_so_addrs6_all(&l6) : 0;
	if ( n6 < 0 ) n6 = 0;
	for ( p = b; p + 4 <= end && ( (NB_IFAM *)p )->msglen > 0; p += ( (NB_IFAM *)p )->msglen ) {
		m = (CONST NB_IFAM *)p;
		if ( m->type != NB_RTM_NEWADDR || m->version != NB_RTM_VERSION || m->msglen < sizeof(NB_IFAM)
		  || p + m->msglen > end || n >= cap || !if_shown(m->index) ) continue;
		sa_split(p + sizeof(NB_IFAM), p + m->msglen, m->addrs, sa);
		k = &l[n];
		knl_memset(k, 0, sizeof(*k));
		k->family = sa_addr(sa[NB_RTAX_IFA], k->addr);
		if ( k->family == 0 ) continue;
		n++;
		k->index = m->index;
		k->plen = sa_plen(sa[NB_RTAX_NETMASK], k->family);
		k->hasbrd = (BOOL)( sa_addr(sa[NB_RTAX_BRD], k->brd) == k->family );
		k->vltime = k->pltime = SO_IFA_FOREVER;
		if ( k->family == AF_INET6 ) {
			k->flags = (UINT)m->addrflags & IF6_MASK;
			for ( i = 0; m->index == card && i < n6; i++ ) {
				if ( same16(l6[i].addr, k->addr) ) {
					k->vltime = l6[i].vltime;
					k->pltime = l6[i].pltime;
					break;
				}
			}
		}
	}
	if ( l6 != NULL ) Kfree(l6);
	Kfree(b);
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		l = NULL;
	}
	*p_list = l;
	return n;
}

/* ---------------------------------------------------------------- routes and neighbours */

LOCAL INT nb_af( INT family )
{
	return ( family == AF_INET ) ? NB_AF_INET : ( family == AF_INET6 ) ? NB_AF_INET6 : -1;
}

/* The records of the routing table of family (op NET_RT_DUMP, or NET_RT_FLAGS with arg) */
LOCAL ER rtlist( INT family, INT op, INT arg, UB **p_buf, UD *p_len )
{
	INT	mib[6] = { NB_CTL_NET, NB_PF_ROUTE, 0, 0, op, arg };

	if ( !knl_so_nb_up() ) return E_OBJ;
	mib[3] = nb_af(family);
	if ( mib[3] < 0 ) return E_PAR;
	return nb_sysctl_all(mib, 6, p_buf, p_len);
}

/* How many records of type there are */
LOCAL INT rt_count( CONST UB *b, UD len, UB type )
{
	CONST UB	*p, *end = b + len;
	INT		n = 0;

	for ( p = b; p + 4 <= end && ( (NB_RTM *)p )->msglen > 0; p += ( (NB_RTM *)p )->msglen ) {
		if ( ( (NB_RTM *)p )->type == type ) n++;
	}
	return n;
}

EXPORT INT knl_so_routes( INT family, T_SOROUTE **p_list )
{
	UB		*b, *p, *end, gw[16];
	UD		len;
	CONST UB	*sa[NB_RTAX_MAX];
	T_SOROUTE	*l, *k;
	CONST NB_RTM	*m;
	INT		n = 0, cap;
	ER		er;

	*p_list = NULL;
	er = rtlist(family, NB_NET_RT_DUMP, 0, &b, &len);
	if ( er < E_OK ) return er;
	cap = rt_count(b, len, NB_RTM_GET);
	l = ( cap > 0 ) ? (T_SOROUTE *)Kmalloc(sizeof(T_SOROUTE) * (SZ)cap) : NULL;
	if ( cap > 0 && l == NULL ) {
		Kfree(b);
		return E_NOMEM;
	}
	for ( p = b, end = b + len; p + 4 <= end && ( (NB_RTM *)p )->msglen > 0; p += ( (NB_RTM *)p )->msglen ) {
		m = (CONST NB_RTM *)p;
		if ( m->type != NB_RTM_GET || m->version != NB_RTM_VERSION || m->msglen < sizeof(NB_RTM)
		  || p + m->msglen > end || n >= cap ) continue;
		if ( m->flags & NB_RTF_LLDATA ) continue;		/* a neighbour, not a route */
		if ( m->index != 0 && !if_shown(m->index) ) continue;
		sa_split(p + sizeof(NB_RTM), p + m->msglen, m->addrs, sa);
		k = &l[n];
		knl_memset(k, 0, sizeof(*k));
		k->family = sa_addr(sa[NB_RTAX_DST], k->dst);
		if ( k->family != family ) continue;
		n++;
		k->index = m->index;
		k->flags = (UINT)m->flags & ( SO_RT_UP | SO_RT_GATEWAY | SO_RT_HOST | SO_RT_REJECT | SO_RT_DYNAMIC
					      | SO_RT_MODIFIED | SO_RT_CONNECTED | SO_RT_STATIC | SO_RT_BLACKHOLE );
		if ( m->flags & NB_RTF_LOCAL )		k->flags |= SO_RT_LOCAL;
		if ( m->flags & NB_RTF_BROADCAST )	k->flags |= SO_RT_BROADCAST;
		k->plen = ( m->flags & SO_RT_HOST ) ? ( ( family == AF_INET ) ? 32 : 128 )
			: sa_plen(sa[NB_RTAX_NETMASK], family);
		if ( ( m->flags & SO_RT_GATEWAY ) && sa_addr(sa[NB_RTAX_GATEWAY], gw) == family ) {
			knl_memcpy(k->gw, gw, 16);
		} else {
			k->flags &= ~SO_RT_GATEWAY;
		}
		k->hassrc = (BOOL)( sa_addr(sa[NB_RTAX_IFA], k->src) == family );
		k->mtu = (UINT)m->mtu;
		k->use = (UINT)m->use;
	}
	Kfree(b);
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		l = NULL;
	}
	*p_list = l;
	return n;
}

EXPORT INT knl_so_neighs( INT family, T_SONEIGH **p_list )
{
	UB		*b, *p, *end;
	UD		len;
	CONST UB	*sa[NB_RTAX_MAX], *dl;
	T_SONEIGH	*l, *k;
	CONST NB_RTM	*m;
	INT		n = 0, cap, i, alen;
	ER		er;

	*p_list = NULL;
	er = rtlist(family, NB_NET_RT_FLAGS, NB_RTF_LLDATA, &b, &len);
	if ( er < E_OK ) return er;
	cap = rt_count(b, len, NB_RTM_GET);
	l = ( cap > 0 ) ? (T_SONEIGH *)Kmalloc(sizeof(T_SONEIGH) * (SZ)cap) : NULL;
	if ( cap > 0 && l == NULL ) {
		Kfree(b);
		return E_NOMEM;
	}
	for ( p = b, end = b + len; p + 4 <= end && ( (NB_RTM *)p )->msglen > 0; p += ( (NB_RTM *)p )->msglen ) {
		m = (CONST NB_RTM *)p;
		if ( m->type != NB_RTM_GET || m->version != NB_RTM_VERSION || m->msglen < sizeof(NB_RTM)
		  || p + m->msglen > end || n >= cap || !if_shown(m->index) ) continue;
		sa_split(p + sizeof(NB_RTM), p + m->msglen, m->addrs, sa);
		k = &l[n];
		knl_memset(k, 0, sizeof(*k));
		k->family = sa_addr(sa[NB_RTAX_DST], k->addr);
		if ( k->family != family ) continue;
		n++;
		k->index = m->index;
		dl = sa[NB_RTAX_GATEWAY];
		if ( dl != NULL && dl[1] == NB_AF_LINK ) {
			alen = dl[6];
			if ( alen > 8 ) alen = 0;
			k->alen = alen;
			for ( i = 0; i < alen; i++ ) k->ll[i] = dl[8 + dl[5] + i];
			if ( alen > 0 ) k->flags |= SO_NB_VALID;
		}
		if ( m->flags & SO_RT_STATIC )		k->flags |= SO_NB_STATIC;
		if ( m->flags & NB_RTF_ANNOUNCE )	k->flags |= SO_NB_PROXY;
		k->expire = ( m->expire > 0 ) ? (UD)m->expire : 0;
	}
	Kfree(b);
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		l = NULL;
	}
	*p_list = l;
	return n;
}

/* ---------------------------------------------------------------- sockets */

/* What the socket numbers of so_api.c are, to find each control block's */
typedef struct {
	INT	s;
	ID	owner;
	INT	family, type;
	UB	la[16], fa[16];
	UINT	lp, fp;
	BOOL	conn;
} SOWHO;

/* An address of the stack's sockaddr_in or _in6: its family, address and port */
LOCAL INT sa_port( CONST UB *sa, UB *a, UINT *p_port )
{
	INT	f = sa_addr(sa, a);

	*p_port = ( f != 0 ) ? ( (UINT)sa[2] << 8 ) | sa[3] : 0;
	return f;
}

/* Each socket of the table, with its family, type and addresses (*p_w, Kfree) */
LOCAL INT so_who( SOWHO **p_w )
{
	INT	*nums;
	ID	*own;
	SOWHO	*w;
	UB	sa[128];
	UINT	sl;
	D	a[5];
	INT	max, n, i, k = 0, fd, type;
	UINT	tl;

	*p_w = NULL;
	max = knl_so_count(NULL) + 16;
	nums = (INT *)Kmalloc(sizeof(INT) * (SZ)max);
	own = (ID *)Kmalloc(sizeof(ID) * (SZ)max);
	w = (SOWHO *)Kmalloc(sizeof(SOWHO) * (SZ)max);
	if ( nums == NULL || own == NULL || w == NULL ) {
		if ( nums != NULL ) Kfree(nums);
		if ( own != NULL ) Kfree(own);
		if ( w != NULL ) Kfree(w);
		return 0;
	}
	n = knl_so_nb_list(nums, own, max);
	if ( n > max ) n = max;
	for ( i = 0; i < n; i++ ) {
		fd = knl_so_nb_fd(nums[i]);
		if ( fd < 0 ) continue;
		knl_memset(&w[k], 0, sizeof(w[k]));
		w[k].s = nums[i];
		w[k].owner = own[i];
		type = 0;
		tl = sizeof(type);
		a[0] = fd; a[1] = NB_SOL_SOCKET; a[2] = NB_SO_TYPE; a[3] = A(&type); a[4] = A(&tl);
		if ( knl_so_nb_call(NB_SYS_getsockopt, a, 5, NULL) != 0 ) continue;
		w[k].type = type;
		sl = sizeof(sa);
		knl_memset(sa, 0, sizeof(sa));
		a[1] = A(sa); a[2] = A(&sl);
		if ( knl_so_nb_call(NB_SYS_getsockname, a, 3, NULL) != 0 ) continue;
		w[k].family = sa_port(sa, w[k].la, &w[k].lp);
		if ( w[k].family == 0 ) continue;
		sl = sizeof(sa);
		knl_memset(sa, 0, sizeof(sa));
		if ( knl_so_nb_call(NB_SYS_getpeername, a, 3, NULL) == 0 ) {
			w[k].conn = (BOOL)( sa_port(sa, w[k].fa, &w[k].fp) == w[k].family );
		}
		k++;
	}
	Kfree(nums);
	Kfree(own);
	if ( k == 0 ) {
		Kfree(w);
		w = NULL;
	}
	*p_w = w;
	return k;
}

EXPORT INT knl_so_pcbs( INT family, INT proto, T_SOPCB **p_list )
{
	LOCAL INT	pcbnum[2][3] = { { -1, -1, -1 }, { -1, -1, -1 } };	/* the pcblist node of each */
	INT		mib[8];
	UB		*b = NULL;
	UD		len = 0;
	T_SOPCB		*l = NULL, *k;
	SOWHO		*w = NULL;
	NB_PCB		*c;
	INT		fi, pi, n = 0, nw, cap, i, j, e;
	BOOL		v4 = (BOOL)( family == AF_INET );

	*p_list = NULL;
	if ( !knl_so_nb_up() ) return E_OBJ;
	if ( family != AF_INET && family != AF_INET6 ) return E_PAR;
	fi = v4 ? 0 : 1;
	pi = ( proto == IPPROTO_TCP ) ? 0 : ( proto == IPPROTO_UDP ) ? 1 : ( proto == IPPROTO_RAW ) ? 2 : -1;
	if ( pi < 0 ) return E_PAR;
	mib[0] = NB_CTL_NET;
	mib[1] = v4 ? NB_AF_INET : NB_AF_INET6;
	mib[2] = ( pi == 0 ) ? NB_IPPROTO_TCP : ( pi == 1 ) ? NB_IPPROTO_UDP : NB_IPPROTO_RAW;
	if ( pcbnum[fi][pi] < 0 ) pcbnum[fi][pi] = nb_child(mib, 3, "pcblist");
	if ( pcbnum[fi][pi] < 0 ) return E_NOSPT;
	mib[3] = pcbnum[fi][pi];
	mib[4] = 0;				/* PCB_ALL */
	mib[5] = 0;
	mib[6] = sizeof(NB_PCB);
	mib[7] = 0x7fffffff;
	e = nb_sysctl(mib, 8, NULL, &len, NULL, 0);
	if ( e != 0 ) return knl_so_nb_er(e);
	len += 16 * sizeof(NB_PCB);
	b = (UB *)Kmalloc((SZ)len);
	if ( b == NULL ) return E_NOMEM;
	mib[7] = (INT)( len / sizeof(NB_PCB) );
	e = nb_sysctl(mib, 8, b, &len, NULL, 0);
	if ( e != 0 ) {
		Kfree(b);
		return knl_so_nb_er(e);
	}
	cap = (INT)( len / sizeof(NB_PCB) );
	l = ( cap > 0 ) ? (T_SOPCB *)Kmalloc(sizeof(T_SOPCB) * (SZ)cap) : NULL;
	if ( cap > 0 && l == NULL ) {
		Kfree(b);
		return E_NOMEM;
	}
	nw = ( cap > 0 ) ? so_who(&w) : 0;
	for ( i = 0; i < cap; i++ ) {
		c = (NB_PCB *)( b + (UD)i * sizeof(NB_PCB) );
		k = &l[n];
		knl_memset(k, 0, sizeof(*k));
		if ( sa_port(c->src, k->laddr, &k->lport) != family ) continue;
		k->conn = (BOOL)( sa_port(c->dst, k->faddr, &k->fport) == family );
		k->family = family;
		k->proto = (INT)c->protocol;
		k->state = ( pi == 0 ) ? (INT)c->tstate : SO_TCPS_CLOSED;
		k->rxq = c->rcvq;
		k->txq = c->sndq;
		k->s = -1;
		for ( j = 0; j < nw; j++ ) {
			if ( w[j].family != family || w[j].lp != k->lport || w[j].conn != k->conn
			  || !same16(w[j].la, k->laddr) ) continue;
			if ( k->conn && ( w[j].fp != k->fport || !same16(w[j].fa, k->faddr) ) ) continue;
			if ( ( pi == 0 && w[j].type != SOCK_STREAM ) || ( pi == 1 && w[j].type != SOCK_DGRAM )
			  || ( pi == 2 && w[j].type != SOCK_RAW ) ) continue;
			k->s = w[j].s;
			k->owner = w[j].owner;
			break;
		}
		n++;
	}
	if ( w != NULL ) Kfree(w);
	Kfree(b);
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		l = NULL;
	}
	*p_list = l;
	return n;
}
