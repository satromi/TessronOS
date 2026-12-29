/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fslock.c
 *	Advisory locks of files (design 7.2, the locks of files): the record locks of fcntl
 *	-- a process's (F_SETLK) and an open file's (F_OFD_SETLK) -- and
 *	flock, for every kind of file the file layer opens.
 *
 *	The locks are kept by the file they are on: its mount and its number
 *	(T_FILE.ino), or the open file itself for one with no number. A file
 *	any lock was ever put on has a node here while it holds a lock or
 *	someone waits for one; the others cost nothing but a look at a count.
 *
 *	Who owns a lock:
 *	  - a record lock of a process (FS_LK_SET without FS_LK_OFD): that
 *	    process. It goes when the process closes any descriptor of the
 *	    file, whichever open file the descriptor names (knl_fslk_close),
 *	    and so with the end of the process. A child of fork has none of
 *	    them; the process keeps them through execve.
 *	  - a record lock of an open file (FS_LK_OFD) and a flock lock: the
 *	    open file. They go when its last descriptor is closed
 *	    (knl_fslk_last), in whichever process that is; a descriptor
 *	    handed on by fork or dup shares them.
 *	Record locks of both kinds see each other: they are one table of
 *	ranges, a process's and an open file's locks two kinds of owner.
 *	flock locks are a table of their own and do not meet record locks.
 *
 *	A lock is taken where no other owner's lock of the range would stop
 *	it: two read locks share, a write lock shares with nothing. Setting
 *	one over a range its owner already holds replaces that part (a lock
 *	split in two where the new one falls inside it, and joined with a
 *	neighbour of the same kind), and FS_LK_UNLCK takes the part away.
 *
 *	A wait (FS_LK_WAIT) is on the node's queue; every change of the
 *	node's locks wakes the queue, and the waiter looks again. A signal
 *	or the end of the process ends the wait with EX_INTR. A process
 *	that would wait for a process that waits, along the chain, for a
 *	lock the first one holds, is told EX_DEADLK instead: only record
 *	locks of processes are followed so, as an open file is no one who
 *	waits.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include "fs_int.h"

#define LK_REC		1		/* a record lock of a process */
#define LK_OFD		2		/* a record lock of an open file */
#define LK_FLOCK	3		/* a flock lock */

#define LK_END		0x7FFFFFFFFFFFFFFFLL	/* the last byte a lock to the end covers */
#define LK_HASH		64
#define LK_MAX		65536		/* locks of the whole system: ENOLCK past them */
#define LK_DEADLK_HOPS	16		/* waits followed at most when a deadlock is looked for */

typedef struct fslk {
	struct fslk	*next;
	UB		kind;		/* LK_* */
	UB		type;		/* FS_LK_RDLCK, FS_LK_WRLCK */
	D		start, end;	/* bytes start .. end, both in */
	ID		pid;		/* LK_REC: its process; otherwise who set it */
	T_FILE		*f;		/* LK_OFD, LK_FLOCK: its open file */
} FSLK;

typedef struct fsnode {
	struct fsnode	*next;		/* in its chain */
	void		*m;		/* the mount, NULL for a file kept by its open file */
	UD		ino;		/* its number, or the open file */
	FSLK		*rec;		/* record locks */
	FSLK		*fl;		/* flock locks */
	INT		waiters;
	T_FSWQ		wq;
} FSNODE;

/* A process waiting for a record lock, and the process whose lock stops it now */
typedef struct fswait_lk {
	struct fswait_lk *next;
	ID		pid;
	ID		blocker;	/* 0: an open file's lock */
} FSWAITLK;

LOCAL ID	lk_mtx = 0;
LOCAL FSNODE	*lk_hash[LK_HASH];
LOCAL INT	lk_nnode = 0;		/* read without the lock: 0 means nothing to let go */
LOCAL INT	lk_count = 0;
LOCAL FSWAITLK	*lk_waits = NULL;

LOCAL ER lk_init( void )
{
	T_CMTX	c;
	ID	id;

	if ( __atomic_load_n(&lk_mtx, __ATOMIC_ACQUIRE) > 0 ) {
		return E_OK;
	}
	c.exinf = NULL;
	c.mtxatr = TA_TFIFO;
	id = tk_cre_mtx(&c);
	if ( id <= 0 ) {
		return (ER)id;
	}
	if ( !__atomic_compare_exchange_n(&lk_mtx, &(ID){ 0 }, id, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		tk_del_mtx(id);			/* another made it first */
	}
	return E_OK;
}

LOCAL void lock( void )		{ tk_loc_mtx(lk_mtx, TMO_FEVR); }
LOCAL void unlock( void )	{ tk_unl_mtx(lk_mtx); }

LOCAL UINT hash_of( void *m, UD ino )
{
	UD	h = (UD)(UBINT)m ^ ( ino * 0x9E3779B97F4A7C15ULL );

	return (UINT)( ( h >> 32 ) ^ h ) % LK_HASH;
}

/* The node of a file, made when make says so; NULL when there is none (or no memory) */
LOCAL FSNODE *node_of( void *m, UD ino, BOOL make )
{
	UINT	h = hash_of(m, ino);
	FSNODE	*n;

	for ( n = lk_hash[h]; n != NULL; n = n->next ) {
		if ( n->m == m && n->ino == ino ) return n;
	}
	if ( !make ) {
		return NULL;
	}
	n = (FSNODE *)Kcalloc(1, sizeof(FSNODE));
	if ( n == NULL ) {
		return NULL;
	}
	n->m = m;
	n->ino = ino;
	knl_fs_wq_init(&n->wq);
	n->next = lk_hash[h];
	lk_hash[h] = n;
	__atomic_add_fetch(&lk_nnode, 1, __ATOMIC_RELEASE);
	return n;
}

/* A node that holds nothing and that no one waits on, taken away */
LOCAL void node_settle( FSNODE *n )
{
	FSNODE	**pp;

	if ( n->rec != NULL || n->fl != NULL || n->waiters > 0 ) {
		return;
	}
	for ( pp = &lk_hash[hash_of(n->m, n->ino)]; *pp != NULL; pp = &(*pp)->next ) {
		if ( *pp == n ) {
			*pp = n->next;
			break;
		}
	}
	__atomic_sub_fetch(&lk_nnode, 1, __ATOMIC_RELEASE);
	Kfree(n);
}

LOCAL BOOL same_owner( CONST FSLK *l, UB kind, ID pid, CONST T_FILE *f )
{
	if ( l->kind != kind ) return FALSE;
	return ( kind == LK_REC ) ? ( l->pid == pid ) : ( l->f == f );
}

LOCAL BOOL clash( CONST FSLK *l, UB type, D start, D end )
{
	return ( l->start <= end && start <= l->end
	      && ( l->type == FS_LK_WRLCK || type == FS_LK_WRLCK ) );
}

/* The first lock of list another owner holds that stops type over start .. end; NULL none */
LOCAL FSLK *blocker_of( FSLK *list, UB kind, ID pid, CONST T_FILE *f, UB type, D start, D end )
{
	FSLK	*l;

	for ( l = list; l != NULL; l = l->next ) {
		if ( !same_owner(l, kind, pid, f) && clash(l, type, start, end) ) return l;
	}
	return NULL;
}

LOCAL FSLK *lk_new( void )
{
	FSLK	*l;

	if ( lk_count >= LK_MAX ) {
		return NULL;
	}
	l = (FSLK *)Kcalloc(1, sizeof(FSLK));
	if ( l != NULL ) lk_count++;
	return l;
}

LOCAL void lk_free( FSLK *l )
{
	lk_count--;
	Kfree(l);
}

/*
 * The owner's locks of *pp set to type over start .. end (FS_LK_UNLCK:
 * taken away there): what it held there cut out, a lock it held over
 * the whole range split around it, and the new one joined with its
 * neighbours of the same type. Nothing else is looked at: the caller
 * found nothing in the way. EX_NOLCK when there is no room for the new
 * pieces, nothing changed then.
 */
LOCAL ER range_set( FSLK **pp, UB kind, ID pid, T_FILE *f, UB type, D start, D end )
{
	FSLK	*l, **lp, *nw = NULL, *split = NULL;

	if ( type != FS_LK_UNLCK ) {
		nw = lk_new();
		if ( nw == NULL ) return EX_NOLCK;
	}
	/* a lock of the owner's holding the whole range, of another type: split in two */
	for ( l = *pp; l != NULL; l = l->next ) {
		if ( same_owner(l, kind, pid, f) && l->start < start && l->end > end && l->type != type ) {
			split = lk_new();
			if ( split == NULL ) {
				if ( nw != NULL ) lk_free(nw);
				return EX_NOLCK;
			}
			break;
		}
	}
	if ( nw != NULL ) {
		nw->kind = kind;
		nw->type = type;
		nw->start = start;
		nw->end = end;
		nw->pid = pid;
		nw->f = f;
	}
	for ( lp = pp; ( l = *lp ) != NULL; ) {
		if ( !same_owner(l, kind, pid, f) ) {
			lp = &l->next;
			continue;
		}
		/* a neighbour or an overlap of the same type: taken into the new one */
		if ( nw != NULL && l->type == type
		  && l->start <= ( ( end == LK_END ) ? end : end + 1 ) && ( start == 0 ? 0 : start - 1 ) <= l->end ) {
			if ( l->start < nw->start ) nw->start = l->start;
			if ( l->end > nw->end ) nw->end = l->end;
			*lp = l->next;
			lk_free(l);
			continue;
		}
		if ( l->end < start || l->start > end ) {
			lp = &l->next;
			continue;
		}
		if ( l->start >= start && l->end <= end ) {
			*lp = l->next;			/* wholly in the range */
			lk_free(l);
			continue;
		}
		if ( l->start < start && l->end > end ) {
			*split = *l;			/* the range inside it: the part after it apart */
			split->start = end + 1;
			split->next = l->next;
			l->next = split;
			l->end = start - 1;
			split = NULL;
			lp = &l->next->next;
			continue;
		}
		if ( l->start < start ) {
			l->end = start - 1;
		} else {
			l->start = end + 1;
		}
		lp = &l->next;
	}
	if ( split != NULL ) lk_free(split);
	if ( nw != NULL ) {
		nw->next = *pp;
		*pp = nw;
	}
	return EX_OK;
}

/* Whether pid waits, along the chain of who waits for whom, for a lock of me */
LOCAL BOOL would_deadlock( ID me, ID pid )
{
	FSWAITLK *w;
	INT	hop;

	for ( hop = 0; hop < LK_DEADLK_HOPS && pid > 0; hop++ ) {
		if ( pid == me ) return TRUE;
		for ( w = lk_waits; w != NULL && w->pid != pid; w = w->next ) ;
		if ( w == NULL ) return FALSE;
		pid = w->blocker;
	}
	return FALSE;
}

LOCAL void wait_unlink( FSWAITLK *me )
{
	FSWAITLK **pp;

	for ( pp = &lk_waits; *pp != NULL; pp = &(*pp)->next ) {
		if ( *pp == me ) {
			*pp = me->next;
			return;
		}
	}
}

/*
 * The calls of fs.c (knl_fs_lock_as) on the open file f of the file
 * (m, ino), for owner: FS_LK_GET, FS_LK_SET, FS_LK_WAIT with FS_LK_OFD
 * or FS_LK_FLOCK. start and end are bytes of the file, end LK_END for a
 * lock to its end however long it grows; the caller worked them out.
 */
EXPORT ER knl_fslk_op( void *m, UD ino, T_FILE *f, INT cmd, T_FSLOCK *lk, ID owner, D start, D end )
{
	UB	kind = ( cmd & FS_LK_FLOCK ) ? LK_FLOCK : ( cmd & FS_LK_OFD ) ? LK_OFD : LK_REC;
	INT	how = cmd & 0x0F;
	UB	type = (UB)lk->type;
	FSNODE	*n;
	FSLK	*b, **list;
	FSWAITLK me;
	T_FSWAITER w;
	BOOL	waiting = FALSE, first = TRUE;
	ER	er;

	er = lk_init();
	if ( er < E_OK ) {
		return EX_NOLCK;
	}
	if ( kind == LK_REC && owner <= 0 ) {
		return EX_INVAL;		/* the kernel's descriptors have no process */
	}
	me.pid = owner;
	me.blocker = 0;
	me.next = NULL;

	lock();
	if ( how == FS_LK_GET ) {
		n = node_of(m, ino, FALSE);
		b = ( n != NULL ) ? blocker_of(n->rec, kind, owner, f, type, start, end) : NULL;
		if ( b == NULL ) {
			lk->type = FS_LK_UNLCK;
		} else {
			lk->type = b->type;
			lk->start = b->start;
			lk->len = ( b->end == LK_END ) ? 0 : b->end - b->start + 1;
			lk->pid = ( b->kind == LK_REC ) ? b->pid : -1;
		}
		unlock();
		return EX_OK;
	}

	n = node_of(m, ino, type != FS_LK_UNLCK);
	if ( n == NULL ) {
		unlock();
		return ( type == FS_LK_UNLCK ) ? EX_OK : EX_NOLCK;
	}
	list = ( kind == LK_FLOCK ) ? &n->fl : &n->rec;

	if ( kind == LK_FLOCK ) {
		FSLK	*l, **lp;

		/* a change of an open file's flock lock: the old one goes first, as a separate step */
		for ( lp = list; ( l = *lp ) != NULL; lp = &l->next ) {
			if ( l->f == f ) break;
		}
		if ( l != NULL ) {
			if ( l->type == type ) {
				unlock();
				return EX_OK;
			}
			*lp = l->next;
			lk_free(l);
			knl_fs_wake_q(&n->wq);
		}
		if ( type == FS_LK_UNLCK ) {
			node_settle(n);
			unlock();
			return EX_OK;
		}
	}

	n->waiters++;				/* the node stays while this call works on it */
	for ( ;; ) {
		b = ( type == FS_LK_UNLCK ) ? NULL : blocker_of(*list, kind, owner, f, type, start, end);
		if ( b == NULL ) {
			er = range_set(list, kind, owner, f, type, start, end);
			if ( er >= EX_OK ) knl_fs_wake_q(&n->wq);
			break;
		}
		if ( how != FS_LK_WAIT ) {
			er = EX_AGAIN;
			break;
		}
		if ( kind == LK_REC ) {
			if ( b->kind == LK_REC && would_deadlock(owner, b->pid) ) {
				er = EX_DEADLK;
				break;
			}
			me.blocker = ( b->kind == LK_REC ) ? b->pid : 0;
			if ( !waiting ) {
				me.next = lk_waits;
				lk_waits = &me;
			}
		}
		if ( !waiting ) {
			unlock();
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				lock();
				er = EX_NOMEM;
				break;
			}
			waiting = TRUE;
			lock();
		}
		if ( first ) {
			/* on the queue, then looked at again: a change meanwhile is not missed */
			knl_fs_wait_arm(&w);
			(void)knl_fs_wait_add(&w, &n->wq);
			first = FALSE;
			continue;
		}
		unlock();
		er = knl_fs_wait(&w, 0);
		lock();
		if ( er == EX_INTR ) {
			break;
		}
		knl_fs_wait_arm(&w);
	}
	if ( waiting && kind == LK_REC ) wait_unlink(&me);
	unlock();
	if ( waiting ) knl_fs_wait_end(&w);
	lock();
	n->waiters--;
	node_settle(n);
	unlock();
	return er;
}

/*
 * A descriptor of process pid was closed: its record locks on the file
 * go, whichever open file they were set through
 */
EXPORT void knl_fslk_close( void *m, UD ino, ID pid )
{
	FSNODE	*n;

	if ( pid <= 0 || __atomic_load_n(&lk_nnode, __ATOMIC_ACQUIRE) == 0 ) {
		return;
	}
	lock();
	n = node_of(m, ino, FALSE);
	if ( n != NULL ) {
		FSLK	*l, **lp;
		BOOL	gone = FALSE;

		for ( lp = &n->rec; ( l = *lp ) != NULL; ) {
			if ( l->kind == LK_REC && l->pid == pid ) {
				*lp = l->next;
				lk_free(l);
				gone = TRUE;
			} else {
				lp = &l->next;
			}
		}
		if ( gone ) knl_fs_wake_q(&n->wq);
		node_settle(n);
	}
	unlock();
}

/* The open file f is closed: its record locks of FS_LK_OFD and its flock lock go */
EXPORT void knl_fslk_last( void *m, UD ino, T_FILE *f )
{
	FSNODE	*n;

	if ( __atomic_load_n(&lk_nnode, __ATOMIC_ACQUIRE) == 0 ) {
		return;
	}
	lock();
	n = node_of(m, ino, FALSE);
	if ( n != NULL ) {
		FSLK	*l, **lp, **lists[2];
		BOOL	gone = FALSE;
		INT	i;

		lists[0] = &n->rec;
		lists[1] = &n->fl;
		for ( i = 0; i < 2; i++ ) {
			for ( lp = lists[i]; ( l = *lp ) != NULL; ) {
				if ( l->kind != LK_REC && l->f == f ) {
					*lp = l->next;
					lk_free(l);
					gone = TRUE;
				} else {
					lp = &l->next;
				}
			}
		}
		if ( gone ) knl_fs_wake_q(&n->wq);
		node_settle(n);
	}
	unlock();
}

/* How many locks there are now (the tests) */
EXPORT INT knl_fslk_count( void )
{
	return __atomic_load_n(&lk_count, __ATOMIC_ACQUIRE);
}
