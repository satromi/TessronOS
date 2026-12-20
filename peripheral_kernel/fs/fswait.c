/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fswait.c
 *	Wait queues of the file layer (design 7.2, waits; ts/fswait.h).
 *
 *	A waiter is woken by a semaphore of its own, at most 1, lent from a
 *	pool for the time it waits. Whoever wakes it sets its woken from 0
 *	to 1 under the queue's spin lock, and only that one signals the
 *	semaphore, after the lock is let go: no service call is made holding
 *	a spin lock. The waiter does not wait while woken is 1. A signal it
 *	did not wait for stays in the semaphore, and costs whoever uses it
 *	next one more look; every waiter looks again when woken.
 *
 *	Each queue is a list of entries under its own spin lock, and the
 *	waiters are on one list besides for knl_fs_wake. An entry stays on
 *	its queue until the wait ends or is cleared; what keeps the queue's
 *	owner alive until then is held by the waiter (knl_fs_wait_hold).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include <ts/psx.h>
#include <ts/time.h>

#define WAKE_BATCH	32		/* semaphores signalled per hold of a lock */

/*
 * The semaphores made, each kept for good once made: a signal that comes
 * after its waiter ended reaches only a semaphore of this pool, never
 * one another part of the kernel made with the same number. The pool
 * has room for all of them, so giving one back never fails.
 */
LOCAL T_SPLOCK		sem_lock;
LOCAL ID		*sem_pool = NULL;
LOCAL INT		sem_n = 0, sem_cap = 0, sem_made = 0;

LOCAL T_SPLOCK		all_lock;
LOCAL T_FSWAITER	*all_head = NULL;	/* every waiter between begin and end */

/* ---------------------------------------------------------------- semaphores */

LOCAL ID sem_take( void )
{
	T_CSEM	cs;
	ID	id = 0, *nb, *old;
	INT	cap, ncap, i;
	UINT	im;

	for ( ;; ) {
		ISpinLock(&sem_lock, &im);
		if ( sem_n > 0 ) {
			id = sem_pool[--sem_n];
			ISpinUnlock(&sem_lock, &im);
			while ( tk_wai_sem(id, 1, TMO_POL) == E_OK ) {
				;		/* a signal meant for the one before */
			}
			return id;
		}
		if ( sem_made < sem_cap ) {
			sem_made++;
			ISpinUnlock(&sem_lock, &im);
			break;
		}
		cap = sem_cap;
		ISpinUnlock(&sem_lock, &im);
		ncap = ( cap == 0 ) ? 64 : cap * 2;
		nb = (ID *)Kmalloc((SZ)ncap * sizeof(ID));
		if ( nb == NULL ) {
			return E_NOMEM;
		}
		ISpinLock(&sem_lock, &im);
		if ( sem_cap == cap ) {
			for ( i = 0; i < sem_n; i++ ) nb[i] = sem_pool[i];
			old = sem_pool;
			sem_pool = nb;
			sem_cap = ncap;
		} else {
			old = nb;		/* another grew it meanwhile */
		}
		ISpinUnlock(&sem_lock, &im);
		if ( old != NULL ) Kfree(old);
	}
	cs.exinf = NULL;
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = 0;
	cs.maxsem = 1;
	id = tk_cre_sem(&cs);
	if ( id <= 0 ) {
		ISpinLock(&sem_lock, &im);
		sem_made--;
		ISpinUnlock(&sem_lock, &im);
	}
	return id;
}

LOCAL void sem_give( ID id )
{
	UINT	im;

	ISpinLock(&sem_lock, &im);
	sem_pool[sem_n++] = id;
	ISpinUnlock(&sem_lock, &im);
}

LOCAL void sem_post( CONST ID *ids, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		(void)tk_sig_sem(ids[i], 1);
	}
}

/* Woken set 0 to 1: TRUE when this caller is the one to signal */
LOCAL BOOL mark( T_FSWAITER *w )
{
	UW	zero = 0;

	return __atomic_compare_exchange_n(&w->woken, &zero, 1, FALSE,
					   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

/* ---------------------------------------------------------------- queues */

EXPORT void knl_fs_wq_init( T_FSWQ *q )
{
	InitSpinLock(&q->lock);
	q->head = NULL;
}

/* Everyone on q woken; called holding no spin lock */
EXPORT void knl_fs_wake_q( T_FSWQ *q )
{
	ID		ids[WAKE_BATCH];
	T_FSWQENT	*e;
	INT		n;
	BOOL		more;
	UINT		im;

	do {
		n = 0;
		more = FALSE;
		ISpinLock(&q->lock, &im);
		for ( e = q->head; e != NULL; e = e->next ) {
			if ( __atomic_load_n(&e->w->woken, __ATOMIC_ACQUIRE) != 0 ) continue;
			if ( n == WAKE_BATCH ) {
				more = TRUE;
				break;
			}
			if ( mark(e->w) ) ids[n++] = e->w->semid;
		}
		ISpinUnlock(&q->lock, &im);
		sem_post(ids, n);
	} while ( more );
}

/* Every waiter woken: for a change no queue stands for */
EXPORT void knl_fs_wake( void )
{
	ID		ids[WAKE_BATCH];
	T_FSWAITER	*w;
	INT		n;
	BOOL		more;
	UINT		im;

	do {
		n = 0;
		more = FALSE;
		ISpinLock(&all_lock, &im);
		for ( w = all_head; w != NULL; w = w->next ) {
			if ( __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) != 0 ) continue;
			if ( n == WAKE_BATCH ) {
				more = TRUE;
				break;
			}
			if ( mark(w) ) ids[n++] = w->semid;
		}
		ISpinUnlock(&all_lock, &im);
		sem_post(ids, n);
	} while ( more );
}

EXPORT void knl_fs_wake_prc( ID pid )
{
	ID		ids[WAKE_BATCH];
	T_FSWAITER	*w;
	INT		n;
	BOOL		more;
	UINT		im;

	if ( pid <= 0 ) return;
	do {
		n = 0;
		more = FALSE;
		ISpinLock(&all_lock, &im);
		for ( w = all_head; w != NULL; w = w->next ) {
			if ( w->pid != pid || __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) != 0 ) continue;
			if ( n == WAKE_BATCH ) {
				more = TRUE;
				break;
			}
			if ( mark(w) ) ids[n++] = w->semid;
		}
		ISpinUnlock(&all_lock, &im);
		sem_post(ids, n);
	} while ( more );
}

/* ---------------------------------------------------------------- waiters */

EXPORT ER knl_fs_wait_begin( T_FSWAITER *w )
{
	UINT	im;
	ID	id;

	id = sem_take();
	if ( id <= 0 ) {
		return ( id < E_OK ) ? (ER)id : E_LIMIT;
	}
	w->semid = id;
	w->pid = knl_ctxtsk->owner;
	w->woken = 0;
	w->due = 0;
	w->nin = 0;
	w->more = NULL;
	w->prev = NULL;
	ISpinLock(&all_lock, &im);
	w->next = all_head;
	if ( all_head != NULL ) all_head->prev = w;
	all_head = w;
	ISpinUnlock(&all_lock, &im);
	return E_OK;
}

/* A free entry of w, NULL when no memory is left */
LOCAL T_FSWQENT *ent_new( T_FSWAITER *w )
{
	T_FSWQCHUNK	*c;

	if ( w->nin < FS_WAIT_NIN ) {
		return &w->in[w->nin++];
	}
	c = w->more;
	if ( c == NULL || c->n == FS_WAIT_NCHUNK ) {
		c = (T_FSWQCHUNK *)Kmalloc(sizeof(T_FSWQCHUNK));
		if ( c == NULL ) return NULL;
		c->n = 0;
		c->next = w->more;
		w->more = c;
	}
	return &c->ent[c->n++];
}

/* Whether w is on q already */
LOCAL BOOL ent_on( T_FSWAITER *w, T_FSWQ *q )
{
	T_FSWQCHUNK	*c;
	INT		i;

	for ( i = 0; i < w->nin; i++ ) {
		if ( w->in[i].q == q ) return TRUE;
	}
	for ( c = w->more; c != NULL; c = c->next ) {
		for ( i = 0; i < c->n; i++ ) {
			if ( c->ent[i].q == q ) return TRUE;
		}
	}
	return FALSE;
}

EXPORT ER knl_fs_wait_add( T_FSWAITER *w, T_FSWQ *q )
{
	T_FSWQENT	*e;
	UINT		im;

	if ( q == NULL || ent_on(w, q) ) {
		return E_OK;
	}
	e = ent_new(w);
	if ( e == NULL ) {
		return E_NOMEM;
	}
	e->w = w;
	e->rel = NULL;
	e->arg = NULL;
	e->q = q;
	e->prev = NULL;
	ISpinLock(&q->lock, &im);
	e->next = q->head;
	if ( q->head != NULL ) q->head->prev = e;
	q->head = e;
	ISpinUnlock(&q->lock, &im);
	return E_OK;
}

EXPORT ER knl_fs_wait_hold( T_FSWAITER *w, void (*rel)( void *arg ), void *arg )
{
	T_FSWQENT	*e = ent_new(w);

	if ( e == NULL ) {
		return E_NOMEM;
	}
	e->w = w;
	e->q = NULL;
	e->next = e->prev = NULL;
	e->rel = rel;
	e->arg = arg;
	return E_OK;
}

EXPORT void knl_fs_wait_arm( T_FSWAITER *w )
{
	__atomic_store_n(&w->woken, 0, __ATOMIC_SEQ_CST);
	w->due = 0;
}

EXPORT void knl_fs_wait_due( T_FSWAITER *w, UD due )
{
	if ( due != 0 && ( w->due == 0 || due < w->due ) ) {
		w->due = due;
	}
}

/*
 * Until woken, until (monotonic ns, 0 none) or w's due: E_OK to look
 * again, E_TMOUT when until has come, EX_INTR for a signal to be handed
 * over or the end of the process.
 */
EXPORT ER knl_fs_wait( T_FSWAITER *w, UD until )
{
	UD	t = until, now = 0;
	TMO_U	tmo = TMO_FEVR;
	ER	er;

	if ( knl_psx_intr() ) {
		return EX_INTR;
	}
	if ( w->due != 0 && ( t == 0 || w->due < t ) ) t = w->due;
	if ( t != 0 ) {
		(void)ts_get_mono(&now);
		if ( now >= t ) {
			return ( until != 0 && now >= until ) ? E_TMOUT : E_OK;
		}
		tmo = (TMO_U)( ( t - now + 999ULL ) / 1000ULL );
	}
	if ( __atomic_load_n(&w->woken, __ATOMIC_ACQUIRE) != 0 ) {
		return E_OK;
	}
	er = tk_wai_sem_u(w->semid, 1, tmo);
	if ( er == E_TMOUT && until != 0 ) {
		(void)ts_get_mono(&now);
		if ( now >= until ) return E_TMOUT;
	}
	return E_OK;
}

/* One entry taken off its queue */
LOCAL void ent_off( T_FSWQENT *e )
{
	T_FSWQ	*q = e->q;
	UINT	im;

	if ( q == NULL ) return;
	ISpinLock(&q->lock, &im);
	if ( e->prev != NULL ) e->prev->next = e->next;
	else q->head = e->next;
	if ( e->next != NULL ) e->next->prev = e->prev;
	ISpinUnlock(&q->lock, &im);
	e->q = NULL;
}

/*
 * Every entry of w off its queue, then what was held let go: the
 * owners of the queues are kept until no entry is on them.
 */
EXPORT void knl_fs_wait_clear( T_FSWAITER *w )
{
	T_FSWQCHUNK	*c, *nc;
	INT		i;

	for ( i = 0; i < w->nin; i++ ) ent_off(&w->in[i]);
	for ( c = w->more; c != NULL; c = c->next ) {
		for ( i = 0; i < c->n; i++ ) ent_off(&c->ent[i]);
	}
	for ( i = 0; i < w->nin; i++ ) {
		if ( w->in[i].rel != NULL ) w->in[i].rel(w->in[i].arg);
	}
	for ( c = w->more; c != NULL; c = nc ) {
		nc = c->next;
		for ( i = 0; i < c->n; i++ ) {
			if ( c->ent[i].rel != NULL ) c->ent[i].rel(c->ent[i].arg);
		}
		Kfree(c);
	}
	w->nin = 0;
	w->more = NULL;
}

EXPORT void knl_fs_wait_end( T_FSWAITER *w )
{
	UINT	im;

	knl_fs_wait_clear(w);
	ISpinLock(&all_lock, &im);
	if ( w->prev != NULL ) w->prev->next = w->next;
	else all_head = w->next;
	if ( w->next != NULL ) w->next->prev = w->prev;
	ISpinUnlock(&all_lock, &im);
	sem_give(w->semid);
	w->semid = 0;
}
