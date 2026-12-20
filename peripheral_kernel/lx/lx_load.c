/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_load.c
 *	A Linux program read into a new space, and the stack it starts
 *	with (design 5.10.3).
 *
 *	The program is mapped where its headers say (ET_EXEC) or at
 *	LX_PIE_BASE (ET_DYN); the interpreter it names (PT_INTERP, the
 *	dynamic linker) at LX_INTERP_BASE, and the first instruction is the
 *	interpreter's. The interpreter's name is looked up as any path of
 *	the process would be. No page of either is read at the load: each
 *	is read from its file the first time the program touches it, or a
 *	call of the program hands it to the kernel (knl_lx_img_fill), as
 *	Linux reads the pages of a mapped file.
 *
 *	The stack is Linux's: from the stack pointer up, argc, the pointers
 *	of argv and a NULL, those of envp and a NULL, the auxiliary vector
 *	ended by AT_NULL, and above them the strings, the platform's name and
 *	16 random bytes (AT_RANDOM). The stack pointer is a multiple of 16.
 *	No vDSO is given (AT_SYSINFO_EHDR): the C library then makes its
 *	calls of the clock as system calls.
 */

#include "lx/lx.h"
#include "sysman/space.h"
#include <ts/proc.h>
#include <ts/psx.h>
#include <ts/time.h>
#include <ts/dlog.h>
#include <ts/umem.h>

#define LX_PIE_BASE	0x0000055555550000ULL	/* an ET_DYN program */
#define LX_INTERP_BASE	0x00000F0000000000ULL	/* its interpreter: below the reservations (TS_MEM_BASE) */

#define AT_NULL		0
#define AT_PHDR		3
#define AT_PHENT	4
#define AT_PHNUM	5
#define AT_PAGESZ	6
#define AT_BASE		7
#define AT_FLAGS	8
#define AT_ENTRY	9
#define AT_UID		11
#define AT_EUID		12
#define AT_GID		13
#define AT_EGID		14
#define AT_PLATFORM	15
#define AT_HWCAP	16
#define AT_CLKTCK	17
#define AT_SECURE	23
#define AT_RANDOM	25
#define AT_HWCAP2	26
#define AT_EXECFN	31
#define AT_MINSIGSTKSZ	51

#define LX_AUXV_MAX	24

/*
 * Pages mapped at a fault besides the one touched: those of the aligned
 * window of this many (64KB) around it that are of the same segment
 * and read already. A program's pages are mostly touched near each
 * other, so one fault stands for many.
 */
#define LX_FAULT_AROUND	16

/*
 * Readahead: a fault on a page no process read yet reads, with as few
 * reads of the file as there are runs of pages not read, the aligned
 * window of LX_FAULT_AROUND and the map's window of pages from the page
 * on (LXMAP.ra). The pages read besides the one touched are marked
 * (SLOT_RA) until a process maps them, which counts them as used. A
 * fault on a marked page reads the next window past what is read at
 * once, so that a program going through its pages meets them read; the
 * window grows, twice as large up to LX_RA_MAX, while half or more of
 * what was read ahead is used. A miss after less than a quarter of it
 * was used shows the pages are touched at places in no order: the
 * window shrinks, down to LX_RA_MIN. A read of the file is at most
 * LX_RA_CHUNK pages, the buffer of the kernel's it goes through.
 */
#define LX_RA_MIN	16
#define LX_RA_INIT	32
#define LX_RA_MAX	256		/* 1MB */
#define LX_RA_CHUNK	64		/* 256KB */

/* A slot's page read ahead and not touched yet by a fault on it: the low bit of its address */
#define SLOT_RA		((UD)1)
#define SLOT_PA(s)	( (s) & ~SLOT_RA )

/* An image whose faults came to this many tells what its pages cost as it is let go */
#define LX_STAT_FAULTS	200

IMPORT UW   knl_ob_chg_serial( CONST TS_UUID *uuid );	/* peripheral_kernel/obj/obname.c */
IMPORT ER   knl_Ishrinker_regist( SZ (*fn)( SZ want ) );	/* kernel/tkernel/memory.c */
IMPORT T_MOUNT *knl_fs_fd_mount( INT fd );		/* peripheral_kernel/fs/fs.c */
IMPORT void knl_fs_keep_regist( BOOL (*has)( T_MOUNT *m ), void (*drop)( T_MOUNT *m, UD ino, BOOL all ) );

/* ---------------------------------------------------------------- the image read as it is touched */

/*
 * A file of a Linux program's image (the program or its interpreter):
 * its loadable segments, the kernel's own descriptor of the file, which
 * the pages are read through when first touched, and the pages read so
 * far. One map serves every process loaded from the same file with the
 * same segments (maps): a page of the file is read once and mapped into
 * each of them. A process holds the map
 * from its load (or fork) to its end.
 *
 * A page read from the file is mapped as a page shared since fork
 * (PTE_SW_COW, and PTE_SW_COWW for a writable segment), the map holding
 * one reference of the frame (PFRAME.refcnt) and every space mapping it
 * one more: the first write to it copies it (knl_space_cow), so a write
 * of one process never reaches the map nor another process. A page
 * beyond the bytes of the file (the bss) is the process's own from the
 * first touch.
 *
 * The cache of pages: when the last process lets a map go, its pages
 * stay, and the next load of the same file finds them. The map then holds no
 * descriptor nor lock; the load that finds it gives it its own. Which
 * file it is, and that the file is as it was, is told
 *  - for an object's record (objfs): by the object's UUID and its change
 *    serial (knl_ob_chg_serial), taken before a page is read and moved on
 *    by every change of the object, through POSIX or through the object
 *    calls of a BTRON application alike;
 *  - for a file of another volume (FAT and the rest): by its mount and
 *    number (T_FILE.ino), the file layer telling each write, truncation,
 *    open with O_TRUNC, unlink and rename of the file, and the mount's
 *    going (keep_drop);
 *  - and for both, by the file's state (same_file) and its segments.
 * A map whose file changed is out of maps at once (stale): no load finds
 * it, and the processes that hold it keep it until their end. The maps no
 * process holds give their pages back, the one let go longest ago first,
 * when memory runs out: the kernel's heap or the pages (lx_shrink, a
 * shrinker of knl_Ishrinker_regist). No count bounds them.
 */
struct lxmap {
	struct lxmap *next;		/* in maps */
	INT	refs;			/* processes holding it */
	INT	fd;			/* owned by the kernel (knl_fs_dup_as); -1 while no process holds it */
	ID	mtx;			/* one read at a time: they move the descriptor's offset; 0 while none holds it */
	T_FSTAT	st;			/* which file, as it was when loaded */
	T_MOUNT	*mnt;			/* the mount the file is on */
	BOOL	obj;			/* an object's record: uuid and ser tell its changes */
	TS_UUID	uuid;
	UW	ser;			/* knl_ob_chg_serial(uuid) before a page was read */
	BOOL	keep;			/* kept when the last process lets it go */
	BOOL	stale;			/* its file changed or went: out of maps, freed as it is let go */
	UD	idle;			/* when the last process let it go (lx_idle_tick), 0 while held */
	UD	npages;			/* frames its slots hold */
	UD	ra;			/* the readahead window, pages */
	UD	ra_last;		/* pages read ahead since the last miss */
	UD	ra_used;		/* of them, mapped into a process since */
	UD	nread, nmap, nfault;	/* pages read from the file, mapped, faults that came */
	UD	nrun;			/* reads of the file of many pages at once (run_chunk) */
	UD	nhit;			/* faults on pages read ahead */
	UD	read_ns;		/* time spent reading them */
	INT	n;
	struct {
		UD	va, memsz, filesz, off;
		UD	attr;		/* the page's entry bits */
		UD	npg;		/* pages holding bytes of the file */
		UD	*pg;		/* their frames' addresses as read (SLOT_RA marked), 0 for not yet */
	} seg[LX_SEG_MAX];
};

LOCAL T_SPLOCK	maps_lock;
LOCAL LXMAP	*maps = NULL;		/* every map held by a process or kept */
LOCAL UD	lx_idle_tick = 0;	/* under maps_lock */
LOCAL UD	lx_drop_ser = 0;	/* changes the file layer told, under maps_lock */
LOCAL INT	lx_cache_on = 0;

/* Whether two states of files are of the same file, unchanged */
LOCAL BOOL same_file( CONST T_FSTAT *a, CONST T_FSTAT *b )
{
	CONST UB *x = (CONST UB *)&a->dev, *y = (CONST UB *)&b->dev;
	UINT	i;

	if ( a->ino != b->ino || a->size != b->size || a->mtime != b->mtime || a->mode != b->mode ) {
		return FALSE;
	}
	for ( i = 0; i < sizeof(a->dev); i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether m is of the file of n, unchanged, with the segments of n (its pages then serve n) */
LOCAL BOOL same_map( CONST LXMAP *m, CONST LXMAP *n )
{
	INT	i;

	if ( m->n != n->n || m->mnt != n->mnt || m->obj != n->obj || !same_file(&m->st, &n->st) ) {
		return FALSE;
	}
	if ( m->obj && ( m->ser != n->ser || ts_uuid_cmp(&m->uuid, &n->uuid) != 0 ) ) {
		return FALSE;
	}
	for ( i = 0; i < m->n; i++ ) {
		if ( m->seg[i].va != n->seg[i].va || m->seg[i].memsz != n->seg[i].memsz
		  || m->seg[i].filesz != n->seg[i].filesz || m->seg[i].off != n->seg[i].off
		  || m->seg[i].attr != n->seg[i].attr ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * A map out of maps freed, with its pages, and its descriptor and lock
 * when it has them. The bytes given back.
 */
LOCAL SZ map_free( LXMAP *m )
{
	SZ	got = (SZ)sizeof(LXMAP);
	INT	i;
	UD	j;

	for ( i = 0; i < m->n; i++ ) {
		for ( j = 0; m->seg[i].pg != NULL && j < m->seg[i].npg; j++ ) {
			if ( m->seg[i].pg[j] != 0 ) {
				knl_upage_put(SLOT_PA(m->seg[i].pg[j]));
				got += PAGE_SIZE;
			}
		}
		if ( m->seg[i].pg != NULL ) {
			Kfree(m->seg[i].pg);
			got += (SZ)( sizeof(UD) * m->seg[i].npg );
		}
	}
	if ( m->fd >= 0 ) (void)fs_close(m->fd);
	if ( m->mtx > 0 ) tk_del_mtx(m->mtx);
	Kfree(m);
	return got;
}

/* m out of maps, under maps_lock */
LOCAL void map_unlink( LXMAP *m )
{
	LXMAP	**pp;

	for ( pp = &maps; *pp != NULL && *pp != m; pp = &(*pp)->next );
	if ( *pp != NULL ) *pp = m->next;
}

/*
 * The maps no process holds, the one let go longest ago first, freed
 * until want bytes are given back: a shrinker of the kernel's heap and of
 * the pages. It waits for nothing: the list's lock is held only to look.
 */
LOCAL SZ lx_shrink( SZ want )
{
	LXMAP	*m, *o;
	SZ	got = 0;
	UINT	im;

	while ( got < want ) {
		ISpinLock(&maps_lock, &im);
		for ( o = NULL, m = maps; m != NULL; m = m->next ) {
			if ( m->refs == 0 && m->idle != 0 && ( o == NULL || m->idle < o->idle ) ) o = m;
		}
		if ( o != NULL ) map_unlink(o);
		ISpinUnlock(&maps_lock, &im);
		if ( o == NULL ) break;
		got += map_free(o);
	}
	return got;
}

/*
 * Whether a map of a file of mount mt is kept by its number: the file
 * layer then tells the changes of mt's files (knl_fs_keep_regist).
 */
LOCAL BOOL keep_has( T_MOUNT *mt )
{
	LXMAP	*m;
	UINT	im;

	ISpinLock(&maps_lock, &im);
	for ( m = maps; m != NULL && !( m->mnt == mt && !m->obj ); m = m->next );
	ISpinUnlock(&maps_lock, &im);
	return ( m != NULL );
}

/*
 * The file numbered ino of mount mt changed or went, or the mount itself
 * goes (all): its maps out of maps; those no process holds freed now,
 * the others as their last process lets them go. Told by the file layer
 * in a task, maybe with its own locks held: nothing of the file layer is
 * called here, a kept map having no descriptor.
 */
LOCAL void keep_drop( T_MOUNT *mt, UD ino, BOOL all )
{
	LXMAP	*m, *nx, *fr = NULL;
	UINT	im;

	ISpinLock(&maps_lock, &im);
	lx_drop_ser++;
	for ( m = maps; m != NULL; m = nx ) {
		nx = m->next;
		if ( m->mnt != mt || !( all || ( !m->obj && m->st.ino == ino ) ) ) continue;
		map_unlink(m);
		m->stale = TRUE;
		if ( m->refs == 0 ) {
			m->next = fr;
			fr = m;
		}
	}
	ISpinUnlock(&maps_lock, &im);
	for ( m = fr; m != NULL; m = nx ) {
		nx = m->next;
		(void)map_free(m);
	}
}

/* The cache asked of the memory and of the file layer, once */
LOCAL void cache_start( void )
{
	INT	off = 0;

	if ( __atomic_compare_exchange_n(&lx_cache_on, &off, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		(void)knl_Ishrinker_regist(lx_shrink);
		knl_fs_keep_regist(keep_has, keep_drop);
	}
}

/* The number objfs gives the file of an object (T_FSTAT.ino) */
LOCAL UD uuid_ino( CONST TS_UUID *u )
{
	UD	h = 1469598103934665603ULL;
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		h = ( h ^ u->b[i] ) * 1099511628211ULL;
	}
	return h & 0x7FFFFFFFFFFFFFFFULL;
}

LOCAL BOOL name_is( CONST char *a, CONST char *b )
{
	while ( *a != '\0' && *a == *b ) {
		a++;
		b++;
	}
	return ( *a == *b );
}

/*
 * What tells m's file and its changes: its mount, and for an object's
 * record the object and its change serial, taken before a page of it is
 * read. A file that is told by neither is not kept.
 */
LOCAL void map_key( LXMAP *m )
{
	m->mnt = knl_fs_fd_mount(m->fd);
	if ( m->mnt == NULL || m->st.size == 0 ) {
		return;
	}
	if ( !name_is(m->mnt->fimp->name, "objfs") ) {
		m->keep = TRUE;
		return;
	}
	/* the object the open file reads, however it was reached: by names or by its UUID */
	if ( knl_objfs_fd_uuid(m->fd, &m->uuid) >= EX_OK && uuid_ino(&m->uuid) == m->st.ino ) {
		m->obj = TRUE;
		m->ser = knl_ob_chg_serial(&m->uuid);
		m->keep = TRUE;
	}
}

/*
 * The map of a file el was loaded from: the one of maps for the same
 * file, unchanged, and segments when there is one, held once more (a
 * kept one taking the descriptor of el and a new lock), else a new one
 * put in maps. The descriptor of el is taken (closed when the map is one
 * there already). NULL when memory runs out.
 */
LOCAL LXMAP *map_new( LXELF *el )
{
	LXMAP	*m, *o;
	T_CMTX	cm;
	UINT	im;
	UD	ser0;
	INT	i;

	cache_start();
	m = (LXMAP *)Kmalloc(sizeof(LXMAP));
	if ( m == NULL ) return NULL;
	knl_memset(m, 0, sizeof(*m));
	m->refs = 1;
	m->fd = el->fd;
	el->fd = -1;
	m->n = el->nseg;
	m->ra = LX_RA_INIT;
	ser0 = __atomic_load_n(&lx_drop_ser, __ATOMIC_ACQUIRE);	/* before the state: a change after it shows */
	if ( fs_fstat(m->fd, &m->st) < E_OK ) {
		m->st.ino = 0;
		m->st.mode = 0;			/* matched by no other: not shared */
	}
	for ( i = 0; i < el->nseg; i++ ) {
		m->seg[i].va = el->seg[i].va;
		m->seg[i].memsz = el->seg[i].memsz;
		m->seg[i].filesz = el->seg[i].filesz;
		m->seg[i].off = el->seg[i].off;
		m->seg[i].attr = ( ( el->seg[i].flags & LX_PF_X ) != 0 ) ? PTE_PAGE_UTEXT
			       : ( ( el->seg[i].flags & LX_PF_W ) != 0 ) ? PTE_PAGE_UDATA : PTE_PAGE_URO;
	}
	if ( m->st.mode != 0 ) {
		map_key(m);
	}
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	m->mtx = tk_cre_mtx(&cm);
	if ( m->mtx <= 0 ) {
		m->mtx = 0;
		(void)map_free(m);
		return NULL;
	}

	if ( m->st.mode != 0 ) {
		LXMAP	*x, *nx, *fr = NULL;

		ISpinLock(&maps_lock, &im);
		for ( o = NULL, x = maps; x != NULL; x = nx ) {
			nx = x->next;
			if ( o == NULL && same_map(x, m) ) {
				o = x;
			} else if ( x->refs == 0 && x->mnt == m->mnt && x->st.ino == m->st.ino
				 && ( !x->obj || knl_ob_chg_serial(&x->uuid) != x->ser ) ) {
				/* a kept one of the file as it was before a change: of no use any more */
				map_unlink(x);
				x->next = fr;
				fr = x;
			}
		}
		if ( o != NULL ) {
			if ( o->refs == 0 ) {
				/* a kept one: the descriptor and the lock of this load are its own now */
				o->fd = m->fd;
				o->mtx = m->mtx;
				o->idle = 0;
				m->fd = -1;
				m->mtx = 0;
			}
			__atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
		}
		ISpinUnlock(&maps_lock, &im);
		for ( x = fr; x != NULL; x = nx ) {
			nx = x->next;
			(void)map_free(x);
		}
		if ( o != NULL ) {
			(void)map_free(m);
			return o;
		}
	}

	for ( i = 0; i < m->n; i++ ) {
		UBINT	s = (UBINT)m->seg[i].va & PAGE_MASK;
		UBINT	e = ( (UBINT)( m->seg[i].va + m->seg[i].filesz ) + PAGE_SIZE - 1 ) & PAGE_MASK;

		if ( m->seg[i].filesz == 0 ) continue;
		m->seg[i].npg = ( e - s ) >> PAGE_SHIFT;
		m->seg[i].pg = (UD *)Kmalloc(sizeof(UD) * m->seg[i].npg);
		if ( m->seg[i].pg == NULL ) {
			(void)map_free(m);
			return NULL;
		}
		knl_memset(m->seg[i].pg, 0, sizeof(UD) * m->seg[i].npg);
	}

	/* two loads of one file at once may both make one: each serves its own processes */
	if ( m->st.mode != 0 ) {
		ISpinLock(&maps_lock, &im);
		if ( lx_drop_ser != ser0 ) {
			m->keep = FALSE;	/* a change told meanwhile may be of this file, before it was in maps */
		}
		m->next = maps;
		maps = m;
		ISpinUnlock(&maps_lock, &im);
	}
	return m;
}

/* What the pages of m cost so far, on the console, for process pid as it ends */
EXPORT void knl_lx_map_tell( ID pid, CONST LXMAP *m )
{
	DLOG(LX, (UB *)"lx: pid %d image of %ld MB: %ld faults, %ld pages read in %ld ms (%ld reads of many, %ld read ahead touched), %ld mapped\n",
		  pid, (D)( m->st.size >> 20 ), (D)m->nfault, (D)m->nread, (D)( m->read_ns / 1000000 ), (D)m->nrun,
		  (D)m->nhit, (D)m->nmap);
}

/*
 * The path that names now the file of lp's program (its image's first
 * map), into out of max: its length, or -errno. What /proc/self/exe
 * says: the program run, not the interpreter that loaded it; a process
 * started from a path has no program object for proc's exe.
 */
EXPORT INT knl_lx_exe_path( LXPRC *lp, char *out, INT max )
{
	LXMAP	*m = ( lp != NULL ) ? lp->map[0] : NULL;
	INT	fd, n;
	ER	er;

	fd = ( m != NULL ) ? __atomic_load_n(&m->fd, __ATOMIC_ACQUIRE) : -1;
	if ( fd < 0 ) return -LX_ENOENT;
	er = fs_fdpath(fd, out, max);
	if ( er < E_OK ) return knl_lx_errno(er);
	if ( out[0] != '/' ) return -LX_ENOENT;
	for ( n = 0; n < max && out[n] != 0; n++ ) ;
	return n;
}

EXPORT void knl_lx_map_hold( LXMAP *m )
{
	if ( m != NULL ) __atomic_add_fetch(&m->refs, 1, __ATOMIC_ACQ_REL);
}

/*
 * One hold of m let go. The count reaches 0 under the list's lock, so a
 * load looking for a map never takes one being freed. The last one keeps
 * the map with its pages when its file is told (keep) and unchanged,
 * closing its descriptor; else frees it. What its faults cost is told
 * and counted anew from there.
 */
EXPORT void knl_lx_map_drop( LXMAP *m )
{
	UD	sz = 0, nf = 0, nr = 0, ns = 0, nrun = 0, nhit = 0, nmap = 0, npg = 0;
	UINT	im;
	BOOL	last, kept = FALSE;
	INT	fd = -1;
	ID	mtx = 0;

	if ( m == NULL ) return;
	ISpinLock(&maps_lock, &im);
	last = ( __atomic_sub_fetch(&m->refs, 1, __ATOMIC_ACQ_REL) == 0 );
	if ( last ) {
		sz = m->st.size;
		nf = m->nfault;
		nr = m->nread;
		ns = m->read_ns;
		nrun = m->nrun;
		nhit = m->nhit;
		nmap = m->nmap;
		npg = m->npages;
		if ( m->keep && !m->stale ) {
			kept = TRUE;
			fd = m->fd;
			mtx = m->mtx;
			m->fd = -1;
			m->mtx = 0;
			m->nfault = m->nread = m->read_ns = m->nrun = m->nhit = m->nmap = 0;
			m->idle = ++lx_idle_tick;
		} else {
			map_unlink(m);
		}
	}
	ISpinUnlock(&maps_lock, &im);
	if ( !last ) return;
	if ( nf >= LX_STAT_FAULTS ) {
		DLOG(LX, (UB *)"lx: image of %ld MB let go%s: %ld faults, %ld pages read in %ld ms (%ld reads of many, %ld read ahead touched), %ld mapped, %ld held\n",
			  (D)( sz >> 20 ), kept ? " and kept" : "", (D)nf, (D)nr, (D)( ns / 1000000 ), (D)nrun,
			  (D)nhit, (D)nmap, (D)npg);
	}
	if ( kept ) {
		if ( fd >= 0 ) (void)fs_close(fd);
		if ( mtx > 0 ) tk_del_mtx(mtx);
	} else {
		(void)map_free(m);
	}
}

/* The first segment of m page pg is of, -1 when none */
LOCAL INT map_seg( CONST LXMAP *m, UBINT pg )
{
	INT	i;

	for ( i = 0; m != NULL && i < m->n; i++ ) {
		UBINT	s = (UBINT)m->seg[i].va & PAGE_MASK;
		UBINT	e = ( (UBINT)( m->seg[i].va + m->seg[i].memsz ) + PAGE_SIZE - 1 ) & PAGE_MASK;

		if ( pg >= s && pg < e ) return i;
	}
	return -1;
}

/*
 * Page pg of m's segments put together in the page at k: each segment's
 * bytes of the file that fall in it, the rest 0 (k is 0 filled). FALSE
 * when the file cannot be read.
 */
LOCAL BOOL map_fill( LXMAP *m, UBINT pg, UB *k )
{
	INT	i, got;
	BOOL	ok = TRUE;

	tk_loc_mtx(m->mtx, TMO_FEVR);
	for ( i = 0; i < m->n && ok; i++ ) {
		UBINT	lo, hi;

		lo = ( pg > (UBINT)m->seg[i].va ) ? pg : (UBINT)m->seg[i].va;
		hi = (UBINT)( m->seg[i].va + m->seg[i].filesz );
		if ( hi > pg + PAGE_SIZE ) hi = pg + PAGE_SIZE;
		if ( lo >= hi ) continue;
		if ( fs_lseek(m->fd, (D)( m->seg[i].off + ( lo - (UBINT)m->seg[i].va ) ), SEEK_SET_) < 0 ) {
			ok = FALSE;
			break;
		}
		got = fs_read(m->fd, k + ( lo - pg ), (SZ)( hi - lo ));
		if ( got < 0 ) ok = FALSE;	/* short at the end of the file: the rest stays 0 */
	}
	tk_unl_mtx(m->mtx);
	return ok;
}

/* A new page holding page pg of m's segments, ready to be run when attr says so; 0 when it fails */
LOCAL UD page_read( LXMAP *m, UBINT pg, UD attr )
{
	PFRAME	*pf;
	UD	pa, t0 = 0, t1 = 0;
	UB	*k;

	pf = knl_alloc_pages(0, ZONE_NORMAL, KAF_ZERO);
	if ( pf == NULL ) return 0;
	pa = knl_pf_to_pa(pf);
	k = (UB *)PA2VA(pa);
	(void)ts_get_mono(&t0);
	if ( !map_fill(m, pg, k) ) {
		knl_free_pages(pf, 0);
		return 0;
	}
	(void)ts_get_mono(&t1);
	__atomic_add_fetch(&m->nread, 1, __ATOMIC_RELAXED);
	__atomic_add_fetch(&m->read_ns, t1 - t0, __ATOMIC_RELAXED);
	if ( PTE_USER_X(attr) ) {
		knl_dcache_clean_pou((UBINT)k, PAGE_SIZE);
		knl_icache_sync((UBINT)k, PAGE_SIZE);
	}
	return pa;
}

/* Whether page pg holds bytes of segment si alone, all of it the file's (read in a run with others) */
LOCAL BOOL page_plain( CONST LXMAP *m, INT si, UBINT pg )
{
	INT	i;

	if ( pg < (UBINT)m->seg[si].va || pg + PAGE_SIZE > (UBINT)( m->seg[si].va + m->seg[si].filesz ) ) {
		return FALSE;
	}
	for ( i = 0; i < m->n; i++ ) {
		if ( i != si && (UBINT)m->seg[i].va < pg + PAGE_SIZE
		  && (UBINT)( m->seg[i].va + m->seg[i].memsz ) > pg ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * The pages j0 .. j1-1 of segment si, none read yet and each plain, read
 * with one read of the file into a buffer of the kernel's and put in
 * their slots, marked as read ahead but for page jf. Pages another
 * process put there meanwhile are kept; anything that fails leaves the
 * slots to be read one at a time. The pages marked.
 */
LOCAL UD run_chunk( LXMAP *m, INT si, UD j0, UD j1, UD jf )
{
	UBINT	s0 = (UBINT)m->seg[si].va & PAGE_MASK;
	UD	pa, j, old, t0 = 0, t1 = 0, nra = 0;
	UB	*buf;
	INT	got, n = 0;
	BOOL	ok;

	buf = (UB *)Kmalloc((SZ)( ( j1 - j0 ) << PAGE_SHIFT ));
	if ( buf == NULL ) return 0;
	(void)ts_get_mono(&t0);
	tk_loc_mtx(m->mtx, TMO_FEVR);
	ok = (BOOL)( fs_lseek(m->fd, (D)( m->seg[si].off + ( s0 + ( j0 << PAGE_SHIFT ) - (UBINT)m->seg[si].va ) ),
			      SEEK_SET_) >= 0 );
	got = ok ? fs_read(m->fd, buf, (SZ)( ( j1 - j0 ) << PAGE_SHIFT )) : -1;
	tk_unl_mtx(m->mtx);
	(void)ts_get_mono(&t1);
	if ( got != (INT)( ( j1 - j0 ) << PAGE_SHIFT ) ) {
		Kfree(buf);
		return 0;
	}
	__atomic_add_fetch(&m->read_ns, t1 - t0, __ATOMIC_RELAXED);
	for ( j = j0; j < j1; j++ ) {
		PFRAME	*pf;
		UB	*k;

		if ( __atomic_load_n(&m->seg[si].pg[j], __ATOMIC_ACQUIRE) != 0 ) continue;
		pf = knl_alloc_pages(0, ZONE_NORMAL, 0);
		if ( pf == NULL ) break;
		pa = knl_pf_to_pa(pf);
		k = (UB *)PA2VA(pa);
		knl_memcpy(k, buf + ( ( j - j0 ) << PAGE_SHIFT ), PAGE_SIZE);
		if ( PTE_USER_X(m->seg[si].attr) ) {
			knl_dcache_clean_pou((UBINT)k, PAGE_SIZE);
			knl_icache_sync((UBINT)k, PAGE_SIZE);
		}
		old = 0;
		if ( __atomic_compare_exchange_n(&m->seg[si].pg[j], &old, ( j == jf ) ? pa : ( pa | SLOT_RA ), FALSE,
						 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			n++;
			if ( j != jf ) nra++;
		} else {
			knl_free_pages(pf, 0);	/* read by another process meanwhile */
		}
	}
	__atomic_add_fetch(&m->nread, (UD)n, __ATOMIC_RELAXED);
	__atomic_add_fetch(&m->npages, (UD)n, __ATOMIC_RELAXED);
	__atomic_add_fetch(&m->nrun, 1, __ATOMIC_RELAXED);
	Kfree(buf);
	return nra;
}

/* Whether page j of segment si may be read in a run: not read yet, and plain */
LOCAL BOOL run_page( CONST LXMAP *m, INT si, UD j )
{
	return ( __atomic_load_n(&m->seg[si].pg[j], __ATOMIC_ACQUIRE) == 0
		 && page_plain(m, si, ( (UBINT)m->seg[si].va & PAGE_MASK ) + ( j << PAGE_SHIFT )) );
}

/*
 * The pages j0 .. j1-1 of segment si not read yet, each run of them read
 * with as few reads of the file as LX_RA_CHUNK allows, marked as read
 * ahead but for page jf (~0 for none). The pages marked.
 */
LOCAL UD run_read( LXMAP *m, INT si, UD j0, UD j1, UD jf )
{
	UD	j, e, nra = 0;

	if ( m->seg[si].pg == NULL ) return 0;
	if ( j1 > m->seg[si].npg ) j1 = m->seg[si].npg;
	for ( j = j0; j < j1; j = e ) {
		if ( !run_page(m, si, j) ) {
			e = j + 1;
			continue;
		}
		for ( e = j + 1; e < j1 && e - j < LX_RA_CHUNK && run_page(m, si, e); e++ );
		nra += run_chunk(m, si, j, e, jf);
	}
	return nra;
}

/*
 * A page read ahead mapped into a process: its mark taken off, and
 * counted as used. Whether it was marked.
 */
LOCAL BOOL ra_take( LXMAP *m, UD *slot )
{
	UD	cur = __atomic_load_n(slot, __ATOMIC_ACQUIRE);

	if ( ( cur & SLOT_RA ) == 0
	  || !__atomic_compare_exchange_n(slot, &cur, SLOT_PA(cur), FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		return FALSE;
	}
	__atomic_add_fetch(&m->ra_used, 1, __ATOMIC_RELAXED);
	return TRUE;
}

/*
 * A fault on page i of segment si, as readahead sees it. A miss (the page
 * not read yet) reads the aligned window and the map's window from i,
 * the window halved first when less than a quarter of what was read
 * ahead since the last miss came to be mapped. A fault on a page read
 * ahead (marked) reads the next window, past the pages read already,
 * twice as large when half or more of what was read ahead was mapped.
 */
LOCAL void readahead( LXMAP *m, INT si, UD i )
{
	UD	*slot = &m->seg[si].pg[i];
	UD	ra = m->ra, base, lim, j, npg = m->seg[si].npg;

	if ( __atomic_load_n(slot, __ATOMIC_ACQUIRE) == 0 ) {
		if ( m->ra_last > 0 && m->ra_used * 4 < m->ra_last && ra > LX_RA_MIN ) {
			ra >>= 1;		/* touched at places in no order */
		}
		m->ra = ra;
		base = i & ~(UD)( LX_FAULT_AROUND - 1 );
		lim = i + ra;
		if ( lim < base + LX_FAULT_AROUND ) lim = base + LX_FAULT_AROUND;
		m->ra_used = 0;
		m->ra_last = run_read(m, si, base, lim, i);
		return;
	}
	if ( !ra_take(m, slot) ) {
		return;
	}
	__atomic_add_fetch(&m->nhit, 1, __ATOMIC_RELAXED);
	if ( ra < LX_RA_MAX && m->ra_used * 2 >= m->ra_last ) ra <<= 1;
	m->ra = ra;
	for ( j = i + 1; j < npg && j < i + LX_RA_MAX && __atomic_load_n(&m->seg[si].pg[j], __ATOMIC_ACQUIRE) != 0; j++ );
	if ( j < npg && j < i + LX_RA_MAX ) {
		m->ra_last += run_read(m, si, j, j + ra, ~(UD)0);
	}
}

/*
 * The page of m held in slot, page pg of the image with the entry bits
 * attr, mapped into the calling process as a page shared since fork:
 * read first when no process read it yet. E_OBJ when the process has a
 * page there by now (another thread's), E_NOMEM or E_IO when memory or
 * the file fails.
 */
LOCAL ER slot_map( LXMAP *m, UD *slot, UBINT pg, UD attr )
{
	UD	pa, old, ent;
	ER	er;

	pa = SLOT_PA(__atomic_load_n(slot, __ATOMIC_ACQUIRE));
	if ( pa == 0 ) {
		pa = page_read(m, pg, attr);
		if ( pa == 0 ) return E_IO;
		old = 0;
		if ( !__atomic_compare_exchange_n(slot, &old, pa, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			knl_free_pages(knl_pa_to_pf(pa), 0);	/* read by another process meanwhile */
			pa = SLOT_PA(old);
		} else {
			__atomic_add_fetch(&m->npages, 1, __ATOMIC_RELAXED);
		}
	} else {
		(void)ra_take(m, slot);
	}

	/* one more reference of the frame, the space's; the map keeps its own */
	__atomic_add_fetch(&knl_pa_to_pf(pa)->refcnt, 1, __ATOMIC_ACQ_REL);
	ent = PTE_USER_W(attr) ? ( PTE_SET_RO(attr) | PTE_SW_COW | PTE_SW_COWW ) : ( attr | PTE_SW_COW );
	er = knl_prc_map_page(pg, pa, ent);
	if ( er < E_OK ) {
		knl_upage_put(pa);
	} else {
		__atomic_add_fetch(&m->nmap, 1, __ATOMIC_RELAXED);
	}
	return er;
}

/*
 * A page of the calling process's image that is not there yet, at va:
 * the map's page when the file has bytes in it, read first when no
 * process read it yet, else a page of the process's own; mapped unless
 * another thread mapped it meanwhile. TRUE when the access may be made
 * again; FALSE when va is not of the image, or its page is there (the
 * fault is the program's own), or memory or the file fails. Not under
 * any lock of the kernel's; the file is read with none held. A page of
 * the shared window is a MAP_SHARED segment's, mapped as the whole
 * segment is (knl_lx_shm_fill).
 */
EXPORT BOOL knl_lx_img_fill( UBINT va )
{
	ID	pid = ts_get_pid();
	LXPRC	*lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
	LXMAP	*m = NULL;
	UBINT	pg = va & PAGE_MASK;
	UD	pa, attr, base, lim, j;
	UD	*slot = NULL;
	UBINT	s0;
	INT	i, si = -1;
	ER	er;

	if ( knl_lx_shm_fill(va) ) {
		return TRUE;			/* a MAP_SHARED segment a fork gave it, mapped now (lx_shm.c) */
	}
	if ( lp == NULL ) return FALSE;
	for ( i = 0; i < LX_NMAP && si < 0; i++ ) {
		m = lp->map[i];
		si = map_seg(m, pg);
	}
	if ( si < 0 || knl_prc_lookup(pid, pg) != ~(UD)0 ) {
		return FALSE;
	}
	__atomic_add_fetch(&m->nfault, 1, __ATOMIC_RELAXED);
	__atomic_add_fetch(&lp->st_imgflt, 1, __ATOMIC_RELAXED);
	attr = m->seg[si].attr;
	i = (INT)( ( pg - ( (UBINT)m->seg[si].va & PAGE_MASK ) ) >> PAGE_SHIFT );
	if ( m->seg[si].pg != NULL && (UD)i < m->seg[si].npg ) {
		slot = &m->seg[si].pg[i];
	}

	if ( slot == NULL ) {
		/* the bss: the process's own */
		pa = page_read(m, pg, attr);
		if ( pa == 0 ) return FALSE;
		er = knl_prc_map_page(pg, pa, attr);
		if ( er < E_OK ) {
			knl_free_pages(knl_pa_to_pf(pa), 0);
			return ( er == E_OBJ );		/* there by now: made by another thread */
		}
		return TRUE;
	}

	/* the pages read ahead, then the page and those of its window not mapped yet, from the map's pages */
	readahead(m, si, (UD)i);
	base = (UD)i & ~(UD)( LX_FAULT_AROUND - 1 );
	lim = base + LX_FAULT_AROUND;
	if ( lim > m->seg[si].npg ) lim = m->seg[si].npg;
	s0 = (UBINT)m->seg[si].va & PAGE_MASK;
	for ( j = base; j < lim; j++ ) {
		UBINT	pj = s0 + ( j << PAGE_SHIFT );

		if ( j != (UD)i && ( map_seg(m, pj) != si || knl_prc_lookup(pid, pj) != ~(UD)0 ) ) {
			continue;		/* another segment's first, or there already */
		}
		er = slot_map(m, &m->seg[si].pg[j], pj, attr);
		if ( j == (UD)i && er < E_OK && er != E_OBJ ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * What the pages [va, va + len) of lp's image allow (TS_MEM_*), when they
 * lie in one segment of it: as its program header said, since the image
 * keeps what the loader mapped (lx_mprotect). FALSE when they are not
 * all of one segment. For mremap, which keeps what the moved pages allow.
 */
EXPORT BOOL knl_lx_img_prot( LXPRC *lp, UBINT va, UD len, UINT *p_prot )
{
	UBINT	s = va & PAGE_MASK, e = ( va + len + PAGE_SIZE - 1 ) & PAGE_MASK;
	LXMAP	*m;
	INT	i, si;

	if ( lp == NULL || len == 0 || e < s ) return FALSE;
	for ( i = 0; i < LX_NMAP; i++ ) {
		m = lp->map[i];
		si = map_seg(m, s);
		if ( si < 0 ) continue;
		if ( e > ( ( (UBINT)( m->seg[si].va + m->seg[si].memsz ) + PAGE_SIZE - 1 ) & PAGE_MASK ) ) {
			return FALSE;
		}
		*p_prot = TS_MEM_READ | ( PTE_USER_W(m->seg[si].attr) ? TS_MEM_WRITE : 0 )
			| ( PTE_USER_X(m->seg[si].attr) ? TS_MEM_EXEC : 0 );
		return TRUE;
	}
	return FALSE;
}

EXPORT ER knl_lx_load( CONST char *path, INT fd, void *space, LXIMG *im )
{
	LXELF	*prog, *in;
	ER	er;

	knl_memset(im, 0, sizeof(*im));
	prog = (LXELF *)Kmalloc(sizeof(LXELF) * 2);
	if ( prog == NULL ) {
		return E_NOMEM;
	}
	in = prog + 1;
	prog->fd = in->fd = -1;
	er = ( path != NULL ) ? knl_elf_load_lx(path, space, LX_PIE_BASE, prog)
			      : knl_elf_load_lx_fd(fd, space, LX_PIE_BASE, prog);
	if ( er < E_OK ) {
		goto exit;
	}
	im->map[0] = map_new(prog);
	if ( im->map[0] == NULL ) {
		er = E_NOMEM;
		goto exit;
	}
	im->entry = im->prog_entry = prog->entry;
	im->phdr = prog->phdr;
	im->phent = prog->phent;
	im->phnum = prog->phnum;
	im->brk = prog->brk;
	if ( prog->interp[0] != '\0' ) {
		er = knl_elf_load_lx(prog->interp, space, LX_INTERP_BASE, in);
		if ( er < E_OK ) {
			goto exit;
		}
		if ( in->interp[0] != '\0' || in->bias == 0 ) {
			er = E_OBJ;		/* an interpreter is ET_DYN and names none of its own */
			goto exit;
		}
		im->map[1] = map_new(in);
		if ( im->map[1] == NULL ) {
			er = E_NOMEM;
			goto exit;
		}
		im->entry = in->entry;
		im->base = in->bias;
	}

    exit:
	if ( prog->fd >= 0 ) (void)fs_close(prog->fd);
	if ( in->fd >= 0 ) (void)fs_close(in->fd);
	if ( er < E_OK ) knl_lx_img_drop(im);
	Kfree(prog);
	return er;
}

/* The maps of an image let go (a load that failed, a process that was not made of it) */
EXPORT void knl_lx_img_drop( LXIMG *im )
{
	INT	i;

	for ( i = 0; i < LX_NMAP; i++ ) {
		knl_lx_map_drop(im->map[i]);
		im->map[i] = NULL;
	}
}

/* len bytes into the space at va, a page at a time through the kernel's view of it */
LOCAL ER put( T_SPACE *sp, UD va, CONST void *src, UD len )
{
	CONST UB *s = (CONST UB *)src;
	UD	n;
	UB	*k;

	while ( len > 0 ) {
		k = (UB *)knl_space_page(sp, (UBINT)va);
		if ( k == NULL ) {
			return E_NOMEM;
		}
		n = PAGE_SIZE - ( va & ( PAGE_SIZE - 1 ) );
		if ( n > len ) n = len;
		knl_memcpy(k, s, (SZ)n);
		va += n;
		s += n;
		len -= n;
	}
	return E_OK;
}

LOCAL UD slen( CONST char *s, CONST char *end )
{
	CONST char *p = s;

	while ( p < end && *p != '\0' ) p++;
	return ( p < end ) ? (UD)( p - s ) : ~(UD)0;
}

EXPORT ER knl_lx_stack( ID pid, void *space, UD top, UD *p_sp, CONST void *arg, SZ argsz, CONST LXIMG *im )
{
	T_SPACE	*sp = (T_SPACE *)space;
	T_LXARG	h;
	CONST char *strs, *end, *s;
	UD	*vec = NULL;
	UD	at, strtop, plat, rnd, execfn = 0, n, i, nv, hw2 = 0, hw;
	UD	aux[LX_AUXV_MAX * 2];
	UB	rb[16];
	INT	na = 0;
	ER	er;

	/* the arguments: argc and envc, and as many strings, each ended */
	if ( arg == NULL || argsz < (SZ)sizeof(T_LXARG) ) {
		h.argc = h.envc = 0;
		strs = end = NULL;
	} else {
		knl_memcpy(&h, arg, sizeof(h));
		strs = (CONST char *)arg + sizeof(h);
		end = (CONST char *)arg + argsz;
	}
	if ( h.argc > LX_ARGC_MAX || h.envc > LX_ENVC_MAX ) {
		return E_PAR;
	}
	nv = (UD)h.argc + h.envc;

	/* the strings at the top, then the platform's name and the random bytes */
	at = top;
	for ( s = strs, n = 0, i = 0; i < nv; i++ ) {
		UD	l = slen(s, end);

		if ( l == ~(UD)0 ) return E_PAR;
		n += l + 1;
		s += l + 1;
	}
	if ( n > (UD)TS_SPN_ARG_MAX ) {
		return E_PAR;
	}
	at -= n;
	strtop = at;
	if ( n > 0 && ( er = put(sp, at, strs, n) ) < E_OK ) {
		return er;
	}
	n = (UD)knl_strlen(knl_lx_platform) + 1;
	at -= n;
	plat = at;
	if ( ( er = put(sp, at, knl_lx_platform, n) ) < E_OK ) return er;
	/*
	 * AT_EXECFN: the path the program was loaded by, as Linux gives the
	 * file execve was asked for (not argv[0], which the caller chooses:
	 * a shell gives the command's name as typed). Bun opens it to read
	 * and map the code of its image when /proc/self/exe cannot be.
	 * argv[0] stands for it when the file has no path (an object
	 * started by its number).
	 */
	if ( im != NULL && im->map[0] != NULL && im->map[0]->fd >= 0 ) {
		char	*fn = (char *)Kmalloc(FS_PATH_MAX);

		if ( fn != NULL && fs_fdpath(im->map[0]->fd, fn, FS_PATH_MAX) >= E_OK && fn[0] == '/' ) {
			n = (UD)knl_strlen(fn) + 1;
			at -= n;
			execfn = at;
			er = put(sp, at, fn, n);
		}
		if ( fn != NULL ) Kfree(fn);
		if ( er < E_OK ) return er;
	}
	at &= ~(UD)15;
	at -= 16;
	rnd = at;
	(void)ts_get_random(rb, sizeof(rb));
	if ( ( er = put(sp, at, rb, sizeof(rb)) ) < E_OK ) return er;

	/* the pointers to the strings */
	vec = (UD *)Kmalloc((SZ)( ( nv + 2 ) * sizeof(UD) ));
	if ( vec == NULL ) {
		return E_NOMEM;
	}
	{
		UD	k = 0, va = strtop;

		for ( s = strs, i = 0; i < nv; i++ ) {
			UD	l = slen(s, end);

			if ( i == 0 && execfn == 0 ) execfn = va;
			vec[k++] = va;
			if ( i + 1 == h.argc ) vec[k++] = 0;
			va += l + 1;
			s += l + 1;
		}
		if ( h.argc == 0 ) vec[k++] = 0;
		vec[k++] = 0;
	}

	/* the auxiliary vector */
#define AUX(t, v)	do { aux[na * 2] = (UD)(t); aux[na * 2 + 1] = (UD)(v); na++; } while ( 0 )
	hw = knl_lx_hwcap(&hw2);
	AUX(AT_PHDR, im->phdr);
	AUX(AT_PHENT, im->phent);
	AUX(AT_PHNUM, im->phnum);
	AUX(AT_PAGESZ, PAGE_SIZE);
	AUX(AT_BASE, im->base);
	AUX(AT_FLAGS, 0);
	AUX(AT_ENTRY, im->prog_entry);
	AUX(AT_UID, knl_lx_uid(pid));
	AUX(AT_EUID, knl_lx_uid(pid));
	AUX(AT_GID, knl_lx_gid(pid));
	AUX(AT_EGID, knl_lx_gid(pid));
	AUX(AT_SECURE, 0);
	AUX(AT_HWCAP, hw);
	AUX(AT_HWCAP2, hw2);
	AUX(AT_CLKTCK, 100);
	AUX(AT_PLATFORM, plat);
	AUX(AT_RANDOM, rnd);
	AUX(AT_MINSIGSTKSZ, 5120);
	if ( execfn != 0 ) AUX(AT_EXECFN, execfn);
	AUX(AT_NULL, 0);
#undef AUX

	/* from argc up: argc, argv, NULL, envp, NULL, auxv; argc at a multiple of 16 */
	n = 8 + ( nv + 2 ) * 8 + (UD)na * 16;
	at = ( at - n ) & ~(UD)15;
	{
		UD	argc = h.argc;

		er = put(sp, at, &argc, 8);
		if ( er >= E_OK ) er = put(sp, at + 8, vec, ( nv + 2 ) * 8);
		if ( er >= E_OK ) er = put(sp, at + 8 + ( nv + 2 ) * 8, aux, (UD)na * 16);
	}
	Kfree(vec);
	if ( er < E_OK ) {
		return er;
	}
	*p_sp = at;
	return E_OK;
}
