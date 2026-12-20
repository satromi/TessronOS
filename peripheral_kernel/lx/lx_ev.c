/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_ev.c
 *	eventfd, timerfd, epoll, signalfd and pidfd of a Linux process, and
 *	the objects of its sockets (lx_sock.c) and inotifys (lx_ino.c)
 *	(design 5.10.11).
 *
 *	Each is an object of the compatibility layer with a count of the
 *	descriptors that hold it (LXF_OBJ, lx_fd.c): dup, fork and a vfork
 *	child's table hold it again, close lets it go, and the last one
 *	frees it. Whether one is ready is worked out from its own state when
 *	asked: an eventfd's count, a timerfd's next expiry against its
 *	clock. Each has a wait queue of the file layer (design 7.2, waits):
 *	a waiter is put on it before it looks, holding the object until its
 *	wait ends, and a change wakes that queue. Nothing wakes a timer's
 *	waiters at its expiry: a wait for one ends then (knl_fs_wait_due).
 *
 *	An epoll keeps what it watches as Linux's does: each item is an open
 *	file and the number of the descriptor it was added by, the open file
 *	being a file of the file layer (knl_fs_file_id) or an object of this
 *	layer (its serial). EPOLL_CTL_MOD and DEL find the item by the open
 *	file the caller's descriptor names now and that number. Closing a
 *	descriptor takes nothing out: an item goes only when no descriptor of
 *	any process names its open file any more, found as a wait looks at it.
 *	So a child that shares its parent's epoll and open files (fork,
 *	vfork) and closes its own copies -- its standard input made /dev/null
 *	before it runs another program, those closed on exec -- leaves the
 *	parent's items as they are. Each wait looks at every item: a file of
 *	the file layer as poll does, an object of this layer by its state. EPOLLET gives an event when it was not there at the
 *	last look, or when the descriptor was read or written since it was
 *	given (LXFD.gen) or the object changed; EPOLLONESHOT gives one until
 *	EPOLL_CTL_MOD. A descriptor closed wakes the waits on the epolls of
 *	its process that watch its open file, so that they let go of the file
 *	they hold while they wait and its last close is not put off. A wait on an epoll is on the epoll's own queue and on those
 *	of everything it watches; a change of what it watches wakes the
 *	epoll's queue (seq), and the waiter puts itself on them all anew.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/fs.h>
#include <ts/time.h>

#define LXO_EVENT	1
#define LXO_TIMER	2
#define LXO_EPOLL	3
#define LXO_SOCK	4		/* a socket: sk, lx_sock.c */
#define LXO_SIGNAL	5		/* 4 is the sockets' (lx_sock.c) */
#define LXO_INOTIFY	6		/* an inotify: ino, lx_ino.c */
#define LXO_PIDFD	7		/* a process: pid */

#define SFD_INFO	128		/* struct signalfd_siginfo */

#define EP_IN		0x0001
#define EP_PRI		0x0002
#define EP_OUT		0x0004
#define EP_ERR		0x0008
#define EP_HUP		0x0010
#define EP_RDNORM	0x0040
#define EP_RDBAND	0x0080
#define EP_WRNORM	0x0100
#define EP_WRBAND	0x0200
#define EP_RDHUP	0x2000
#define EP_EXCLUSIVE	( 1U << 28 )
#define EP_WAKEUP	( 1U << 29 )
#define EP_ONESHOT	( 1U << 30 )
#define EP_ET		( 1U << 31 )
#define EP_KINDS	( EP_EXCLUSIVE | EP_WAKEUP | EP_ONESHOT | EP_ET )

#define EPOLL_CTL_ADD	1
#define EPOLL_CTL_DEL	2
#define EPOLL_CTL_MOD	3

#define LO_NONBLOCK	0x800
#define LO_CLOEXEC	0x80000
#define EFD_SEMAPHORE	1
#define TFD_TIMER_ABSTIME	1
#define TFD_TIMER_CANCEL_ON_SET	2

#define EV_MAX		0xFFFFFFFFFFFFFFFEULL	/* the most an eventfd's count holds */
#define EP_ITEMS_MAX	LX_FD_MAX

/* struct epoll_event: packed on x86-64 (12 bytes), aligned on arm64 (16) */
#ifdef CPU_CORE_X86_64
#define EP_EVSZ		12
#define EP_DATA		4
#else
#define EP_EVSZ		16
#define EP_DATA		8
#endif

typedef struct {
	UB	kind;			/* LXF_FS: fid is knl_fs_file_id's; LXF_OBJ: an object's serial */
	UD	fid;			/* the open file */
	INT	fd;			/* the number of the descriptor it was added by */
	UW	events;			/* what is watched, EPOLLET and EPOLLONESHOT */
	UD	data;			/* epoll_data, given back as it was */
	UW	last;			/* what was ready at the last look */
	UW	gen;			/* the descriptor's and object's changes when last given */
	BOOL	off;			/* EPOLLONESHOT given: nothing until EPOLL_CTL_MOD */
	UB	act;			/* in a wait's copy: EPA_* */
} EPI;

#define EPA_NONE	0		/* nothing learned */
#define EPA_KEEP	1		/* what was learned to put back */
#define EPA_GONE	2		/* its descriptor closed: taken out */

typedef struct lxobj {
	UB	kind;			/* LXO_* */
	UD	serial;			/* never that of another object: what an epoll's item keeps */
	struct lxobj *hnext;		/* in obj_hash, while it is held */
	UB	nonblock;		/* O_NONBLOCK of the open file */
	INT	ref;			/* descriptors holding it */
	UW	seq;			/* changes, for EPOLLET */
	/* eventfd */
	UD	count;
	BOOL	sem;
	/* timerfd */
	UD	clk;
	D	next;			/* the next expiry on its clock in ns, 0 none */
	D	intv;			/* the interval, 0 once */
	UD	ticks;			/* expiries not read yet */
	/* signalfd: the signals it reads (Linux's numbers) */
	UD	smask;
	/* epoll */
	EPI	*it;
	INT	n, max;
	T_FSWQ	wq;			/* waiters on it (ts/fswait.h) */
	/* socket: what lx_sock.c keeps of it, freed with the object */
	struct lxsock *sk;
	/* inotify: what lx_ino.c keeps of it, freed with the object */
	struct lxino *ino;
	/* pidfd: the process, and the next of pidfds */
	ID	pid;
	struct lxobj *pnext;
} LXOBJ;

/* Every object's state; held only to look or change, never across a wait or a call of the file layer */
LOCAL ID	ev_mtx = 0;

LOCAL void ev_lk( void )
{
	if ( __atomic_load_n(&ev_mtx, __ATOMIC_ACQUIRE) <= 0 ) {
		T_CMTX	cm;
		ID	id, none = 0;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		id = tk_cre_mtx(&cm);
		if ( id > 0 && !__atomic_compare_exchange_n(&ev_mtx, &none, id, FALSE,
							       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			tk_del_mtx(id);
		}
	}
	tk_loc_mtx(ev_mtx, TMO_FEVR);
}

LOCAL void ev_ulk( void )	{ tk_unl_mtx(ev_mtx); }

/*
 * Every pidfd, for the end of its process told (knl_lx_pid_told); its
 * own lock, held only to walk or change the list and to wake, never
 * with ev_mtx
 */
LOCAL ID	pid_mtx = 0;
LOCAL LXOBJ	*pidfds = NULL;

LOCAL void pid_lk( void )
{
	if ( __atomic_load_n(&pid_mtx, __ATOMIC_ACQUIRE) <= 0 ) {
		T_CMTX	cm;
		ID	id, none = 0;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		id = tk_cre_mtx(&cm);
		if ( id > 0 && !__atomic_compare_exchange_n(&pid_mtx, &none, id, FALSE,
							       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			tk_del_mtx(id);
		}
	}
	tk_loc_mtx(pid_mtx, TMO_FEVR);
}

LOCAL void pid_ulk( void )	{ tk_unl_mtx(pid_mtx); }

/* ---------------------------------------------------------------- objects */

/* Every object by its serial, for an epoll's items (obj_find); under ev_mtx */
#define OBJ_HASH	64
LOCAL LXOBJ	*obj_hash[OBJ_HASH];
LOCAL UD	obj_serial = 0;

LOCAL LXOBJ *obj_new( UB kind, BOOL nonblock )
{
	LXOBJ	*o = (LXOBJ *)Kmalloc(sizeof(LXOBJ));
	INT	b;

	if ( o == NULL ) return NULL;
	knl_memset(o, 0, sizeof(*o));
	o->kind = kind;
	o->nonblock = nonblock ? 1 : 0;
	o->ref = 1;
	knl_fs_wq_init(&o->wq);
	ev_lk();
	o->serial = ++obj_serial;
	b = (INT)( o->serial % OBJ_HASH );
	o->hnext = obj_hash[b];
	obj_hash[b] = o;
	ev_ulk();
	return o;
}

/* The object of that serial held (knl_lx_obj_drop), NULL once nothing holds it any more */
LOCAL LXOBJ *obj_find( UD serial )
{
	LXOBJ	*o;
	INT	r;

	ev_lk();
	for ( o = obj_hash[serial % OBJ_HASH]; o != NULL && o->serial != serial; o = o->hnext ) ;
	if ( o != NULL ) {
		/* only one still held: one whose count came to 0 is on its way out */
		r = __atomic_load_n(&o->ref, __ATOMIC_ACQUIRE);
		while ( r > 0 && !__atomic_compare_exchange_n(&o->ref, &r, r + 1, FALSE,
							     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) ;
		if ( r <= 0 ) o = NULL;
	}
	ev_ulk();
	return o;
}

EXPORT void knl_lx_obj_hold( LXOBJ *o )
{
	__atomic_fetch_add(&o->ref, 1, __ATOMIC_ACQ_REL);
}

EXPORT void knl_lx_obj_drop( LXOBJ *o )
{
	if ( __atomic_sub_fetch(&o->ref, 1, __ATOMIC_ACQ_REL) == 0 ) {
		LXOBJ	**hp;

		ev_lk();
		for ( hp = &obj_hash[o->serial % OBJ_HASH]; *hp != NULL && *hp != o; hp = &( *hp )->hnext ) ;
		if ( *hp != NULL ) *hp = o->hnext;
		ev_ulk();
		if ( o->kind == LXO_PIDFD ) {
			LXOBJ	**pp;

			pid_lk();
			for ( pp = &pidfds; *pp != NULL && *pp != o; pp = &( *pp )->pnext ) ;
			if ( *pp != NULL ) *pp = o->pnext;
			pid_ulk();
		}
		if ( o->it != NULL ) Kfree(o->it);
		if ( o->sk != NULL ) knl_lx_sock_free(o->sk);	/* nothing told on wq after this */
		if ( o->ino != NULL ) knl_lx_ino_free(o->ino);
		Kfree(o);			/* a waiter holds it: none is on its queue */
	}
}

LOCAL void obj_rel( void *arg )
{
	knl_lx_obj_drop((LXOBJ *)arg);
}

/* w put on o's queue, o held until the wait ends */
EXPORT void knl_lx_obj_wait( LXOBJ *o, T_FSWAITER *w )
{
	if ( knl_fs_wait_hold(w, obj_rel, o) < E_OK ) return;
	knl_lx_obj_hold(o);
	(void)knl_fs_wait_add(w, &o->wq);
}

/* O_NONBLOCK of the open file: set to on when on >= 0; what it is (after) */
EXPORT BOOL knl_lx_obj_nonblock( LXOBJ *o, INT on )
{
	if ( on >= 0 ) o->nonblock = on ? 1 : 0;
	return (BOOL)o->nonblock;
}

/* A new descriptor holding a new object: the number, or -errno (the object freed) */
LOCAL BINT obj_fd( LXOBJ *o, BOOL cloexec )
{
	BINT	r;

	if ( o == NULL ) return -LX_ENOMEM;
	r = knl_lx_fd_obj(knl_lx_me(), o, cloexec);
	if ( r < 0 ) knl_lx_obj_drop(o);
	return r;
}

/*
 * A new descriptor of a socket (lx_sock.c): the object holds sk, and
 * *p_wq is set to the object's queue, which the stack's notices wake.
 * The number, or -errno with sk freed (knl_lx_sock_free).
 */
EXPORT BINT knl_lx_obj_new_sock( struct lxsock *sk, T_FSWQ **p_wq, BOOL nonblock, BOOL cloexec )
{
	LXOBJ	*o = obj_new(LXO_SOCK, nonblock);

	if ( o == NULL ) {
		knl_lx_sock_free(sk);
		return -LX_ENOMEM;
	}
	o->sk = sk;
	*p_wq = &o->wq;
	return obj_fd(o, cloexec);
}

/* A new descriptor of a new inotify (lx_ino.c): the number, or -errno */
EXPORT BINT knl_lx_obj_new_ino( BOOL nonblock, BOOL cloexec )
{
	LXOBJ	*o = obj_new(LXO_INOTIFY, nonblock);

	if ( o == NULL ) return -LX_ENOMEM;
	o->ino = knl_lx_ino_new(&o->wq, &o->seq);
	if ( o->ino == NULL ) {
		knl_lx_obj_drop(o);
		return -LX_ENOMEM;
	}
	return obj_fd(o, cloexec);
}

LOCAL LXOBJ *obj_of( UD fd, UB kind, BINT *p_err );

/* The inotify behind fd, its object held in *p_o; NULL with *p_err -EBADF or -EINVAL */
EXPORT struct lxino *knl_lx_obj_ino( UD fd, LXOBJ **p_o, BINT *p_err )
{
	LXOBJ	*o = obj_of(fd, LXO_INOTIFY, p_err);

	*p_o = o;
	return ( o != NULL ) ? o->ino : NULL;
}

/* The socket an object is, NULL for one that is not */
EXPORT struct lxsock *knl_lx_obj_sock( LXOBJ *o )
{
	return ( o->kind == LXO_SOCK ) ? o->sk : NULL;
}

/* ioctl of an object's descriptor: FIONBIO for each, the socket's own for a socket */
EXPORT BINT knl_lx_obj_ioctl( LXOBJ *o, UD cmd, UD arg )
{
	INT	on;

	if ( cmd == 0x5421 ) {			/* FIONBIO */
		if ( !knl_lx_cpin(&on, arg, sizeof(on)) ) return -LX_EFAULT;
		(void)knl_lx_obj_nonblock(o, on ? 1 : 0);
		return 0;
	}
	if ( o->kind == LXO_SOCK ) return knl_lx_sock_ioctl(o->sk, cmd, arg);
	if ( o->kind == LXO_INOTIFY ) return knl_lx_ino_ioctl(o->ino, cmd, arg);
	return -LX_ENOTTY;
}

/* The mode fstat gives: a socket's S_IFSOCK, the anonymous inode's 0600 for the others */
EXPORT UINT knl_lx_obj_mode( LXOBJ *o )
{
	return ( o->kind == LXO_SOCK ) ? 0140777 : 0600;
}

/* The object of kind behind fd, held; NULL with *p_err -EBADF or -EINVAL */
LOCAL LXOBJ *obj_of( UD fd, UB kind, BINT *p_err )
{
	LXOBJ	*o = NULL;
	INT	k, h;
	UW	gen;

	k = ( fd < LX_FD_MAX ) ? knl_lx_fd_what(knl_lx_me(), (INT)fd, &h, &o, &gen) : LXF_NONE;
	if ( k == LXF_NONE ) {
		*p_err = -LX_EBADF;
		return NULL;
	}
	if ( k != LXF_OBJ || o->kind != kind ) {
		if ( o != NULL ) knl_lx_obj_drop(o);
		*p_err = -LX_EINVAL;
		return NULL;
	}
	return o;
}

/*
 * A wait of w up to end and to wake (monotonic ns, 0 for none): 0 to
 * look again, 1 when end has come, -EINTR for a signal to be handed over.
 */
EXPORT BINT knl_lx_wait( T_FSWAITER *w, UD end, UD wake )
{
	ER	er;

	knl_fs_wait_due(w, wake);
	er = knl_fs_wait(w, end);
	if ( er == EX_INTR ) return -LX_EINTR;
	return ( er == E_TMOUT ) ? 1 : 0;
}

/* A wait on o's queue begun, so that the caller looks again before waiting: 0, or -errno */
LOCAL BINT wait_on( T_FSWAITER *w, LXOBJ *o )
{
	if ( knl_fs_wait_begin(w) < E_OK ) return -LX_ENOMEM;
	(void)knl_fs_wait_add(w, &o->wq);
	return 0;
}

/* ---------------------------------------------------------------- eventfd */

LOCAL BINT ev_new( UD initval, UD flags )
{
	LXOBJ	*o;

	if ( ( flags & ~(UD)( EFD_SEMAPHORE | LO_NONBLOCK | LO_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	o = obj_new(LXO_EVENT, (BOOL)( ( flags & LO_NONBLOCK ) != 0 ));
	if ( o != NULL ) {
		o->count = (UW)initval;
		o->sem = (BOOL)( ( flags & EFD_SEMAPHORE ) != 0 );
	}
	return obj_fd(o, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
}

EXPORT BINT lx_eventfd2( UD initval, UD flags, UD a2, UD a3, UD a4, UD a5 )	{ return ev_new(initval, flags); }
EXPORT BINT lx_eventfd( UD initval, UD a1, UD a2, UD a3, UD a4, UD a5 )		{ return ev_new(initval, 0); }

LOCAL BINT ev_rw( LXOBJ *o, UD ubuf, UD len, BOOL wr )
{
	UD	v = 0;
	BINT	r = 0;
	T_FSWAITER w;
	BOOL	waiting = FALSE;

	if ( len < 8 ) return -LX_EINVAL;
	if ( wr ) {
		if ( !knl_lx_cpin(&v, ubuf, 8) ) return -LX_EFAULT;
		if ( v == ~0ULL ) return -LX_EINVAL;
	}
	for ( ;; ) {
		BOOL	done = FALSE;

		if ( waiting ) knl_fs_wait_arm(&w);
		ev_lk();
		if ( wr ) {
			if ( v <= EV_MAX - o->count ) {
				o->count += v;
				done = TRUE;
			}
		} else if ( o->count > 0 ) {
			v = o->sem ? 1 : o->count;
			o->count -= v;
			done = TRUE;
		}
		if ( done ) o->seq++;
		ev_ulk();
		if ( done ) break;
		if ( o->nonblock ) {
			r = -LX_EAGAIN;
			break;
		}
		if ( !waiting ) {
			r = wait_on(&w, o);
			if ( r < 0 ) break;
			waiting = TRUE;
			continue;
		}
		r = knl_lx_wait(&w, 0, 0);
		if ( r < 0 ) break;
	}
	if ( waiting ) knl_fs_wait_end(&w);
	if ( r < 0 ) return r;
	knl_fs_wake_q(&o->wq);
	if ( !wr && !knl_lx_cpout(ubuf, &v, 8) ) return -LX_EFAULT;
	return 8;
}

/* ---------------------------------------------------------------- timerfd */

/* The clock of a timer (the alarm clocks as theirs), or -EINVAL */
LOCAL BINT tm_clock( UD clk )
{
	switch ( clk ) {
	  case 0: case 1: case 7:	return (BINT)clk;	/* REALTIME, MONOTONIC, BOOTTIME */
	  case 8:			return 0;		/* REALTIME_ALARM */
	  case 9:			return 7;		/* BOOTTIME_ALARM */
	  default:			return -LX_EINVAL;
	}
}

LOCAL D tm_now( LXOBJ *o )
{
	D	ns = 0;

	(void)knl_lx_clock_ns(o->clk, &ns);
	return ns;
}

/* The expiries up to now counted into ticks; under the lock */
LOCAL void tm_advance( LXOBJ *o, D now )
{
	D	k;

	if ( o->next == 0 || now < o->next ) return;
	if ( o->intv > 0 ) {
		k = ( now - o->next ) / o->intv + 1;
		o->ticks += (UD)k;
		o->next += k * o->intv;
	} else {
		o->ticks++;
		o->next = 0;
	}
	o->seq++;
}

/* When the next expiry comes on the monotonic clock, 0 none; under the lock */
LOCAL UD tm_wake( LXOBJ *o, D now )
{
	UD	mono = 0;

	if ( o->next == 0 ) return 0;
	(void)ts_get_mono(&mono);
	return mono + (UD)( ( o->next > now ) ? o->next - now : 0 );
}

EXPORT BINT lx_timerfd_create( UD clk, UD flags, UD a2, UD a3, UD a4, UD a5 )
{
	LXOBJ	*o;
	BINT	c = tm_clock(clk);

	if ( c < 0 ) return c;
	if ( ( flags & ~(UD)( LO_NONBLOCK | LO_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	o = obj_new(LXO_TIMER, (BOOL)( ( flags & LO_NONBLOCK ) != 0 ));
	if ( o != NULL ) o->clk = (UD)c;
	return obj_fd(o, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
}

/* struct itimerspec: { it_interval, it_value }, each { tv_sec, tv_nsec } */
LOCAL void tm_get( LXOBJ *o, D now, D v[4] )
{
	D	left = ( o->next == 0 ) ? 0 : ( o->next > now ) ? o->next - now : 1;

	v[0] = o->intv / 1000000000LL;
	v[1] = o->intv % 1000000000LL;
	v[2] = left / 1000000000LL;
	v[3] = left % 1000000000LL;
}

EXPORT BINT lx_timerfd_settime( UD fd, UD flags, UD unew, UD uold, UD a4, UD a5 )
{
	LXOBJ	*o;
	D	nv[4], ov[4], now, val, intv;
	BINT	r = 0;

	if ( ( flags & ~(UD)( TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET ) ) != 0 ) return -LX_EINVAL;
	if ( !knl_lx_cpin(nv, unew, sizeof(nv)) ) return -LX_EFAULT;
	if ( nv[0] < 0 || nv[1] < 0 || nv[1] >= 1000000000LL
	  || nv[2] < 0 || nv[3] < 0 || nv[3] >= 1000000000LL ) return -LX_EINVAL;
	o = obj_of(fd, LXO_TIMER, &r);
	if ( o == NULL ) return r;
	intv = nv[0] * 1000000000LL + nv[1];
	val = nv[2] * 1000000000LL + nv[3];
	ev_lk();
	now = tm_now(o);
	tm_advance(o, now);
	tm_get(o, now, ov);
	o->ticks = 0;
	o->intv = intv;
	if ( val == 0 ) {
		o->next = 0;
	} else {
		o->next = ( ( flags & TFD_TIMER_ABSTIME ) != 0 ) ? val : now + val;
		if ( o->next <= 0 ) o->next = 1;
	}
	o->seq++;
	ev_ulk();
	knl_fs_wake_q(&o->wq);			/* a waiter's expiry changed */
	knl_lx_obj_drop(o);
	if ( uold != 0 && !knl_lx_cpout(uold, ov, sizeof(ov)) ) return -LX_EFAULT;
	return 0;
}

EXPORT BINT lx_timerfd_gettime( UD fd, UD ucur, UD a2, UD a3, UD a4, UD a5 )
{
	LXOBJ	*o;
	D	v[4], now;
	BINT	r = 0;

	o = obj_of(fd, LXO_TIMER, &r);
	if ( o == NULL ) return r;
	ev_lk();
	now = tm_now(o);
	tm_advance(o, now);
	tm_get(o, now, v);
	ev_ulk();
	knl_lx_obj_drop(o);
	return knl_lx_cpout(ucur, v, sizeof(v)) ? 0 : -LX_EFAULT;
}

LOCAL BINT tm_read( LXOBJ *o, UD ubuf, UD len )
{
	UD	v, wake;
	BINT	r = 0;
	T_FSWAITER w;
	BOOL	waiting = FALSE;

	if ( len < 8 ) return -LX_EINVAL;
	for ( ;; ) {
		D	now;

		if ( waiting ) knl_fs_wait_arm(&w);
		ev_lk();
		now = tm_now(o);
		tm_advance(o, now);
		v = o->ticks;
		o->ticks = 0;
		wake = tm_wake(o, now);
		ev_ulk();
		if ( v > 0 ) break;
		if ( o->nonblock ) {
			r = -LX_EAGAIN;
			break;
		}
		if ( !waiting ) {
			r = wait_on(&w, o);
			if ( r < 0 ) break;
			waiting = TRUE;
			continue;
		}
		r = knl_lx_wait(&w, 0, wake);
		if ( r < 0 ) break;
	}
	if ( waiting ) knl_fs_wait_end(&w);
	if ( r < 0 ) return r;
	return knl_lx_cpout(ubuf, &v, 8) ? 8 : -LX_EFAULT;
}

/* ---------------------------------------------------------------- signalfd */

/*
 * A signalfd reads the signals of its set pending for the reading
 * thread -- sent to it, to its process, or Linux's own -- as struct
 * signalfd_siginfo, taking them from those pending. A signal comes with
 * a wake of every waiter of the file layer (knl_fs_wake), so a wait on
 * one looks again then; a caught one let through stops the wait as any
 * other call's (EINTR).
 */
#define SIG_UNCATCH	( ( 1ULL << ( 9 - 1 ) ) | ( 1ULL << ( 19 - 1 ) ) )	/* SIGKILL, SIGSTOP */

EXPORT BINT lx_signalfd4( UD fd, UD umask, UD sz, UD flags, UD a4, UD a5 )
{
	LXOBJ	*o;
	UD	m;
	BINT	r = 0;

	if ( sz != 8 || ( flags & ~(UD)( LO_NONBLOCK | LO_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	if ( !knl_lx_cpin(&m, umask, sizeof(m)) ) return -LX_EFAULT;
	m &= ~SIG_UNCATCH;
	if ( (INT)fd == -1 ) {
		o = obj_new(LXO_SIGNAL, (BOOL)( ( flags & LO_NONBLOCK ) != 0 ));
		if ( o != NULL ) o->smask = m;
		return obj_fd(o, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
	}
	o = obj_of(fd, LXO_SIGNAL, &r);
	if ( o == NULL ) return r;
	ev_lk();
	o->smask = m;
	o->seq++;
	ev_ulk();
	knl_fs_wake_q(&o->wq);
	knl_lx_obj_drop(o);
	return (BINT)fd;
}

EXPORT BINT lx_signalfd( UD fd, UD umask, UD sz, UD a3, UD a4, UD a5 )
{
	return lx_signalfd4(fd, umask, sz, 0, 0, 0);
}

LOCAL BINT sg_read( LXOBJ *o, UD ubuf, UD len )
{
	UB	info[SFD_INFO];
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	UD	n = 0;
	BINT	r = 0;
	INT	sig, code;
	ID	from;

	if ( len < SFD_INFO ) return -LX_EINVAL;
	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		while ( n + SFD_INFO <= len ) {
			sig = knl_lx_sig_take(o->smask, &code, &from);
			if ( sig == 0 ) break;
			knl_memset(info, 0, sizeof(info));
			*(UW *)( info + 0 ) = (UW)sig;		/* ssi_signo */
			*(INT *)( info + 8 ) = code;		/* ssi_code */
			*(UW *)( info + 12 ) = (UW)from;	/* ssi_pid */
			if ( !knl_lx_cpout(ubuf + n, info, SFD_INFO) ) {
				r = -LX_EFAULT;
				break;
			}
			n += SFD_INFO;
		}
		if ( r < 0 || n > 0 ) break;
		if ( o->nonblock ) {
			r = -LX_EAGAIN;
			break;
		}
		if ( !waiting ) {
			r = wait_on(&w, o);
			if ( r < 0 ) break;
			waiting = TRUE;
			continue;
		}
		r = knl_lx_wait(&w, 0, 0);
		if ( r < 0 ) break;
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return ( n > 0 ) ? (BINT)n : r;
}

/* An inotify's events read, waited for unless O_NONBLOCK */
LOCAL BINT in_read( LXOBJ *o, UD ubuf, UD len )
{
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	BINT	r;

	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		r = knl_lx_ino_read(o->ino, ubuf, len);
		if ( r != 0 ) break;
		if ( o->nonblock ) {
			r = -LX_EAGAIN;
			break;
		}
		if ( !waiting ) {
			r = wait_on(&w, o);
			if ( r < 0 ) break;
			waiting = TRUE;
			continue;
		}
		r = knl_lx_wait(&w, 0, 0);
		if ( r < 0 ) break;
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return r;
}

/* ---------------------------------------------------------------- pidfd */

/*
 * pidfd_open: a descriptor of process pid, readable (POLLIN) once its end
 * is told -- the child its parent may collect with wait4 -- or once it
 * is gone, as Linux's. The end of every process is told here
 * (knl_lx_pid_told, from proc.c), a Linux program's or not; a pidfd is
 * close-on-exec, as Linux makes it. PIDFD_NONBLOCK is O_NONBLOCK.
 */
#define PIDFD_NONBLOCK	LO_NONBLOCK

LOCAL BOOL pid_done( ID pid )
{
	T_PRCINFO pi;

	return ( knl_prc_info(pid, &pi) < E_OK || pi.done ) ? TRUE : FALSE;
}

EXPORT BINT lx_pidfd_open( UD upid, UD flags, UD a2, UD a3, UD a4, UD a5 )
{
	T_PRCINFO pi;
	LXOBJ	*o;

	if ( (INT)upid <= 0 || ( flags & ~(UD)PIDFD_NONBLOCK ) != 0 ) return -LX_EINVAL;
	/* another user's process is not there for the caller, as in proc (knl_obprc_sees) */
	if ( !knl_obprc_sees((ID)upid) || knl_prc_info((ID)upid, &pi) < E_OK ) return -LX_ESRCH;
	o = obj_new(LXO_PIDFD, (BOOL)( ( flags & PIDFD_NONBLOCK ) != 0 ));
	if ( o == NULL ) return -LX_ENOMEM;
	o->pid = (ID)upid;
	pid_lk();
	o->pnext = pidfds;
	pidfds = o;
	pid_ulk();
	return obj_fd(o, TRUE);
}

/* pidfd_send_signal: kill of the pidfd's process (info NULL and flags 0 only) */
EXPORT BINT lx_pidfd_send_signal( UD fd, UD sig, UD uinfo, UD flags, UD a4, UD a5 )
{
	LXOBJ	*o;
	BINT	r;
	ID	pid;

	if ( uinfo != 0 || flags != 0 ) return -LX_EINVAL;
	o = obj_of(fd, LXO_PIDFD, &r);
	if ( o == NULL ) return r;
	pid = o->pid;
	knl_lx_obj_drop(o);
	if ( pid_done(pid) ) return -LX_ESRCH;
	return lx_kill((UD)pid, sig, 0, 0, 0, 0);
}

/* The end of process pid told: its pidfds' waiters look again */
EXPORT void knl_lx_pid_told( ID pid )
{
	LXOBJ	*o;

	if ( __atomic_load_n(&pidfds, __ATOMIC_ACQUIRE) == NULL ) return;
	pid_lk();
	for ( o = pidfds; o != NULL; o = o->pnext ) {
		if ( o->pid != pid ) continue;
		__atomic_add_fetch(&o->seq, 1, __ATOMIC_ACQ_REL);
		knl_fs_wake_q(&o->wq);
	}
	pid_ulk();
}

/* ---------------------------------------------------------------- reading, writing, polling */

/* read and write of an object's descriptor */
EXPORT BINT knl_lx_obj_rw( LXOBJ *o, UD ubuf, UD len, BOOL wr )
{
	switch ( o->kind ) {
	  case LXO_EVENT:
		return ev_rw(o, ubuf, len, wr);
	  case LXO_TIMER:
		return wr ? -LX_EINVAL : tm_read(o, ubuf, len);
	  case LXO_SIGNAL:
		return wr ? -LX_EINVAL : sg_read(o, ubuf, len);
	  case LXO_INOTIFY:
		return wr ? -LX_EINVAL : in_read(o, ubuf, len);
	  case LXO_SOCK:
		return knl_lx_sock_rw(o, o->sk, ubuf, len, wr);
	  default:
		return -LX_EINVAL;
	}
}

/*
 * What of POLLIN and POLLOUT an object is ready for, its changes in
 * *p_seq and when a timer's next expiry comes (monotonic ns, 0 none)
 * in *p_wake. An epoll's descriptor is not ready for anything here.
 */
EXPORT UINT knl_lx_obj_poll( LXOBJ *o, UD *p_wake, UW *p_seq )
{
	UINT	r = 0;
	D	now;

	*p_wake = 0;
	if ( o->kind == LXO_SOCK ) {
		return knl_lx_sock_poll(o->sk, p_seq);	/* asks the stack: not under ev_lk */
	}
	if ( o->kind == LXO_PIDFD ) {
		*p_seq = __atomic_load_n(&o->seq, __ATOMIC_ACQUIRE);
		return pid_done(o->pid) ? ( EP_IN | EP_RDNORM ) : 0;	/* asks the processes: not under ev_lk */
	}
	ev_lk();
	switch ( o->kind ) {
	  case LXO_EVENT:
		if ( o->count > 0 ) r |= EP_IN | EP_RDNORM;
		if ( o->count < EV_MAX ) r |= EP_OUT | EP_WRNORM;
		break;
	  case LXO_TIMER:
		now = tm_now(o);
		tm_advance(o, now);
		if ( o->ticks > 0 ) r |= EP_IN | EP_RDNORM;
		*p_wake = tm_wake(o, now);
		break;
	  case LXO_SIGNAL:
		if ( knl_lx_sig_pend_of(o->smask) != 0 ) r |= EP_IN | EP_RDNORM;
		break;
	  case LXO_INOTIFY:
		if ( knl_lx_ino_ready(o->ino) ) r |= EP_IN | EP_RDNORM;
		break;
	  default:
		break;
	}
	*p_seq = o->seq;
	ev_ulk();
	return r;
}

/* ---------------------------------------------------------------- epoll */

LOCAL BINT ep_new( UD flags )
{
	if ( ( flags & ~(UD)LO_CLOEXEC ) != 0 ) return -LX_EINVAL;
	return obj_fd(obj_new(LXO_EPOLL, FALSE), (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
}

EXPORT BINT lx_epoll_create1( UD flags, UD a1, UD a2, UD a3, UD a4, UD a5 )	{ return ep_new(flags); }

EXPORT BINT lx_epoll_create( UD size, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return ( (INT)size <= 0 ) ? -LX_EINVAL : ep_new(0);
}

/* The item of that open file added by descriptor number fd: its index, -1 none */
LOCAL INT ep_find( LXOBJ *ep, UB kind, UD fid, INT fd )
{
	INT	i;

	for ( i = 0; i < ep->n; i++ ) {
		if ( ep->it[i].fd == fd && ep->it[i].fid == fid && ep->it[i].kind == kind ) return i;
	}
	return -1;
}

LOCAL void ep_del( LXOBJ *ep, INT i )
{
	ep->it[i] = ep->it[--ep->n];
}

EXPORT BINT lx_epoll_ctl( UD epfd, UD op, UD fd, UD uev, UD a4, UD a5 )
{
	LXOBJ	*ep, *t = NULL;
	UB	e[16];
	INT	k, h, i;
	UD	fid = 0;
	UW	gen, events = 0;
	UD	data = 0;
	BINT	r = 0;

	ep = obj_of(epfd, LXO_EPOLL, &r);
	if ( ep == NULL ) return r;
	k = ( fd < LX_FD_MAX ) ? knl_lx_fd_what(knl_lx_me(), (INT)fd, &h, &t, &gen) : LXF_NONE;
	if ( t != NULL ) {
		if ( t == ep ) r = -LX_EINVAL;		/* itself */
		fid = t->serial;
		knl_lx_obj_drop(t);
	} else if ( k == LXF_FS ) {
		fid = knl_fs_file_id(h);		/* the open file the descriptor names now */
	}
	if ( k == LXF_NONE ) r = -LX_EBADF;
	if ( r == 0 && op != EPOLL_CTL_DEL ) {
		if ( !knl_lx_cpin(e, uev, EP_EVSZ) ) {
			r = -LX_EFAULT;
		} else {
			events = *(UW *)( e + 0 );
			knl_memcpy(&data, e + EP_DATA, sizeof(data));
		}
	}
	if ( r < 0 ) {
		knl_lx_obj_drop(ep);
		return r;
	}
	ev_lk();
	i = ep_find(ep, (UB)k, fid, (INT)fd);
	switch ( op ) {
	  case EPOLL_CTL_ADD:
		if ( i >= 0 ) {
			r = -LX_EEXIST;
			break;
		}
		if ( ep->n == ep->max ) {
			INT	nmax = ( ep->max == 0 ) ? 16 : ep->max * 2;
			EPI	*nit;

			if ( nmax > EP_ITEMS_MAX ) {
				r = -LX_ENOSPC;
				break;
			}
			nit = (EPI *)Kmalloc((SZ)nmax * sizeof(EPI));
			if ( nit == NULL ) {
				r = -LX_ENOMEM;
				break;
			}
			if ( ep->n > 0 ) knl_memcpy(nit, ep->it, (SZ)ep->n * sizeof(EPI));
			if ( ep->it != NULL ) Kfree(ep->it);
			ep->it = nit;
			ep->max = nmax;
		}
		i = ep->n++;
		knl_memset(&ep->it[i], 0, sizeof(EPI));
		ep->it[i].kind = (UB)k;
		ep->it[i].fid = fid;
		ep->it[i].fd = (INT)fd;
		/* fall through */
	  case EPOLL_CTL_MOD:
		if ( i < 0 ) {
			r = -LX_ENOENT;
			break;
		}
		ep->it[i].events = events;
		ep->it[i].data = data;
		ep->it[i].last = 0;
		ep->it[i].off = FALSE;
		break;
	  case EPOLL_CTL_DEL:
		if ( i < 0 ) {
			r = -LX_ENOENT;
		} else {
			ep_del(ep, i);
		}
		break;
	  default:
		r = -LX_EINVAL;
		break;
	}
	if ( r == 0 ) ep->seq++;		/* its waiters on what it watches anew */
	ev_ulk();
	if ( r == 0 ) knl_fs_wake_q(&ep->wq);
	knl_lx_obj_drop(ep);
	return r;
}

/*
 * What the open file of item it is ready for (Linux's POLL* bits), its changes
 * and its timer's wake; -1 when no descriptor names the file any more.
 * The changes of the descriptor it was added by are counted as well
 * while that number of lp still names the same file (EPOLLET).
 */
LOCAL INT ep_look( LXPRC *lp, CONST EPI *it, UW *p_gen, UD *p_wake, T_FSWAITER *w )
{
	LXOBJ	*o = NULL, *d = NULL;
	UINT	ev = 0, got;
	INT	k, h = -1;
	UW	gen = 0, seq = 0;
	UINT	r = 0;

	*p_wake = 0;
	k = knl_lx_fd_what(lp, it->fd, &h, &d, &gen);
	if ( d != NULL ) {
		if ( k != it->kind || d->serial != it->fid ) gen = 0;
		knl_lx_obj_drop(d);
	} else if ( k != it->kind || ( k == LXF_FS && knl_fs_file_id(h) != it->fid ) ) {
		gen = 0;
	}
	if ( it->kind == LXF_OBJ ) {
		o = obj_find(it->fid);
		if ( o == NULL ) return -1;
		if ( w != NULL ) knl_lx_obj_wait(o, w);
		r = knl_lx_obj_poll(o, p_wake, &seq);
		knl_lx_obj_drop(o);
	} else {
		if ( it->events & ( EP_IN | EP_RDNORM | EP_RDHUP ) )	ev |= FS_POLL_IN;
		if ( it->events & ( EP_PRI | EP_RDBAND ) )		ev |= FS_POLL_PRI;
		if ( it->events & ( EP_OUT | EP_WRNORM | EP_WRBAND ) )	ev |= FS_POLL_OUT;
		got = knl_fs_poll_id(it->fid, ev, w);
		if ( got & FS_POLL_NVAL ) return -1;
		if ( got & FS_POLL_IN )		r |= EP_IN | EP_RDNORM;
		if ( got & FS_POLL_PRI )	r |= EP_PRI;
		if ( got & FS_POLL_OUT )	r |= EP_OUT | EP_WRNORM;
		if ( got & FS_POLL_ERR )	r |= EP_ERR;
		if ( got & FS_POLL_HUP )	r |= EP_HUP | EP_RDHUP;
	}
	*p_gen = gen + seq;
	return (INT)( r & ( it->events | EP_ERR | EP_HUP ) & ~EP_KINDS );
}

/*
 * One look at every descriptor of ep, as many as max of those ready
 * written to uev. How many, -errno; the earliest timer's expiry in
 * *p_wake. w, unless NULL, put on each one's queues before it is looked at.
 */
LOCAL BINT ep_scan( LXPRC *lp, LXOBJ *ep, UD uev, INT max, UD *p_wake, T_FSWAITER *w )
{
	EPI	*snap;
	UB	e[16];
	INT	i, j, n, got = 0;

	*p_wake = 0;
	ev_lk();
	n = ep->n;
	snap = ( n > 0 ) ? (EPI *)Kmalloc((SZ)n * sizeof(EPI)) : NULL;
	if ( n > 0 && snap == NULL ) {
		ev_ulk();
		return -LX_ENOMEM;
	}
	if ( n > 0 ) knl_memcpy(snap, ep->it, (SZ)n * sizeof(EPI));
	ev_ulk();

	for ( i = 0; i < n; i++ ) {
		EPI	*s = &snap[i];
		UW	gen = 0, give;
		UD	wake;
		INT	rv;

		s->act = EPA_NONE;
		if ( s->off ) continue;
		rv = ep_look(lp, s, &gen, &wake, w);
		if ( rv < 0 ) {
			s->act = EPA_GONE;
			continue;
		}
		if ( wake != 0 && ( *p_wake == 0 || wake < *p_wake ) ) *p_wake = wake;
		give = (UW)rv;
		if ( ( s->events & EP_ET ) != 0 && gen == s->gen ) {
			give &= ~s->last;		/* edge: only what came since the last look */
		}
		if ( give != 0 && got >= max ) {
			continue;			/* no room: left as it was, given by a later wait */
		}
		s->act = EPA_KEEP;
		s->last = (UW)rv;
		if ( give != 0 && got < max ) {
			knl_memset(e, 0, sizeof(e));
			*(UW *)( e + 0 ) = give;
			knl_memcpy(e + EP_DATA, &s->data, sizeof(s->data));
			if ( !knl_lx_cpout(uev + (UD)got * EP_EVSZ, e, EP_EVSZ) ) {
				Kfree(snap);
				return -LX_EFAULT;
			}
			got++;
			s->gen = gen;
			if ( ( s->events & EP_ONESHOT ) != 0 ) s->off = TRUE;
		}
	}

	/* what was learned put back, where the item is still the same */
	ev_lk();
	for ( i = 0; i < n; i++ ) {
		EPI	*s = &snap[i];

		if ( s->act == EPA_NONE ) continue;
		j = ep_find(ep, s->kind, s->fid, s->fd);
		if ( j < 0 || ep->it[j].events != s->events || ep->it[j].data != s->data ) {
			continue;			/* changed meanwhile (EPOLL_CTL_MOD, DEL) */
		}
		if ( s->act == EPA_GONE ) {
			ep_del(ep, j);
		} else {
			ep->it[j].last = s->last;
			ep->it[j].gen = s->gen;
			ep->it[j].off = s->off;
		}
	}
	ev_ulk();
	if ( snap != NULL ) Kfree(snap);
	return got;
}

/* epoll_wait up to end (monotonic ns; 0 none, 1 no wait at all) */
LOCAL BINT ep_wait( UD epfd, UD uev, UD maxevents, UD end )
{
	LXPRC	*lp = knl_lx_me();
	LXOBJ	*ep;
	UD	wake;
	BINT	r = 0;
	T_FSWAITER w;
	BOOL	waiting = FALSE, on = FALSE;
	UW	seq = 0;

	if ( (INT)maxevents <= 0 || maxevents > 0x7FFFFFFF / EP_EVSZ ) return -LX_EINVAL;
	if ( !knl_lx_uok(uev, (SZ)maxevents * EP_EVSZ, TRUE) ) return -LX_EFAULT;
	ep = obj_of(epfd, LXO_EPOLL, &r);
	if ( ep == NULL ) return r;
	for ( ;; ) {
		T_FSWAITER *reg = NULL;

		if ( waiting ) {
			UW	now_seq;

			knl_fs_wait_arm(&w);
			ev_lk();
			now_seq = ep->seq;
			ev_ulk();
			if ( !on || now_seq != seq ) {
				/* on the epoll's queue, then on those of all it watches as it is now */
				knl_fs_wait_clear(&w);
				(void)knl_fs_wait_add(&w, &ep->wq);
				seq = now_seq;
				on = TRUE;
				reg = &w;
			}
		}
		r = ep_scan(lp, ep, uev, (INT)maxevents, &wake, reg);
		if ( r != 0 || end == 1 ) break;
		if ( !waiting ) {
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = -LX_ENOMEM;
				break;
			}
			waiting = TRUE;
			continue;
		}
		r = knl_lx_wait(&w, end, wake);
		if ( r != 0 ) {
			if ( r > 0 ) r = 0;		/* the time is up */
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	knl_lx_obj_drop(ep);
	return r;
}

/* The end of a wait of ms (-1 none, 0 none at all) */
LOCAL UD end_ms( INT ms )
{
	UD	now = 0;

	if ( ms < 0 ) return 0;
	if ( ms == 0 ) return 1;
	(void)ts_get_mono(&now);
	return now + (UD)ms * 1000000ULL;
}

EXPORT BINT lx_epoll_wait( UD epfd, UD uev, UD maxevents, UD timeout, UD a4, UD a5 )
{
	return ep_wait(epfd, uev, maxevents, end_ms((INT)timeout));
}

/* epoll_pwait and epoll_pwait2: the signal mask while it waits, as ppoll */
LOCAL BINT ep_pwait( UD epfd, UD uev, UD maxevents, UD end, UD usig, UD sigsz )
{
	UD	m = 0;
	BINT	r;

	if ( usig != 0 ) {
		if ( sigsz != 8 ) return -LX_EINVAL;
		if ( !knl_lx_cpin(&m, usig, sizeof(m)) ) return -LX_EFAULT;
		knl_lx_sig_temp(m);
	}
	r = ep_wait(epfd, uev, maxevents, end);
	if ( usig != 0 ) knl_lx_sig_untemp(r);
	return r;
}

EXPORT BINT lx_epoll_pwait( UD epfd, UD uev, UD maxevents, UD timeout, UD usig, UD sigsz )
{
	return ep_pwait(epfd, uev, maxevents, end_ms((INT)timeout), usig, sigsz);
}

EXPORT BINT lx_epoll_pwait2( UD epfd, UD uev, UD maxevents, UD uts, UD usig, UD sigsz )
{
	D	t[2];
	UD	end = 0, now = 0;

	if ( uts != 0 ) {
		if ( !knl_lx_cpin(t, uts, sizeof(t)) ) return -LX_EFAULT;
		if ( t[0] < 0 || t[1] < 0 || t[1] >= 1000000000LL ) return -LX_EINVAL;
		if ( t[0] == 0 && t[1] == 0 ) {
			end = 1;
		} else {
			(void)ts_get_mono(&now);
			end = now + (UD)t[0] * 1000000000ULL + (UD)t[1];
		}
	}
	return ep_pwait(epfd, uev, maxevents, end, usig, sigsz);
}

/* The open file descriptor fd of lp names, as an epoll's item keeps it: its kind (LXF_*) in *p_kind. Under lp's lock. */
EXPORT UD knl_lx_ep_fid( LXPRC *lp, INT fd, UB *p_kind )
{
	*p_kind = lp->fd[fd].kind;
	if ( *p_kind == LXF_OBJ ) return lp->fd[fd].obj->serial;
	if ( *p_kind == LXF_FS ) return knl_fs_file_id(lp->fd[fd].h);
	return 0;
}

/*
 * A descriptor of lp naming that open file closed: the waits on lp's
 * epolls that watch the file woken, so that each lets go of the file it
 * held while it waited (knl_fs_poll_id, knl_lx_obj_wait) and looks
 * again; an item whose file no descriptor names any more then goes.
 * Nothing is taken out here: another descriptor, of this process or of
 * another, may still name it. Under lp's lock, which keeps each
 * descriptor's object held while it is looked at.
 */
EXPORT void knl_lx_ep_closed( LXPRC *lp, UB kind, UD fid )
{
	INT	i, j;
	BOOL	hit;

	if ( kind != LXF_OBJ && kind != LXF_FS ) return;
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		LXOBJ	*o = lp->fd[i].obj;

		if ( lp->fd[i].kind != LXF_OBJ || o->kind != LXO_EPOLL ) continue;
		hit = FALSE;
		ev_lk();
		for ( j = 0; j < o->n && !hit; j++ ) {
			hit = (BOOL)( o->it[j].kind == kind && o->it[j].fid == fid );
		}
		if ( hit ) o->seq++;
		ev_ulk();
		if ( hit ) knl_fs_wake_q(&o->wq);
	}
}
