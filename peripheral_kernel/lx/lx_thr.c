/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_thr.c
 *	Threads and futexes of a Linux process (design 5.10.8, 5.10.9).
 *
 *	A thread is a task of the process (knl_prc_cre_tsk) that starts as
 *	a copy of the frame of the clone that made it; what Linux keeps of
 *	each thread is its LXTHR, by its task (knl_lx_thr). The first
 *	thread's is made with the process, and taken by its task as that
 *	first calls.
 *
 *	A futex is a word of the process's memory, named by the process and
 *	its address; a word of the shared window, by its address alone
 *	(fx_key), as it is at that address in every process. The tasks waiting on one hang in a list of a table
 *	hashed by the name, each list kept by a mutex of the kernel (the
 *	word is read with the list held, and reading it may take a fault of
 *	the process's memory). A waiter sleeps in knl_lx_nap, which a wake,
 *	a signal (knl_lx_sig_kick) or the time running out ends.
 */

#include "lx/lx.h"
#include "cpu_task.h"
#include <ts/proc.h>
#include <ts/psx.h>
#include <ts/time.h>

EXPORT LXTHR	*knl_lx_thr[NUM_TSKID];

/* clone's flags of a thread */
#define LX_CLONE_VM		0x00000100UL
#define LX_CLONE_FS		0x00000200UL
#define LX_CLONE_FILES		0x00000400UL
#define LX_CLONE_SIGHAND	0x00000800UL
#define LX_CLONE_THREAD		0x00010000UL
#define LX_CLONE_SYSVSEM	0x00040000UL
#define LX_CLONE_SETTLS		0x00080000UL
#define LX_CLONE_PARENT_SETTID	0x00100000UL
#define LX_CLONE_CHILD_CLEARTID	0x00200000UL
#define LX_CLONE_DETACHED	0x00400000UL
#define LX_CLONE_CHILD_SETTID	0x01000000UL

#define LX_THREAD_NEED	( LX_CLONE_VM | LX_CLONE_SIGHAND | LX_CLONE_THREAD )
#define LX_THREAD_OK	( LX_THREAD_NEED | LX_CLONE_FS | LX_CLONE_FILES | LX_CLONE_SYSVSEM \
			| LX_CLONE_SETTLS | LX_CLONE_PARENT_SETTID | LX_CLONE_CHILD_CLEARTID \
			| LX_CLONE_DETACHED | LX_CLONE_CHILD_SETTID )

LOCAL void lk( LXPRC *lp )	{ tk_loc_mtx(lp->mtx, TMO_FEVR); }
LOCAL void ulk( LXPRC *lp )	{ tk_unl_mtx(lp->mtx); }

/* ---------------------------------------------------------------- the threads */

/* A thread of lp numbered tid, its mask from's (none: nothing held back), in lp's list */
EXPORT LXTHR *knl_lx_thr_new( LXPRC *lp, ID tid, CONST LXTHR *from )
{
	LXTHR	*t = (LXTHR *)Kmalloc(sizeof(LXTHR));

	if ( t == NULL ) {
		return NULL;
	}
	knl_memset(t, 0, sizeof(*t));
	t->lp = lp;
	t->tid = tid;
	t->mask = ( from != NULL ) ? from->mask : 0;
	t->ss_flags = LX_SS_DISABLE;
	lk(lp);
	t->next = lp->thr;
	lp->thr = t;
	lp->nthr++;
	ulk(lp);
	return t;
}

/* t out of its process's list (its task's entry cleared), and freed. Under lp->mtx */
LOCAL void thr_drop( LXPRC *lp, LXTHR *t )
{
	LXTHR	**pp;

	for ( pp = &lp->thr; *pp != NULL; pp = &(*pp)->next ) {
		if ( *pp == t ) {
			*pp = t->next;
			break;
		}
	}
	if ( t->tskid > 0 && knl_lx_thr[t->tskid - 1] == t ) {
		knl_lx_thr[t->tskid - 1] = NULL;
	}
	Kfree(t);
}

/* The process (or vfork child) ends: its threads' tasks are gone or going, their LXTHRs go */
EXPORT void knl_lx_thr_free_all( LXPRC *lp )
{
	lk(lp);
	while ( lp->thr != NULL ) {
		thr_drop(lp, lp->thr);
	}
	lp->nthr = 0;
	ulk(lp);
}

/*
 * execve in the same number by thread keep: the process's other tasks
 * are gone, their LXTHRs go, and keep is its first thread, numbered as
 * the process
 */
EXPORT void knl_lx_futex_end( ID pid );

EXPORT void knl_lx_thr_only( LXPRC *lp, LXTHR *keep )
{
	LXTHR	*t, *nx;

	knl_lx_futex_end(lp->pid);	/* the others' tasks were made dormant, some in a futex's wait */
	lk(lp);
	for ( t = lp->thr; t != NULL; t = nx ) {
		nx = t->next;
		if ( t != keep ) thr_drop(lp, t);
	}
	lp->nthr = ( keep != NULL ) ? 1 : 0;
	if ( keep != NULL ) {
		keep->tid = lp->pid;
		keep->clear_tid = 0;
		keep->robust = 0;
		keep->tpend = 0;
	}
	ulk(lp);
}

/*
 * The calling task's thread. The first thread of a process takes the
 * LXTHR made with the process (tskid 0) as it first calls; a task of a
 * Linux process that has none (none was made for it) is given one.
 */
EXPORT LXTHR *knl_lx_thr_me( void )
{
	ID	tskid = knl_ctxtsk->tskid;
	LXTHR	*t = knl_lx_thr[tskid - 1];
	LXPRC	*lp;

	if ( t != NULL && t->tskid == tskid ) {
		return t;
	}
	lp = knl_lx_me();
	if ( lp == NULL ) {
		return NULL;
	}
	lk(lp);
	for ( t = lp->thr; t != NULL; t = t->next ) {
		if ( t->tskid == 0 ) {
			t->tskid = tskid;
			knl_lx_thr[tskid - 1] = t;
			break;
		}
	}
	ulk(lp);
	if ( t == NULL ) {
		t = knl_lx_thr_new(lp, LX_TID_BASE + tskid, NULL);
		if ( t != NULL ) {
			t->tskid = tskid;
			knl_lx_thr[tskid - 1] = t;
		}
	}
	return t;
}

/*
 * A sleep of the calling thread up to tmo microseconds (TMO_FEVR: no
 * end), which a futex's wake or a signal for it ends early. E_OK when
 * woken (or for no reason: the caller looks again), E_TMOUT, E_RLWAI
 * when there is a signal to hand over or the process ends.
 */
EXPORT ER knl_lx_nap( LXTHR *t, TMO_U tmo )
{
	ER	er;

	__atomic_store_n(&t->napping, 1, __ATOMIC_SEQ_CST);
	if ( knl_psx_intr() ) {
		__atomic_store_n(&t->napping, 0, __ATOMIC_SEQ_CST);
		return E_RLWAI;
	}
	er = tk_slp_tsk_u(tmo);
	__atomic_store_n(&t->napping, 0, __ATOMIC_SEQ_CST);
	if ( knl_psx_intr() ) {
		return E_RLWAI;
	}
	return ( er == E_TMOUT ) ? E_TMOUT : E_OK;
}

/*
 * clone(CLONE_THREAD): a task of this process that starts where this
 * call returns, with 0 in the register of the value, on the stack it is
 * given, with the thread pointer CLONE_SETTLS gives or the caller's;
 * the caller's priority and mask. Answers the new thread's number.
 */
EXPORT BINT knl_lx_clone_thread( UD flags, UD newsp, UD ptid, UD tls, UD ctid )
{
	LXPRC	*lp = knl_lx_me();
	LXTHR	*me = knl_lx_thr_me(), *t;
	T_EXCFRAME *f = knl_lx_frame();
	T_CTSK	ct;
	T_RTSK	rt;
	ID	tid;
	INT	v;

	if ( ( flags & LX_THREAD_NEED ) != LX_THREAD_NEED || ( flags & ~( LX_THREAD_OK | 0xFFUL ) ) != 0 ) {
		return -LX_EINVAL;
	}
	if ( lp == NULL || me == NULL || f == NULL || lp->vtsk != 0 || newsp == 0 ) {
		return -LX_EINVAL;
	}
	(void)tk_ref_tsk(TSK_SELF, &rt);
	knl_memset(&ct, 0, sizeof(ct));
	ct.exinf = NULL;
	ct.tskatr = TA_HLNG | TA_RNG3;
	ct.task = (FP)(UBINT)knl_lx_frame_sp(f);	/* where it starts is its frame's (knl_tsk_set_uframe) */
	ct.itskpri = rt.tskpri;
	ct.stksz = PAGE_SIZE;			/* the stack it runs on is the one it is given */
	tid = knl_prc_cre_tsk(&ct);
	if ( tid <= 0 ) {
		return ( tid == E_NOMEM ) ? -LX_ENOMEM : -LX_EAGAIN;
	}
	t = knl_lx_thr_new(lp, LX_TID_BASE + tid, me);
	if ( t == NULL ) {
		(void)tk_del_tsk(tid);
		return -LX_ENOMEM;
	}
	t->tskid = tid;
	if ( knl_tsk_set_uframe(tid, f, 0, newsp,
				( ( flags & LX_CLONE_SETTLS ) != 0 ) ? tls : knl_lx_frame_tls(f)) < E_OK ) {
		goto err;
	}
	v = (INT)t->tid;
	if ( ( flags & LX_CLONE_PARENT_SETTID ) != 0 && !knl_lx_cpout(ptid, &v, sizeof(v)) ) {
		goto err;
	}
	if ( ( flags & LX_CLONE_CHILD_SETTID ) != 0 && !knl_lx_cpout(ctid, &v, sizeof(v)) ) {
		goto err;
	}
	if ( ( flags & LX_CLONE_CHILD_CLEARTID ) != 0 ) {
		t->clear_tid = ctid;
	}
	knl_lx_thr[tid - 1] = t;
	if ( tk_sta_tsk(tid, 0) < E_OK ) {
		knl_lx_thr[tid - 1] = NULL;
		goto err;
	}
	/*
	 * Once started, t is the new thread's: it may end and free t before
	 * this call returns, so the number taken before the start is answered
	 */
	return (BINT)v;

    err:
	(void)tk_del_tsk(tid);
	lk(lp);
	thr_drop(lp, t);
	lp->nthr--;
	ulk(lp);
	return -LX_EAGAIN;
}

/* ---------------------------------------------------------------- futexes */

#define FX_NLIST	32

/*
 * A task's wait on a futex. Each task has one, by its number (fx_slot),
 * not on its stack: a process's end makes its tasks dormant wherever
 * they are, one in a wait with them, and the wait stays on its list
 * until the end of the process takes it off (knl_lx_futex_end) or the
 * next task of that number waits.
 */
typedef struct fxwait {
	struct fxwait	*next, *prev;
	struct fxlist	*l;		/* the list it is on, while on */
	ID		pid;		/* the process of the task waiting */
	ID		key;		/* whose memory the word is in: pid, 0 for the shared window (fx_key) */
	UD		addr;
	UW		bits;
	ID		tskid;		/* the task waiting */
	volatile BOOL	on;
	volatile BOOL	woken;
} FXWAIT;

typedef struct fxlist {
	ID	mtx;
	FXWAIT	*head;
} FXLIST;

LOCAL FXLIST	fx_list[FX_NLIST];
LOCAL FXWAIT	fx_slot[NUM_TSKID];
LOCAL volatile INT fx_state = 0;		/* 0 none, 1 being made, 2 ready */

LOCAL BOOL fx_ready( void )
{
	T_CMTX	cm;
	INT	i, z = 0;

	if ( __atomic_load_n(&fx_state, __ATOMIC_ACQUIRE) == 2 ) {
		return TRUE;
	}
	if ( __atomic_compare_exchange_n(&fx_state, &z, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		for ( i = 0; i < FX_NLIST; i++ ) {
			fx_list[i].mtx = tk_cre_mtx(&cm);
			fx_list[i].head = NULL;
			if ( fx_list[i].mtx <= 0 ) {
				__atomic_store_n(&fx_state, 0, __ATOMIC_RELEASE);
				return FALSE;
			}
		}
		__atomic_store_n(&fx_state, 2, __ATOMIC_RELEASE);
		return TRUE;
	}
	while ( __atomic_load_n(&fx_state, __ATOMIC_ACQUIRE) == 1 ) {
		tk_dly_tsk(1);
	}
	return __atomic_load_n(&fx_state, __ATOMIC_ACQUIRE) == 2;
}

/*
 * Whose memory a word is in. A word of the shared window is at the same
 * address in every process that maps it (obj/obmem.c, lx_shm.c), so it
 * is the same futex in all of them, as a futex of MAP_SHARED memory is
 * on Linux; any other word is the process's own.
 */
LOCAL ID fx_key( ID pid, UD addr )
{
	return ( addr >= SHM_WINDOW_BASE && addr < SHM_WINDOW_END ) ? 0 : pid;
}

LOCAL FXLIST *fx_of( ID pid, UD addr )
{
	UD	h = ( addr >> 2 ) ^ ( addr >> 12 ) ^ ( (UD)pid * 0x9E3779B97F4A7C15ULL );

	return &fx_list[( h ^ ( h >> 32 ) ) % FX_NLIST];
}

LOCAL void fx_lock( FXLIST *l )		{ tk_loc_mtx(l->mtx, TMO_FEVR); }
LOCAL void fx_unlock( FXLIST *l )	{ tk_unl_mtx(l->mtx); }

LOCAL void fx_add( FXLIST *l, FXWAIT *w )
{
	w->prev = NULL;
	w->next = l->head;
	if ( l->head != NULL ) l->head->prev = w;
	l->head = w;
	w->l = l;
	__atomic_store_n(&w->on, TRUE, __ATOMIC_RELEASE);
}

LOCAL void fx_del( FXLIST *l, FXWAIT *w )
{
	if ( w->prev != NULL ) w->prev->next = w->next; else l->head = w->next;
	if ( w->next != NULL ) w->next->prev = w->prev;
	w->next = w->prev = NULL;
	__atomic_store_n(&w->on, FALSE, __ATOMIC_RELEASE);
}

/* The list w is on, locked; NULL when it is on none (a requeue may move it meanwhile) */
LOCAL FXLIST *fx_lock_of( FXWAIT *w )
{
	FXLIST	*l;

	for ( ;; ) {
		if ( !__atomic_load_n(&w->on, __ATOMIC_ACQUIRE) ) return NULL;
		l = __atomic_load_n(&w->l, __ATOMIC_ACQUIRE);
		fx_lock(l);
		if ( w->on && w->l == l ) return l;
		fx_unlock(l);
	}
}

/*
 * w out of its list, told it is woken, and woken: its task, while it is
 * still one of w's process (not one of that number made since its end).
 * Under its list.
 */
LOCAL void fx_wake_one( FXLIST *l, FXWAIT *w )
{
	TCB	*tc = knl_tsk_tcb(w->tskid);

	fx_del(l, w);
	__atomic_store_n(&w->woken, TRUE, __ATOMIC_RELEASE);
	if ( tc != NULL && tc->owner == w->pid ) {
		(void)tk_wup_tsk(w->tskid);
	}
}

/* Up to n waiters on (pid, addr) whose bits meet bits woken: how many */
LOCAL INT fx_wake( ID pid, UD addr, INT n, UW bits )
{
	FXLIST	*l;

	pid = fx_key(pid, addr);
	l = fx_of(pid, addr);
	FXWAIT	*w, *nx;
	INT	k = 0;

	fx_lock(l);
	for ( w = l->head; w != NULL && k < n; w = nx ) {
		nx = w->next;
		if ( w->key == pid && w->addr == addr && ( w->bits & bits ) != 0 ) {
			fx_wake_one(l, w);
			k++;
		}
	}
	fx_unlock(l);
	return k;
}

EXPORT BINT knl_lx_futex_wake( UD uaddr, INT n, UW bits )
{
	if ( !fx_ready() ) return -LX_ENOMEM;
	return fx_wake(ts_get_pid(), uaddr, n, bits);
}

/* The waits of process pid's tasks taken off their lists, as it ends (knl_lx_prc_end) */
EXPORT void knl_lx_futex_end( ID pid )
{
	FXWAIT	*w;
	FXLIST	*l;
	INT	i;

	if ( __atomic_load_n(&fx_state, __ATOMIC_ACQUIRE) != 2 ) return;
	for ( i = 0; i < NUM_TSKID; i++ ) {
		w = &fx_slot[i];
		if ( !__atomic_load_n(&w->on, __ATOMIC_ACQUIRE) || w->pid != pid ) continue;
		l = fx_lock_of(w);
		if ( l == NULL ) continue;
		if ( w->pid == pid ) fx_del(l, w);
		fx_unlock(l);
	}
}

/*
 * Wait on uaddr while it holds val, up to end (in ns of the clock clk,
 * 0 none). 0 when woken, -EAGAIN, -ETIMEDOUT, -EINTR.
 */
LOCAL BINT fx_wait( UD uaddr, UW val, UW bits, D end, BOOL realtime )
{
	LXTHR	*t = knl_lx_thr_me();
	FXWAIT	*w;
	FXLIST	*l;
	UW	now_v;
	D	now;
	TMO_U	tmo;
	BINT	r = 0;
	ER	er;

	if ( t == NULL || t->tskid <= 0 || t->tskid > NUM_TSKID ) return -LX_EINVAL;
	if ( ( uaddr & 3 ) != 0 ) return -LX_EINVAL;
	w = &fx_slot[t->tskid - 1];
	l = fx_lock_of(w);			/* left by a task of this number ended in its wait */
	if ( l != NULL ) {
		fx_del(l, w);
		fx_unlock(l);
	}
	w->pid = ts_get_pid();
	w->key = fx_key(w->pid, uaddr);
	w->addr = uaddr;
	w->bits = bits;
	w->tskid = t->tskid;
	__atomic_store_n(&w->woken, FALSE, __ATOMIC_RELEASE);
	l = fx_of(w->key, uaddr);
	fx_lock(l);
	if ( !knl_lx_cpin(&now_v, uaddr, sizeof(now_v)) ) {
		fx_unlock(l);
		return -LX_EFAULT;
	}
	if ( now_v != val ) {
		fx_unlock(l);
		return -LX_EAGAIN;
	}
	fx_add(l, w);
	fx_unlock(l);

	for ( ;; ) {
		if ( __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) ) break;
		tmo = TMO_FEVR;
		if ( end > 0 ) {
			(void)knl_lx_clock_ns(realtime ? 0 : 1, &now);	/* CLOCK_REALTIME, CLOCK_MONOTONIC */
			if ( now >= end ) {
				r = -LX_ETIMEDOUT;
				break;
			}
			tmo = (TMO_U)( ( end - now ) / 1000LL + 1 );
		}
		er = knl_lx_nap(t, tmo);
		if ( __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) ) break;
		if ( er == E_RLWAI ) {
			r = -LX_EINTR;
			break;
		}
	}
	if ( r != 0 ) {
		/* on the list it is on now: a requeue may have moved it to another word's */
		l = fx_lock_of(w);
		if ( l == NULL || __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) ) {
			r = 0;				/* woken as it gave up: taken as woken */
		} else {
			fx_del(l, w);
		}
		if ( l != NULL ) fx_unlock(l);
	}
	return r;
}

/* n waiters on uaddr woken, up to m more moved to uaddr2: how many woken */
LOCAL BINT fx_requeue( UD uaddr, UD uaddr2, INT n, INT m, BOOL cmp, UW val )
{
	ID	pid = fx_key(ts_get_pid(), uaddr), pid2 = fx_key(ts_get_pid(), uaddr2);
	FXLIST	*a = fx_of(pid, uaddr), *b = fx_of(pid2, uaddr2);
	FXWAIT	*w, *nx;
	UW	v;
	INT	k = 0, moved = 0;

	if ( ( uaddr & 3 ) != 0 || ( uaddr2 & 3 ) != 0 ) return -LX_EINVAL;
	if ( a == b ) {
		fx_lock(a);
	} else if ( a < b ) {
		fx_lock(a);
		fx_lock(b);
	} else {
		fx_lock(b);
		fx_lock(a);
	}
	if ( cmp ) {
		if ( !knl_lx_cpin(&v, uaddr, sizeof(v)) ) {
			k = -LX_EFAULT;
			goto out;
		}
		if ( v != val ) {
			k = -LX_EAGAIN;
			goto out;
		}
	}
	for ( w = a->head; w != NULL; w = nx ) {
		nx = w->next;
		if ( w->key != pid || w->addr != uaddr ) continue;
		if ( k < n ) {
			fx_wake_one(a, w);
			k++;
		} else if ( moved < m ) {
			fx_del(a, w);
			w->key = pid2;
			w->addr = uaddr2;
			fx_add(b, w);
			moved++;
		} else {
			break;
		}
	}
    out:
	fx_unlock(a);
	if ( a != b ) fx_unlock(b);
	return ( k < 0 ) ? k : ( cmp ? k + moved : k );
}

#define FUTEX_WAIT		0
#define FUTEX_WAKE		1
#define FUTEX_REQUEUE		3
#define FUTEX_CMP_REQUEUE	4
#define FUTEX_WAIT_BITSET	9
#define FUTEX_WAKE_BITSET	10
#define FUTEX_PRIVATE_FLAG	128
#define FUTEX_CLOCK_REALTIME	256
#define FUTEX_BITSET_ALL	0xFFFFFFFFU
#define LX_FX_ANSWERS		6

LOCAL BINT fx_op( INT cmd, UD op, UD uaddr, UD val, UD utime, UD uaddr2, UD val3 );

/* A struct timespec of the process's: ns, -errno */
LOCAL BINT ts_ns( UD uts, D *p_ns )
{
	D	ts[2];

	if ( !knl_lx_cpin(ts, uts, sizeof(ts)) ) return -LX_EFAULT;
	if ( ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000LL ) return -LX_EINVAL;
	*p_ns = ts[0] * 1000000000LL + ts[1];
	return 0;
}

/*
 * What the futex calls answered, by operation (op & 15) and answer:
 * 0, -EAGAIN, -ETIMEDOUT, -EINTR, another error, and a wake's woken
 * count summed. Told with the costs of the calls as a process ends
 * (lx_main.c), and started again then.
 */
EXPORT UD knl_lx_fx_count[16][LX_FX_ANSWERS];

LOCAL BINT fx_counted( INT cmd, BINT r )
{
	INT	k = ( r >= 0 ) ? 0 : ( r == -LX_EAGAIN ) ? 1 : ( r == -LX_ETIMEDOUT ) ? 2 : ( r == -LX_EINTR ) ? 3 : 4;

	__atomic_fetch_add(&knl_lx_fx_count[cmd & 15][k], 1, __ATOMIC_RELAXED);
	if ( r > 0 ) __atomic_fetch_add(&knl_lx_fx_count[cmd & 15][5], (UD)r, __ATOMIC_RELAXED);
	return r;
}

EXPORT BINT lx_futex( UD uaddr, UD op, UD val, UD utime, UD uaddr2, UD val3 )
{
	INT	cmd = (INT)( op & ~( FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME ) );

	return fx_counted(cmd, fx_op(cmd, op, uaddr, val, utime, uaddr2, val3));
}

LOCAL BINT fx_op( INT cmd, UD op, UD uaddr, UD val, UD utime, UD uaddr2, UD val3 )
{
	BOOL	rt = ( op & FUTEX_CLOCK_REALTIME ) != 0;
	D	ns = 0, end = 0;
	BINT	r;

	if ( !fx_ready() ) return -LX_ENOMEM;
	switch ( cmd ) {
	  case FUTEX_WAIT:
		/* the time is from now; with FUTEX_CLOCK_REALTIME measured on that clock (Linux 4.5) */
		if ( utime != 0 ) {
			D	now = 0;

			r = ts_ns(utime, &ns);
			if ( r < 0 ) return r;
			(void)knl_lx_clock_ns(rt ? 0 : 1, &now);	/* CLOCK_REALTIME, CLOCK_MONOTONIC */
			end = now + ns;
			if ( end <= 0 ) end = 1;
		}
		return fx_wait(uaddr, (UW)val, FUTEX_BITSET_ALL, end, rt);
	  case FUTEX_WAIT_BITSET:
		if ( (UW)val3 == 0 ) return -LX_EINVAL;
		if ( utime != 0 ) {
			r = ts_ns(utime, &end);
			if ( r < 0 ) return r;
			if ( end <= 0 ) end = 1;
		}
		return fx_wait(uaddr, (UW)val, (UW)val3, end, rt);
	  case FUTEX_WAKE:
		return fx_wake(ts_get_pid(), uaddr, (INT)( (W)val < 0 ? 0x7FFFFFFF : val ), FUTEX_BITSET_ALL);
	  case FUTEX_WAKE_BITSET:
		if ( (UW)val3 == 0 ) return -LX_EINVAL;
		return fx_wake(ts_get_pid(), uaddr, (INT)( (W)val < 0 ? 0x7FFFFFFF : val ), (UW)val3);
	  case FUTEX_REQUEUE:
		return fx_requeue(uaddr, uaddr2, (INT)val, (INT)( utime & 0x7FFFFFFF ), FALSE, 0);
	  case FUTEX_CMP_REQUEUE:
		return fx_requeue(uaddr, uaddr2, (INT)val, (INT)( utime & 0x7FFFFFFF ), TRUE, (UW)val3);
	  default:
		return -LX_ENOSYS;		/* WAKE_OP and the PI operations (design 5.10.9) */
	}
}

/* ---------------------------------------------------------------- robust lists */

#define FUTEX_WAITERS		0x80000000U
#define FUTEX_OWNER_DIED	0x40000000U
#define FUTEX_TID_MASK		0x3FFFFFFFU
#define ROBUST_LIST_LIMIT	2048

EXPORT BINT lx_set_robust_list( UD head, UD len, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();

	if ( len != 24 ) return -LX_EINVAL;
	if ( t != NULL ) {
		t->robust = head;
		t->robust_len = len;
	}
	return 0;
}

EXPORT BINT lx_get_robust_list( UD pid, UD uhead, UD ulen, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	len = 24;

	if ( pid != 0 && t != NULL && pid != (UD)t->tid ) return -LX_EPERM;
	if ( t == NULL ) return -LX_ESRCH;
	if ( !knl_lx_cpout(uhead, &t->robust, sizeof(UD)) || !knl_lx_cpout(ulen, &len, sizeof(UD)) ) {
		return -LX_EFAULT;
	}
	return 0;
}

/* The lock at uaddr held by t: marked as its holder gone, a waiter woken */
LOCAL void robust_one( LXTHR *t, UD uaddr )
{
	UW	v, nv;

	if ( ( uaddr & 3 ) != 0 || !knl_lx_cpin(&v, uaddr, sizeof(v)) ) return;
	if ( ( v & FUTEX_TID_MASK ) != (UW)t->tid ) return;
	nv = ( v & FUTEX_WAITERS ) | FUTEX_OWNER_DIED;
	if ( !knl_lx_cpout(uaddr, &nv, sizeof(nv)) ) return;
	if ( ( v & FUTEX_WAITERS ) != 0 ) {
		(void)knl_lx_futex_wake(uaddr, 1, FUTEX_BITSET_ALL);
	}
}

/* The locks of t's robust list as t ends (struct robust_list_head: next, futex_offset, list_op_pending) */
LOCAL void robust_walk( LXTHR *t )
{
	UD	head[3], e;
	D	off;
	INT	n;

	if ( t->robust == 0 || !knl_lx_cpin(head, t->robust, sizeof(head)) ) return;
	off = (D)head[1];
	for ( e = head[0], n = 0; e != t->robust && e != 0 && n < ROBUST_LIST_LIMIT; n++ ) {
		UD	nx;

		if ( !knl_lx_cpin(&nx, e, sizeof(nx)) ) return;
		if ( e != head[2] ) robust_one(t, (UD)( (D)e + off ));
		e = nx;
	}
	if ( head[2] != 0 ) robust_one(t, (UD)( (D)head[2] + off ));
}

/* ---------------------------------------------------------------- the end of a thread */

/*
 * The calling thread ends (exit): its clear_child_tid zeroed and woken,
 * its robust locks let go, its LXTHR gone, its task ended. The process's
 * last thread ends the process.
 */
EXPORT void knl_lx_thr_exit( LXTHR *t, INT code )
{
	LXPRC	*lp = t->lp;
	INT	z = 0;
	BOOL	last;

	lk(lp);
	last = ( --lp->nthr <= 0 );
	ulk(lp);
	if ( last ) {
		ts_ext_prc(code);		/* no return */
	}
	robust_walk(t);
	if ( t->clear_tid != 0 && knl_lx_cpout(t->clear_tid, &z, sizeof(z)) ) {
		(void)knl_lx_futex_wake(t->clear_tid, 1, FUTEX_BITSET_ALL);
	}
	lk(lp);
	thr_drop(lp, t);
	ulk(lp);
	knl_lx_sig_sync(lp);			/* the mask of the process without it */
	__atomic_fetch_sub(&lp->inside, 1, __ATOMIC_RELAXED);
	tk_exd_tsk();				/* no return */
}

EXPORT BINT lx_exit( UD code, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	LXTHR	*t;

	if ( lp != NULL && lp->vtsk != 0 ) {
		knl_lx_vexit(lp, (INT)( code & 0xFF ));	/* a vfork child: its own number ends (no return) */
	}
	t = knl_lx_thr_me();
	if ( lp == NULL || t == NULL || lp->nthr <= 1 ) {
		ts_ext_prc((INT)( code & 0xFF ));	/* the last thread: the process (no return) */
	}
	knl_lx_thr_exit(t, (INT)( code & 0xFF ));	/* no return */
	return 0;
}

EXPORT BINT lx_set_tid_address( UD uaddr, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();

	if ( t == NULL ) return ts_get_pid();
	t->clear_tid = uaddr;
	return t->tid;
}

EXPORT BINT lx_gettid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();

	return ( t != NULL ) ? t->tid : ts_get_pid();
}

/* ---------------------------------------------------------------- membarrier, prctl */

#define MEMBARRIER_CMD_QUERY				0
#define MEMBARRIER_CMD_PRIVATE_EXPEDITED		8
#define MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED	16

EXPORT BINT lx_membarrier( UD cmd, UD flags, UD cpu, UD a3, UD a4, UD a5 )
{
	switch ( cmd ) {
	  case MEMBARRIER_CMD_QUERY:
		return MEMBARRIER_CMD_PRIVATE_EXPEDITED | MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED;
	  case MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED:
		return 0;
	  case MEMBARRIER_CMD_PRIVATE_EXPEDITED:
		knl_sync_cores(knl_ctxtsk->tskctxb.ttbr0);
		return 0;
	  default:
		return -LX_EINVAL;
	}
}

#define PR_SET_NAME	15
#define PR_GET_NAME	16
#define PR_SET_VMA	0x53564d41

EXPORT BINT lx_prctl( UD opt, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	char	name[16];
	BINT	r;

	switch ( opt ) {
	  case PR_SET_NAME:
		r = knl_lx_cstr(name, a1, sizeof(name));
		if ( r == -LX_ENAMETOOLONG ) {
			name[sizeof(name) - 1] = '\0';
		} else if ( r < 0 ) {
			return r;
		}
		return 0;			/* the task keeps the name it was made with */
	  case PR_GET_NAME:
		knl_memset(name, 0, sizeof(name));
		return knl_lx_cpout(a1, name, sizeof(name)) ? 0 : -LX_EFAULT;
	  case PR_SET_VMA:
		return 0;
	  default:
		return -LX_EINVAL;
	}
}

/*
 * personality: the execution domain and its flags. Linux answers the
 * one before and takes any new one; 0xffffffff only asks. Each process's
 * is kept by its number, for the process it was set by (a process that
 * takes the number later starts from PER_LINUX, 0); a fork or an execve
 * starts from 0 as well. None of the flags changes what the system does
 * here: ADDR_NO_RANDOMIZE has nothing to turn off, since mmap places a
 * mapping by its hint or the lowest free stretch. Bun asks it before it
 * moves its code to a random address.
 */
#define PER_QUERY	0xffffffffUL

LOCAL struct {
	LXPRC	*lp;			/* the process it was set by, told apart by when it started */
	UD	t0;
	UW	persona;
} lx_persona[CNF_PID_MAX];

EXPORT BINT lx_personality( UD persona, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	pid = ts_get_pid();
	UW	was = 0;

	if ( lp == NULL || pid <= 0 || pid >= CNF_PID_MAX ) return 0;
	if ( lx_persona[pid].lp == lp && lx_persona[pid].t0 == lp->st_t0 ) was = lx_persona[pid].persona;
	if ( ( persona & 0xffffffffUL ) != PER_QUERY ) {
		lx_persona[pid].persona = (UW)persona;
		lx_persona[pid].lp = lp;
		lx_persona[pid].t0 = lp->st_t0;
	}
	return (BINT)was;
}
