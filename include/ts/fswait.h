/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts/fswait.h
 *	Waiting for a change of what the file layer keeps (design 7.2,
 *	waits): the kernel's only.
 *
 *	A waiter is put on the wait queue of each thing it waits for before
 *	it looks at that thing, and whoever changes the thing wakes everyone
 *	on its queue after the change, so a change between the look and the
 *	wait is never missed:
 *
 *		knl_fs_wait_begin(&w);
 *		for ( first = TRUE; ; first = FALSE ) {
 *			knl_fs_wait_arm(&w);
 *			if ( first ) knl_fs_wait_add(&w, &thing->wq);
 *			if ( ready(thing) ) break;
 *			if ( knl_fs_wait(&w, until) != E_OK ) break;
 *		}
 *		knl_fs_wait_end(&w);
 */

#ifndef __TS_FSWAIT_H__
#define __TS_FSWAIT_H__

#include <tk/tkernel.h>

#ifdef __cplusplus
extern "C" {
#endif

struct fs_waiter;

/* One waiter on one queue, or (q NULL) only something to let go at the end */
typedef struct fs_wqent {
	struct fs_wqent	*next, *prev;	/* in q's list */
	struct fs_wq	*q;
	struct fs_waiter *w;
	void		(*rel)( void *arg );	/* called at the end, NULL none */
	void		*arg;
} T_FSWQENT;

/* Who waits for a change of one thing (a pipe, a terminal, an object of the Linux layer) */
typedef struct fs_wq {
	T_SPLOCK	lock;
	T_FSWQENT	*head;
} T_FSWQ;

#define FS_WAIT_NIN	4		/* entries a waiter holds in itself */
#define FS_WAIT_NCHUNK	32		/* entries of each piece added beyond */

typedef struct fs_wqchunk {
	struct fs_wqchunk *next;
	INT		n;
	T_FSWQENT	ent[FS_WAIT_NCHUNK];
} T_FSWQCHUNK;

/* A wait of one task: on its own stack, from knl_fs_wait_begin to knl_fs_wait_end */
typedef struct fs_waiter {
	struct fs_waiter *next, *prev;	/* in the list of all (knl_fs_wake) */
	ID		semid;		/* woken by a signal of it (at most 1) */
	ID		pid;		/* the process of the task that waits, 0 the kernel's */
	UW		woken;		/* set 0 to 1 by the one who signals */
	UD		due;		/* when a looker wants to look again (monotonic ns), 0 none */
	INT		nin;
	T_FSWQENT	in[FS_WAIT_NIN];
	T_FSWQCHUNK	*more;
} T_FSWAITER;

IMPORT void knl_fs_wq_init( T_FSWQ *q );
IMPORT ER   knl_fs_wait_begin( T_FSWAITER *w );
IMPORT ER   knl_fs_wait_add( T_FSWAITER *w, T_FSWQ *q );
IMPORT ER   knl_fs_wait_hold( T_FSWAITER *w, void (*rel)( void *arg ), void *arg );
IMPORT ER   knl_fs_wait_fd( T_FSWAITER *w, INT fd, UINT events );
IMPORT void knl_fs_wait_arm( T_FSWAITER *w );
IMPORT void knl_fs_wait_due( T_FSWAITER *w, UD due );
IMPORT ER   knl_fs_wait( T_FSWAITER *w, UD until );
IMPORT void knl_fs_wait_clear( T_FSWAITER *w );
IMPORT void knl_fs_wait_end( T_FSWAITER *w );
IMPORT void knl_fs_wake_q( T_FSWQ *q );

/*
 * The waits of the tasks of process pid woken to look again, as
 * knl_fs_wake does for every wait: for a change only that process sees
 * (it is to end, design 5.5).
 */
IMPORT void knl_fs_wake_prc( ID pid );

#ifdef __cplusplus
}
#endif
#endif /* __TS_FSWAIT_H__ */
