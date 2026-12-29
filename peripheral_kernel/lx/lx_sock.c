/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_sock.c
 *	The sockets of a Linux process (design 5.10.13).
 *
 *	A socket is an object of the compatibility layer (LXF_OBJ, kind
 *	LXO_SOCK of lx_ev.c) with a count of the descriptors that hold it,
 *	as an eventfd is: dup, fork and SCM_RIGHTS share it, the last close
 *	closes it. An AF_INET or AF_INET6 socket is a socket of the NetBSD
 *	stack (so_), the kernel's own (owner 0): it is the descriptors that
 *	hold it, not a process, as a Linux socket is a file shared by those
 *	who have it open.
 *
 *	The stack's socket never blocks (O_NONBLOCK from the start). A call
 *	that is to wait -- the Linux descriptor without O_NONBLOCK, the call
 *	without MSG_DONTWAIT -- waits on the object's wait queue of the file
 *	layer (ts/fswait.h), as a pipe's reader does: put on the queue,
 *	look again, wait. The stack wakes that queue alone at every change
 *	of the socket (knl_so_watch, the socket's upcall), so that poll,
 *	select and epoll wait on it as well. SO_RCVTIMEO and SO_SNDTIMEO are
 *	the end of such a wait.
 *
 *	Linux's struct sockaddr has no sa_len: its family is 16 bits where
 *	BSD's has the length and an 8 bit family. The numbers of the
 *	families, of SOCK_* and of the errno values are those of sodef.h
 *	already; the option names and MSG_* are turned here.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/so.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/time.h>
#include <tm/tmonitor.h>

/*
 * Options lwIP's headers have no names for (make NETSTACK=lwip), or
 * only with a feature of it built in. The numbers are BSD's; lwIP
 * answers one it does not know with ENOPROTOOPT, and so does the call.
 */
#if !TS_NETSTACK_NETBSD
#ifndef IPPROTO_ICMPV6
#define IPPROTO_ICMPV6		58
#endif
#ifndef ICMP6_FILTER
#define ICMP6_FILTER		18
#endif
#ifndef IP_ADD_MEMBERSHIP
#define IP_ADD_MEMBERSHIP	3
#define IP_DROP_MEMBERSHIP	4
#endif
#ifndef IP_MULTICAST_IF
#define IP_MULTICAST_TTL	5
#define IP_MULTICAST_IF		6
#define IP_MULTICAST_LOOP	7
#endif
#ifndef IP_RECVTOS
#define IP_RECVTOS		9
#endif
#endif

/* errno of the network, the same on every architecture */
#define LX_ENOTSOCK		88
#define LX_EDESTADDRREQ		89
#define LX_EMSGSIZE		90
#define LX_EPROTOTYPE		91
#define LX_ENOPROTOOPT		92
#define LX_ESOCKTNOSUPPORT	94
#define LX_EPROTONOSUPPORT	93
#define LX_EAFNOSUPPORT		97
#define LX_EADDRINUSE		98
#define LX_EISCONN		106
#define LX_ENOTCONN		107
#define LX_ECONNREFUSED		111
#define LX_EINPROGRESS		115

#define LX_ENOBUFS		105

#define LAF_UNSPEC	0
#define LAF_UNIX	1
#define LAF_INET	2
#define LAF_INET6	10
#define LAF_NETLINK	16

#define LIPPROTO_ICMP	1
#define LIPPROTO_ICMPV6	58

#define LSOCK_STREAM	1
#define LSOCK_DGRAM	2
#define LSOCK_RAW	3
#define LSOCK_SEQPACKET	5
#define LSOCK_TYPE	0xf
#define LSOCK_NONBLOCK	0x800
#define LSOCK_CLOEXEC	0x80000

#define LMSG_OOB	0x0001
#define LMSG_PEEK	0x0002
#define LMSG_CTRUNC	0x0008
#define LMSG_TRUNC	0x0020
#define LMSG_DONTWAIT	0x0040
#define LMSG_WAITALL	0x0100
#define LMSG_NOSIGNAL	0x4000
#define LMSG_CMSG_CLOEXEC 0x40000000

#define LSOL_SOCKET	1
#define LSOL_IP		0
#define LSOL_TCP	6
#define LSOL_IPV6	41
#define LSOL_ICMPV6	58
#define LSOL_RAW	255

#define LIP_RETOPTS	7
#define LIP_RECVTTL	12
#define LICMP6_FILTER	1

#define LSIGPIPE	13
#define LFIONREAD	0x541B
#define LFIONBIO	0x5421

#define LPOLLIN		0x0001
#define LPOLLPRI	0x0002
#define LPOLLOUT	0x0004
#define LPOLLERR	0x0008
#define LPOLLHUP	0x0010
#define LPOLLRDNORM	0x0040
#define LPOLLWRNORM	0x0100
#define LPOLLRDHUP	0x2000

#define SA_LMAX		128		/* struct sockaddr_storage */
#define SK_CHUNK	( 64 * 1024 )	/* bytes moved through the kernel at a time */

struct uxname;

typedef struct lxsock {
	INT	domain, type, proto;	/* Linux's numbers */
	INT	s;			/* the stack's socket, -1 none */
	T_FSWQ	*wq;			/* its object's wait queue (lx_ev.c) */
	UW	seq;			/* changes the stack told, for EPOLLET */
	UD	rcvtmo, sndtmo;		/* SO_RCVTIMEO, SO_SNDTIMEO in ns, 0 none */

	/* AF_UNIX: an end of a stream object, held by the socket itself */
	BOOL	ux;
	T_OBKHOLD end;			/* hnd -1: not connected; set once */
	OBPWAIT	w;			/* on the end's watchers: its changes wake wq */
	struct uxname *nm;		/* the name it is bound to, NULL none */
	BOOL	rdshut;			/* shutdown(SHUT_RD) */
	UB	name[SA_LMAX];		/* its own address and its peer's, as sodef.h has them */
	UB	peer[SA_LMAX];
	socklen_t namelen, peerlen;	/* 0: none */
	ID	peerpid;		/* SO_PEERCRED: the process of the other end as it
					   connected (listened), 0 none */
	UINT	peerid[2];		/* and the numbers of its user and group then */

	struct lxsock *anext, *aprev;	/* on the list of every socket, for /proc/net (ux_lk) */
	UD	ino;			/* its inode's number, as readlink of /proc/<pid>/fd says it */
	UD	peerino;		/* AF_UNIX: the inode of the socket at the other end, 0 none yet */
	INT	backlog;		/* listen's backlog as Linux keeps it, 0 not listening */
	UINT	uid;			/* the user of the process that made it */
	struct lxnl *nl;		/* AF_NETLINK: its answers (lx_net.c), NULL for the others */
	BOOL	ping;			/* SOCK_DGRAM of ICMP: a raw socket of the stack under it */
	UH	ident;			/* the identifier of its echo requests, its "port"; 0 not bound yet */
	BOOL	bare;			/* AF_UNIX SOCK_DGRAM: only for the ioctls of the interfaces, no messages yet */
} LXSOCK;

LOCAL LXSOCK	*sk_all = NULL;

/* ---------------------------------------------------------------- the object */

/* A change of the socket told by the stack, its lock held: only wake */
LOCAL void sk_told( void *arg )
{
	LXSOCK	*sk = (LXSOCK *)arg;

	__atomic_add_fetch(&sk->seq, 1, __ATOMIC_ACQ_REL);
	knl_fs_wake_q(sk->wq);
}

LOCAL void ux_free( LXSOCK *sk );
LOCAL void ux_lk( void );
LOCAL void ux_ulk( void );

/* A socket made: zeroed, its maker's user, on the list of every socket */
LOCAL LXSOCK *sk_alloc( void )
{
	LXSOCK	*sk = (LXSOCK *)Kmalloc(sizeof(LXSOCK));

	if ( sk == NULL ) return NULL;
	knl_memset(sk, 0, sizeof(*sk));
	sk->s = -1;
	sk->uid = knl_lx_uid(ts_get_pid());
	ux_lk();
	sk->anext = sk_all;
	if ( sk_all != NULL ) sk_all->aprev = sk;
	sk_all = sk;
	ux_ulk();
	return sk;
}

/* Its inode's number once its descriptor fd is there: that of its object, as fstat and readlink say */
LOCAL void sk_ino( LXSOCK *sk, BINT fd )
{
	struct lxobj *o = NULL;
	INT	h;
	UW	gen;

	if ( fd < 0 ) return;
	if ( knl_lx_fd_what(knl_lx_me(), (INT)fd, &h, &o, &gen) == LXF_OBJ && o != NULL ) {
		sk->ino = (UD)(UBINT)o & 0xFFFFFFFFULL;
	}
	if ( o != NULL ) knl_lx_obj_drop(o);
}

/* The process waiting on the socket told of a change made here */
LOCAL void sk_wake( LXSOCK *sk )
{
	__atomic_add_fetch(&sk->seq, 1, __ATOMIC_ACQ_REL);
	knl_fs_wake_q(sk->wq);
}

/* The object of a socket of the stack (so_getobj), E_NOEXS for one of AF_UNIX or one not made yet */
EXPORT ER knl_lx_sock_uuid( LXSOCK *sk, TS_UUID *p_uuid )
{
	if ( sk == NULL || sk->ux || sk->s < 0 ) {
		return E_NOEXS;
	}
	return so_getobj(sk->s, p_uuid);
}

/* The last descriptor gone: the stack's socket closed, which stops the notices first */
EXPORT void knl_lx_sock_free( LXSOCK *sk )
{
	ux_lk();
	if ( sk->aprev != NULL ) sk->aprev->anext = sk->anext; else sk_all = sk->anext;
	if ( sk->anext != NULL ) sk->anext->aprev = sk->aprev;
	ux_ulk();
	if ( sk->s >= 0 ) (void)so_close(sk->s);
	if ( sk->ux ) ux_free(sk);
	if ( sk->nl != NULL ) knl_lx_nl_free(sk->nl);
	Kfree(sk);
}

/*
 * A new descriptor of a socket of the stack s, its queue the object's:
 * the number, or -errno (s closed)
 */
LOCAL BINT sk_fd( INT s, INT domain, INT type, INT proto, BOOL nonblock, BOOL cloexec, BOOL ping )
{
	LXSOCK	*sk;
	INT	one = 1;
	BINT	r;

	sk = sk_alloc();
	if ( sk == NULL ) {
		(void)so_close(s);
		return -LX_ENOMEM;
	}
	sk->domain = domain;
	sk->type = type;
	sk->proto = proto;
	sk->s = s;
	sk->ping = ping;
	(void)so_ioctl(s, FIONBIO, &one);
	/* the object first, so that the queue is there before the stack tells anything */
	r = knl_lx_obj_new_sock(sk, &sk->wq, nonblock, cloexec);	/* on failure sk and s go */
	if ( r >= 0 ) {
		(void)knl_so_watch(s, sk_told, sk);
		sk_ino(sk, r);
	}
	return r;
}

/* The socket behind fd, its object held in *p_o; NULL with *p_err */
LOCAL LXSOCK *sk_of( UD fd, struct lxobj **p_o, BINT *p_err )
{
	struct lxobj *o = NULL;
	LXSOCK	*sk;
	INT	h, k;
	UW	gen;

	k = ( fd < LX_FD_MAX ) ? knl_lx_fd_what(knl_lx_me(), (INT)fd, &h, &o, &gen) : LXF_NONE;
	if ( k == LXF_NONE ) {
		*p_err = -LX_EBADF;
		return NULL;
	}
	sk = ( o != NULL ) ? (LXSOCK *)knl_lx_obj_sock(o) : NULL;
	if ( sk == NULL || sk->bare ) {
		if ( o != NULL ) knl_lx_obj_drop(o);
		*p_err = ( sk == NULL ) ? -LX_ENOTSOCK : -LX_EOPNOTSUPP;
		return NULL;
	}
	*p_o = o;
	return sk;
}

/* The errno of an so_ call that failed with er */
LOCAL BINT so_err( INT er )
{
	INT	e = knl_so_errno();

	if ( e > 0 ) return -(BINT)e;
	switch ( er ) {
	  case E_TMOUT:	return -LX_EAGAIN;
	  case E_NOSPT:	return -LX_EOPNOTSUPP;
	  case E_ID:	return -LX_EBADF;
	  case E_PAR:	return -LX_EINVAL;
	  case E_NOMEM:	return -LX_ENOMEM;
	  default:	return knl_lx_errno(er);
	}
}

/* ---------------------------------------------------------------- waiting */

typedef BINT (*SKTRY)( LXSOCK *sk, void *ctx );

/*
 * try(sk, ctx) until it answers anything but -EAGAIN: once more each time
 * the stack tells a change, up to tmo ns (0: no end; then -EAGAIN, as
 * Linux answers at the end of SO_RCVTIMEO), or -EINTR for a signal. Not
 * waiting (nb) answers what the first try did.
 */
LOCAL BINT sk_wait( LXSOCK *sk, BOOL nb, UD tmo, SKTRY try, void *ctx )
{
	T_FSWAITER w;
	UD	end = 0;
	BINT	r, wr;

	r = try(sk, ctx);
	if ( r != -LX_EAGAIN || nb ) return r;
	if ( knl_fs_wait_begin(&w) < E_OK ) return -LX_ENOMEM;
	(void)knl_fs_wait_add(&w, sk->wq);
	if ( tmo != 0 ) {
		(void)ts_get_mono(&end);
		end += tmo;
	}
	for ( ;; ) {
		knl_fs_wait_arm(&w);
		r = try(sk, ctx);
		if ( r != -LX_EAGAIN ) break;
		wr = knl_lx_wait(&w, end, 0);
		if ( wr < 0 ) {
			r = wr;
			break;
		}
		if ( wr > 0 ) break;		/* the time is up: -EAGAIN */
	}
	knl_fs_wait_end(&w);
	return r;
}

LOCAL UINT ux_ready( LXSOCK *sk );
LOCAL BOOL ping_head( LXSOCK *sk );

/* What the socket is ready for, as Linux's poll says it */
LOCAL UINT sk_ready( LXSOCK *sk )
{
	struct pollfd p;
	UINT	r = 0;

	if ( sk->ux ) return ux_ready(sk);
	if ( sk->nl != NULL ) {
		return LPOLLOUT | LPOLLWRNORM | ( knl_lx_nl_ready(sk->nl) ? LPOLLIN | LPOLLRDNORM : 0 );
	}
	if ( sk->s < 0 ) return LPOLLHUP;
	p.fd = sk->s;
	p.events = POLLIN | POLLOUT | POLLPRI;
	p.revents = 0;
	if ( so_poll(&p, 1, TMO_POL) < 0 ) return LPOLLERR;
	if ( p.revents & ( POLLIN | POLLRDNORM ) )	r |= LPOLLIN | LPOLLRDNORM;
	if ( p.revents & POLLPRI )			r |= LPOLLPRI;
	if ( p.revents & ( POLLOUT | POLLWRNORM ) )	r |= LPOLLOUT | LPOLLWRNORM;
	if ( p.revents & POLLERR )			r |= LPOLLERR;
	if ( p.revents & POLLHUP )			r |= LPOLLHUP;
	if ( p.revents & POLLNVAL )			r |= LPOLLERR;
	/* an ICMP socket: readable only for a reply of its own, the others under it taken away */
	if ( sk->ping && ( r & LPOLLIN ) != 0 && !ping_head(sk) ) r &= ~(UINT)( LPOLLIN | LPOLLRDNORM );
	return r;
}

/* For poll, select and epoll (lx_ev.c): what it is ready for, its changes in *p_seq */
EXPORT UINT knl_lx_sock_poll( LXSOCK *sk, UW *p_seq )
{
	*p_seq = __atomic_load_n(&sk->seq, __ATOMIC_ACQUIRE);
	return sk_ready(sk);
}

/* ---------------------------------------------------------------- addresses */

/* A Linux address of the process (len bytes at ua) as sodef.h has it, in sa (SA_LMAX) */
LOCAL BINT sa_in( UD ua, UD len, UB *sa, socklen_t *p_len )
{
	UH	fam;

	if ( len < 2 || len > SA_LMAX ) return -LX_EINVAL;
	if ( !knl_lx_cpin(sa, ua, (SZ)len) ) return -LX_EFAULT;
	fam = (UH)( sa[0] | ( sa[1] << 8 ) );
	if ( fam != LAF_INET && fam != LAF_INET6 ) return -LX_EAFNOSUPPORT;
	/* longer than the family's (a union of both, as some give): the rest unread, as Linux does */
	if ( fam == LAF_INET && len > 16 ) len = 16;
	if ( fam == LAF_INET6 && len > 28 ) len = 28;
	sa[0] = (UB)len;
	sa[1] = (UB)fam;
	*p_len = (socklen_t)len;
	return 0;
}

/*
 * An address of sodef.h's form (len bytes) given back to the process as
 * Linux has it: as much as ulen (in, the room) says, and the length of
 * the whole into it
 */
LOCAL BINT sa_out( UB *sa, socklen_t len, UD ua, UD ulen )
{
	UINT	room;

	if ( ua == 0 || ulen == 0 ) return 0;
	if ( !knl_lx_cpin(&room, ulen, sizeof(room)) ) return -LX_EFAULT;
	if ( (INT)room < 0 ) return -LX_EINVAL;
	if ( len < 2 ) len = 2;
	sa[0] = sa[1];				/* the family, 16 bits little endian */
	sa[1] = 0;
	if ( room > len ) room = len;
	if ( room > 0 && !knl_lx_cpout(ua, sa, room) ) return -LX_EFAULT;
	return knl_lx_cpout(ulen, &len, sizeof(len)) ? 0 : -LX_EFAULT;
}

/* A struct sockaddr_nl of the process (len bytes at ua), as Linux has it, into sa */
LOCAL BINT nl_sa_in( UD ua, UD len, UB *sa, socklen_t *p_len )
{
	if ( len < 12 || len > SA_LMAX ) return -LX_EINVAL;
	if ( !knl_lx_cpin(sa, ua, (SZ)len) ) return -LX_EFAULT;
	if ( ( sa[0] | ( sa[1] << 8 ) ) != LAF_NETLINK ) return -LX_EINVAL;
	*p_len = (socklen_t)len;
	return 0;
}

/* The port of an ICMP socket's address (sa as sodef.h has it), the identifier its bind asks for */
LOCAL UH sa_port( CONST UB *sa )
{
	return (UH)( ( (UH)sa[2] << 8 ) | sa[3] );
}

/* ---------------------------------------------------------------- AF_UNIX */

/*
 * An AF_UNIX stream socket is an end of a pair of stream objects
 * (OB_S_STREAM, design 18.8), the same as a TessronOS program's
 * socketpair, held by the socket (T_OBKHOLD) and not by a process's key:
 * the descriptors share it, its last close lets it go. The end's
 * watchers (OBPWAIT with tell) wake the socket's queue at every change
 * of it, as the stack's upcall does for the others.
 *
 * A name is either a path, where bind makes an object of its own (a
 * plain object of the file's form, seen as any other), or a name of the
 * abstract space (sun_path starting with a 0 byte), with no object. The
 * names bound are in a table of this layer; a listening name holds the
 * ends that came to it, one of each pair connect made, for accept.
 */

#define UX_PATH_MAX	108		/* sun_path */
#define UX_BACKLOG_MAX	128
#define UX_ACCEPT	( UX_BACKLOG_MAX + 1 )

typedef struct uxname {
	struct uxname	*next;
	LXSOCK		*sk;		/* the socket bound to it */
	BOOL		abstract;
	UB		name[UX_PATH_MAX];	/* abstract: the bytes after the 0 byte */
	INT		len;
	UD		ino;		/* a path: the object made there */
	TS_UUID		dev;
	BOOL		listening;
	ID		pid;		/* the process that made it listen (SO_PEERCRED of who connects) */
	UINT		id[2];		/* the numbers of its user and group */
	INT		backlog, n;
	T_OBKHOLD	q[UX_ACCEPT];	/* ends that came, in order */
	LXSOCK		*qsk[UX_ACCEPT];	/* the socket that connected each, with its inode: */
	UD		qino[UX_ACCEPT];	/* found again on the list of every socket at accept */
	ID		qpid[UX_ACCEPT];	/* the process that connected each */
	UINT		qid[UX_ACCEPT][2];	/* and the numbers of its user and group */
} UXNAME;

LOCAL UXNAME	*ux_names = NULL;

/* The numbers of the calling process's user and group, for SO_PEERCRED */
LOCAL void ids_now( UINT id[2] )
{
	id[0] = knl_lx_uid(ts_get_pid());
	id[1] = knl_lx_gid(ts_get_pid());
}
LOCAL ID	ux_mtx = 0;
LOCAL UW	ux_auto = 0;		/* names given by autobind so far */

/* The table: held only to look or change, never across a wait or a call of the file layer */
LOCAL void ux_lk( void )
{
	if ( __atomic_load_n(&ux_mtx, __ATOMIC_ACQUIRE) <= 0 ) {
		T_CMTX	cm;
		ID	id, none = 0;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		id = tk_cre_mtx(&cm);
		if ( id > 0 && !__atomic_compare_exchange_n(&ux_mtx, &none, id, FALSE,
							    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			(void)tk_del_mtx(id);
		}
	}
	(void)tk_loc_mtx(ux_mtx, TMO_FEVR);
}

LOCAL void ux_ulk( void )
{
	(void)tk_unl_mtx(ux_mtx);
}

/* A change of the end, told with the lock of the watchers' lists held: only wake */
LOCAL void ux_told( OBPWAIT *w )
{
	LXSOCK	*sk = (LXSOCK *)( (UB *)w - __builtin_offsetof(LXSOCK, w) );

	__atomic_add_fetch(&sk->seq, 1, __ATOMIC_ACQ_REL);
	knl_fs_wake_q(sk->wq);
}

/* The socket's queue woken from here (a connection came to a listener, SHUT_RD) */
LOCAL void ux_wake( LXSOCK *sk )
{
	__atomic_add_fetch(&sk->seq, 1, __ATOMIC_ACQ_REL);
	knl_fs_wake_q(sk->wq);
}

/* The end connected to the socket, once: its watcher put on it, so that every change wakes the socket */
LOCAL void ux_attach( LXSOCK *sk, CONST T_OBKHOLD *end )
{
	sk->end.ops = end->ops;
	sk->end.nowait = end->nowait;
	sk->end.type = end->type;
	sk->end.sub = end->sub;
	__atomic_store_n(&sk->end.hnd, end->hnd, __ATOMIC_RELEASE);
	(void)knl_ob_hold_pol(&sk->end, &sk->w);
}

LOCAL BOOL ux_connected( LXSOCK *sk )
{
	return (BOOL)( __atomic_load_n(&sk->end.hnd, __ATOMIC_ACQUIRE) >= 0 );
}

/* A pair of ends made and held: E_OK, or an error with nothing held */
LOCAL ER ux_pair( T_OBKHOLD h[2] )
{
	T_OBCRE	c;
	ID	keys[2];
	INT	i;
	ER	er;

	h[0].hnd = h[1].hnd = -1;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_STREAM;
	er = ob_cre_key(&c, OB_OP_R | OB_OP_W, keys, NULL);
	if ( er < E_OK ) return er;
	for ( i = 0; i < 2; i++ ) {
		if ( er >= E_OK ) er = knl_ob_key_hold(keys[i], &h[i], NULL);
		(void)ob_cls_obj(keys[i]);	/* the holds keep the ends open */
	}
	if ( er < E_OK ) {
		knl_ob_key_drop(&h[0]);
		knl_ob_key_drop(&h[1]);
	}
	return er;
}

/*
 * A new descriptor of an AF_UNIX socket, connected to end (NULL: not
 * yet; the hold becomes the socket's, or is let go on failure): the
 * number, or -errno. The socket itself into *p_sk.
 */
LOCAL BINT ux_fd( CONST T_OBKHOLD *end, INT type, BOOL nb, BOOL cx, LXSOCK **p_sk )
{
	LXSOCK	*sk;
	BINT	r;

	sk = sk_alloc();
	if ( sk == NULL ) {
		if ( end != NULL ) {
			T_OBKHOLD h = *end;

			knl_ob_key_drop(&h);
		}
		return -LX_ENOMEM;
	}
	sk->domain = LAF_UNIX;
	sk->type = type;
	sk->s = -1;
	sk->ux = TRUE;
	sk->end.hnd = -1;
	sk->w.tell = ux_told;
	sk->name[0] = 2;		/* unnamed: the family alone */
	sk->name[1] = LAF_UNIX;
	sk->namelen = 2;
	r = knl_lx_obj_new_sock(sk, &sk->wq, nb, cx);	/* on failure sk goes */
	if ( r < 0 ) {
		if ( end != NULL ) {
			T_OBKHOLD h = *end;

			knl_ob_key_drop(&h);
		}
		return r;
	}
	if ( end != NULL ) ux_attach(sk, end);
	sk_ino(sk, r);
	if ( p_sk != NULL ) *p_sk = sk;
	return r;
}

/* The socket's name let go, with the ends that came to it and were never accepted */
LOCAL void ux_unbind( LXSOCK *sk )
{
	UXNAME	**pp, *nm = NULL;
	INT	i;

	ux_lk();
	for ( pp = &ux_names; *pp != NULL; pp = &(*pp)->next ) {
		if ( *pp == sk->nm ) {
			nm = *pp;
			*pp = nm->next;
			break;
		}
	}
	sk->nm = NULL;
	ux_ulk();
	if ( nm == NULL ) return;
	for ( i = 0; i < nm->n; i++ ) knl_ob_key_drop(&nm->q[i]);	/* their connectors see the end gone */
	Kfree(nm);
}

LOCAL void ux_free( LXSOCK *sk )
{
	if ( sk->nm != NULL ) ux_unbind(sk);
	knl_obpoll_unlink(&sk->w);		/* no tell under way or to come */
	knl_ob_key_drop(&sk->end);
}

LOCAL UINT ux_ready( LXSOCK *sk )
{
	UINT	m = 0;
	INT	r;

	if ( sk->nm != NULL && sk->nm->listening ) {
		ux_lk();
		if ( sk->nm != NULL && sk->nm->n > 0 ) m = LPOLLIN | LPOLLRDNORM;
		ux_ulk();
		return m;
	}
	if ( !ux_connected(sk) ) return LPOLLOUT | LPOLLWRNORM;	/* as Linux: writable, nothing to read */
	r = knl_ob_hold_pol(&sk->end, &sk->w);
	if ( r < 0 ) return LPOLLERR | LPOLLHUP;
	if ( r & OB_PL_IN )	m |= LPOLLIN | LPOLLRDNORM;
	if ( r & OB_PL_OUT )	m |= LPOLLOUT | LPOLLWRNORM;
	if ( r & OB_PL_HUP )	m |= LPOLLHUP;
	if ( r & OB_PL_RDHUP )	m |= LPOLLRDHUP;
	if ( sk->rdshut )	m |= LPOLLIN | LPOLLRDNORM | LPOLLRDHUP;
	return m;
}

/*
 * The address of the process (len bytes at ua) as a name: abstract, or a
 * path (0 terminated within sun_path, or ended by len). Into nm's name,
 * len and abstract; *p_sa the address as sodef.h has it (SA_LMAX), for
 * getsockname. 0, 1 for an address of the family alone (autobind), or
 * -errno.
 */
LOCAL BINT ux_sa_in( UD ua, UD len, UXNAME *nm, UB *sa, socklen_t *p_n )
{
	UB	raw[2 + UX_PATH_MAX];
	INT	k;

	if ( len < 2 || len > sizeof(raw) ) return -LX_EINVAL;
	if ( !knl_lx_cpin(raw, ua, (SZ)len) ) return -LX_EFAULT;
	if ( ( raw[0] | ( raw[1] << 8 ) ) != LAF_UNIX ) return -LX_EINVAL;
	if ( len == 2 ) return 1;
	if ( raw[2] == 0 ) {
		nm->abstract = TRUE;
		nm->len = (INT)len - 3;
		knl_memcpy(nm->name, raw + 3, nm->len);
	} else {
		nm->abstract = FALSE;
		for ( k = 0; k < (INT)len - 2 && raw[2 + k] != 0; k++ ) ;
		if ( k >= UX_PATH_MAX ) return -LX_ENAMETOOLONG;
		knl_memcpy(nm->name, raw + 2, k);
		nm->name[k] = 0;
		nm->len = k;
		len = (UD)( 2 + k + 1 );	/* as Linux gives it back: with the 0 */
	}
	knl_memcpy(sa, raw, (INT)len);
	if ( !nm->abstract ) sa[len - 1] = 0;
	sa[0] = (UB)len;
	sa[1] = LAF_UNIX;
	*p_n = (socklen_t)len;
	return 0;
}

/* The object at a path (as the file layer has it): its identity, or -errno */
LOCAL BINT ux_path_id( CONST char *path, UD *p_ino, TS_UUID *p_dev )
{
	T_FSTAT	st;
	ER	er;

	er = fs_stat(path, &st);
	if ( er < EX_OK ) return knl_lx_errno(er);
	*p_ino = st.ino;
	*p_dev = st.dev;
	return 0;
}

/* The name of nm in the table, bound or listening, under the lock */
LOCAL UXNAME *ux_find( CONST UXNAME *nm )
{
	UXNAME	*p;

	for ( p = ux_names; p != NULL; p = p->next ) {
		if ( p->abstract != nm->abstract ) continue;
		if ( p->abstract ? ( p->len == nm->len && knl_lx_same(p->name, nm->name, nm->len) )
				 : ( p->ino == nm->ino && knl_lx_same(&p->dev, &nm->dev, sizeof(TS_UUID)) ) ) {
			return p;
		}
	}
	return NULL;
}

/*
 * The socket bound to nm (made by the caller, the socket's once in the
 * table): a path's object made first (EADDRINUSE when there is one), an
 * abstract name only when no socket has it. 0 or -errno; nm is the
 * caller's to free on an error.
 */
LOCAL BINT ux_bind_name( LXSOCK *sk, UXNAME *nm, UD upath )
{
	LXPRC	*lp = knl_lx_me();
	char	*path = NULL;
	BINT	r = 0;
	INT	h;

	if ( !nm->abstract ) {
		path = (char *)Kmalloc(FS_PATH_MAX);
		if ( path == NULL ) return -LX_ENOMEM;
		r = knl_lx_path(lp, upath, path);
		if ( r == 0 ) {
			h = knl_fs_open_as(path, O_WRONLY | O_CREAT | O_EXCL, lp->fspid);
			if ( h == EX_EXIST ) {
				r = -LX_EADDRINUSE;
			} else if ( h < 0 ) {
				r = knl_lx_errno(h);
			} else {
				(void)fs_close(h);
				r = ux_path_id(path, &nm->ino, &nm->dev);
			}
		}
		Kfree(path);
		if ( r < 0 ) return r;
	}
	nm->sk = sk;
	ux_lk();
	if ( sk->nm != NULL ) {
		r = -LX_EINVAL;			/* bound already */
	} else if ( nm->abstract && ux_find(nm) != NULL ) {
		r = -LX_EADDRINUSE;
	} else {
		nm->next = ux_names;
		ux_names = nm;
		sk->nm = nm;
	}
	ux_ulk();
	return r;
}

/* A name of the abstract space given to a socket bound to none (bind of the family alone, listen) */
LOCAL BINT ux_autobind( LXSOCK *sk )
{
	UXNAME	*nm;
	BINT	r;
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		UW	v = __atomic_add_fetch(&ux_auto, 1, __ATOMIC_ACQ_REL) & 0xfffff;
		INT	k;

		nm = (UXNAME *)Kmalloc(sizeof(UXNAME));
		if ( nm == NULL ) return -LX_ENOMEM;
		knl_memset(nm, 0, sizeof(*nm));
		nm->abstract = TRUE;
		nm->len = 5;
		for ( k = 4; k >= 0; k-- ) {
			nm->name[k] = (UB)"0123456789abcdef"[v & 15];
			v >>= 4;
		}
		r = ux_bind_name(sk, nm, 0);
		if ( r == 0 ) {
			sk->name[0] = (UB)( 3 + nm->len );
			sk->name[1] = LAF_UNIX;
			sk->name[2] = 0;
			knl_memcpy(sk->name + 3, nm->name, nm->len);
			sk->namelen = (socklen_t)( 3 + nm->len );
			return 0;
		}
		Kfree(nm);
		if ( r != -LX_EADDRINUSE ) return r;
	}
	return -LX_EADDRINUSE;
}

LOCAL BINT ux_bind( LXSOCK *sk, UD ua, UD len )
{
	UXNAME	*nm;
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r;

	if ( sk->nm != NULL || ux_connected(sk) ) return -LX_EINVAL;
	nm = (UXNAME *)Kmalloc(sizeof(UXNAME));
	if ( nm == NULL ) return -LX_ENOMEM;
	knl_memset(nm, 0, sizeof(*nm));
	r = ux_sa_in(ua, len, nm, sa, &n);
	if ( r == 1 ) {
		Kfree(nm);
		return ux_autobind(sk);
	}
	if ( r == 0 ) r = ux_bind_name(sk, nm, ua + 2);
	if ( r < 0 ) {
		Kfree(nm);
		return r;
	}
	knl_memcpy(sk->name, sa, (INT)n);
	sk->namelen = n;
	return 0;
}

LOCAL BINT ux_listen( LXSOCK *sk, INT backlog )
{
	BINT	r = 0;

	if ( ux_connected(sk) ) return -LX_EINVAL;
	if ( sk->nm == NULL ) {
		r = ux_autobind(sk);
		if ( r < 0 ) return r;
	}
	if ( backlog < 1 ) backlog = 1;
	if ( backlog > UX_BACKLOG_MAX ) backlog = UX_BACKLOG_MAX;
	ux_lk();
	sk->nm->backlog = backlog;
	sk->nm->listening = TRUE;
	sk->nm->pid = knl_lx_me()->pid;
	ids_now(sk->nm->id);
	ux_ulk();
	return 0;
}

/*
 * A connection to the socket listening on the name the address says: a
 * pair made, one end put on the listener's list (its queue woken), the
 * other connected to sk. ECONNREFUSED: nobody listens there; EAGAIN: its
 * list is full, as Linux answers a socket that does not wait.
 */
LOCAL BINT ux_connect_by( LXSOCK *sk, UD ua, UD len, UXNAME *wp )
{
	UXNAME	*nm;
	T_OBKHOLD h[2];
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r;
	ER	er;

	if ( ux_connected(sk) ) return -LX_EISCONN;
	if ( sk->nm != NULL && sk->nm->listening ) return -LX_EINVAL;
	knl_memset(wp, 0, sizeof(*wp));
	r = ux_sa_in(ua, len, wp, sa, &n);
	if ( r == 1 ) return -LX_EINVAL;
	if ( r < 0 ) return r;
	if ( !wp->abstract ) {
		char	*path = (char *)Kmalloc(FS_PATH_MAX);

		if ( path == NULL ) return -LX_ENOMEM;
		r = knl_lx_path(knl_lx_me(), ua + 2, path);
		if ( r == 0 ) r = ux_path_id(path, &wp->ino, &wp->dev);
		Kfree(path);
		if ( r < 0 ) return r;
	}
	er = ux_pair(h);
	if ( er < E_OK ) return knl_lx_errno(er);
	ux_lk();
	nm = ux_find(wp);
	if ( nm == NULL || !nm->listening ) {
		r = -LX_ECONNREFUSED;
	} else if ( nm->n >= nm->backlog ) {
		r = -LX_EAGAIN;
	} else {
		nm->qpid[nm->n] = knl_lx_me()->pid;
		nm->qsk[nm->n] = sk;
		nm->qino[nm->n] = sk->ino;
		ids_now(nm->qid[nm->n]);
		nm->q[nm->n++] = h[1];
		h[1].hnd = -1;
		sk->peerpid = nm->pid;
		sk->peerid[0] = nm->id[0];
		sk->peerid[1] = nm->id[1];
		ux_wake(nm->sk);
	}
	ux_ulk();
	if ( r < 0 ) {
		knl_ob_key_drop(&h[0]);
		knl_ob_key_drop(&h[1]);
		return r;
	}
	knl_memcpy(sk->peer, sa, (INT)n);
	sk->peerlen = n;
	ux_attach(sk, &h[0]);
	return 0;
}

/* The name looked for is kept off the stack: with its list of who came it is large */
LOCAL BINT ux_connect( LXSOCK *sk, UD ua, UD len )
{
	UXNAME	*wp = (UXNAME *)Kmalloc(sizeof(UXNAME));
	BINT	r;

	if ( wp == NULL ) return -LX_ENOMEM;
	r = ux_connect_by(sk, ua, len, wp);
	Kfree(wp);
	return r;
}

/*
 * The socket accept made and the one that connected, each told the
 * other's inode, as the two ends of one connection: the connecting one
 * only while it is still there (on the list of every socket, with the
 * same inode)
 */
LOCAL void ux_peers( LXSOCK *nsk, LXSOCK *csk, UD cino )
{
	LXSOCK	*p;

	ux_lk();
	for ( p = sk_all; p != NULL; p = p->anext ) {
		if ( p == csk && p->ino == cino ) {
			p->peerino = nsk->ino;
			nsk->peerino = cino;
			break;
		}
	}
	ux_ulk();
}

/* An end that came to a listener taken: 0 into *ctx, -EAGAIN none yet */
typedef struct {
	T_OBKHOLD h;
	LXSOCK	*sk;			/* the socket that connected, and its inode */
	UD	ino;
	ID	pid;			/* the process that connected */
	UINT	id[2];			/* the numbers of its user and group */
} UXACC;

LOCAL BINT ux_acc_try( LXSOCK *sk, void *ctx )
{
	UXACC	*a = (UXACC *)ctx;
	BINT	r = -LX_EAGAIN;
	INT	i;

	ux_lk();
	if ( sk->nm == NULL || !sk->nm->listening ) {
		r = -LX_EINVAL;
	} else if ( sk->nm->n > 0 ) {
		a->h = sk->nm->q[0];
		a->sk = sk->nm->qsk[0];
		a->ino = sk->nm->qino[0];
		a->pid = sk->nm->qpid[0];
		a->id[0] = sk->nm->qid[0][0];
		a->id[1] = sk->nm->qid[0][1];
		sk->nm->n--;
		for ( i = 0; i < sk->nm->n; i++ ) {
			sk->nm->q[i] = sk->nm->q[i + 1];
			sk->nm->qsk[i] = sk->nm->qsk[i + 1];
			sk->nm->qino[i] = sk->nm->qino[i + 1];
			sk->nm->qpid[i] = sk->nm->qpid[i + 1];
			sk->nm->qid[i][0] = sk->nm->qid[i + 1][0];
			sk->nm->qid[i][1] = sk->nm->qid[i + 1][1];
		}
		r = 0;
	}
	ux_ulk();
	return r;
}

LOCAL BINT ux_accept( struct lxobj *o, LXSOCK *sk, UD ua, UD ulen, UD flags )
{
	UXACC	a;
	LXSOCK	*nsk = NULL;
	UB	sa[2];
	BINT	r, e;

	if ( sk->nm == NULL || !sk->nm->listening ) return -LX_EINVAL;
	a.h.hnd = -1;
	a.sk = NULL;
	a.ino = 0;
	a.pid = 0;
	r = sk_wait(sk, knl_lx_obj_nonblock(o, -1), sk->rcvtmo, ux_acc_try, &a);
	if ( r < 0 ) return r;
	r = ux_fd(&a.h, sk->type, (BOOL)( ( flags & LSOCK_NONBLOCK ) != 0 ),
		  (BOOL)( ( flags & LSOCK_CLOEXEC ) != 0 ), &nsk);
	if ( r < 0 ) return r;
	ux_peers(nsk, a.sk, a.ino);
	nsk->peerpid = a.pid;
	nsk->peerid[0] = a.id[0];
	nsk->peerid[1] = a.id[1];
	knl_memcpy(nsk->name, sk->name, (INT)sk->namelen);	/* as Linux: the listener's name */
	nsk->namelen = sk->namelen;
	sa[0] = 2;				/* the connector: unnamed */
	sa[1] = LAF_UNIX;
	e = sa_out(sa, 2, ua, ulen);
	if ( e < 0 ) {
		(void)lx_close((UD)r, 0, 0, 0, 0, 0);
		r = e;
	}
	return r;
}

LOCAL BINT ux_shutdown( LXSOCK *sk, INT how )
{
	INT	wr = OB_SHUT_WR;
	SZ	asz;
	ER	er;

	if ( !ux_connected(sk) ) return -LX_ENOTCONN;
	if ( how == 0 || how == 2 ) {
		sk->rdshut = TRUE;
		ux_wake(sk);
	}
	if ( how == 1 || how == 2 ) {
		er = knl_ob_hold_wri(&sk->end, OB_ST_STATE, &wr, sizeof(wr), &asz, TRUE);
		if ( er < E_OK && er != E_IO ) return knl_lx_errno(er);
	}
	return 0;
}

/* FIONREAD of an AF_UNIX socket: the bytes there to be read */
LOCAL BINT ux_nread( LXSOCK *sk, INT *p_v )
{
	T_OBSTSTAT s;
	SZ	asz;
	ER	er;

	*p_v = 0;
	if ( !ux_connected(sk) ) return 0;
	er = knl_ob_hold_rtm(&sk->end, OB_ST_STATE, &s, sizeof(s), &asz, TMO_POL);
	if ( er < E_OK ) return knl_lx_errno(er);
	*p_v = (INT)s.ready;
	return 0;
}

/*
 * An AF_UNIX SOCK_DGRAM socket: made, as the C library makes one only
 * for the ioctls of the interfaces (if_nametoindex and the like), but
 * with no messages yet; the calls of a socket on it answer EOPNOTSUPP
 */
LOCAL BINT ux_bare( INT proto, BOOL nb, BOOL cx )
{
	LXSOCK	*sk;
	BINT	r;

	if ( proto != 0 ) return -LX_EPROTONOSUPPORT;
	sk = sk_alloc();
	if ( sk == NULL ) return -LX_ENOMEM;
	sk->domain = LAF_UNIX;
	sk->type = LSOCK_DGRAM;
	sk->bare = TRUE;
	r = knl_lx_obj_new_sock(sk, &sk->wq, nb, cx);	/* on failure sk goes */
	sk_ino(sk, r);
	return r;
}

LOCAL BINT ux_new( INT type, INT proto, BOOL nb, BOOL cx )
{
	if ( type == LSOCK_DGRAM ) return ux_bare(proto, nb, cx);
	if ( type == LSOCK_SEQPACKET ) return -LX_EPROTONOSUPPORT;	/* message boundaries: not yet */
	if ( type != LSOCK_STREAM ) return -LX_ESOCKTNOSUPPORT;
	if ( proto != 0 ) return -LX_EPROTONOSUPPORT;
	return ux_fd(NULL, type, nb, cx, NULL);
}

/* ---------------------------------------------------------------- ICMP sockets */

/*
 * SOCK_DGRAM of IPPROTO_ICMP or IPPROTO_ICMPV6, Linux's ping socket, is
 * open to every user, as Linux's with net.ipv4.ping_group_range from 0
 * to the highest group. Under it is a raw socket of the stack, the
 * kernel's. Its "port" is the identifier of its echo requests: given
 * by bind, else the first not in use, taken when it is bound or first
 * sends. What is sent is an echo request without the IP header: its
 * identifier is set here, and so is the checksum of ICMP for IPv4 (the
 * stack makes ICMPv6's). What is read is an echo reply with that
 * identifier, without the IP header; anything else the raw socket gets
 * is taken away unread. SOCK_RAW is the administrator's alone, as
 * Linux's needs CAP_NET_RAW.
 */

LOCAL UH	ping_next = 0;		/* the last identifier given */

/* Whether ident is another ICMP socket's of the family of me (ux_lk held) */
LOCAL BOOL ident_taken( LXSOCK *me, UH ident )
{
	LXSOCK	*sk;

	for ( sk = sk_all; sk != NULL; sk = sk->anext ) {
		if ( sk != me && sk->ping && sk->domain == me->domain && sk->ident == ident ) return TRUE;
	}
	return FALSE;
}

/* The socket's identifier set: want, or (0) the first free after the last given */
LOCAL BINT ping_ident( LXSOCK *sk, UH want )
{
	INT	i;
	UH	c;
	BINT	r = 0;

	ux_lk();
	if ( sk->ident != 0 ) {
		r = ( want == 0 || want == sk->ident ) ? 0 : -LX_EINVAL;
	} else if ( want != 0 ) {
		if ( ident_taken(sk, want) ) r = -LX_EADDRINUSE; else sk->ident = want;
	} else {
		for ( i = 0; i < 65536 && sk->ident == 0; i++ ) {
			c = ++ping_next;
			if ( c != 0 && !ident_taken(sk, c) ) sk->ident = c;
		}
		if ( sk->ident == 0 ) r = -LX_EADDRINUSE;
	}
	ux_ulk();
	return r;
}

/* The checksum of ICMP for IPv4 over n bytes (its own field 0 as summed) */
LOCAL UH icmp_sum( CONST UB *p, SZ n )
{
	UW	s = 0;
	SZ	i;

	for ( i = 0; i + 1 < n; i += 2 ) s += ( (UW)p[i] << 8 ) | p[i + 1];
	if ( n & 1 ) s += (UW)p[n - 1] << 8;
	while ( s >> 16 ) s = ( s & 0xFFFF ) + ( s >> 16 );
	return (UH)~s;
}

/*
 * An echo request about to go (len bytes at b): its identifier and, for
 * IPv4, its checksum set. -EINVAL for anything but an echo request, as
 * Linux answers.
 */
LOCAL BINT ping_out( LXSOCK *sk, UB *b, SZ len )
{
	UH	sum;
	BINT	r;

	if ( len < 8 ) return -LX_EINVAL;
	if ( b[0] != ( ( sk->domain == LAF_INET ) ? 8 : 128 ) || b[1] != 0 ) return -LX_EINVAL;
	r = ping_ident(sk, 0);
	if ( r < 0 ) return r;
	b[4] = (UB)( sk->ident >> 8 );
	b[5] = (UB)sk->ident;
	if ( sk->domain == LAF_INET ) {
		b[2] = b[3] = 0;
		sum = icmp_sum(b, len);
		b[2] = (UB)( sum >> 8 );
		b[3] = (UB)sum;
	}
	return 0;
}

/*
 * Where in a datagram of the raw socket under an ICMP socket (n bytes at
 * b, n of them read) the ICMP message of an echo reply to it starts; -1
 * for one not its own. IPv4's come with the IP header, IPv6's without.
 */
LOCAL INT ping_match( LXSOCK *sk, CONST UB *b, INT n )
{
	INT	off = 0;

	if ( sk->domain == LAF_INET ) {
		if ( n < 20 ) return -1;
		off = ( b[0] & 0x0F ) * 4;
	}
	if ( sk->ident == 0 || n < off + 8 ) return -1;
	if ( b[off] != ( ( sk->domain == LAF_INET ) ? 0 : 129 ) || b[off + 1] != 0 ) return -1;
	if ( ( ( (UH)b[off + 4] << 8 ) | b[off + 5] ) != sk->ident ) return -1;
	return off;
}

#define PING_LOOK	128		/* enough of a datagram to see whose it is: a whole IPv4 header and 8 bytes */

/* Whether the first datagram under the ICMP socket is its own, the others before it taken away */
LOCAL BOOL ping_head( LXSOCK *sk )
{
	UB	b[PING_LOOK];
	INT	n;

	for ( ;; ) {
		n = so_recvfrom(sk->s, b, sizeof(b), MSG_PEEK, NULL, NULL);
		if ( n < 0 ) return FALSE;
		if ( ping_match(sk, b, n) >= 0 ) return TRUE;
		(void)so_recvfrom(sk->s, b, sizeof(b), 0, NULL, NULL);
	}
}

/*
 * A raw socket of the administrator's of IPv4: the IP header as Linux
 * gives it. The stack gives ip_len without the header and ip_off in the
 * byte order of the host, as the BSDs keep for raw sockets; Linux gives
 * both as they came, in the order of the network.
 */
LOCAL void raw_v4_hdr( UB *b, INT n )
{
	UH	len, off;
	INT	hl;

	if ( n < 20 || ( b[0] >> 4 ) != 4 ) return;
	hl = ( b[0] & 0x0F ) * 4;
	knl_memcpy(&len, b + 2, 2);
	knl_memcpy(&off, b + 6, 2);
	len = (UH)( len + hl );
	b[2] = (UB)( len >> 8 );
	b[3] = (UB)len;
	b[6] = (UB)( off >> 8 );
	b[7] = (UB)off;
}

/* ---------------------------------------------------------------- making */

LOCAL BINT inet_new( INT domain, INT type, INT proto, BOOL nb, BOOL cloexec )
{
	INT	s;
	BOOL	ping = FALSE;

	if ( type == LSOCK_RAW ) {
		if ( !knl_ob_is_admin(knl_ob_crd_of(ts_get_pid())) ) return -LX_EPERM;
		if ( proto <= 0 || proto > 255 ) return -LX_EPROTONOSUPPORT;
	} else if ( type == LSOCK_DGRAM && proto == ( ( domain == LAF_INET ) ? LIPPROTO_ICMP : LIPPROTO_ICMPV6 ) ) {
		ping = TRUE;
	} else if ( type != LSOCK_STREAM && type != LSOCK_DGRAM ) {
		return -LX_EPROTONOSUPPORT;
	}
	s = knl_so_socket_as(domain, ( type == LSOCK_RAW || ping ) ? SOCK_RAW : type, proto, 0);
	if ( s < 0 ) return so_err(s);
	if ( ping && domain == LAF_INET6 ) {
		UW	f[8];

		knl_memset(f, 0, sizeof(f));
		f[129 >> 5] = 1U << ( 129 & 31 );	/* echo replies alone let through */
		(void)so_setsockopt(s, IPPROTO_ICMPV6, ICMP6_FILTER, f, sizeof(f));
	}
	return sk_fd(s, domain, type, proto, nb, cloexec, ping);
}

/* A netlink socket: its answers are this layer's own (lx_net.c) */
LOCAL BINT nl_new( INT type, INT proto, BOOL nb, BOOL cx )
{
	LXSOCK	*sk;
	BINT	r = 0;

	if ( type != LSOCK_RAW && type != LSOCK_DGRAM ) return -LX_ESOCKTNOSUPPORT;
	sk = sk_alloc();
	if ( sk == NULL ) return -LX_ENOMEM;
	sk->domain = LAF_NETLINK;
	sk->type = type;
	sk->proto = proto;
	sk->nl = knl_lx_nl_new(proto, &r);
	if ( sk->nl == NULL ) {
		knl_lx_sock_free(sk);
		return r;
	}
	r = knl_lx_obj_new_sock(sk, &sk->wq, nb, cx);	/* on failure sk goes */
	sk_ino(sk, r);
	return r;
}

EXPORT BINT lx_socket( UD domain, UD type, UD proto, UD a3, UD a4, UD a5 )
{
	INT	t = (INT)( type & LSOCK_TYPE );
	BOOL	nb = (BOOL)( ( type & LSOCK_NONBLOCK ) != 0 );
	BOOL	cx = (BOOL)( ( type & LSOCK_CLOEXEC ) != 0 );

	if ( ( type & ~(UD)( LSOCK_TYPE | LSOCK_NONBLOCK | LSOCK_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	switch ( domain ) {
	  case LAF_INET:
	  case LAF_INET6:
		return inet_new((INT)domain, t, (INT)proto, nb, cx);
	  case LAF_UNIX:
		return ux_new(t, (INT)proto, nb, cx);
	  case LAF_NETLINK:
		return nl_new(t, (INT)proto, nb, cx);
	  default:
		return -LX_EAFNOSUPPORT;
	}
}

/* A pair of AF_UNIX stream sockets connected to each other: the two ends of one pair of stream objects */
EXPORT BINT lx_socketpair( UD domain, UD type, UD proto, UD usv, UD a4, UD a5 )
{
	INT	t = (INT)( type & LSOCK_TYPE );
	BOOL	nb = (BOOL)( ( type & LSOCK_NONBLOCK ) != 0 );
	BOOL	cx = (BOOL)( ( type & LSOCK_CLOEXEC ) != 0 );
	T_OBKHOLD h[2];
	LXSOCK	*ska = NULL, *skb = NULL;
	INT	sv[2];
	BINT	a, b;
	ER	er;

	if ( ( type & ~(UD)( LSOCK_TYPE | LSOCK_NONBLOCK | LSOCK_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	if ( domain != LAF_UNIX ) return -LX_EAFNOSUPPORT;
	if ( t == LSOCK_DGRAM || t == LSOCK_SEQPACKET ) return -LX_EPROTONOSUPPORT;	/* message boundaries: not yet */
	if ( t != LSOCK_STREAM ) return -LX_ESOCKTNOSUPPORT;
	if ( proto != 0 ) return -LX_EPROTONOSUPPORT;
	er = ux_pair(h);
	if ( er < E_OK ) return knl_lx_errno(er);
	a = ux_fd(&h[0], t, nb, cx, &ska);
	if ( a < 0 ) {
		knl_ob_key_drop(&h[1]);
		return a;
	}
	b = ux_fd(&h[1], t, nb, cx, &skb);
	if ( b < 0 ) {
		(void)lx_close((UD)a, 0, 0, 0, 0, 0);
		return b;
	}
	ska->peerpid = skb->peerpid = knl_lx_me()->pid;
	ska->peerino = skb->ino;
	skb->peerino = ska->ino;
	ids_now(ska->peerid);
	skb->peerid[0] = ska->peerid[0];
	skb->peerid[1] = ska->peerid[1];
	sv[0] = (INT)a;
	sv[1] = (INT)b;
	if ( !knl_lx_cpout(usv, sv, sizeof(sv)) ) {
		(void)lx_close((UD)a, 0, 0, 0, 0, 0);
		(void)lx_close((UD)b, 0, 0, 0, 0, 0);
		return -LX_EFAULT;
	}
	return 0;
}

/* ---------------------------------------------------------------- connecting */

EXPORT BINT lx_bind( UD fd, UD ua, UD len, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	UB	sa[SA_LMAX];
	socklen_t n;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		r = ux_bind(sk, ua, len);
		knl_lx_obj_drop(o);
		return r;
	}
	if ( sk->nl != NULL ) {
		r = nl_sa_in(ua, len, sa, &n);
		if ( r == 0 ) r = knl_lx_nl_bind(sk->nl, sa, (UINT)n);
		knl_lx_obj_drop(o);
		return r;
	}
	r = sa_in(ua, len, sa, &n);
	if ( r == 0 && sk->ping ) {
		/* the port is the identifier; the raw socket under it takes the address alone */
		r = ping_ident(sk, sa_port(sa));
		sa[2] = sa[3] = 0;
	}
	if ( r == 0 ) {
		er = so_bind(sk->s, (struct sockaddr *)sa, n);
		r = ( er < E_OK ) ? so_err(er) : 0;
	}
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_listen( UD fd, UD backlog, UD a2, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		r = ux_listen(sk, (INT)backlog);
	} else if ( sk->nl != NULL || sk->ping ) {
		r = -LX_EOPNOTSUPP;
	} else {
		er = so_listen(sk->s, (INT)backlog);
		r = ( er < E_OK ) ? so_err(er) : 0;
		/* as Linux keeps it: a backlog past net.core.somaxconn (4096), or none, is that */
		if ( r == 0 ) sk->backlog = ( (INT)backlog <= 0 || (INT)backlog > 4096 ) ? 4096 : (INT)backlog;
	}
	knl_lx_obj_drop(o);
	return r;
}

/* A connection under way done: 0 made, -errno failed, -EAGAIN not yet */
LOCAL BINT conn_try( LXSOCK *sk, void *ctx )
{
	UINT	rd = sk_ready(sk);
	INT	e = 0;
	socklen_t n = sizeof(e);

	if ( ( rd & ( LPOLLOUT | LPOLLERR | LPOLLHUP ) ) == 0 ) return -LX_EAGAIN;
	if ( so_getsockopt(sk->s, SOL_SOCKET, SO_ERROR, &e, &n) < E_OK ) return -LX_EINVAL;
	return ( e != 0 ) ? -(BINT)e : 0;
}

EXPORT BINT lx_connect( UD fd, UD ua, UD len, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	UB	sa[SA_LMAX];
	socklen_t n;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		r = ux_connect(sk, ua, len);
		knl_lx_obj_drop(o);
		return r;
	}
	if ( sk->nl != NULL ) {
		/* only the kernel answers here: its address is taken, another's refused as sending would be */
		r = nl_sa_in(ua, len, sa, &n);
		if ( r == 0 && ( sa[4] | sa[5] | sa[6] | sa[7] ) != 0 ) r = -LX_ECONNREFUSED;
		knl_lx_obj_drop(o);
		return r;
	}
	r = sa_in(ua, len, sa, &n);
	if ( r == 0 && sk->ping ) {
		r = ping_ident(sk, 0);
		sa[2] = sa[3] = 0;
	}
	if ( r == 0 ) {
		er = so_connect(sk->s, (struct sockaddr *)sa, n);
		r = ( er < E_OK ) ? so_err(er) : 0;
		if ( r == -LX_EINPROGRESS && !knl_lx_obj_nonblock(o, -1) ) {
			r = sk_wait(sk, FALSE, sk->sndtmo, conn_try, NULL);
			if ( r == -LX_EAGAIN ) r = -LX_EINPROGRESS;	/* SO_SNDTIMEO ran out */
		}
	}
	knl_lx_obj_drop(o);
	return r;
}

typedef struct {
	UB		sa[SA_LMAX];
	socklen_t	n;
	INT		s;
} ACC;

LOCAL BINT acc_try( LXSOCK *sk, void *ctx )
{
	ACC	*a = (ACC *)ctx;
	INT	s;

	a->n = SA_LMAX;
	s = knl_so_accept_as(sk->s, (struct sockaddr *)a->sa, &a->n, 0);
	if ( s < 0 ) return so_err(s);
	a->s = s;
	return 0;
}

EXPORT BINT lx_accept4( UD fd, UD ua, UD ulen, UD flags, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	ACC	a;
	BINT	r;

	if ( ( flags & ~(UD)( LSOCK_NONBLOCK | LSOCK_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		r = ux_accept(o, sk, ua, ulen, flags);
		knl_lx_obj_drop(o);
		return r;
	}
	if ( sk->nl != NULL || sk->ping ) {
		knl_lx_obj_drop(o);
		return -LX_EOPNOTSUPP;
	}
	a.s = -1;
	r = sk_wait(sk, knl_lx_obj_nonblock(o, -1), sk->rcvtmo, acc_try, &a);
	if ( r == 0 ) {
		r = sk_fd(a.s, sk->domain, sk->type, sk->proto, (BOOL)( ( flags & LSOCK_NONBLOCK ) != 0 ),
			  (BOOL)( ( flags & LSOCK_CLOEXEC ) != 0 ), FALSE);
		if ( r >= 0 ) {
			BINT	e = sa_out(a.sa, a.n, ua, ulen);

			if ( e < 0 ) {
				(void)lx_close((UD)r, 0, 0, 0, 0, 0);
				r = e;
			}
		}
	}
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_accept( UD fd, UD ua, UD ulen, UD a3, UD a4, UD a5 )
{
	return lx_accept4(fd, ua, ulen, 0, 0, 0);
}

EXPORT BINT lx_shutdown( UD fd, UD how, UD a2, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	BINT	r;
	ER	er;

	if ( how > 2 ) return -LX_EINVAL;
	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		r = ux_shutdown(sk, (INT)how);
	} else if ( sk->nl != NULL ) {
		r = -LX_EOPNOTSUPP;
	} else {
		er = so_shutdown(sk->s, (INT)how);
		r = ( er < E_OK ) ? so_err(er) : 0;
	}
	knl_lx_obj_drop(o);
	return r;
}

LOCAL BINT name_of( UD fd, UD ua, UD ulen, BOOL peer )
{
	struct lxobj *o;
	LXSOCK	*sk;
	UB	sa[SA_LMAX];
	socklen_t n = SA_LMAX;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( sk->ux ) {
		if ( peer && !ux_connected(sk) ) {
			r = -LX_ENOTCONN;
		} else if ( peer && sk->peerlen == 0 ) {
			sa[0] = 2;			/* a peer with no name */
			sa[1] = LAF_UNIX;
			r = sa_out(sa, 2, ua, ulen);
		} else {
			knl_memcpy(sa, peer ? sk->peer : sk->name, SA_LMAX);
			r = sa_out(sa, peer ? sk->peerlen : sk->namelen, ua, ulen);
		}
		knl_lx_obj_drop(o);
		return r;
	}
	if ( sk->nl != NULL ) {
		/* its own port, or the kernel's (0) as its peer */
		if ( peer ) knl_memset(sa, 0, 12); else knl_lx_nl_name(sk->nl, sa);
		sa[0] = 12;
		sa[1] = LAF_NETLINK;
		r = sa_out(sa, 12, ua, ulen);
		knl_lx_obj_drop(o);
		return r;
	}
	er = peer ? so_getpeername(sk->s, (struct sockaddr *)sa, &n)
		  : so_getsockname(sk->s, (struct sockaddr *)sa, &n);
	if ( er >= E_OK && sk->ping && !peer && n >= 4 ) {
		sa[2] = (UB)( sk->ident >> 8 );		/* the port: its identifier */
		sa[3] = (UB)sk->ident;
	}
	r = ( er < E_OK ) ? so_err(er) : sa_out(sa, n, ua, ulen);
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_getsockname( UD fd, UD ua, UD ulen, UD a3, UD a4, UD a5 )	{ return name_of(fd, ua, ulen, FALSE); }
EXPORT BINT lx_getpeername( UD fd, UD ua, UD ulen, UD a3, UD a4, UD a5 )	{ return name_of(fd, ua, ulen, TRUE); }

/* ---------------------------------------------------------------- sending and receiving */

/*
 * One transfer: the bytes in the kernel's buffer (buf, len), the
 * address of a datagram (sa, n) and the flags of the stack. What it
 * moved, or -errno; -EAGAIN when it is to wait.
 */
typedef struct {
	UB		*buf;
	SZ		len;
	INT		flags;
	UB		sa[SA_LMAX];
	socklen_t	n;
	BOOL		to;		/* sending: sa is where to */
	BOOL		trunc;		/* receiving: the datagram was longer than len */
} XFER;

LOCAL BINT ux_send_try( LXSOCK *sk, void *ctx )
{
	XFER	*x = (XFER *)ctx;
	SZ	asz = 0;
	ER	er;

	if ( !ux_connected(sk) ) return -LX_ENOTCONN;
	er = knl_ob_hold_wri(&sk->end, OB_ST_DATA, x->buf, x->len, &asz, TRUE);
	if ( er >= E_OK ) return (BINT)asz;
	if ( er == E_TMOUT ) return -LX_EAGAIN;
	if ( er == E_IO || er == E_NOEXS ) return -LX_EPIPE;
	return knl_lx_errno(er);
}

LOCAL BINT ux_recv_try( LXSOCK *sk, void *ctx )
{
	XFER	*x = (XFER *)ctx;
	SZ	asz = 0;
	ER	er;

	if ( sk->rdshut ) return 0;
	if ( !ux_connected(sk) ) return -LX_ENOTCONN;
	if ( x->flags & MSG_PEEK ) return -LX_EOPNOTSUPP;
	er = knl_ob_hold_rtm(&sk->end, OB_ST_DATA, x->buf, x->len, &asz, TMO_POL);
	if ( er >= E_OK ) return (BINT)asz;
	if ( er == E_TMOUT ) return -LX_EAGAIN;
	if ( er == E_NOEXS ) return 0;
	return knl_lx_errno(er);
}

#define PING_MAX	65536		/* the longest datagram of the raw socket under an ICMP socket */

/*
 * recv of an ICMP socket: its next echo reply without the IP header, the
 * datagrams not its own taken away. The bytes the reply has, more than
 * x->len when cut (x->trunc then).
 */
LOCAL BINT ping_recv( LXSOCK *sk, XFER *x )
{
	BOOL	peek = (BOOL)( ( x->flags & MSG_PEEK ) != 0 );
	UB	*b;
	INT	n, off;
	BINT	r;

	b = (UB *)Kmalloc(PING_MAX);
	if ( b == NULL ) return -LX_ENOMEM;
	for ( ;; ) {
		x->n = SA_LMAX;
		n = so_recvfrom(sk->s, b, PING_MAX, peek ? MSG_PEEK : 0, (struct sockaddr *)x->sa, &x->n);
		if ( n < 0 ) {
			r = so_err(n);
			break;
		}
		off = ping_match(sk, b, n);
		if ( off >= 0 ) {
			r = n - off;
			x->trunc = (BOOL)( (SZ)r > x->len );
			knl_memcpy(x->buf, b + off, x->trunc ? x->len : (SZ)r);
			break;
		}
		if ( peek ) (void)so_recvfrom(sk->s, b, PING_LOOK, 0, NULL, NULL);
	}
	Kfree(b);
	return r;
}

LOCAL BINT send_try( LXSOCK *sk, void *ctx )
{
	XFER	*x = (XFER *)ctx;
	INT	r;

	if ( sk->ux ) return ux_send_try(sk, ctx);
	if ( sk->nl != NULL ) {
		UW	dst = 0;
		BINT	k;

		if ( x->to ) knl_memcpy(&dst, x->sa + 4, 4);
		k = knl_lx_nl_send(sk->nl, x->buf, x->len, dst);
		if ( k >= 0 ) sk_wake(sk);		/* its answers are there to read */
		return k;
	}
	if ( sk->ping ) {
		BINT	k = ping_out(sk, x->buf, x->len);

		if ( k < 0 ) return k;
	}
	r = so_sendto(sk->s, x->buf, x->len, x->flags, x->to ? (struct sockaddr *)x->sa : NULL,
		      x->to ? x->n : 0);
	return ( r < 0 ) ? so_err(r) : (BINT)r;
}

LOCAL BINT recv_try( LXSOCK *sk, void *ctx )
{
	XFER	*x = (XFER *)ctx;
	INT	r;

	if ( sk->ux ) {
		x->n = 0;
		return ux_recv_try(sk, ctx);
	}
	x->trunc = FALSE;
	if ( sk->nl != NULL ) {
		knl_memset(x->sa, 0, 12);		/* from the kernel: port 0 */
		x->sa[0] = 12;
		x->sa[1] = LAF_NETLINK;
		x->n = 12;
		return knl_lx_nl_recv(sk->nl, x->buf, x->len, (BOOL)( ( x->flags & MSG_PEEK ) != 0 ), &x->trunc);
	}
	if ( sk->ping ) return ping_recv(sk, x);
	x->n = SA_LMAX;
	r = so_recvfrom(sk->s, x->buf, x->len, x->flags, (struct sockaddr *)x->sa, &x->n);
	if ( r < 0 ) return so_err(r);
	if ( sk->type == LSOCK_RAW && sk->domain == LAF_INET ) raw_v4_hdr(x->buf, r);
	return (BINT)r;
}

/* A part of the process's buffers (iov, niov of Linux's struct iovec) */
typedef struct {
	UD	base, len;
} LXIOV;

#define IOV_MAX		1024

/* The bytes of the process's iovecs from byte at, up to len, into buf / out of it */
LOCAL BOOL iov_copy( CONST LXIOV *iov, INT niov, UD at, UB *buf, SZ len, BOOL in )
{
	INT	i;
	UD	k;

	for ( i = 0; i < niov && len > 0; i++ ) {
		if ( at >= iov[i].len ) {
			at -= iov[i].len;
			continue;
		}
		k = iov[i].len - at;
		if ( k > (UD)len ) k = (UD)len;
		if ( in ? !knl_lx_cpin(buf, iov[i].base + at, (SZ)k)
			: !knl_lx_cpout(iov[i].base + at, buf, (SZ)k) ) return FALSE;
		buf += k;
		len -= (SZ)k;
		at = 0;
	}
	return TRUE;
}

LOCAL UD iov_total( CONST LXIOV *iov, INT niov )
{
	UD	t = 0;
	INT	i;

	for ( i = 0; i < niov; i++ ) t += iov[i].len;
	return t;
}

LOCAL INT msg_in( UD f )
{
	INT	r = 0;

	if ( f & LMSG_OOB )	r |= MSG_OOB;
	if ( f & LMSG_PEEK )	r |= MSG_PEEK;
	return r;
}

/*
 * Sending what the iovecs hold, to the address sa (n bytes, n 0: the
 * peer). A stream that may wait sends all of it, in pieces, unless a
 * signal or SO_SNDTIMEO comes after some went (then what went). EPIPE
 * raises SIGPIPE unless MSG_NOSIGNAL.
 */
LOCAL BINT sk_send( struct lxobj *o, LXSOCK *sk, CONST LXIOV *iov, INT niov, UD flags,
		    CONST UB *sa, socklen_t n )
{
	XFER	x;
	UD	total = iov_total(iov, niov), done = 0;
	BOOL	nb = (BOOL)( knl_lx_obj_nonblock(o, -1) || ( flags & LMSG_DONTWAIT ) != 0 );
	BINT	r = 0;

	if ( sk->type != LSOCK_STREAM && total > ( ( sk->type == LSOCK_RAW ) ? 65535 : 65507 ) ) return -LX_EMSGSIZE;
	x.len = (SZ)( ( total < SK_CHUNK ) ? total : SK_CHUNK );
	if ( sk->type != LSOCK_STREAM ) x.len = (SZ)total;
	x.buf = (UB *)Kmalloc(( x.len > 0 ) ? x.len : 1);
	if ( x.buf == NULL ) return -LX_ENOMEM;
	x.flags = msg_in(flags);
	x.to = (BOOL)( n > 0 );
	if ( x.to ) {
		knl_memcpy(x.sa, sa, (INT)n);
		x.n = n;
	}
	do {
		SZ	k = (SZ)( ( total - done < (UD)x.len ) ? total - done : (UD)x.len ), saved = x.len;

		if ( !iov_copy(iov, niov, done, x.buf, k, TRUE) ) {
			r = -LX_EFAULT;
			break;
		}
		x.len = k;
		r = sk_wait(sk, nb, sk->sndtmo, send_try, &x);
		x.len = saved;
		if ( r < 0 ) break;
		done += (UD)r;
	} while ( done < total && sk->type == LSOCK_STREAM && !nb );
	Kfree(x.buf);
	if ( done > 0 ) return (BINT)done;
	if ( r == -LX_EPIPE && ( flags & LMSG_NOSIGNAL ) == 0 ) {
		(void)lx_tkill((UD)lx_gettid(0, 0, 0, 0, 0, 0), LSIGPIPE, 0, 0, 0, 0);
	}
	return r;
}

/*
 * Receiving into the iovecs: what came, at most what they hold, waiting
 * unless MSG_DONTWAIT or O_NONBLOCK; MSG_WAITALL on a stream waits for
 * all of it (or the end, or a signal after some came). The address it
 * came from into sa, *p_n.
 */
LOCAL BINT sk_recv( struct lxobj *o, LXSOCK *sk, CONST LXIOV *iov, INT niov, UD flags,
		    UB *sa, socklen_t *p_n, INT *p_mflags )
{
	XFER	x;
	UD	total = iov_total(iov, niov), done = 0;
	BOOL	nb = (BOOL)( knl_lx_obj_nonblock(o, -1) || ( flags & LMSG_DONTWAIT ) != 0 );
	BINT	r = 0;

	x.len = (SZ)( ( total < SK_CHUNK ) ? total : SK_CHUNK );
	if ( sk->type != LSOCK_STREAM && total > SK_CHUNK ) x.len = 65536;
	x.buf = (UB *)Kmalloc(( x.len > 0 ) ? x.len : 1);
	if ( x.buf == NULL ) return -LX_ENOMEM;
	x.flags = msg_in(flags);
	x.n = 0;
	x.trunc = FALSE;
	if ( p_mflags != NULL ) *p_mflags = 0;
	if ( total == 0 && sk->type != LSOCK_STREAM && !sk->ux && sk->nl == NULL ) {
		/*
		 * No room, as Linux takes it of a datagram socket: the next
		 * datagram is waited for, its sender given and the datagram taken
		 * (left with MSG_PEEK), 0 bytes read and MSG_TRUNC said. The stack
		 * answers a read of no room at once, so one byte is asked for.
		 */
		x.len = 1;
		r = sk_wait(sk, nb, sk->rcvtmo, recv_try, &x);
		if ( r > 0 ) {
			if ( sa != NULL ) {
				knl_memcpy(sa, x.sa, (INT)( ( x.n < SA_LMAX ) ? x.n : SA_LMAX ));
				*p_n = x.n;
			}
			if ( p_mflags != NULL ) *p_mflags |= LMSG_TRUNC;
			r = 0;
		}
		Kfree(x.buf);
		return r;
	}
	do {
		SZ	saved = x.len, got;

		if ( (UD)x.len > total - done ) x.len = (SZ)( total - done );
		r = sk_wait(sk, nb, sk->rcvtmo, recv_try, &x);
		got = ( x.trunc ) ? x.len : (SZ)r;	/* a datagram cut: only what there was room for */
		x.len = saved;
		if ( r <= 0 ) break;
		if ( !iov_copy(iov, niov, done, x.buf, got, FALSE) ) {
			r = -LX_EFAULT;
			break;
		}
		if ( done == 0 && sa != NULL ) {
			knl_memcpy(sa, x.sa, (INT)( ( x.n < SA_LMAX ) ? x.n : SA_LMAX ));
			*p_n = x.n;
		}
		if ( x.trunc ) {
			/* MSG_TRUNC asked: the whole length, as Linux answers for a datagram */
			if ( p_mflags != NULL ) *p_mflags |= LMSG_TRUNC;
			done += ( flags & LMSG_TRUNC ) ? (UD)r : (UD)got;
			break;
		}
		done += (UD)r;
	} while ( ( flags & LMSG_WAITALL ) != 0 && sk->type == LSOCK_STREAM && done < total
		  && ( flags & LMSG_PEEK ) == 0 );
	Kfree(x.buf);
	if ( done > 0 ) return (BINT)done;
	return r;
}

/* read and write of a socket's descriptor (lx_ev.c) */
EXPORT BINT knl_lx_sock_rw( struct lxobj *o, LXSOCK *sk, UD ubuf, UD len, BOOL wr )
{
	LXIOV	v;

	if ( sk->bare ) return -LX_EOPNOTSUPP;
	v.base = ubuf;
	v.len = len;
	return wr ? sk_send(o, sk, &v, 1, 0, NULL, 0) : sk_recv(o, sk, &v, 1, 0, NULL, NULL, NULL);
}

/*
 * readv and writev of a socket's descriptor (lx_fd.c): the iovecs at
 * uiov (cnt of Linux's struct iovec) as one send or recv, so that a
 * datagram is not cut into one for each
 */
EXPORT BINT knl_lx_sock_rwv( struct lxobj *o, LXSOCK *sk, UD uiov, UD cnt, BOOL wr )
{
	LXIOV	*iov;
	BINT	r;

	if ( sk->bare ) return -LX_EOPNOTSUPP;
	if ( cnt > IOV_MAX ) return -LX_EINVAL;
	if ( cnt == 0 ) return 0;
	iov = (LXIOV *)Kmalloc(sizeof(LXIOV) * (SZ)cnt);
	if ( iov == NULL ) return -LX_ENOMEM;
	if ( !knl_lx_cpin(iov, uiov, sizeof(LXIOV) * (SZ)cnt) ) {
		Kfree(iov);
		return -LX_EFAULT;
	}
	r = wr ? sk_send(o, sk, iov, (INT)cnt, 0, NULL, 0) : sk_recv(o, sk, iov, (INT)cnt, 0, NULL, NULL, NULL);
	Kfree(iov);
	return r;
}

EXPORT BINT lx_sendto( UD fd, UD ubuf, UD len, UD flags, UD ua, UD alen )
{
	struct lxobj *o;
	LXSOCK	*sk;
	LXIOV	v;
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	r = 0;
	if ( ua != 0 && sk->type != LSOCK_STREAM ) r = ( sk->nl != NULL ) ? nl_sa_in(ua, alen, sa, &n) : sa_in(ua, alen, sa, &n);
	if ( r == 0 ) {
		v.base = ubuf;
		v.len = len;
		r = sk_send(o, sk, &v, 1, flags, sa, n);
	}
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_recvfrom( UD fd, UD ubuf, UD len, UD flags, UD ua, UD ulen )
{
	struct lxobj *o;
	LXSOCK	*sk;
	LXIOV	v;
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r, e;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	v.base = ubuf;
	v.len = len;
	r = sk_recv(o, sk, &v, 1, flags, sa, &n, NULL);
	if ( r >= 0 && ua != 0 && n > 0 ) {
		e = sa_out(sa, n, ua, ulen);
		if ( e < 0 ) r = e;
	} else if ( r >= 0 && ulen != 0 && n == 0 && ua != 0 ) {
		UINT	z = 0;

		(void)knl_lx_cpout(ulen, &z, sizeof(z));	/* a stream: no address */
	}
	knl_lx_obj_drop(o);
	return r;
}

/* Linux's struct msghdr of a 64 bit process */
typedef struct {
	UD	name;
	UINT	namelen;
	UINT	pad;
	UD	iov;
	UD	iovlen;
	UD	control;
	UD	controllen;
	INT	flags;
	INT	pad2;
} LXMSG;

/* The iovecs of a message, in memory of their own (*p_iov, Kfree) */
LOCAL BINT msg_iov( CONST LXMSG *m, LXIOV **p_iov )
{
	LXIOV	*iov;

	*p_iov = NULL;
	if ( m->iovlen > IOV_MAX ) return -LX_EMSGSIZE;
	if ( m->iovlen == 0 ) return 0;
	iov = (LXIOV *)Kmalloc(sizeof(LXIOV) * (SZ)m->iovlen);
	if ( iov == NULL ) return -LX_ENOMEM;
	if ( !knl_lx_cpin(iov, m->iov, sizeof(LXIOV) * (SZ)m->iovlen) ) {
		Kfree(iov);
		return -LX_EFAULT;
	}
	*p_iov = iov;
	return 0;
}

EXPORT BINT lx_sendmsg( UD fd, UD umsg, UD flags, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	LXMSG	m;
	LXIOV	*iov;
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r;

	if ( !knl_lx_cpin(&m, umsg, sizeof(m)) ) return -LX_EFAULT;
	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	r = 0;
	if ( m.controllen != 0 ) r = -LX_EOPNOTSUPP;	/* SCM_RIGHTS and the like: not on the stack's sockets */
	if ( r == 0 && m.name != 0 && sk->type != LSOCK_STREAM ) {
		r = ( sk->nl != NULL ) ? nl_sa_in(m.name, m.namelen, sa, &n) : sa_in(m.name, m.namelen, sa, &n);
	}
	if ( r == 0 ) r = msg_iov(&m, &iov);
	if ( r == 0 ) {
		r = sk_send(o, sk, iov, (INT)m.iovlen, flags, sa, n);
		if ( iov != NULL ) Kfree(iov);
	}
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_recvmsg( UD fd, UD umsg, UD flags, UD a3, UD a4, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	LXMSG	m;
	LXIOV	*iov;
	UB	sa[SA_LMAX];
	socklen_t n = 0;
	BINT	r, e;
	INT	mf = 0;

	if ( !knl_lx_cpin(&m, umsg, sizeof(m)) ) return -LX_EFAULT;
	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	r = msg_iov(&m, &iov);
	if ( r == 0 ) {
		r = sk_recv(o, sk, iov, (INT)m.iovlen, flags, sa, &n, &mf);
		if ( iov != NULL ) Kfree(iov);
	}
	if ( r >= 0 ) {
		UINT	nl = m.namelen;
		UD	zero = 0;

		if ( m.name != 0 && n > 0 ) {
			e = sa_out(sa, n, m.name, umsg + 8);
			if ( e < 0 ) r = e;
		} else {
			nl = 0;
			(void)knl_lx_cpout(umsg + 8, &nl, sizeof(nl));
		}
		/* no control messages come from the stack's sockets here */
		(void)knl_lx_cpout(umsg + 40, &zero, sizeof(zero));
		(void)knl_lx_cpout(umsg + 48, &mf, sizeof(INT));
	}
	knl_lx_obj_drop(o);
	return r;
}

/* ---------------------------------------------------------------- options */

/* Linux's level and name as sodef.h has them: FALSE when there is none such */
LOCAL BOOL opt_ts( INT level, INT name, INT *p_level, INT *p_name )
{
	LOCAL CONST UH	sol[][2] = {
		{ 1, SO_DEBUG }, { 2, SO_REUSEADDR }, { 3, SO_TYPE }, { 4, SO_ERROR },
		{ 5, SO_DONTROUTE }, { 6, SO_BROADCAST }, { 7, SO_SNDBUF }, { 8, SO_RCVBUF },
		{ 9, SO_KEEPALIVE }, { 10, SO_OOBINLINE }, { 13, SO_LINGER }, { 15, SO_REUSEPORT },
		{ 18, SO_RCVLOWAT }, { 19, SO_SNDLOWAT }, { 30, SO_ACCEPTCONN },
		{ 32, SO_SNDBUF }, { 33, SO_RCVBUF },		/* SO_SNDBUFFORCE, SO_RCVBUFFORCE */
	};
	LOCAL CONST UH	tcp[][2] = {
		{ 1, TCP_NODELAY }, { 4, TCP_KEEPIDLE }, { 5, TCP_KEEPINTVL }, { 6, TCP_KEEPCNT },
	};
	LOCAL CONST UH	ip[][2] = {
		{ 1, IP_TOS }, { 2, IP_TTL }, { 13, IP_RECVTOS }, { 32, IP_MULTICAST_IF },
		{ 33, IP_MULTICAST_TTL }, { 34, IP_MULTICAST_LOOP }, { 35, IP_ADD_MEMBERSHIP },
		{ 36, IP_DROP_MEMBERSHIP },
	};
#if TS_NETSTACK_NETBSD		/* lwIP is built without IPv6 */
	LOCAL CONST UH	ip6[][2] = {
		{ 16, IPV6_UNICAST_HOPS }, { 17, IPV6_MULTICAST_IF }, { 18, IPV6_MULTICAST_HOPS },
		{ 19, IPV6_MULTICAST_LOOP }, { 20, IPV6_JOIN_GROUP }, { 21, IPV6_LEAVE_GROUP },
		{ 26, IPV6_V6ONLY }, { 51, IPV6_RECVHOPLIMIT }, { 66, IPV6_RECVTCLASS }, { 67, IPV6_TCLASS },
	};
#endif
	CONST UH	(*t)[2];
	INT		n, i;

	switch ( level ) {
	  case LSOL_SOCKET:	t = sol; n = sizeof(sol) / sizeof(sol[0]); *p_level = SOL_SOCKET; break;
	  case LSOL_TCP:	t = tcp; n = sizeof(tcp) / sizeof(tcp[0]); *p_level = IPPROTO_TCP; break;
	  case LSOL_IP:		t = ip; n = sizeof(ip) / sizeof(ip[0]); *p_level = IPPROTO_IP; break;
#if TS_NETSTACK_NETBSD
	  case LSOL_IPV6:	t = ip6; n = sizeof(ip6) / sizeof(ip6[0]); *p_level = IPPROTO_IPV6; break;
#endif
	  default:		return FALSE;
	}
	for ( i = 0; i < n; i++ ) {
		if ( t[i][0] == (UH)name ) {
			*p_name = t[i][1];
			return TRUE;
		}
	}
	return FALSE;
}

/* SO_RCVTIMEO, SO_SNDTIMEO: struct timeval of a 64 bit process */
LOCAL BINT tmo_set( UD *p_tmo, UD uval, UD len )
{
	D	tv[2];

	if ( len < sizeof(tv) ) return -LX_EINVAL;
	if ( !knl_lx_cpin(tv, uval, sizeof(tv)) ) return -LX_EFAULT;
	if ( tv[0] < 0 || tv[1] < 0 || tv[1] >= 1000000 ) return -LX_EINVAL;	/* EDOM on Linux, as near */
	*p_tmo = (UD)tv[0] * 1000000000ULL + (UD)tv[1] * 1000ULL;
	return 0;
}

LOCAL BINT tmo_get( UD tmo, UD uval, UD ulen )
{
	D	tv[2];
	UINT	len;

	if ( !knl_lx_cpin(&len, ulen, sizeof(len)) ) return -LX_EFAULT;
	if ( len < sizeof(tv) ) return -LX_EINVAL;
	tv[0] = (D)( tmo / 1000000000ULL );
	tv[1] = (D)( ( tmo % 1000000000ULL ) / 1000ULL );
	len = sizeof(tv);
	if ( !knl_lx_cpout(uval, tv, sizeof(tv)) ) return -LX_EFAULT;
	return knl_lx_cpout(ulen, &len, sizeof(len)) ? 0 : -LX_EFAULT;
}

/* An int answered (what getsockopt gives for most) */
LOCAL BINT int_get( INT v, UD uval, UD ulen )
{
	UINT	len;

	if ( !knl_lx_cpin(&len, ulen, sizeof(len)) ) return -LX_EFAULT;
	if ( (INT)len < 0 ) return -LX_EINVAL;
	if ( len > sizeof(v) ) len = sizeof(v);
	if ( !knl_lx_cpout(uval, &v, len) ) return -LX_EFAULT;
	return knl_lx_cpout(ulen, &len, sizeof(len)) ? 0 : -LX_EFAULT;
}

/*
 * SO_PEERCRED of an AF_UNIX socket: struct ucred (pid, uid, gid) of the
 * process at the other end as it connected, or made the name listen; a
 * socket not connected has none (pid 0, uid and gid -1, as Linux). The
 * user and group are the numbers getuid and getgid answered to that
 * process then.
 */
LOCAL BINT cred_get( CONST LXSOCK *sk, UD uval, UD ulen )
{
	INT	c[3];
	UINT	len;

	if ( !knl_lx_cpin(&len, ulen, sizeof(len)) ) return -LX_EFAULT;
	if ( (INT)len < 0 ) return -LX_EINVAL;
	c[0] = (INT)sk->peerpid;
	c[1] = ( sk->peerpid != 0 ) ? (INT)sk->peerid[0] : -1;
	c[2] = ( sk->peerpid != 0 ) ? (INT)sk->peerid[1] : -1;
	if ( len > sizeof(c) ) len = sizeof(c);
	if ( !knl_lx_cpout(uval, c, len) ) return -LX_EFAULT;
	return knl_lx_cpout(ulen, &len, sizeof(len)) ? 0 : -LX_EFAULT;
}

/*
 * ICMP6_FILTER of a raw socket of ICMPv6: Linux's bit of a type set
 * blocks it, the stack's set lets it through; the eight words inverted
 * either way
 */
LOCAL BINT filt_set( LXSOCK *sk, UD uval, UD len )
{
	UW	f[8];
	INT	i;
	ER	er;

	if ( sk->domain != LAF_INET6 || sk->proto != LIPPROTO_ICMPV6 ) return -LX_ENOPROTOOPT;
	if ( len < sizeof(f) ) return -LX_EINVAL;
	if ( !knl_lx_cpin(f, uval, sizeof(f)) ) return -LX_EFAULT;
	for ( i = 0; i < 8; i++ ) f[i] = ~f[i];
	er = so_setsockopt(sk->s, IPPROTO_ICMPV6, ICMP6_FILTER, f, sizeof(f));
	return ( er < E_OK ) ? so_err(er) : 0;
}

LOCAL BINT filt_get( LXSOCK *sk, UD uval, UD ulen )
{
	UW	f[8];
	UINT	len;
	socklen_t n = sizeof(f);
	INT	i;
	ER	er;

	if ( sk->domain != LAF_INET6 || sk->proto != LIPPROTO_ICMPV6 ) return -LX_ENOPROTOOPT;
	if ( !knl_lx_cpin(&len, ulen, sizeof(len)) ) return -LX_EFAULT;
	er = so_getsockopt(sk->s, IPPROTO_ICMPV6, ICMP6_FILTER, f, &n);
	if ( er < E_OK ) return so_err(er);
	for ( i = 0; i < 8; i++ ) f[i] = ~f[i];
	if ( len > sizeof(f) ) len = sizeof(f);
	if ( !knl_lx_cpout(uval, f, len) ) return -LX_EFAULT;
	return knl_lx_cpout(ulen, &len, sizeof(len)) ? 0 : -LX_EFAULT;
}

EXPORT BINT lx_setsockopt( UD fd, UD level, UD name, UD uval, UD len, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	UB	v[64];
	INT	tl, tn;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( level == LSOL_SOCKET && ( name == 20 || name == 21 ) ) {
		r = tmo_set(( name == 20 ) ? &sk->rcvtmo : &sk->sndtmo, uval, len);
	} else if ( sk->ux ) {
		/* the sizes of the buffers, SO_PASSCRED and the like: the stream object's own, taken as said */
		r = ( level == LSOL_SOCKET ) ? 0 : -LX_ENOPROTOOPT;
	} else if ( sk->nl != NULL ) {
		INT	iv = 0;

		if ( len < sizeof(iv) ) r = -LX_EINVAL;
		else if ( !knl_lx_cpin(&iv, uval, sizeof(iv)) ) r = -LX_EFAULT;
		else r = knl_lx_nl_setopt(sk->nl, (INT)level, (INT)name, iv);
	} else if ( sk->ping && ( ( level == LSOL_IP && ( name == LIP_RECVTTL || name == LIP_RETOPTS ) )
				|| ( level == LSOL_ICMPV6 && name == LICMP6_FILTER ) ) ) {
		/* taken, with no effect: no control messages come, and the filter is the socket's own */
		r = 0;
	} else if ( level == LSOL_ICMPV6 && name == LICMP6_FILTER ) {
		r = filt_set(sk, uval, len);
	} else if ( !opt_ts((INT)level, (INT)name, &tl, &tn) ) {
		r = -LX_ENOPROTOOPT;
	} else if ( len > sizeof(v) ) {
		r = -LX_EINVAL;
	} else if ( len > 0 && !knl_lx_cpin(v, uval, (SZ)len) ) {
		r = -LX_EFAULT;
	} else {
		if ( level == LSOL_IP && name == 32 && len >= 8 ) {
			/*
			 * IP_MULTICAST_IF given as struct ip_mreq or ip_mreqn (what
			 * Linux takes of 8 bytes or more): the interface's address
			 * after the group's, the one struct in_addr the stack takes
			 */
			knl_memcpy(v, v + 4, 4);
			len = 4;
		}
		er = so_setsockopt(sk->s, tl, tn, v, (socklen_t)len);
		r = ( er < E_OK ) ? so_err(er) : 0;
	}
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_getsockopt( UD fd, UD level, UD name, UD uval, UD ulen, UD a5 )
{
	struct lxobj *o;
	LXSOCK	*sk;
	UB	v[64];
	UINT	len;
	socklen_t n;
	INT	tl, tn;
	BINT	r;
	ER	er;

	sk = sk_of(fd, &o, &r);
	if ( sk == NULL ) return r;
	if ( level == LSOL_SOCKET && ( name == 20 || name == 21 ) ) {
		r = tmo_get(( name == 20 ) ? sk->rcvtmo : sk->sndtmo, uval, ulen);
	} else if ( level == LSOL_SOCKET && name == 3 ) {
		r = int_get(sk->type, uval, ulen);		/* SO_TYPE */
	} else if ( level == LSOL_SOCKET && name == 39 ) {
		r = int_get(sk->domain, uval, ulen);		/* SO_DOMAIN */
	} else if ( level == LSOL_SOCKET && name == 38 ) {
		r = int_get(( sk->proto != 0 || sk->ux || sk->nl != NULL ) ? sk->proto	/* SO_PROTOCOL */
			    : ( sk->type == LSOCK_STREAM ) ? IPPROTO_TCP : IPPROTO_UDP, uval, ulen);
	} else if ( sk->ux && level == LSOL_SOCKET && name == 4 ) {
		r = int_get(0, uval, ulen);			/* SO_ERROR */
	} else if ( sk->ux && level == LSOL_SOCKET && ( name == 7 || name == 8 ) ) {
		r = int_get(OB_ST_BUF, uval, ulen);		/* SO_SNDBUF, SO_RCVBUF */
	} else if ( sk->ux && level == LSOL_SOCKET && name == 30 ) {
		r = int_get(( sk->nm != NULL && sk->nm->listening ) ? 1 : 0, uval, ulen);	/* SO_ACCEPTCONN */
	} else if ( sk->ux && level == LSOL_SOCKET && name == 17 ) {
		r = cred_get(sk, uval, ulen);			/* SO_PEERCRED */
	} else if ( sk->ux ) {
		r = -LX_ENOPROTOOPT;
	} else if ( sk->nl != NULL ) {
		INT	iv = 0;

		r = knl_lx_nl_getopt(sk->nl, (INT)level, (INT)name, &iv);
		if ( r == 0 ) r = int_get(iv, uval, ulen);
	} else if ( level == LSOL_ICMPV6 && name == LICMP6_FILTER && !sk->ping ) {
		r = filt_get(sk, uval, ulen);
	} else if ( !opt_ts((INT)level, (INT)name, &tl, &tn) ) {
		r = -LX_ENOPROTOOPT;
	} else if ( !knl_lx_cpin(&len, ulen, sizeof(len)) ) {
		r = -LX_EFAULT;
	} else {
		n = sizeof(v);
		er = so_getsockopt(sk->s, tl, tn, v, &n);
		if ( er < E_OK ) {
			r = so_err(er);
		} else {
			if ( len > n ) len = n;
			r = ( knl_lx_cpout(uval, v, len) && knl_lx_cpout(ulen, &len, sizeof(len)) ) ? 0 : -LX_EFAULT;
		}
	}
	knl_lx_obj_drop(o);
	return r;
}

/*
 * ioctl of a socket's descriptor (lx_ev.c): FIONREAD, and those of the
 * interfaces (SIOCGIF* and the like, lx_net.c); -ENOTTY for the rest
 */
EXPORT BINT knl_lx_sock_ioctl( LXSOCK *sk, UD cmd, UD arg )
{
	INT	v = 0;
	ER	er;

	if ( cmd != LFIONREAD ) return knl_lx_net_ioctl(cmd, arg, sk->domain);
	if ( sk->bare ) return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	if ( sk->nl != NULL ) {
		v = knl_lx_nl_next(sk->nl);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	}
	if ( sk->ux ) {
		BINT	r = ux_nread(sk, &v);

		if ( r < 0 ) return r;
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	}
	er = so_ioctl(sk->s, FIONREAD, &v);
	if ( er < E_OK ) return so_err(er);
	return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
}

/* ---------------------------------------------------------------- for /proc/net */

/*
 * Who holds socket s of the stack (lx_net.c): the inode of the Linux
 * socket over it, its maker's user and the backlog it listens with (0
 * not listening)
 */
EXPORT BOOL knl_lx_sock_who( INT s, UD *p_ino, UINT *p_uid, INT *p_backlog )
{
	LXSOCK	*sk;
	BOOL	found = FALSE;

	ux_lk();
	for ( sk = sk_all; sk != NULL; sk = sk->anext ) {
		if ( !sk->ux && sk->s == s ) {
			*p_ino = sk->ino;
			*p_uid = sk->uid;
			*p_backlog = sk->backlog;
			found = TRUE;
			break;
		}
	}
	ux_ulk();
	return found;
}

/*
 * Every AF_UNIX socket as NETLINK_SOCK_DIAG shows it (lx_net.c), in a
 * block of its own (*p_list, Kfree; NULL for none): how many there are,
 * or -errno. Taken under the lock of the table alone: no call of the
 * object layer is made, so the bytes waiting in a connection are not
 * counted.
 */
EXPORT INT knl_lx_sock_unix_list( T_LXUXDIAG **p_list )
{
	LXSOCK		*sk;
	T_LXUXDIAG	*l, *d;
	INT		n = 0, cap = 0, len;

	*p_list = NULL;
	for ( ;; ) {
		ux_lk();
		n = 0;
		for ( sk = sk_all; sk != NULL; sk = sk->anext ) {
			if ( sk->domain == LAF_UNIX ) n++;
		}
		if ( n <= cap ) break;
		ux_ulk();
		if ( *p_list != NULL ) Kfree(*p_list);
		cap = n + 8;
		*p_list = (T_LXUXDIAG *)Kmalloc(sizeof(T_LXUXDIAG) * (SZ)cap);
		if ( *p_list == NULL ) return -LX_ENOMEM;
	}
	l = *p_list;
	n = 0;
	for ( sk = sk_all; sk != NULL && l != NULL; sk = sk->anext ) {
		if ( sk->domain != LAF_UNIX ) continue;
		d = &l[n++];
		knl_memset(d, 0, sizeof(*d));
		d->ino = sk->ino;
		d->type = sk->type;
		d->uid = sk->uid;
		d->rdshut = sk->rdshut;
		if ( sk->nm != NULL && sk->nm->listening ) {
			d->state = 10;			/* TCP_LISTEN */
			d->rq = sk->nm->n;		/* the connections waiting, and how many may */
			d->wq = sk->nm->backlog;
		} else if ( ux_connected(sk) ) {
			d->state = 1;			/* TCP_ESTABLISHED */
			d->peer = sk->peerino;
		} else {
			d->state = 7;			/* TCP_CLOSE */
		}
		/* its name as sun_path has it (an accepted one's the listener's, as Linux names it) */
		len = (INT)sk->namelen - 2;
		if ( len > 0 ) {
			if ( len > UX_PATH_MAX ) len = UX_PATH_MAX;
			knl_memcpy(d->name, sk->name + 2, (SZ)len);
			d->nlen = len;
		}
	}
	ux_ulk();
	if ( n == 0 && l != NULL ) {
		Kfree(l);
		*p_list = NULL;
	}
	return n;
}

/*
 * The lines of /proc/net/unix after n (max bytes in t), one for each
 * AF_UNIX socket: as Linux has them, the address of the kernel's socket
 * hidden (zeros, as it is to all but the privileged). The new end, or -1
 * when it does not fit.
 */
EXPORT INT knl_lx_sock_unix_text( UB *t, INT n, INT max )
{
	LXSOCK	*sk;
	UB	line[64 + UX_PATH_MAX + 2];
	INT	k, i, len;
	BOOL	listening, conn;

	if ( n < 0 ) return n;
	ux_lk();
	for ( sk = sk_all; sk != NULL && n >= 0; sk = sk->anext ) {
		if ( !sk->ux ) continue;
		listening = (BOOL)( sk->nm != NULL && sk->nm->listening );
		conn = ux_connected(sk);
		k = tm_sprintf(line, (UB *)"0000000000000000: %08X %08X %08X %04X %02X %5lu",
			       conn ? 2 : 1, 0, listening ? 0x10000 : 0, sk->type,
			       conn ? 3 : 1, (UD)sk->ino);
		if ( sk->nm != NULL ) {
			len = sk->nm->len;
			if ( len > UX_PATH_MAX ) len = UX_PATH_MAX;
			line[k++] = ' ';
			if ( sk->nm->abstract ) line[k++] = '@';
			for ( i = 0; i < len; i++ ) {		/* an abstract name's 0 bytes as @ */
				line[k++] = ( sk->nm->name[i] == 0 ) ? '@' : sk->nm->name[i];
			}
		}
		line[k++] = '\n';
		line[k] = 0;
		n = knl_oj_put(t, n, max, (CONST char *)line);
	}
	ux_ulk();
	return n;
}
