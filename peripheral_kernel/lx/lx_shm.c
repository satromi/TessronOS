/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_shm.c
 *	MAP_SHARED of a Linux process (design 5.10.17)
 *
 *	What a process maps with MAP_SHARED is a segment: memory the kernel
 *	holds as an object of the memory manager (obj/obmem.c), one record
 *	in the shared window. The window is at the same address in every
 *	process, so the processes that map a segment see the same pages at
 *	the same address, and a futex in it is the same futex in all of them
 *	(lx_thr.c).
 *
 *	A segment of a file is a stretch of the file, found by the file (its
 *	mount and number in the file layer) and the stretch: a second
 *	mapping of the same stretch, by this process or another, is the same
 *	segment. The kernel keeps a descriptor of its own of the open file
 *	the first mapping was made through, and writes the pages that differ
 *	from the file back through it: at msync, at munmap, and as the
 *	process ends or calls execve. A read of the file through a
 *	descriptor of a Linux process writes the segments back first, and a
 *	write is copied into them, so that read and write see what the
 *	mappings hold, as Linux's page cache makes them. What is past the end
 *	of the file is never written back.
 *
 *	An anonymous MAP_SHARED is a segment of no file, shared with the
 *	children the process forks.
 *
 *	A process's mapping of a segment is a view. A child the process
 *	forks has its views, mapped into its space by its parent once
 *	knl_prc_fork returns, or by the child itself as it first touches one
 *	(knl_lx_shm_fill). The record keeps its address as long as one
 *	process has it mapped: a view going while others are not mapped yet
 *	maps them first.
 *
 *	shm_mtx is held only around the lists: the memory manager's mapping
 *	takes the process table's lock, which is held as fork copies the
 *	views. The file is read and written with it not held.
 */

#include "lx/lx.h"
#include <ts/fs.h>
#include <ts/proc.h>

IMPORT INT  knl_obmem_kref_new( UD size );
IMPORT void knl_obmem_kref_drop( INT h );
IMPORT ER   knl_obmem_kref_map( INT h, ID pid, BOOL write, UBINT *p_va );
IMPORT ER   knl_obmem_kref_unmap( INT h, ID pid );
IMPORT ER   knl_obmem_kref_rw( INT h, UD off, void *buf, SZ n, BOOL in );

#define LPROT_WRITE	0x2

/* The segments a read or write of a file looks at in one go */
#define SHM_TOUCH	16

typedef struct lxseg {
	struct lxseg	*next;
	INT		h;		/* its object, the kernel's key */
	UD		len;		/* bytes, whole pages */
	UBINT		va;		/* its address in the window, 0 until it is first mapped */
	void		*m;		/* the file: its mount and number (lk_key of fs.c), NULL none */
	UD		ino;
	D		off;		/* where in the file it starts */
	INT		fh;		/* the kernel's descriptor of the file, -1 none */
	BOOL		fw;		/* fh may be written */
	INT		refs;		/* views and the calls at work on it */
} LXSEG;

typedef struct lxview {
	struct lxview	*next;
	ID		pid;		/* the process whose space it is in */
	LXSEG		*s;
	INT		n;		/* mmap calls it stands for, each undone by a munmap */
	BOOL		write;
	BOOL		mapped;		/* in the space yet, or taken to be mapped */
	BOOL		busy;		/* taken: being mapped by a call now, whose end the faults wait for */
} LXVIEW;

LOCAL LXSEG	*seg_list = NULL;
LOCAL LXVIEW	*view_list = NULL;
LOCAL ID	shm_mtx = 0;
LOCAL volatile INT shm_state = 0;	/* 0 none, 1 being made, 2 ready */
LOCAL volatile INT shm_nfile = 0;	/* segments of files there are */

LOCAL BOOL shm_ready( void )
{
	T_CMTX	cm;
	INT	z = 0;

	if ( __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) == 2 ) {
		return TRUE;
	}
	if ( __atomic_compare_exchange_n(&shm_state, &z, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		shm_mtx = tk_cre_mtx(&cm);
		__atomic_store_n(&shm_state, ( shm_mtx > 0 ) ? 2 : 0, __ATOMIC_RELEASE);
		return ( shm_mtx > 0 );
	}
	while ( __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) == 1 ) {
		tk_dly_tsk(1);
	}
	return __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) == 2;
}

#define LOCK()		tk_loc_mtx(shm_mtx, TMO_FEVR)
#define UNLOCK()	tk_unl_mtx(shm_mtx)

/* ---------------------------------------------------------------- the file */

LOCAL BOOL same( CONST UB *a, CONST UB *b, UD n )
{
	UD	i;

	for ( i = 0; i < n && a[i] == b[i]; i++ ) ;
	return ( i == n );
}

/* The file's size, or -1 */
LOCAL D file_size( INT fh )
{
	T_FSTAT	st;

	return ( fs_fstat(fh, &st) >= EX_OK ) ? (D)st.size : -1;
}

/*
 * The segment's bytes [from, to) written back to the file where they
 * differ from it, a page at a time, never past the file's end. The
 * caller holds the segment.
 */
LOCAL void seg_flush( LXSEG *s, UD from, UD to )
{
	UB	*a, *b;
	D	fsz;
	UD	p, n;
	INT	got;

	if ( s->fh < 0 || !s->fw ) {
		return;
	}
	fsz = file_size(s->fh);
	if ( fsz <= s->off ) {
		return;
	}
	if ( to > s->len ) to = s->len;
	if ( (D)to > fsz - s->off ) to = (UD)( fsz - s->off );
	if ( from >= to ) {
		return;
	}
	a = (UB *)Kmalloc(PAGE_SIZE * 2);
	if ( a == NULL ) {
		return;
	}
	b = a + PAGE_SIZE;
	for ( p = from & ~(UD)( PAGE_SIZE - 1 ); p < to; p += PAGE_SIZE ) {
		UD	lo = ( p < from ) ? from : p;

		n = ( p + PAGE_SIZE < to ) ? p + PAGE_SIZE - lo : to - lo;
		if ( knl_obmem_kref_rw(s->h, lo, a, (SZ)n, FALSE) < E_OK ) break;
		got = fs_pread(s->fh, b, (SZ)n, s->off + (D)lo);
		if ( got == (INT)n && same(a, b, n) ) continue;
		(void)fs_pwrite(s->fh, a, (SZ)n, s->off + (D)lo);
	}
	Kfree(a);
}

/* The file's bytes [from, to) of the segment read into it (from the kernel's descriptor) */
LOCAL void seg_load( LXSEG *s, UD from, UD to )
{
	UB	*a;
	UD	p, n;
	INT	got;

	if ( s->fh < 0 ) {
		return;
	}
	if ( to > s->len ) to = s->len;
	a = (UB *)Kmalloc(PAGE_SIZE);
	if ( a == NULL ) {
		return;
	}
	for ( p = from; p < to; p += n ) {
		n = ( to - p > PAGE_SIZE ) ? PAGE_SIZE : to - p;
		got = fs_pread(s->fh, a, (SZ)n, s->off + (D)p);
		if ( got <= 0 ) break;		/* the end of the file: the rest stays as it is */
		(void)knl_obmem_kref_rw(s->h, p, a, (SZ)got, TRUE);
		if ( (UD)got < n ) break;
	}
	Kfree(a);
}

/* ---------------------------------------------------------------- segments and views */

/* A segment let go of: the last one writes it back and lets the memory and the file go */
LOCAL void seg_put( LXSEG *s )
{
	LXSEG	**pp;
	BOOL	last;

	LOCK();
	last = ( --s->refs == 0 );
	if ( last ) {
		for ( pp = &seg_list; *pp != NULL && *pp != s; pp = &(*pp)->next ) ;
		if ( *pp != NULL ) *pp = s->next;
		if ( s->m != NULL ) __atomic_sub_fetch(&shm_nfile, 1, __ATOMIC_RELAXED);
	}
	UNLOCK();
	if ( !last ) {
		return;
	}
	seg_flush(s, 0, s->len);
	if ( s->fh >= 0 ) (void)knl_fs_close_as(s->fh, 0);
	knl_obmem_kref_drop(s->h);
	Kfree(s);
}

/* The view of process pid that va is in, or NULL. Under the lock. */
LOCAL LXVIEW *view_at( ID pid, UBINT va )
{
	LXVIEW	*v;

	for ( v = view_list; v != NULL; v = v->next ) {
		if ( v->pid == pid && v->s->va != 0 && va >= v->s->va && va < v->s->va + v->s->len ) {
			return v;
		}
	}
	return NULL;
}

LOCAL LXVIEW *view_of( ID pid, LXSEG *s )
{
	LXVIEW	*v;

	for ( v = view_list; v != NULL && !( v->pid == pid && v->s == s ); v = v->next ) ;
	return v;
}

LOCAL void view_unlink( LXVIEW *v )
{
	LXVIEW	**pp;

	for ( pp = &view_list; *pp != NULL && *pp != v; pp = &(*pp)->next ) ;
	if ( *pp != NULL ) *pp = v->next;
}

/*
 * The view of s of process pid taken to be mapped (mapped and busy)
 * mapped (er E_OK) or not: the faults waiting for it go on. A view
 * gone meanwhile (unmapped by another thread of the process before
 * this mapped it) is taken out of the space again.
 */
LOCAL void view_taken( ID pid, LXSEG *s, ER er )
{
	LXVIEW	*v;

	LOCK();
	v = view_of(pid, s);
	if ( v != NULL ) {
		v->busy = FALSE;
		if ( er < E_OK ) v->mapped = FALSE;
	}
	UNLOCK();
	if ( v == NULL && er >= E_OK ) {
		(void)knl_obmem_kref_unmap(s->h, pid);
	}
}

/*
 * The views of s not mapped yet mapped, so that the record keeps its
 * address once the caller's goes: before a view of s is unmapped. The
 * caller holds s.
 */
LOCAL void seg_keep( LXSEG *s, ID but )
{
	LXVIEW	*v;
	ID	pid;
	BOOL	w = FALSE;
	ER	er;

	for ( ;; ) {
		pid = 0;
		LOCK();
		for ( v = view_list; v != NULL; v = v->next ) {
			if ( v->s == s && !v->mapped && v->pid != but ) {
				pid = v->pid;
				w = v->write;
				v->mapped = TRUE;	/* taken: another round does not map it again */
				v->busy = TRUE;
				break;
			}
		}
		UNLOCK();
		if ( pid == 0 ) {
			return;
		}
		er = knl_obmem_kref_map(s->h, pid, w, NULL);
		view_taken(pid, s, er);
		if ( er < E_OK ) {
			return;
		}
	}
}

/* A view gone: out of its space, and its segment let go of */
LOCAL void view_drop( LXVIEW *v )
{
	LXSEG	*s = v->s;

	if ( v->mapped ) {
		seg_flush(s, 0, s->len);
		seg_keep(s, v->pid);
		(void)knl_obmem_kref_unmap(s->h, v->pid);
	}
	Kfree(v);
	seg_put(s);
}

/*
 * s, held by the caller (one reference, which the view takes over or
 * is let go), mapped into process pid: its address in the window
 */
LOCAL BINT view_make( LXSEG *s, ID pid, BOOL write )
{
	LXVIEW	*v, *nv;
	UBINT	va = 0;
	ER	er;

	nv = (LXVIEW *)Kmalloc(sizeof(LXVIEW));
	if ( nv == NULL ) {
		seg_put(s);
		return -LX_ENOMEM;
	}
	er = knl_obmem_kref_map(s->h, pid, write, &va);
	if ( er < E_OK ) {
		Kfree(nv);
		seg_put(s);
		return -LX_ENOMEM;
	}
	LOCK();
	if ( s->va == 0 ) s->va = va;
	v = view_of(pid, s);
	if ( v != NULL ) {
		v->n++;
		v->mapped = TRUE;
		if ( write ) v->write = TRUE;
		s->refs--;			/* the view holds it already */
	} else {
		nv->pid = pid;
		nv->s = s;
		nv->n = 1;
		nv->write = write;
		nv->mapped = TRUE;
		nv->busy = FALSE;
		nv->next = view_list;
		view_list = nv;
		nv = NULL;
	}
	UNLOCK();
	if ( nv != NULL ) Kfree(nv);
	return (BINT)va;
}

/* ---------------------------------------------------------------- mmap, munmap, msync */

/*
 * mmap with MAP_SHARED: of the file of fd, or (anon) of no file. len and
 * off are whole pages. The address, or -errno.
 */
EXPORT BINT knl_lx_shm_mmap( UD fd, UD len, UD prot, UD off, BOOL anon )
{
	ID	pid = ts_get_pid();
	BOOL	write = (BOOL)( ( prot & LPROT_WRITE ) != 0 );
	LXSEG	*s, *ns;
	INT	fh = -1, acc = 0, h;
	void	*m = NULL;
	UD	ino = 0;
	T_FSTAT	st;
	BINT	r;

	if ( !shm_ready() ) {
		return -LX_ENOMEM;
	}
	if ( !anon ) {
		fh = knl_lx_fd_kdup(fd);
		if ( fh < 0 ) {
			return fh;
		}
		acc = fs_fcntl(fh, FS_F_GETFL, 0);
		if ( fs_fstat(fh, &st) < EX_OK || ( st.mode & FS_IFMT ) != FS_IFREG ) {
			(void)knl_fs_close_as(fh, 0);
			return -LX_ENODEV;	/* a pipe, a directory, a device: nothing to map */
		}
		if ( acc < 0 || ( acc & FS_O_ACCMODE ) == FS_O_WRONLY
		  || ( write && ( acc & FS_O_ACCMODE ) != FS_O_RDWR ) ) {
			(void)knl_fs_close_as(fh, 0);
			return -LX_EACCES;
		}
		(void)knl_fs_fd_ino(fh, &m, &ino);

		/* the segment of the same stretch of the file, when there is one */
		LOCK();
		for ( s = seg_list; s != NULL; s = s->next ) {
			if ( s->m == m && s->ino == ino && s->off <= (D)off && (D)( off + len ) <= s->off + (D)s->len ) {
				break;
			}
		}
		if ( s != NULL ) {
			s->refs++;
			if ( write && !s->fw ) {
				/* written back through a descriptor that may write */
				h = s->fh;
				s->fh = fh;
				s->fw = TRUE;
				fh = h;
			}
		}
		UNLOCK();
		if ( s != NULL ) {
			if ( fh >= 0 ) (void)knl_fs_close_as(fh, 0);
			r = view_make(s, pid, write);
			return ( r < 0 ) ? r : r + (BINT)( (D)off - s->off );
		}
	}

	ns = (LXSEG *)Kmalloc(sizeof(LXSEG));
	if ( ns == NULL ) {
		if ( fh >= 0 ) (void)knl_fs_close_as(fh, 0);
		return -LX_ENOMEM;
	}
	knl_memset(ns, 0, sizeof(*ns));
	ns->h = knl_obmem_kref_new(len);
	if ( ns->h < E_OK ) {
		Kfree(ns);
		if ( fh >= 0 ) (void)knl_fs_close_as(fh, 0);
		return -LX_ENOMEM;
	}
	ns->len = len;
	ns->m = m;
	ns->ino = ino;
	ns->off = (D)off;
	ns->fh = fh;
	ns->fw = (BOOL)( !anon && ( acc & FS_O_ACCMODE ) == FS_O_RDWR );
	ns->refs = 1;
	seg_load(ns, 0, len);
	LOCK();
	ns->next = seg_list;
	seg_list = ns;
	if ( m != NULL ) __atomic_add_fetch(&shm_nfile, 1, __ATOMIC_RELAXED);
	UNLOCK();
	return view_make(ns, pid, write);
}

/* munmap of [addr, addr + len) of the window: TRUE when a view of the caller's is there */
EXPORT BOOL knl_lx_shm_munmap( UD addr, UD len )
{
	ID	pid = ts_get_pid();
	LXVIEW	*v;
	BOOL	gone = FALSE;

	(void)len;
	if ( addr < SHM_WINDOW_BASE || addr >= SHM_WINDOW_END || !shm_ready() ) {
		return FALSE;
	}
	LOCK();
	v = view_at(pid, (UBINT)addr);
	if ( v != NULL && --v->n <= 0 ) {
		view_unlink(v);
		gone = TRUE;
	}
	UNLOCK();
	if ( gone ) {
		view_drop(v);
	}
	return ( v != NULL );
}

#define LMS_ASYNC	1
#define LMS_INVALIDATE	2
#define LMS_SYNC	4

EXPORT BINT lx_msync( UD addr, UD len, UD flags, UD a3, UD a4, UD a5 )
{
	ID	pid = ts_get_pid();
	LXVIEW	*v;
	LXSEG	*s = NULL;
	UD	from;

	if ( ( addr & ( PAGE_SIZE - 1 ) ) != 0 || ( flags & ~(UD)( LMS_ASYNC | LMS_INVALIDATE | LMS_SYNC ) ) != 0
	  || ( flags & ( LMS_ASYNC | LMS_SYNC ) ) == ( LMS_ASYNC | LMS_SYNC ) ) {
		return -LX_EINVAL;
	}
	if ( addr < SHM_WINDOW_BASE || addr >= SHM_WINDOW_END || !shm_ready() ) {
		/* a private mapping, or the process's own memory: nothing to write back */
		return knl_lx_uok(addr, (SZ)( ( len > 0 ) ? 1 : 0 ), FALSE) ? 0 : -LX_ENOMEM;
	}
	LOCK();
	v = view_at(pid, (UBINT)addr);
	if ( v != NULL ) {
		s = v->s;
		s->refs++;
	}
	UNLOCK();
	if ( s == NULL ) {
		return -LX_ENOMEM;
	}
	from = addr - s->va;
	seg_flush(s, from, from + len);
	if ( ( flags & LMS_SYNC ) != 0 && s->fh >= 0 ) {
		(void)fs_fsync(s->fh);
	}
	seg_put(s);
	return 0;
}

/* ---------------------------------------------------------------- reads and writes of the file */

/* Whether there is a segment of a file at all: the reads and writes look no further when not */
EXPORT BOOL knl_lx_shm_files( void )
{
	return ( __atomic_load_n(&shm_nfile, __ATOMIC_RELAXED) > 0 );
}

/*
 * A read of len bytes at pos of the file of descriptor h about to be
 * made (wrote FALSE): the segments of that stretch written back first.
 * A write of them made (wrote TRUE): copied into the segments.
 */
EXPORT void knl_lx_shm_rw( INT h, D pos, UD len, BOOL wrote )
{
	LXSEG	*s, *got[SHM_TOUCH];
	void	*m = NULL;
	UD	ino = 0, from, to;
	INT	n = 0, i;

	if ( !knl_lx_shm_files() || pos < 0 || len == 0 || !knl_fs_fd_ino(h, &m, &ino) ) {
		return;
	}
	LOCK();
	for ( s = seg_list; s != NULL && n < SHM_TOUCH; s = s->next ) {
		if ( s->m == m && s->ino == ino && pos < s->off + (D)s->len && pos + (D)len > s->off ) {
			s->refs++;
			got[n++] = s;
		}
	}
	UNLOCK();
	for ( i = 0; i < n; i++ ) {
		s = got[i];
		from = ( pos > s->off ) ? (UD)( pos - s->off ) : 0;
		to = (UD)( pos + (D)len - s->off );
		if ( wrote ) {
			seg_load(s, from, to);
		} else {
			seg_flush(s, from, to);
		}
		seg_put(s);
	}
}

/* ---------------------------------------------------------------- processes */

/*
 * A fork: the views of the calling process are the child's too, not in
 * its space yet. Under the process table's lock (knl_lx_prc_fork):
 * nothing here maps.
 */
EXPORT ER knl_lx_shm_fork( ID from, ID to )
{
	LXVIEW	*v, *nv, *add = NULL;
	ER	er = E_OK;

	if ( __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) != 2 ) {
		return E_OK;			/* no segment was ever made */
	}
	LOCK();
	for ( v = view_list; v != NULL; v = v->next ) {
		if ( v->pid != from ) continue;
		nv = (LXVIEW *)Kmalloc(sizeof(LXVIEW));
		if ( nv == NULL ) {
			er = E_NOMEM;
			break;
		}
		*nv = *v;
		nv->pid = to;
		nv->mapped = FALSE;
		nv->busy = FALSE;
		nv->s->refs++;
		nv->next = add;
		add = nv;
	}
	if ( er >= E_OK ) {
		while ( add != NULL ) {
			nv = add->next;
			add->next = view_list;
			view_list = add;
			add = nv;
		}
	} else {
		while ( add != NULL ) {
			nv = add->next;
			add->s->refs--;		/* the caller still holds each */
			Kfree(add);
			add = nv;
		}
	}
	UNLOCK();
	return er;
}

/* The views of process pid not in its space yet mapped into it: the parent, once fork returns */
EXPORT void knl_lx_shm_fork_map( ID pid )
{
	LXVIEW	*v;
	LXSEG	*s;
	BOOL	w = FALSE;
	ER	er;

	if ( __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) != 2 ) {
		return;
	}
	for ( ;; ) {
		s = NULL;
		LOCK();
		for ( v = view_list; v != NULL; v = v->next ) {
			if ( v->pid == pid && !v->mapped ) {
				s = v->s;
				s->refs++;
				w = v->write;
				v->mapped = TRUE;
				v->busy = TRUE;
				break;
			}
		}
		UNLOCK();
		if ( s == NULL ) {
			return;
		}
		er = knl_obmem_kref_map(s->h, pid, w, NULL);
		view_taken(pid, s, er);		/* not mapped: the child maps it as it touches it */
		seg_put(s);
		if ( er < E_OK ) {
			return;
		}
	}
}

/*
 * A page of the window that the calling process touched and that is
 * not in its space: a view of its own not mapped yet mapped. A view
 * another call is mapping now (the parent as fork returns, another
 * thread) is waited for. TRUE when the access may be made again; FALSE
 * when va is no view's of the process or its view was in the space
 * already. The view may have been mapped after the fault looked at the
 * page table, so the callers (knl_lx_fault, knl_prc_user_ok) read the
 * page table again before taking the fault as the program's own.
 */
EXPORT BOOL knl_lx_shm_fill( UBINT va )
{
	ID	pid = ts_get_pid();
	LXVIEW	*v;
	LXSEG	*s = NULL;
	BOOL	w = FALSE, waited = FALSE, found;
	ER	er;

	if ( va < SHM_WINDOW_BASE || va >= SHM_WINDOW_END
	  || __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) != 2 ) {
		return FALSE;
	}
	for ( ;; ) {
		LOCK();
		v = view_at(pid, va);
		found = ( v != NULL );
		if ( v != NULL && v->busy ) {
			UNLOCK();
			tk_dly_tsk(1);
			waited = TRUE;
			continue;
		}
		if ( v != NULL && !v->mapped ) {
			s = v->s;
			w = v->write;
			s->refs++;
			v->mapped = TRUE;
			v->busy = TRUE;
		}
		UNLOCK();
		break;
	}
	if ( s == NULL ) {
		return ( found && waited );	/* mapped by the call waited for: once more */
	}
	er = knl_obmem_kref_map(s->h, pid, w, NULL);
	view_taken(pid, s, er);
	seg_put(s);
	return ( er >= E_OK );
}

/*
 * Process pid's views all gone, written back first: as it ends, or as
 * execve gives it another image (its space is new then, and what is
 * unmapped there was not there)
 */
EXPORT void knl_lx_shm_end( ID pid )
{
	LXVIEW	*v, **pp;

	if ( pid <= 0 || __atomic_load_n(&shm_state, __ATOMIC_ACQUIRE) != 2 ) {
		return;
	}
	for ( ;; ) {
		LOCK();
		for ( pp = &view_list; *pp != NULL && (*pp)->pid != pid; pp = &(*pp)->next ) ;
		v = *pp;
		if ( v != NULL ) *pp = v->next;
		UNLOCK();
		if ( v == NULL ) {
			return;
		}
		view_drop(v);
	}
}
