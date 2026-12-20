/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pipefs.c
 *	Pipes (design 5.8.2).
 *
 *	A pipe is a ring of PIPE_SIZE bytes in the kernel's memory with two
 *	open files of the file layer, the end that reads and the end that
 *	writes (knl_fs_pipe_as makes them). Each end may have many
 *	descriptors, in many processes; the layer closes an end when its
 *	last descriptor goes, and the pipe goes with its second end.
 *
 *	A read waits while the ring is empty and some end writes; with no
 *	end that writes it answers 0, the end of the file. A write waits for
 *	room, puts in what fits and waits again until all is in; with no end
 *	that reads it answers EX_PIPE and the writer is sent SIGPIPE. A write
 *	of at most PIPE_BUF bytes goes in whole or not at all, so that lines
 *	written by several processes do not mix. With FS_O_NONBLOCK neither
 *	waits (EX_AGAIN). A wait is on the pipe's wait queue, put on it
 *	before the ring is looked at (design 7.2, waits); whatever changes
 *	the ring or its ends wakes that queue only. A signal or the end of
 *	the process stops a wait (EX_INTR).
 *
 *	A FIFO (design 7.2, FIFOs) is a pipe with a name: an object of the
 *	file's form marked as one (objfs.c). The pipe is made as the object
 *	is first opened and kept by its object's UUID while any open file of
 *	it is open, so that every process that opens the name shares it; it
 *	goes, with whatever was not read, when the last is closed, as on
 *	Linux. An open file of it is an end that reads, writes or both
 *	(O_RDWR), and becomes an open file of the pipes' mount, the calls
 *	on it this file's. Opening waits as fifo(7) says: for reading, until
 *	a writer is there or has come and gone since; for writing, until a
 *	reader is; FS_O_NONBLOCK opens for reading at once and for writing
 *	only when a reader is there (EX_NXIO otherwise); O_RDWR at once.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include <ts/psx.h>
#include <ts/time.h>
#include <ts/dt.h>
#include <ts/uuid.h>

#define PIPE_SIZE	( 64 * 1024 )
#define PIPE_BUF	512

typedef struct pipe_ {
	UB	*buf;
	UINT	head;			/* where the next byte read is */
	UINT	len;			/* bytes in the ring */
	INT	readers, writers;	/* ends not yet closed */
	UD	ino;
	TS_TIME	mtime;
	T_FSWQ	wq;			/* readers and writers waiting, and fs_poll */
	/* a FIFO: its object, the next in the list, and the opens of each kind so far */
	BOOL	named;
	TS_UUID	uuid;
	struct pipe_ *next;
	UW	ropens, wopens;
} PIPE;

LOCAL ID	pipe_mtxid = 0;
LOCAL UD	pipe_seq = 0;
LOCAL PIPE	*fifo_list = NULL;	/* the FIFOs open now, under pipe_mtxid */

EXPORT ER knl_pipe_init( void )
{
	T_CMTX	c;

	if ( pipe_mtxid > 0 ) {
		return E_OK;
	}
	c.exinf = NULL;
	c.mtxatr = TA_TFIFO;
	pipe_mtxid = tk_cre_mtx(&c);
	return ( pipe_mtxid > 0 ) ? E_OK : (ER)pipe_mtxid;
}

LOCAL ER pipe_lock( void )
{
	if ( pipe_mtxid <= 0 ) {
		return E_OBJ;
	}
	tk_loc_mtx(pipe_mtxid, TMO_FEVR);
	return E_OK;
}

LOCAL void pipe_unlock( void )
{
	tk_unl_mtx(pipe_mtxid);
}

/* An end reads unless it was opened only to write, and writes unless only to read (a FIFO's O_RDWR does both) */
LOCAL BOOL is_reader( CONST T_FILE *f )
{
	return ( ( f->oflags & O_ACCMODE ) != O_WRONLY );
}

LOCAL BOOL is_writer( CONST T_FILE *f )
{
	return ( ( f->oflags & O_ACCMODE ) != O_RDONLY );
}

EXPORT ER knl_pipe_make( T_FILE *rd, T_FILE *wr )
{
	PIPE	*p;
	ER	er;

	p = (PIPE *)Kcalloc(1, sizeof(PIPE));
	if ( p == NULL ) {
		return EX_NOMEM;
	}
	p->buf = (UB *)Kmalloc(PIPE_SIZE);
	if ( p->buf == NULL ) {
		Kfree(p);
		return EX_NOMEM;
	}
	er = pipe_lock();
	if ( er < E_OK ) {
		Kfree(p->buf);
		Kfree(p);
		return EX_NOMEM;
	}
	knl_fs_wq_init(&p->wq);
	p->readers = 1;
	p->writers = 1;
	p->ino = ++pipe_seq;
	(void)dt_gettime(&p->mtime);
	pipe_unlock();
	rd->obj = p;
	wr->obj = p;
	rd->ino = wr->ino = p->ino;
	return EX_OK;
}

LOCAL INT pipe_read( T_FILE *f, void *buf, SZ len )
{
	PIPE	*p = (PIPE *)f->obj;
	UB	*d = (UB *)buf;
	SZ	n, k;
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	INT	r;

	if ( p == NULL || !is_reader(f) ) {
		return EX_BADF;
	}
	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		(void)pipe_lock();
		if ( p->len > 0 ) {
			n = ( len < (SZ)p->len ) ? len : (SZ)p->len;
			k = PIPE_SIZE - p->head;
			if ( k > n ) k = n;
			knl_memcpy(d, p->buf + p->head, (INT)k);
			if ( n > k ) {
				knl_memcpy(d + k, p->buf, (INT)( n - k ));
			}
			p->head = (UINT)( ( p->head + n ) % PIPE_SIZE );
			p->len -= (UINT)n;
			if ( p->len == 0 ) p->head = 0;
			pipe_unlock();
			knl_fs_wake_q(&p->wq);
			r = (INT)n;
			break;
		}
		if ( p->writers == 0 ) {
			pipe_unlock();
			r = 0;
			break;
		}
		pipe_unlock();
		if ( ( f->oflags & FS_O_NONBLOCK ) != 0 ) {
			r = EX_AGAIN;
			break;
		}
		if ( !waiting ) {
			/* on the queue first, then looked at again */
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = EX_NOMEM;
				break;
			}
			(void)knl_fs_wait_add(&w, &p->wq);
			waiting = TRUE;
			continue;
		}
		if ( knl_fs_wait(&w, 0) == EX_INTR ) {
			r = EX_INTR;
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return r;
}

LOCAL INT pipe_write( T_FILE *f, CONST void *buf, SZ len )
{
	PIPE	*p = (PIPE *)f->obj;
	CONST UB *s = (CONST UB *)buf;
	SZ	done = 0, room, n, at, k;
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	INT	r = 0;

	if ( p == NULL || !is_writer(f) ) {
		return EX_BADF;
	}
	while ( done < len ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		(void)pipe_lock();
		if ( p->readers == 0 ) {
			pipe_unlock();
			(void)knl_psx_kill(ts_get_pid(), TS_SIGPIPE);
			r = EX_PIPE;
			break;
		}
		room = PIPE_SIZE - (SZ)p->len;
		n = len - done;
		if ( n > room ) n = room;
		if ( len - done <= PIPE_BUF && n < len - done ) {
			n = 0;				/* a short write goes in whole */
		}
		if ( n > 0 ) {
			at = (SZ)( ( p->head + p->len ) % PIPE_SIZE );
			k = PIPE_SIZE - at;
			if ( k > n ) k = n;
			knl_memcpy(p->buf + at, s + done, (INT)k);
			if ( n > k ) {
				knl_memcpy(p->buf, s + done + k, (INT)( n - k ));
			}
			p->len += (UINT)n;
			done += n;
			(void)dt_gettime(&p->mtime);
		}
		pipe_unlock();
		if ( n > 0 ) {
			knl_fs_wake_q(&p->wq);
			continue;
		}
		if ( ( f->oflags & FS_O_NONBLOCK ) != 0 ) {
			r = EX_AGAIN;
			break;
		}
		if ( !waiting ) {
			/* on the queue first, then looked at again */
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = EX_NOMEM;
				break;
			}
			(void)knl_fs_wait_add(&w, &p->wq);
			waiting = TRUE;
			continue;
		}
		if ( knl_fs_wait(&w, 0) == EX_INTR ) {
			r = EX_INTR;
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return ( done > 0 || r == 0 ) ? (INT)done : r;
}

LOCAL ER pipe_close( T_FILE *f )
{
	PIPE	*p = (PIPE *)f->obj;
	BOOL	gone;

	if ( p == NULL ) {
		return EX_OK;
	}
	(void)pipe_lock();
	if ( is_reader(f) ) p->readers--;
	if ( is_writer(f) ) p->writers--;
	gone = ( p->readers <= 0 && p->writers <= 0 );
	if ( gone && p->named ) {
		PIPE	**pp;

		for ( pp = &fifo_list; *pp != NULL; pp = &(*pp)->next ) {
			if ( *pp == p ) {
				*pp = p->next;
				break;
			}
		}
	}
	pipe_unlock();
	f->obj = NULL;
	if ( gone ) {
		Kfree(p->buf);		/* no end is left, so no waiter holds it */
		Kfree(p);
	} else {
		knl_fs_wake_q(&p->wq);	/* the other end sees one fewer */
	}
	return EX_OK;
}

LOCAL UINT pipe_poll( T_FILE *f, UINT events )
{
	PIPE	*p = (PIPE *)f->obj;
	UINT	r = 0;

	(void)events;
	if ( p == NULL ) {
		return FS_POLL_NVAL;
	}
	(void)pipe_lock();
	if ( is_reader(f) ) {
		if ( p->len > 0 ) r |= FS_POLL_IN;
		if ( p->writers == 0 && ( !p->named || p->wopens > 0 ) ) {
			r |= FS_POLL_IN | FS_POLL_HUP;	/* a FIFO no one has written to yet does not end */
		}
	}
	if ( is_writer(f) ) {
		if ( p->readers == 0 ) {
			r |= FS_POLL_ERR;
		} else if ( PIPE_SIZE - p->len >= PIPE_BUF ) {
			r |= FS_POLL_OUT;
		}
	}
	pipe_unlock();
	return r;
}

/* A waiter of fs_poll put on the pipe's queue */
LOCAL void pipe_pollwait( T_FILE *f, UINT events, struct fs_waiter *w )
{
	PIPE	*p = (PIPE *)f->obj;

	(void)events;
	if ( p != NULL ) (void)knl_fs_wait_add(w, &p->wq);
}

LOCAL ER pipe_fxstat( T_FILE *f, T_FSXSTAT *st )
{
	PIPE	*p = (PIPE *)f->obj;

	if ( p == NULL ) {
		return EX_BADF;
	}
	(void)pipe_lock();
	st->st.mode = FS_IFIFO | 0600;
	st->st.size = p->len;
	st->st.mtime = (UD)p->mtime;
	st->st.ino = p->ino;
	st->blksize = PIPE_BUF;
	pipe_unlock();
	return EX_OK;
}

LOCAL ER pipe_ioctl( T_FILE *f, UINT cmd, void *arg )
{
	PIPE	*p = (PIPE *)f->obj;

	if ( p == NULL ) {
		return EX_BADF;
	}
	if ( cmd == FS_IOC_NREAD ) {
		(void)pipe_lock();
		*(INT *)arg = is_reader(f) ? (INT)p->len : 0;
		pipe_unlock();
		return EX_OK;
	}
	return EX_NOTTY;
}

/* ---------------------------------------------------------------- FIFOs */

IMPORT T_MOUNT *knl_fs_pipe_mount( void );	/* fs.c */

/* The FIFO of object u, made when there is none; NULL without memory. Under the lock */
LOCAL PIPE *fifo_get( CONST TS_UUID *u )
{
	PIPE	*p;

	for ( p = fifo_list; p != NULL; p = p->next ) {
		if ( ts_uuid_cmp(&p->uuid, u) == 0 ) return p;
	}
	p = (PIPE *)Kcalloc(1, sizeof(PIPE));
	if ( p == NULL ) {
		return NULL;
	}
	p->buf = (UB *)Kmalloc(PIPE_SIZE);
	if ( p->buf == NULL ) {
		Kfree(p);
		return NULL;
	}
	knl_fs_wq_init(&p->wq);
	p->named = TRUE;
	p->uuid = *u;
	p->ino = ++pipe_seq;
	(void)dt_gettime(&p->mtime);
	p->next = fifo_list;
	fifo_list = p;
	return p;
}

/*
 * The FIFO object u opened as f with oflags (objfs.c): f becomes an end
 * of its pipe, an open file of the pipes' mount from here on. Waits as
 * the head of this file says; EX_INTR on a signal, EX_NXIO for a write
 * end opened without waiting while no one reads. On an error f holds
 * nothing of the pipe.
 */
EXPORT ER knl_fifo_open( CONST TS_UUID *u, UINT oflags, T_FILE *f )
{
	PIPE	*p;
	UINT	acc = oflags & O_ACCMODE;
	BOOL	rd = ( acc != O_WRONLY ), wr = ( acc != O_RDONLY );
	BOOL	nonblock = ( ( oflags & FS_O_NONBLOCK ) != 0 );
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	UW	since;
	ER	er = EX_OK;

	if ( pipe_lock() < E_OK ) {
		return EX_NOMEM;
	}
	p = fifo_get(u);
	if ( p == NULL ) {
		pipe_unlock();
		return EX_NOMEM;
	}
	if ( !rd && p->readers == 0 && nonblock ) {
		/* a writer that does not wait: someone must read already */
		BOOL	gone = ( p->readers <= 0 && p->writers <= 0 );

		if ( gone ) {
			fifo_list = p->next;	/* just made, first in the list */
			pipe_unlock();
			Kfree(p->buf);
			Kfree(p);
		} else {
			pipe_unlock();
		}
		return EX_NXIO;
	}
	if ( rd ) { p->readers++; p->ropens++; }
	if ( wr ) { p->writers++; p->wopens++; }
	since = rd ? p->wopens : p->ropens;
	pipe_unlock();
	knl_fs_wake_q(&p->wq);			/* those that wait for this end */

	f->obj = p;
	f->ino = p->ino;
	f->mode = FS_IFIFO;
	f->offset = 0;
	f->size = 0;

	/* the other end waited for: one there now, or one that came (and maybe went) since */
	if ( acc != O_RDWR && !( rd && nonblock ) ) {
		for ( ;; ) {
			BOOL	there;

			if ( waiting ) knl_fs_wait_arm(&w);
			(void)pipe_lock();
			there = rd ? ( p->writers > 0 || p->wopens != since )
				   : ( p->readers > 0 || p->ropens != since );
			pipe_unlock();
			if ( there ) break;
			if ( !waiting ) {
				if ( knl_fs_wait_begin(&w) < E_OK ) {
					er = EX_NOMEM;
					break;
				}
				(void)knl_fs_wait_add(&w, &p->wq);
				waiting = TRUE;
				continue;
			}
			if ( knl_fs_wait(&w, 0) == EX_INTR ) {
				er = EX_INTR;
				break;
			}
		}
		if ( waiting ) knl_fs_wait_end(&w);
	}
	if ( er < EX_OK ) {
		(void)pipe_close(f);		/* the end taken back */
		return er;
	}
	f->mount = knl_fs_pipe_mount();		/* its calls are a pipe's from here */
	return EX_OK;
}

/* Whether f is an end of a FIFO (the pipes' mount, with a name) */
EXPORT BOOL knl_fifo_is( T_FILE *f )
{
	PIPE	*p = (PIPE *)f->obj;

	return ( f->mount == knl_fs_pipe_mount() && p != NULL && p->named );
}

EXPORT CONST T_FIMP knl_fimp_pipe = {
	.name    = "pipe",
	.close   = pipe_close,
	.read    = pipe_read,
	.write   = pipe_write,
	.fxstat  = pipe_fxstat,
	.ioctl   = pipe_ioctl,
	.poll    = pipe_poll,
	.pollwait = pipe_pollwait,
};
