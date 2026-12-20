/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fs.c
 *	File management, common layer (design 12.2).
 *
 *	Keeps the fimp registry, the mount table and the descriptors, and
 *	routes each call to the fimp of the mount whose mount point is the
 *	longest prefix of the path. The path handed to the fimp is the rest
 *	of the path below that mount point, always starting with '/'.
 *
 *	A mount is not taken down while a descriptor is open on it or a
 *	call is at work on it through a path (its busy count), so a
 *	process that detaches cannot pull a volume from under another.
 *
 *	When its device or medium goes, a mount is marked gone instead:
 *	paths no longer find it, its descriptors answer EX_IO without
 *	reaching the fimp (but for the close of the last, which lets go of
 *	what the fimp holds for the file and writes nothing), and it is
 *	let go -- the fimp's state freed, the
 *	device closed, the mount point free again -- once the last of
 *	them is closed and no call is at work on it.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include <ts/ob.h>
#include <ts/psx.h>
#include <ts/time.h>
#include <ts/dlog.h>
#include <ts/sysnote.h>

IMPORT INT knl_obfile_shut( BOOL finish );	/* obfile.c: the volumes of objects, the machine going off */

#define FS_MAX_FIMP	16

LOCAL CONST T_FIMP	*fs_fimp[FS_MAX_FIMP];
LOCAL INT		fs_nfimp = 0;

/*
 * The mount table: an entry is made the first time one more mount is
 * wanted than there are entries, and is kept, free or in use, for the
 * life of the system. A descriptor points at its mount, and a pointer
 * that stays good after the mount is let go is what makes a descriptor
 * on a mount whose device went safe to look at. fs_nmount is how many
 * entries have been made; both are looked at under fs_mtxid.
 */
LOCAL T_MOUNT		*fs_mount[FS_MAX_MOUNT];
LOCAL INT		fs_nmount = 0;
LOCAL ID		fs_mtxid = 0;		/* mount table and descriptors */

/*
 * Descriptors and open files (design 5.8.2). A descriptor is a slot
 * with its owner that names an open file; the open file holds the
 * offset and the flags, as POSIX's open file description, and is shared
 * by the descriptors fs_dup makes and those handed to a child
 * (knl_fs_give). An open file goes -- the fimp's close -- once no
 * descriptor names it and no call is at work on it. Both tables are
 * looked at under fs_mtxid.
 */
typedef struct {
	T_FILE	*f;
	ID	owner;			/* the process, 0 for the kernel */
	BOOL	used;
} FSLOT;

LOCAL FSLOT		fs_slot[FS_MAX_FILE];
LOCAL T_FILE		fs_file[FS_MAX_FILE];
LOCAL UW		fs_file_gen[FS_MAX_FILE];	/* each entry's uses: an open file's identity with its index */

/* Pipes are open files of a mount that no path reaches (pipefs.c) */
LOCAL T_MOUNT		fs_pipe_mount;
IMPORT ER		knl_pipe_init( void );

/*
 * What keeps the contents of files past their being open, by their
 * mount and number (T_FILE.ino): the pages of the images of Linux
 * programs (lx_load.c). It is told when a file of a mount it keeps
 * changes or goes -- written, cut, opened with O_TRUNC, unlinked,
 * renamed or written over by a rename -- and when the mount itself goes
 * (knl_fs_keep_regist). has says whether it keeps a file of the mount,
 * so that a mount none is kept of costs no lookup of the file's number.
 * Told in a task, maybe with fs_mtxid held: it calls nothing of here.
 */
LOCAL BOOL		(*fs_keep_has)( T_MOUNT *m ) = NULL;
LOCAL void		(*fs_keep_drop)( T_MOUNT *m, UD ino, BOOL all ) = NULL;

/* ---------------------------------------------------------------- strings */

LOCAL INT str_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != '\0' && n < FS_PATH_MAX ) n++;
	return n;
}

/*
 * Whether a path is one a file system may be given: EX_INVAL without
 * one, EX_NAMETOOLONG when the whole of it takes FS_PATH_MAX bytes or
 * more, or one of its names more than NAME_MAX (FS_NAME_MAX - 1) bytes.
 * Every file system here holds a name of that many bytes whole, so a
 * longer one is refused before any of them sees it, never cut.
 */
LOCAL ER path_check( CONST char *path )
{
	INT	n, k = 0;

	if ( path == NULL ) {
		return EX_INVAL;
	}
	for ( n = 0; path[n] != '\0'; n++ ) {
		if ( n >= FS_PATH_MAX - 1 ) {
			return EX_NAMETOOLONG;
		}
		if ( path[n] == '/' ) {
			k = 0;
		} else if ( ++k >= FS_NAME_MAX ) {
			return EX_NAMETOOLONG;
		}
	}
	return EX_OK;
}

LOCAL BOOL str_same( CONST char *a, CONST char *b )
{
	while ( *a != '\0' && *a == *b ) { a++; b++; }
	return ( *a == *b );
}

/*
 * Whether two device names are one disk, or a disk and a unit of it:
 * "uda" and "uda0". A whole disk's name ends in a letter, its units add
 * the number.
 */
LOCAL BOOL dev_overlap( CONST char *a, CONST char *b )
{
	CONST char	*a0 = a, *b0 = b, *rest;

	while ( *a != '\0' && *a == *b ) { a++; b++; }
	if ( *a == *b ) {
		return TRUE;
	}
	if ( *a == '\0' && a > a0 && !( a[-1] >= '0' && a[-1] <= '9' ) ) {
		rest = b;
	} else if ( *b == '\0' && b > b0 && !( b[-1] >= '0' && b[-1] <= '9' ) ) {
		rest = a;
	} else {
		return FALSE;
	}
	for ( ; *rest != '\0'; rest++ ) {
		if ( *rest < '0' || *rest > '9' ) return FALSE;
	}
	return TRUE;
}

LOCAL void str_ncpy( char *dst, CONST char *src, INT max )
{
	INT	i;

	for ( i = 0; i < max - 1 && src[i] != '\0'; i++ ) {
		dst[i] = src[i];
	}
	dst[i] = '\0';
}

/* ---------------------------------------------------------------- tables */

/* The open file a descriptor names, held busy until fd_put; NULL when none */
LOCAL T_FILE *fd_get( INT fd )
{
	T_FILE	*f = NULL;

	if ( fd < 0 || fd >= FS_MAX_FILE ) {
		return NULL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( fs_slot[fd].used && fs_slot[fd].f != NULL ) {
		f = fs_slot[fd].f;
		f->busy++;
	}
	tk_unl_mtx(fs_mtxid);

	return f;
}

LOCAL void mount_reap( T_MOUNT *m );

/* fslock.c: the locks of a file, by its mount and number */
IMPORT void knl_fslk_close( void *m, UD ino, ID pid );
IMPORT void knl_fslk_last( void *m, UD ino, T_FILE *f );
IMPORT ER   knl_fslk_op( void *m, UD ino, T_FILE *f, INT cmd, T_FSLOCK *lk, ID owner, D start, D end );

/*
 * The file an open file is of, as the locks know it: its mount and its
 * number, or (no number) the open file itself
 */
LOCAL void lk_key( T_FILE *f, void **p_m, UD *p_ino )
{
	if ( f->ino != 0 ) {
		*p_m = f->mount;
		*p_ino = f->ino;
	} else {
		*p_m = NULL;
		*p_ino = (UD)(UBINT)f;
	}
}

/*
 * An open file no descriptor names and no call works on any more: the
 * fimp's close, then the entry free. Called without the lock. The close
 * is called on a mount that is gone too, so that what the fimp holds for
 * the file (memory, an object kept open) is let go; the fimp then
 * touches no medium (T_MOUNT.gone), and the answer is EX_IO.
 */
LOCAL ER file_last( T_FILE *f )
{
	T_MOUNT	*m;
	void	*km;
	UD	kino;
	ER	er;

	lk_key(f, &km, &kino);
	knl_fslk_last(km, kino, f);		/* its own locks go with it */
	m = f->mount;
	er = ( m->fimp->close != NULL ) ? m->fimp->close(f) : EX_OK;
	if ( m->gone ) {
		er = EX_IO;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	f->owner = 0;
	f->obj = NULL;
	f->used = FALSE;
	if ( m != &fs_pipe_mount ) {
		mount_reap(m);
	}
	tk_unl_mtx(fs_mtxid);

	return er;
}

LOCAL void fd_put( T_FILE *f )
{
	BOOL	last;

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	f->busy--;
	last = ( f->refs == 0 && f->busy == 0 );
	if ( last ) f->busy = 1;		/* this caller closes it */
	tk_unl_mtx(fs_mtxid);
	if ( last ) {
		(void)file_last(f);
	}
}

/* A free open file, taken; NULL when there is none. Under the lock */
LOCAL T_FILE *file_new( void )
{
	INT	i;

	for ( i = 0; i < FS_MAX_FILE; i++ ) {
		if ( !fs_file[i].used ) {
			T_FILE	*f = &fs_file[i];

			if ( ++fs_file_gen[i] == 0 ) fs_file_gen[i] = 1;
			knl_memset(f, 0, sizeof(*f));
			f->used = TRUE;
			f->mode = FS_IFREG;
			return f;
		}
	}
	return NULL;
}

/*
 * A free descriptor for owner naming f, f's count of them up; -1 when
 * there is none, or the owner holds FS_PRC_FILE already. Under the lock.
 */
LOCAL INT slot_new( T_FILE *f, ID owner )
{
	INT	i, n = 0, fd = -1;

	for ( i = 0; i < FS_MAX_FILE; i++ ) {
		if ( !fs_slot[i].used ) {
			if ( fd < 0 ) fd = i;
		} else if ( owner > 0 && fs_slot[i].owner == owner ) {
			n++;
		}
	}
	if ( fd < 0 || n >= FS_PRC_FILE ) {
		return -1;
	}
	fs_slot[fd].used = TRUE;
	fs_slot[fd].owner = owner;
	fs_slot[fd].f = f;
	f->refs++;
	return fd;
}

/*
 * Mount whose mount point is the longest prefix of 'path'.
 *	"/boot/x" under mount "/boot" gives the remainder "/x"; the mount
 *	point itself gives "/".
 */
LOCAL T_MOUNT *find_mount( CONST char *path, CONST char **rest )
{
	T_MOUNT	*best = NULL;
	INT	bestlen = 0, i, n;

	if ( path[0] != '/' ) {
		return NULL;
	}
	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT *m = fs_mount[i];
		INT	j;

		if ( !m->used || m->gone ) continue;
		n = m->pathlen;
		if ( n == 1 ) {				/* "/" matches everything */
			if ( bestlen == 0 ) { best = m; bestlen = 1; }
			continue;
		}
		for ( j = 0; j < n; j++ ) {
			if ( path[j] != (char)m->path[j] ) break;
		}
		if ( j < n ) continue;
		if ( path[n] != '\0' && path[n] != '/' ) continue;	/* "/booty" */
		if ( n > bestlen ) { best = m; bestlen = n; }
	}
	if ( best == NULL ) {
		return NULL;
	}
	if ( rest != NULL ) {
		*rest = ( bestlen == 1 ) ? path : ( ( path[bestlen] == '\0' ) ? "/" : path + bestlen );
	}
	return best;
}

/* Whether nothing is using a mount: no call at work on it, no file open on it */
LOCAL BOOL mount_idle( CONST T_MOUNT *m )
{
	INT	i;

	if ( m->busy > 0 ) {
		return FALSE;
	}
	for ( i = 0; i < FS_MAX_FILE; i++ ) {
		if ( fs_file[i].used && fs_file[i].mount == m ) return FALSE;
	}
	return TRUE;
}

LOCAL void keep_mount( T_MOUNT *m );

/* A mount taken down: the fimp lets go of it and the device is closed. Under the lock */
LOCAL void mount_free( T_MOUNT *m )
{
	SZ	asz;

	keep_mount(m);
	if ( m->fimp->unmount != NULL ) m->fimp->unmount(m);
	if ( m->dd > 0 ) {
		/* what the unmount wrote last, its mark, out of the device's cache as well */
		if ( !m->gone && ( m->flags & FS_MNT_RDONLY ) == 0 ) {
			(void)tk_swri_dev(m->dd, TDN_FLUSH, NULL, 0, &asz);
		}
		tk_cls_dev(m->dd, 0);
	}
	m->dd = 0;
	m->gone = FALSE;
	m->objok = FALSE;
	m->used = FALSE;
}

/*
 * The device object of a mount's volume, asked of the device manager
 * the first time and kept: a mount made at start-up comes before the
 * device objects have their UUIDs. Zero for a volume with no device.
 */
LOCAL void mount_obj( T_MOUNT *m, TS_UUID *p_uuid )
{
	if ( !m->objok && m->dev[0] != 0 && knl_obdev_uuid(m->dev, &m->obj) >= E_OK ) {
		m->objok = TRUE;
	}
	if ( m->objok ) {
		*p_uuid = m->obj;
	} else {
		knl_memset(p_uuid, 0, sizeof(*p_uuid));
	}
}

/*
 * A mount whose device went, or one no path reaches (made from a disk's
 * key), taken down once its last user is done. Under the lock
 */
LOCAL void mount_reap( T_MOUNT *m )
{
	if ( m->used && ( m->gone || m->pathlen == 0 ) && mount_idle(m) ) {
		mount_free(m);
	}
}

/* The mount of a path, held busy until mount_put */
LOCAL T_MOUNT *mount_get( CONST char *path, CONST char **rest )
{
	T_MOUNT	*m;

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = find_mount(path, rest);
	if ( m != NULL ) m->busy++;
	tk_unl_mtx(fs_mtxid);

	return m;
}

LOCAL void mount_put( T_MOUNT *m )
{
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m->busy--;
	mount_reap(m);
	tk_unl_mtx(fs_mtxid);
}

LOCAL BOOL mount_rdonly( CONST T_MOUNT *m )
{
	return ( (m->flags & FS_MNT_RDONLY) != 0 );
}

/* ---------------------------------------------------------------- what is kept of files */

EXPORT void knl_fs_keep_regist( BOOL (*has)( T_MOUNT *m ), void (*drop)( T_MOUNT *m, UD ino, BOOL all ) )
{
	__atomic_store_n(&fs_keep_drop, drop, __ATOMIC_RELEASE);
	__atomic_store_n(&fs_keep_has, has, __ATOMIC_RELEASE);
}

/* Whether a file of m is kept */
LOCAL BOOL keep_has( T_MOUNT *m )
{
	BOOL	(*has)( T_MOUNT *m ) = __atomic_load_n(&fs_keep_has, __ATOMIC_ACQUIRE);

	return ( has != NULL && (*has)(m) );
}

/* The file numbered ino of m changed or went */
LOCAL void keep_drop( T_MOUNT *m, UD ino )
{
	void	(*drop)( T_MOUNT *m, UD ino, BOOL all ) = __atomic_load_n(&fs_keep_drop, __ATOMIC_ACQUIRE);

	if ( drop != NULL ) (*drop)(m, ino, FALSE);
}

/* The file an open file is changed by the call just made on it */
LOCAL void keep_file( T_FILE *f )
{
	if ( keep_has(f->mount) ) keep_drop(f->mount, f->ino);
}

/*
 * The number of the file at rest of m, about to be changed or taken away
 * by a call: told, with keep_drop, once the call is made (a load of the
 * file meanwhile is let go then). FALSE when none of m is kept, or there
 * is no such file.
 */
LOCAL BOOL keep_ino( T_MOUNT *m, CONST char *rest, UD *p_ino )
{
	T_FSTAT	st;

	if ( !keep_has(m) || m->fimp->stat == NULL || m->fimp->stat(m, rest, &st) < EX_OK ) {
		return FALSE;
	}
	*p_ino = st.ino;
	return TRUE;
}

/* The mount m goes: nothing kept of it stays */
LOCAL void keep_mount( T_MOUNT *m )
{
	void	(*drop)( T_MOUNT *m, UD ino, BOOL all ) = __atomic_load_n(&fs_keep_drop, __ATOMIC_ACQUIRE);

	if ( drop != NULL ) (*drop)(m, 0, TRUE);
}

/* ---------------------------------------------------------------- start-up */

EXPORT ER fs_main( void )
{
	T_CMTX	cmtx;
	INT	i;

	if ( fs_mtxid > 0 ) {
		return E_OK;
	}
	fs_nmount = 0;
	for ( i = 0; i < FS_MAX_FILE; i++ ) {
		fs_file[i].used = FALSE;
		fs_slot[i].used = FALSE;
	}
	fs_nfimp = 0;

	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	fs_mtxid = tk_cre_mtx(&cmtx);
	if ( fs_mtxid <= 0 ) {
		return (ER)fs_mtxid;
	}

	knl_memset(&fs_pipe_mount, 0, sizeof(fs_pipe_mount));
	fs_pipe_mount.fimp = &knl_fimp_pipe;
	fs_pipe_mount.used = TRUE;

	return knl_pipe_init();
}

EXPORT ER fs_regist( CONST T_FIMP *fimp )
{
	INT	i;

	if ( fimp == NULL || fimp->name == NULL ) {
		return EX_INVAL;
	}
	for ( i = 0; i < fs_nfimp; i++ ) {
		if ( str_same(fs_fimp[i]->name, fimp->name) ) return EX_EXIST;
	}
	if ( fs_nfimp >= FS_MAX_FIMP ) {
		return EX_NOSPC;
	}
	fs_fimp[fs_nfimp++] = fimp;

	return EX_OK;
}

/* The name of the i-th file system registered, NULL past the last (/proc/filesystems) */
EXPORT CONST char *knl_fs_fimp_name( INT i )
{
	return ( i >= 0 && i < fs_nfimp ) ? (CONST char *)fs_fimp[i]->name : NULL;
}

/*
 * Mount: opens the block device and hands the mount to the fimp.
 *	devnm is a device name such as "vblka0"; a fimp that keeps its
 *	data in memory takes NULL. A mount point or a device already in
 *	use is refused (EX_BUSY): two mounts of one device would each
 *	keep their own idea of what is on it. With 'whole', a device that
 *	contains or lies in one mounted is refused too: a disk and its
 *	partition are the same blocks. With FS_MNT_RDONLY the device is
 *	opened for reading and nothing that writes is let through
 *	(EX_ROFS). A mount that is gone still holds its device and its
 *	mount point until it is let go. owner: who a disk mounted at
 *	FS_MEDIA_DIR is for (NULL: nobody's, the administrators').
 */
LOCAL ER attach( CONST char *fimpnm, CONST char *devnm, CONST char *path, UINT flags, BOOL whole,
		 CONST TS_UUID *owner )
{
	CONST T_FIMP	*fimp = NULL;
	T_MOUNT		*m = NULL;
	INT		i, len;
	ID		dd = 0;
	ER		er;

	/* "" for a mount no path reaches, made from a disk's key (knl_fs_open_vol) */
	if ( fimpnm == NULL || path == NULL || ( path[0] != '/' && path[0] != '\0' ) ) {
		return EX_INVAL;
	}
	len = str_len(path);
	if ( len >= FS_PATH_MAX ) {
		return EX_NAMETOOLONG;
	}
	if ( len > 1 && path[len - 1] == '/' ) {
		return EX_INVAL;			/* no trailing slash */
	}
	if ( devnm != NULL && str_len(devnm) >= FS_DEVNM_MAX ) {
		return EX_NAMETOOLONG;
	}
	for ( i = 0; i < fs_nfimp; i++ ) {
		if ( str_same(fs_fimp[i]->name, fimpnm) ) { fimp = fs_fimp[i]; break; }
	}
	if ( fimp == NULL ) {
		return EX_NOENT;
	}

	tk_loc_mtx(fs_mtxid, TMO_FEVR);

	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT		*e = fs_mount[i];
		CONST char	*d = (CONST char *)e->dev;

		if ( e->used && ( ( path[0] != '\0' && str_same((CONST char *)e->path, path) )
		  || ( devnm != NULL && ( str_same(d, devnm)
					|| ( whole && d[0] != '\0' && dev_overlap(d, devnm) ) ) ) ) ) {
			er = EX_BUSY;
			goto exit;
		}
		if ( !e->used && m == NULL ) m = e;
	}
	if ( m == NULL ) {
		/* every entry is in use: one more, kept from now on */
		if ( fs_nmount >= FS_MAX_MOUNT ) {
			er = EX_NOSPC;
			goto exit;
		}
		m = (T_MOUNT *)Kcalloc(1, sizeof(T_MOUNT));
		if ( m == NULL ) {
			er = EX_NOMEM;
			goto exit;
		}
		fs_mount[fs_nmount++] = m;
	}

	if ( devnm != NULL ) {
		dd = tk_opn_dev((UB *)devnm, ( (flags & FS_MNT_RDONLY) != 0 ) ? TD_READ : TD_UPDATE);
		if ( dd < E_OK ) {
			er = EX_NOENT;
			goto exit;
		}
	}

	m->fimp    = fimp;
	m->dd      = dd;
	m->flags   = flags;
	m->exinf   = NULL;
	m->busy    = 0;
	m->gone    = FALSE;
	m->objok   = FALSE;
	m->pathlen = len;
	str_ncpy((char *)m->path, path, FS_PATH_MAX);
	str_ncpy((char *)m->dev, ( devnm != NULL ) ? devnm : "", FS_DEVNM_MAX);
	if ( owner != NULL ) {
		m->owner = *owner;
	} else {
		knl_memset(&m->owner, 0, sizeof(m->owner));
	}
	m->used    = TRUE;

	er = ( fimp->mount != NULL ) ? fimp->mount(m) : EX_OK;
	if ( er < EX_OK ) {
		m->used = FALSE;
		if ( dd > 0 ) tk_cls_dev(dd, 0);
	}

    exit:
	tk_unl_mtx(fs_mtxid);

	return er;
}

EXPORT ER fs_attach( CONST char *fimpnm, CONST char *devnm, CONST char *path, UINT flags )
{
	return attach(fimpnm, devnm, path, flags, FALSE, NULL);
}

/* A live mount, by its mount point or by its device. Under the lock */
LOCAL T_MOUNT *mount_by( CONST char *path, CONST char *devnm )
{
	INT	i;

	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT	*m = fs_mount[i];

		if ( !m->used || m->gone ) continue;
		if ( path != NULL && str_same((CONST char *)m->path, path) ) return m;
		if ( devnm != NULL && str_same((CONST char *)m->dev, devnm) ) return m;
	}
	return NULL;
}

/* Taken down, unless a file of it is open or a call is at work on it (EX_BUSY). Under the lock */
LOCAL ER detach( T_MOUNT *m )
{
	if ( !mount_idle(m) ) {
		return EX_BUSY;
	}
	mount_free(m);

	return EX_OK;
}

EXPORT ER fs_detach( CONST char *path )
{
	T_MOUNT	*m;
	ER	er;

	if ( path == NULL ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(path, NULL);
	er = ( m != NULL ) ? detach(m) : EX_NOENT;
	tk_unl_mtx(fs_mtxid);

	return er;
}

/* ---------------------------------------------------------------- mounts of device objects */

/* FS_MEDIA_DIR "/" devnm into buf; FALSE when that is not one name there */
/* a descriptor that is a disk's root opened from its key (vd, knl_fs_open_vol) */
#define FS_O_VOLUME	0x8000

/* Whether a descriptor of the mount is a disk's root opened from its key (vd). Under the lock */
LOCAL BOOL vd_open( CONST T_MOUNT *m )
{
	INT	i;

	for ( i = 0; i < FS_MAX_FILE; i++ ) {
		if ( fs_file[i].used && fs_file[i].mount == m && ( fs_file[i].oflags & FS_O_VOLUME ) != 0 ) {
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL BOOL media_path( CONST char *devnm, char *buf )
{
	CONST char	*dir = FS_MEDIA_DIR;
	INT		n = 0, i;

	for ( i = 0; dir[i] != '\0'; i++ ) buf[n++] = dir[i];
	buf[n++] = '/';
	for ( i = 0; devnm[i] != '\0'; i++ ) {
		if ( n >= FS_PATH_MAX - 1 ) return FALSE;
		buf[n++] = devnm[i];
	}
	buf[n] = '\0';

	return knl_fs_media_path(buf);
}

EXPORT ER knl_fs_attach_media( CONST char *fimpnm, CONST char *devnm, UINT flags, CONST TS_UUID *owner )
{
	char	path[FS_PATH_MAX];

	if ( devnm == NULL || !media_path(devnm, path) ) {
		return EX_INVAL;
	}
	/* opened already from its key, with no path: the same mount takes the path */
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	{
		T_MOUNT	*m = mount_by(NULL, devnm);

		if ( m != NULL && m->pathlen == 0
		  && ( ( flags & FS_MNT_RDONLY ) != 0 || !mount_rdonly(m) ) ) {
			str_ncpy((char *)m->path, path, FS_PATH_MAX);
			m->pathlen = str_len(path);
			if ( owner != NULL ) {
				m->owner = *owner;
			} else {
				knl_memset(&m->owner, 0, sizeof(m->owner));
			}
			tk_unl_mtx(fs_mtxid);
			return EX_OK;
		}
	}
	tk_unl_mtx(fs_mtxid);
	return attach(fimpnm, devnm, path, flags, TRUE, owner);
}

EXPORT ER knl_fs_detach_media( CONST char *devnm )
{
	char	path[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er;

	if ( devnm == NULL || !media_path(devnm, path) ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(NULL, devnm);
	if ( m == NULL ) {
		er = EX_NOENT;
	} else if ( !str_same((CONST char *)m->path, path) ) {
		er = EX_ACCES;			/* one the system made elsewhere (/boot) */
	} else if ( vd_open(m) ) {
		/* still open from its key: only the path goes, the mount with the last of them */
		m->path[0] = '\0';
		m->pathlen = 0;
		er = EX_OK;
	} else {
		er = detach(m);
	}
	tk_unl_mtx(fs_mtxid);

	return er;
}

LOCAL void mnt_copy( T_FSMNT *d, CONST T_MOUNT *m )
{
	str_ncpy((char *)d->path, (CONST char *)m->path, FS_PATH_MAX);
	str_ncpy((char *)d->fimp, m->fimp->name, FS_FIMPNM_MAX);
	str_ncpy((char *)d->dev, (CONST char *)m->dev, FS_DEVNM_MAX);
	d->flags = m->flags;
	knl_memset(&d->obj, 0, sizeof(d->obj));
}

EXPORT BOOL knl_fs_mount_of( CONST char *devnm, T_FSMNT *p_mnt )
{
	T_MOUNT	*m;

	if ( devnm == NULL || devnm[0] == '\0' || fs_mtxid <= 0 ) {
		return FALSE;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(NULL, devnm);
	if ( m != NULL && p_mnt != NULL ) {
		mnt_copy(p_mnt, m);
	}
	tk_unl_mtx(fs_mtxid);

	return ( m != NULL );
}

/*
 * What holds a device's live mount: where it is reached, and the
 * descriptors that name its open files, a disk's roots opened from a
 * key (vd) apart from the rest and owner's counted again in nown. These
 * are what keep the mount from going (mount_idle, vd_open).
 */
EXPORT ER knl_fs_use_of( CONST char *devnm, ID owner, T_FSRDEV *pk )
{
	T_MOUNT	*m;
	INT	i;

	if ( devnm == NULL || pk == NULL ) {
		return EX_INVAL;
	}
	knl_memset(pk, 0, sizeof(*pk));
	if ( devnm[0] == '\0' || fs_mtxid <= 0 ) {
		return EX_OK;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(NULL, devnm);
	if ( m != NULL ) {
		pk->mounted = TRUE;
		pk->flags = m->flags;
		str_ncpy((char *)pk->path, (CONST char *)m->path, FS_PATH_MAX);
		if ( m->pathlen > 0 ) {
			pk->media = knl_fs_media_path((CONST char *)m->path);
			pk->system = !pk->media;
		}
		for ( i = 0; i < FS_MAX_FILE; i++ ) {
			T_FILE	*f = fs_slot[i].f;

			if ( !fs_slot[i].used || f == NULL || !f->used || f->mount != m ) continue;
			if ( ( f->oflags & FS_O_VOLUME ) != 0 ) {
				pk->nvol++;
			} else {
				pk->nfile++;
			}
			if ( fs_slot[i].owner == owner ) pk->nown++;
		}
	}
	tk_unl_mtx(fs_mtxid);

	return EX_OK;
}

EXPORT INT knl_fs_revoke( CONST char *devnm )
{
	INT	i, n = 0;

	if ( devnm == NULL || devnm[0] == '\0' || fs_mtxid <= 0 ) {
		return 0;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT	*m = fs_mount[i];

		if ( !m->used || m->gone || !str_same((CONST char *)m->dev, devnm) ) continue;
		m->gone = TRUE;
		n++;
		mount_reap(m);
	}
	tk_unl_mtx(fs_mtxid);

	return n;
}

/* ---------------------------------------------------------------- files */

/* ---------------------------------------------------------------- links onto another mount */

/*
 * A link of objfs whose target lies on another mount -- an absolute
 * target there, or a relative one whose ".." goes above the root -- is
 * not followed inside objfs. The walk ends with EX_XLINK and leaves the
 * path it would go on with in the calling task's slot; the call here
 * takes it and looks that path up again from the root of the mount
 * table, as Linux resolves the target of a link from the root. The
 * links followed so far are carried into the walk again, so LINK_HOPS
 * counts the whole lookup (EX_LOOP past them).
 *
 * Only the path a call here armed is walked so (knl_fs_xl_armed): the
 * walks of objfs for anything else, and the calls that do not look up
 * again (rename, link, the calls on a vd), keep to objfs as before and
 * see EX_NOENT. A call within another (fs_lxstat into fs_xstat) arms
 * its own path and gives the slot back as it found it. The slot is
 * empty again whenever a call here returns: xl_end lets go of what is
 * in it, on every way out, and EX_XLINK never leaves the layer. A task
 * is not stopped inside a call of the kernel (design 5.5.4), so no
 * path is left behind by a task that ends.
 */
typedef struct {
	char	*armed;		/* the path the call at work looks up (its own copy of the name) */
	char	*next;		/* where the walk goes on, Kmalloc'd: taken by xl_next or freed by xl_end */
	INT	hops;		/* links followed up to next */
	INT	carry;		/* links followed before the walk of armed began */
	BOOL	nomake;		/* next came from the last name of a path to make a file by */
} XLSLOT;

LOCAL XLSLOT	fs_xl[NUM_TSKID];

typedef struct {
	XLSLOT	save;		/* the slot as the call this one is within had it */
	XLSLOT	*s;		/* the calling task's slot, NULL when not a task */
	char	*buf;		/* the path looked up again, when not the caller's */
	BOOL	nomake;		/* buf is where a link as the last name leads: no file made there */
} XLWALK;

LOCAL XLSLOT *xl_slot( void )
{
	ID	tid = tk_get_tid();

	return ( tid > 0 && tid <= NUM_TSKID ) ? &fs_xl[tid - 1] : NULL;
}

/* A call taking path begins: armed when arm, else nothing of it is walked again */
LOCAL CONST char *xl_begin( XLWALK *w, CONST char *path, BOOL arm )
{
	w->buf = NULL;
	w->nomake = FALSE;
	w->s = xl_slot();
	if ( w->s != NULL ) {
		w->save = *w->s;
		w->s->armed = ( arm ) ? (char *)path : NULL;
		w->s->next = NULL;
		w->s->hops = 0;
		w->s->carry = 0;
		w->s->nomake = FALSE;
	}
	return path;
}

/*
 * After one try of the call, *p_r its result: TRUE with *p_path the path
 * to try again with when the walk went onto another mount, FALSE when
 * the call is done (an EX_XLINK with no path kept turned to EX_NOENT)
 */
LOCAL BOOL xl_next( XLWALK *w, CONST char **p_path, INT *p_r )
{
	XLSLOT	*s = w->s;

	if ( *p_r != EX_XLINK ) {
		return FALSE;
	}
	if ( s == NULL || s->armed == NULL || s->next == NULL ) {
		*p_r = EX_NOENT;
		return FALSE;
	}
	if ( w->buf != NULL ) Kfree(w->buf);
	w->buf = s->next;
	s->next = NULL;
	s->armed = w->buf;
	s->carry = s->hops;
	w->nomake = (BOOL)( w->nomake || s->nomake );
	*p_path = w->buf;
	return TRUE;
}

/* The call done with result r: its slot given back, nothing of it kept */
LOCAL INT xl_end( XLWALK *w, INT r )
{
	if ( w->s != NULL ) {
		if ( w->s->next != NULL ) Kfree(w->s->next);
		*w->s = w->save;
	}
	if ( w->buf != NULL ) Kfree(w->buf);
	return ( r == EX_XLINK ) ? EX_NOENT : r;
}

/* The body of a call taking path: tried again for as long as the walk goes onto another mount */
#define XL_RUN(path, arm, call)						\
	XLWALK		w_;						\
	CONST char	*xp = xl_begin(&w_, (path), (BOOL)( arm ));	\
	INT		r_;						\
	do {								\
		r_ = (INT)( call );					\
	} while ( xl_next(&w_, &xp, &r_) );				\
	return xl_end(&w_, r_);

EXPORT BOOL knl_fs_xl_armed( CONST char *path, INT *p_hops )
{
	XLSLOT	*s = xl_slot();
	INT	i;

	if ( s == NULL || s->armed == NULL || path == NULL ) {
		return FALSE;
	}
	for ( i = 0; s->armed[i] != 0 && s->armed[i] == path[i]; i++ ) ;
	if ( s->armed[i] != path[i] ) {
		return FALSE;
	}
	if ( p_hops != NULL ) *p_hops = s->carry;
	return TRUE;
}

EXPORT BOOL knl_fs_xl_leave( CONST char *np, INT hops, BOOL nomake )
{
	XLSLOT	*s = xl_slot();
	T_MOUNT	*m;
	char	*c;
	INT	n;
	BOOL	other;

	if ( s == NULL || s->armed == NULL || np == NULL ) {
		return FALSE;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = find_mount(np, NULL);
	other = (BOOL)( m != NULL && m->pathlen > 1 );
	tk_unl_mtx(fs_mtxid);
	if ( !other ) {
		return FALSE;
	}
	n = str_len(np);
	c = (char *)Kmalloc((SZ)n + 1);
	if ( c == NULL ) {
		return FALSE;
	}
	knl_memcpy(c, np, (SZ)n + 1);
	if ( s->next != NULL ) Kfree(s->next);
	s->next = c;
	s->hops = hops;
	s->nomake = nomake;
	return TRUE;
}

/*
 * Open for a process (owner, its pid) or for the kernel (0). The mount
 * is looked up and the descriptor reserved under one lock, so the mount
 * cannot be taken down in between.
 */
LOCAL INT open_once( CONST char *path, UINT oflags, UINT mode, ID owner )
{
	CONST char	*rest;
	T_MOUNT		*m;
	T_FILE		*f = NULL;
	INT		fd = -1;
	UD		ino = 0;
	BOOL		kept = FALSE;
	ER		er;

	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = find_mount(path, &rest);
	if ( m == NULL ) {
		tk_unl_mtx(fs_mtxid);
		return EX_NOENT;
	}
	if ( mount_rdonly(m) && ( (oflags & O_ACCMODE) != O_RDONLY
				|| (oflags & (O_CREAT | O_TRUNC)) != 0 ) ) {
		tk_unl_mtx(fs_mtxid);
		return EX_ROFS;
	}
	f = file_new();
	if ( f != NULL ) {
		fd = slot_new(f, owner);
		if ( fd < 0 ) f->used = FALSE;
	}
	if ( fd < 0 ) {
		tk_unl_mtx(fs_mtxid);
		return EX_MFILE;
	}
	f->owner  = owner;
	f->mount  = m;
	f->oflags = oflags;
	f->cmode  = mode;
	f->busy   = 1;			/* the fimp works on it: not closed meanwhile */
	tk_unl_mtx(fs_mtxid);

	if ( (oflags & O_TRUNC) != 0 ) {
		kept = keep_ino(m, rest, &ino);
	}
	er = ( m->fimp->open != NULL ) ? m->fimp->open(m, rest, oflags, f) : EX_NOTSUP;
	if ( kept ) {
		keep_drop(m, ino);
	}
	if ( er < EX_OK ) {
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		fs_slot[fd].used = FALSE;
		fs_slot[fd].f = NULL;
		f->owner = 0;
		f->used = FALSE;
		tk_unl_mtx(fs_mtxid);
		return (INT)er;
	}
	if ( (oflags & O_APPEND) != 0 ) {
		f->offset = f->size;
	}
	fd_put(f);

	return fd;
}

EXPORT INT knl_fs_open_mode_as( CONST char *path, UINT oflags, UINT mode, ID owner )
{
	XL_RUN(path, TRUE, open_once(xp, ( w_.nomake ) ? ( oflags & ~(UINT)O_CREAT ) : oflags, mode, owner))
}

EXPORT INT knl_fs_open_fimp( CONST T_FIMP *fimp, ER (*open)( T_MOUNT *m, CONST void *arg, UINT oflags, T_FILE *f ),
			     CONST void *arg, UINT oflags, ID owner )
{
	T_MOUNT	*m = NULL;
	T_FILE	*f = NULL;
	INT	fd = -1, i;
	ER	er;

	if ( fimp == NULL || open == NULL || ( oflags & ( O_CREAT | O_TRUNC ) ) != 0 ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	for ( i = 0; i < fs_nmount; i++ ) {
		if ( fs_mount[i]->used && !fs_mount[i]->gone && fs_mount[i]->fimp == fimp ) {
			m = fs_mount[i];
			break;
		}
	}
	if ( m == NULL ) {
		tk_unl_mtx(fs_mtxid);
		return EX_NOENT;
	}
	if ( mount_rdonly(m) && ( oflags & O_ACCMODE ) != O_RDONLY ) {
		tk_unl_mtx(fs_mtxid);
		return EX_ROFS;
	}
	f = file_new();
	if ( f != NULL ) {
		fd = slot_new(f, owner);
		if ( fd < 0 ) f->used = FALSE;
	}
	if ( fd < 0 ) {
		tk_unl_mtx(fs_mtxid);
		return EX_MFILE;
	}
	f->owner  = owner;
	f->mount  = m;
	f->oflags = oflags;
	f->cmode  = FS_CMODE_NONE;
	f->busy   = 1;			/* the fimp works on it: not closed meanwhile */
	tk_unl_mtx(fs_mtxid);

	er = open(m, arg, oflags, f);
	if ( er < EX_OK ) {
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		fs_slot[fd].used = FALSE;
		fs_slot[fd].f = NULL;
		f->owner = 0;
		f->used = FALSE;
		tk_unl_mtx(fs_mtxid);
		return (INT)er;
	}
	fd_put(f);
	return fd;
}

EXPORT ER knl_fs_fd_with( INT fd, ER (*fn)( T_FILE *f, void *arg ), void *arg )
{
	T_FILE	*f = fd_get(fd);
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	er = ( f->mount == NULL || f->mount->gone ) ? EX_IO : fn(f, arg);
	fd_put(f);
	return er;
}

EXPORT INT knl_fs_open_as( CONST char *path, UINT oflags, ID owner )
{
	return knl_fs_open_mode_as(path, oflags, FS_CMODE_NONE, owner);
}

EXPORT INT fs_open( CONST char *path, UINT oflags )
{
	return knl_fs_open_mode_as(path, oflags, FS_CMODE_NONE, 0);
}

EXPORT INT fs_open_mode( CONST char *path, UINT oflags, UINT mode )
{
	return knl_fs_open_mode_as(path, oflags, mode & 07777, 0);
}

/*
 * The descriptor goes. When it was the last of its open file and no
 * call is at work on that, the file is closed: on a mount that is gone
 * by the fimp writing nothing, its volume no longer there (EX_IO says that
 * what was written last may not have reached it). The last one lets the
 * mount go.
 */
/*
 * Descriptor fd taken off the table, under the lock: its open file one
 * descriptor fewer. The open file when that was the last that named it
 * and no call works on it (the caller then closes it, file_last, with
 * the lock let go); NULL otherwise.
 */
LOCAL T_FILE *slot_take( INT fd )
{
	T_FILE	*f = fs_slot[fd].f;

	fs_slot[fd].used = FALSE;
	fs_slot[fd].f = NULL;
	fs_slot[fd].owner = 0;
	f->refs--;
	if ( f->refs != 0 || f->busy != 0 ) {
		return NULL;			/* another descriptor, or a waiter on it (knl_fs_wait_fd) */
	}
	f->busy = 1;
	return f;
}

/*
 * The descriptor fd closed; the record locks process lkowner holds on
 * its file go with it (design 7.2, the locks of files), whichever open file they were set
 * through
 */
EXPORT ER knl_fs_close_as( INT fd, ID lkowner )
{
	T_FILE	*f;
	void	*km;
	UD	kino;

	if ( fd < 0 || fd >= FS_MAX_FILE ) {
		return EX_BADF;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( !fs_slot[fd].used || fs_slot[fd].f == NULL ) {
		tk_unl_mtx(fs_mtxid);
		return EX_BADF;
	}
	lk_key(fs_slot[fd].f, &km, &kino);
	f = slot_take(fd);
	tk_unl_mtx(fs_mtxid);

	knl_fslk_close(km, kino, lkowner);
	return ( f != NULL ) ? file_last(f) : EX_OK;
}

EXPORT ER fs_close( INT fd )
{
	ID	owner;

	if ( fd < 0 || fd >= FS_MAX_FILE ) {
		return EX_BADF;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	owner = fs_slot[fd].used ? fs_slot[fd].owner : 0;
	tk_unl_mtx(fs_mtxid);
	return knl_fs_close_as(fd, owner);
}

/* Whether a descriptor is open and belongs to that owner */
EXPORT BOOL knl_fs_mine( INT fd, ID owner )
{
	BOOL	yes;

	if ( fd < 0 || fd >= FS_MAX_FILE || fs_mtxid <= 0 ) {
		return FALSE;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	yes = ( fs_slot[fd].used && fs_slot[fd].owner == owner );
	tk_unl_mtx(fs_mtxid);
	return yes;
}

/*
 * A process is ending: whatever it left open is closed. The table is
 * looked through under one hold of the lock, a handful of the process's
 * descriptors at a time. Taking the lock once per entry made every
 * ending a few thousand turns of a lock that the other endings and every
 * file call also want, and with many processes ending at once they
 * queued behind each other for minutes, the reaper among them.
 *
 * Each descriptor is taken off the table there and then, its owner
 * looked at under the same hold; only the open files no descriptor
 * names any more are closed with the lock let go. A number is never
 * kept across the lock: let go, it may be closed and given to another
 * process (fs_close looks at no owner), whose descriptor a close by
 * number would then take.
 */
#define FS_END_BATCH	32

EXPORT void knl_fs_prc_end( ID pid )
{
	INT	fd = 0, n, k, i;
	T_FILE	*got[FS_END_BATCH];
	void	*km[FS_END_BATCH];
	UD	kino[FS_END_BATCH];

	if ( pid <= 0 || fs_mtxid <= 0 ) {
		return;
	}
	while ( fd < FS_MAX_FILE ) {
		n = 0;
		k = 0;
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		for ( ; fd < FS_MAX_FILE && n < FS_END_BATCH && k < FS_END_BATCH; fd++ ) {
			if ( fs_slot[fd].used && fs_slot[fd].f != NULL && fs_slot[fd].owner == pid ) {
				T_FILE	*f;

				lk_key(fs_slot[fd].f, &km[k], &kino[k]);
				k++;
				f = slot_take(fd);
				if ( f != NULL ) got[n++] = f;
			}
		}
		tk_unl_mtx(fs_mtxid);

		for ( i = 0; i < k; i++ ) {
			knl_fslk_close(km[i], kino[i], pid);	/* the process's record locks */
		}
		for ( i = 0; i < n; i++ ) {
			(void)file_last(got[i]);
		}
	}
}

/* A second descriptor of the same open file, for owner */
EXPORT INT knl_fs_dup_as( INT fd, ID owner )
{
	INT	nfd = EX_BADF;

	if ( fd < 0 || fd >= FS_MAX_FILE ) {
		return EX_BADF;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( fs_slot[fd].used && fs_slot[fd].f != NULL ) {
		nfd = slot_new(fs_slot[fd].f, owner);
		if ( nfd < 0 ) nfd = EX_MFILE;
	}
	tk_unl_mtx(fs_mtxid);

	return nfd;
}

EXPORT INT fs_dup( INT fd )
{
	return knl_fs_dup_as(fd, 0);
}

/*
 * Descriptors of 'from' given to 'to' as well: each of the open files
 * gets one more descriptor, owned by 'to'. All or none.
 */
EXPORT ER knl_fs_give( CONST INT *fds, INT n, ID from, ID to, INT *out )
{
	INT	i, j;
	ER	er = EX_OK;

	if ( n < 0 || ( n > 0 && ( fds == NULL || out == NULL ) ) ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	for ( i = 0; i < n; i++ ) {
		INT	fd = fds[i];

		if ( fd < 0 || fd >= FS_MAX_FILE || !fs_slot[fd].used || fs_slot[fd].owner != from ) {
			er = EX_BADF;
			break;
		}
		out[i] = slot_new(fs_slot[fd].f, to);
		if ( out[i] < 0 ) {
			er = EX_MFILE;
			break;
		}
	}
	if ( er < EX_OK ) {
		for ( j = 0; j < i; j++ ) {
			fs_slot[out[j]].f->refs--;	/* the caller's still name them */
			fs_slot[out[j]].used = FALSE;
			fs_slot[out[j]].f = NULL;
		}
	}
	tk_unl_mtx(fs_mtxid);

	return er;
}

/*
 * A pipe: two open files of the pipe fimp, the reading end in fd[0], the
 * writing end in fd[1], owned by owner.
 */
IMPORT ER knl_pipe_make( T_FILE *rd, T_FILE *wr );

EXPORT ER knl_fs_pipe_as( INT fd[2], ID owner )
{
	T_FILE	*r = NULL, *w = NULL;
	INT	a = -1, b = -1;
	ER	er;

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	r = file_new();
	w = ( r != NULL ) ? file_new() : NULL;
	if ( w != NULL ) {
		a = slot_new(r, owner);
		b = ( a >= 0 ) ? slot_new(w, owner) : -1;
	}
	if ( b < 0 ) {
		if ( a >= 0 ) { fs_slot[a].used = FALSE; fs_slot[a].f = NULL; }
		if ( r != NULL ) r->used = FALSE;
		if ( w != NULL ) w->used = FALSE;
		tk_unl_mtx(fs_mtxid);
		return EX_MFILE;
	}
	r->mount = w->mount = &fs_pipe_mount;
	r->owner = w->owner = owner;
	r->oflags = O_RDONLY;
	w->oflags = O_WRONLY;
	r->mode = w->mode = FS_IFIFO;
	tk_unl_mtx(fs_mtxid);

	er = knl_pipe_make(r, w);
	if ( er < EX_OK ) {
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		fs_slot[a].used = fs_slot[b].used = FALSE;
		fs_slot[a].f = fs_slot[b].f = NULL;
		r->used = w->used = FALSE;
		tk_unl_mtx(fs_mtxid);
		return er;
	}
	fd[0] = a;
	fd[1] = b;
	return EX_OK;
}

EXPORT ER fs_pipe( INT fd[2] )
{
	return knl_fs_pipe_as(fd, 0);
}


/* The descriptor's mount went with its device: nothing is asked of the fimp */
#define GONE(f)		( (f)->mount->gone )

/*
 * The most one read or write moves: what its INT answer can count,
 * whole pages of it. A larger request moves that much and answers so;
 * the caller goes on from there, as with any short read or write.
 */
#define FS_RW_MAX	( (SZ)0x7FFFF000 )

/* ---------------------------------------------------------------- the offset lock */

/*
 * An open file of a regular file or a directory has a lock of its
 * offset: a read, write, lseek or getdents through any descriptor of it
 * takes the offset, moves it on and puts it back under the lock, so
 * that threads sharing a descriptor (or a parent and a child it was
 * handed to) take the offset in turn, and an O_APPEND write finds the
 * end and writes there with no other write of the open file between.
 * A pipe or a device has none: their reads may wait without end, and
 * their offset means nothing.
 *
 * The mutex of a slot of fs_file is made the first time it is wanted
 * and kept for the life of the system. The task holding it may take it
 * again (knl_fs_pos_hold around the pieces of one transfer, then each
 * piece's fs_read): fs_pos_dep counts that.
 */
LOCAL ID	fs_pos_mtx[FS_MAX_FILE];
LOCAL ID	fs_pos_tsk[FS_MAX_FILE];
LOCAL INT	fs_pos_dep[FS_MAX_FILE];

/* The slot of f's offset lock, -1 when f has none */
LOCAL INT pos_slot( T_FILE *f )
{
	if ( f < &fs_file[0] || f >= &fs_file[FS_MAX_FILE] ) return -1;
	if ( f->mode != FS_IFREG && f->mode != FS_IFDIR ) return -1;
	return (INT)( f - fs_file );
}

/* f's offset taken: EX_OK (also when it has no lock), EX_INTR when the wait was ended, EX_NOMEM */
LOCAL ER pos_lock( T_FILE *f )
{
	INT	i = pos_slot(f);
	ID	me, id;

	if ( i < 0 ) return EX_OK;
	me = tk_get_tid();
	id = __atomic_load_n(&fs_pos_mtx[i], __ATOMIC_ACQUIRE);
	if ( id > 0 && fs_pos_tsk[i] == me ) {
		T_RMTX	rm;

		/* the task's own hold, unless it is a number left by a task that ended */
		if ( tk_ref_mtx(id, &rm) >= E_OK && rm.htsk == me ) {
			fs_pos_dep[i]++;
			return EX_OK;
		}
	}
	if ( id <= 0 ) {
		T_CMTX	cm;

		knl_memset(&cm, 0, sizeof(cm));
		cm.mtxatr = TA_INHERIT;
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		id = fs_pos_mtx[i];
		if ( id <= 0 ) {
			id = tk_cre_mtx(&cm);
			if ( id > 0 ) __atomic_store_n(&fs_pos_mtx[i], id, __ATOMIC_RELEASE);
		}
		tk_unl_mtx(fs_mtxid);
		if ( id <= 0 ) return EX_NOMEM;
	}
	if ( tk_loc_mtx(id, TMO_FEVR) < E_OK ) return EX_INTR;
	fs_pos_tsk[i] = me;
	fs_pos_dep[i] = 1;
	return EX_OK;
}

/* What pos_lock took let go */
LOCAL void pos_unlock( T_FILE *f )
{
	INT	i = pos_slot(f);

	if ( i < 0 || fs_pos_tsk[i] != tk_get_tid() ) return;
	if ( --fs_pos_dep[i] > 0 ) return;
	fs_pos_tsk[i] = 0;
	tk_unl_mtx(fs_pos_mtx[i]);
}

EXPORT T_FILE *knl_fs_pos_hold( INT fd )
{
	T_FILE	*f = fd_get(fd);

	if ( f == NULL ) return NULL;
	if ( pos_slot(f) < 0 || GONE(f) || pos_lock(f) < EX_OK ) {
		fd_put(f);
		return NULL;
	}
	return f;
}

EXPORT void knl_fs_pos_free( T_FILE *f )
{
	if ( f == NULL ) return;
	pos_unlock(f);
	fd_put(f);
}

/* The size of the open file now: the fimp's, when another open file of it may have changed it */
LOCAL UD file_size( T_FILE *f )
{
	if ( f->mode == FS_IFREG && f->mount->fimp->cursize != NULL ) {
		return f->mount->fimp->cursize(f);
	}
	return f->size;
}

EXPORT INT fs_read( INT fd, void *buf, SZ len )
{
	T_FILE	*f = fd_get(fd);
	INT	r;

	if ( f == NULL || buf == NULL ) {
		if ( f != NULL ) fd_put(f);
		return EX_BADF;
	}
	if ( GONE(f) ) {
		r = EX_IO;
	} else if ( (f->oflags & O_ACCMODE) == O_WRONLY ) {
		r = EX_BADF;
	} else if ( f->mode == FS_IFDIR ) {
		r = EX_ISDIR;
	} else if ( len == 0 ) {
		r = 0;
	} else if ( len < 0 ) {
		r = EX_INVAL;
	} else if ( f->mount->fimp->read == NULL ) {
		r = EX_NOTSUP;
	} else if ( ( r = pos_lock(f) ) >= EX_OK ) {
		if ( len > FS_RW_MAX ) len = FS_RW_MAX;
		r = f->mount->fimp->read(f, buf, len);
		pos_unlock(f);
	}
	fd_put(f);
	return r;
}

EXPORT INT fs_write( INT fd, CONST void *buf, SZ len )
{
	T_FILE	*f = fd_get(fd);
	INT	r;

	if ( f == NULL || buf == NULL ) {
		if ( f != NULL ) fd_put(f);
		return EX_BADF;
	}
	if ( GONE(f) ) {
		r = EX_IO;
	} else if ( (f->oflags & O_ACCMODE) == O_RDONLY ) {
		r = EX_BADF;
	} else if ( f->mode == FS_IFDIR ) {
		r = EX_ISDIR;
	} else if ( len == 0 ) {
		r = 0;
	} else if ( len < 0 ) {
		r = EX_INVAL;
	} else if ( f->mount->fimp->write == NULL ) {
		r = EX_NOTSUP;
	} else if ( ( r = pos_lock(f) ) >= EX_OK ) {
		if ( len > FS_RW_MAX ) len = FS_RW_MAX;
		if ( (f->oflags & O_APPEND) != 0 && f->mode == FS_IFREG ) {
			f->offset = f->size;	/* the fimp finds the end again under its own lock */
		}
		r = f->mount->fimp->write(f, buf, len);
		pos_unlock(f);
		keep_file(f);
	}
	fd_put(f);
	return r;
}

/*
 * The vector read or written at off: the fimp's own when it has one;
 * else, for a regular file, the open file's offset put there and back
 * under its lock, the fimp's read or write called piece by piece.
 */
LOCAL INT prw_vec( INT fd, CONST T_FSIOV *iov, INT cnt, D off, BOOL wr )
{
	CONST T_FIMP *fi;
	T_FILE	*f;
	SZ	total = 0;
	UD	was;
	INT	i, r;

	if ( cnt < 0 || ( cnt > 0 && iov == NULL ) ) return EX_INVAL;
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len < 0 || iov[i].len > FS_RW_MAX - total ) return EX_INVAL;
		if ( iov[i].len > 0 && iov[i].base == NULL ) return EX_FAULT;
		total += iov[i].len;
	}
	f = fd_get(fd);
	if ( f == NULL ) return EX_BADF;
	fi = f->mount->fimp;
	if ( GONE(f) ) {
		r = EX_IO;
	} else if ( f->mode == FS_IFIFO || ( f->mode != FS_IFREG && f->mode != FS_IFDIR
					     && ( wr ? fi->pwritev : fi->preadv ) == NULL ) ) {
		r = EX_SPIPE;
	} else if ( (f->oflags & O_ACCMODE) == ( wr ? O_RDONLY : O_WRONLY ) ) {
		r = EX_BADF;
	} else if ( f->mode == FS_IFDIR ) {
		r = EX_ISDIR;
	} else if ( off < 0 ) {
		r = EX_INVAL;
	} else if ( total == 0 ) {
		r = 0;
	} else if ( ( wr ? fi->pwritev : fi->preadv ) != NULL ) {
		r = wr ? fi->pwritev(f, iov, cnt, (UD)off) : fi->preadv(f, iov, cnt, (UD)off);
	} else if ( wr ? fi->write == NULL : fi->read == NULL ) {
		r = EX_NOTSUP;
	} else if ( ( r = pos_lock(f) ) >= EX_OK ) {
		was = f->offset;
		f->offset = ( wr && (f->oflags & O_APPEND) != 0 ) ? f->size : (UD)off;
		total = 0;
		for ( i = 0; i < cnt; i++ ) {
			if ( iov[i].len == 0 ) continue;
			r = wr ? fi->write(f, iov[i].base, iov[i].len) : fi->read(f, iov[i].base, iov[i].len);
			if ( r < 0 ) break;
			total += r;
			if ( r < iov[i].len ) break;
		}
		if ( total > 0 || r >= 0 ) r = (INT)total;
		f->offset = was;
		pos_unlock(f);
	}
	if ( wr && r > 0 ) keep_file(f);
	fd_put(f);
	return r;
}

EXPORT INT fs_preadv( INT fd, CONST T_FSIOV *iov, INT cnt, D off )	{ return prw_vec(fd, iov, cnt, off, FALSE); }
EXPORT INT fs_pwritev( INT fd, CONST T_FSIOV *iov, INT cnt, D off )	{ return prw_vec(fd, iov, cnt, off, TRUE); }

EXPORT INT fs_pread( INT fd, void *buf, SZ len, D off )
{
	T_FSIOV	v;

	if ( len > FS_RW_MAX ) len = FS_RW_MAX;
	v.base = buf;
	v.len = len;
	return prw_vec(fd, &v, 1, off, FALSE);
}

EXPORT INT fs_pwrite( INT fd, CONST void *buf, SZ len, D off )
{
	T_FSIOV	v;

	if ( len > FS_RW_MAX ) len = FS_RW_MAX;
	v.base = (void *)buf;
	v.len = len;
	return prw_vec(fd, &v, 1, off, TRUE);
}

/*
 * readv and writev of the kernel: the vector at the descriptor's offset,
 * the offset's lock held across it (a pipe or a terminal has none), each
 * piece an fs_read or fs_write of the same task, which passes the lock
 */
LOCAL INT rw_vec( INT fd, CONST T_FSIOV *iov, INT cnt, BOOL wr )
{
	T_FILE	*hold;
	SZ	total = 0;
	INT	i, r = 0;

	if ( cnt < 0 || ( cnt > 0 && iov == NULL ) ) return EX_INVAL;
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len < 0 || iov[i].len > FS_RW_MAX - total ) return EX_INVAL;
		total += iov[i].len;
	}
	hold = knl_fs_pos_hold(fd);
	total = 0;
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len == 0 ) continue;
		r = wr ? fs_write(fd, iov[i].base, iov[i].len) : fs_read(fd, iov[i].base, iov[i].len);
		if ( r < 0 ) break;
		total += r;
		if ( r < iov[i].len ) break;
	}
	knl_fs_pos_free(hold);
	return ( total > 0 || r >= 0 ) ? (INT)total : r;
}

EXPORT INT fs_readv( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return rw_vec(fd, iov, cnt, FALSE); }
EXPORT INT fs_writev( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return rw_vec(fd, iov, cnt, TRUE); }

EXPORT D fs_lseek( INT fd, D offset, INT whence )
{
	T_FILE	*f = fd_get(fd);
	D	pos;

	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( GONE(f) ) {
		fd_put(f);
		return EX_IO;
	}
	if ( f->mode == FS_IFIFO ) {
		fd_put(f);
		return EX_SPIPE;		/* a pipe has no offset, as lseek(2) */
	}
	pos = pos_lock(f);
	if ( pos < EX_OK ) {
		fd_put(f);
		return pos;
	}
	switch ( whence ) {
	  case SEEK_SET_:	pos = offset;				break;
	  case SEEK_CUR_:	pos = (D)f->offset + offset;		break;
	  case SEEK_END_:	pos = (D)file_size(f) + offset;		break;
	  default:		pos = EX_INVAL;				break;
	}
	if ( pos >= 0 ) {
		f->offset = (UD)pos;
	} else if ( whence >= SEEK_SET_ && whence <= SEEK_END_ ) {
		pos = EX_INVAL;
	}
	pos_unlock(f);
	fd_put(f);

	return pos;
}

LOCAL ER stat_once( CONST char *path, T_FSTAT *st )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( path == NULL || st == NULL ) {
		return EX_INVAL;
	}
	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( m->fimp->stat != NULL ) {
		er = m->fimp->stat(m, rest, st);
	} else if ( m->fimp->xstat != NULL ) {
		T_FSXSTAT	x;

		er = m->fimp->xstat(m, rest, &x);
		if ( er >= EX_OK ) *st = x.st;
	} else {
		er = EX_NOTSUP;
	}
	if ( er >= EX_OK ) {
		mount_obj(m, &st->dev);
	}
	mount_put(m);

	return er;
}

EXPORT ER fs_stat( CONST char *path, T_FSTAT *st )
{
	XL_RUN(path, TRUE, stat_once(xp, st))
}

EXPORT ER fs_fstat( INT fd, T_FSTAT *st )
{
	T_FSXSTAT	x;
	ER		er;

	if ( st == NULL ) {
		return EX_BADF;
	}
	er = fs_fxstat(fd, &x);
	if ( er >= EX_OK ) {
		*st = x.st;
	}
	return er;
}

/* What the layer fills in where a fimp said nothing */
LOCAL void xstat_fill( T_FSXSTAT *x )
{
	if ( x->nlink == 0 ) x->nlink = 1;
	if ( x->atime == 0 ) x->atime = x->st.mtime;
	if ( x->ctime == 0 ) x->ctime = x->st.mtime;
	if ( x->blksize == 0 ) x->blksize = 4096;
}

EXPORT ER fs_fxstat( INT fd, T_FSXSTAT *st )
{
	T_FILE	*f = fd_get(fd);
	ER	er = EX_OK;

	if ( f == NULL || st == NULL ) {
		if ( f != NULL ) fd_put(f);
		return EX_BADF;
	}
	knl_memset(st, 0, sizeof(*st));
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( f->mount->fimp->fxstat != NULL ) {
		er = f->mount->fimp->fxstat(f, st);
	} else {
		st->st.mode  = f->mode | FS_IRWXU;
		st->st.size  = file_size(f);
		st->st.mtime = 0;
		st->st.ino   = f->ino;
	}
	if ( er >= EX_OK ) {
		if ( f->mount != &fs_pipe_mount ) {
			mount_obj(f->mount, &st->st.dev);
		}
		xstat_fill(st);
	}
	fd_put(f);

	return er;
}

EXPORT ER fs_fsearch( INT fd )
{
	T_FILE	*f = fd_get(fd);
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( ( f->mode & FS_IFMT ) != FS_IFDIR ) {
		er = EX_NOTDIR;
	} else if ( f->mount->fimp->search != NULL ) {
		er = f->mount->fimp->search(f);
	} else {
		er = EX_OK;
	}
	fd_put(f);
	return er;
}

LOCAL ER xstat_once( CONST char *path, T_FSXSTAT *st )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( path == NULL || st == NULL ) {
		return EX_INVAL;
	}
	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	knl_memset(st, 0, sizeof(*st));
	if ( m->fimp->xstat != NULL ) {
		er = m->fimp->xstat(m, rest, st);
	} else if ( m->fimp->stat != NULL ) {
		er = m->fimp->stat(m, rest, &st->st);
		if ( er >= EX_OK ) {
			st->st.mode = ( st->st.mode & FS_IFMT ) | ( ( st->st.mode & FS_IFDIR ) ? 0755 : 0644 );
		}
	} else {
		er = EX_NOTSUP;
	}
	if ( er >= EX_OK ) {
		mount_obj(m, &st->st.dev);
		xstat_fill(st);
	}
	mount_put(m);

	return er;
}

EXPORT ER fs_xstat( CONST char *path, T_FSXSTAT *st )
{
	XL_RUN(path, TRUE, xstat_once(xp, st))
}

EXPORT ER fs_ftruncate( INT fd, UD len )
{
	T_FILE	*f = fd_get(fd);
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( (f->oflags & O_ACCMODE) == O_RDONLY ) {
		er = EX_BADF;
	} else if ( GONE(f) ) {
		er = EX_IO;
	} else if ( f->mount->fimp->truncate == NULL ) {
		er = EX_NOTSUP;
	} else if ( ( er = pos_lock(f) ) >= EX_OK ) {
		/* a fimp may pull the offset back within the new size (FAT) */
		er = f->mount->fimp->truncate(f, len);
		pos_unlock(f);
		keep_file(f);
	}
	fd_put(f);
	return er;
}

EXPORT ER fs_truncate( CONST char *path, UD len )
{
	INT	fd;
	ER	er;

	fd = fs_open(path, O_WRONLY);
	if ( fd < 0 ) {
		return (ER)fd;
	}
	er = fs_ftruncate(fd, len);
	fs_close(fd);

	return er;
}

EXPORT INT fs_getdents( INT fd, T_DIRENT *buf, INT nent )
{
	T_FILE	*f = fd_get(fd);
	INT	r;

	if ( f == NULL || buf == NULL || nent <= 0 ) {
		if ( f != NULL ) fd_put(f);
		return EX_BADF;
	}
	if ( GONE(f) ) {
		r = EX_IO;
	} else if ( f->mode != FS_IFDIR ) {
		r = EX_NOTDIR;
	} else if ( f->mount->fimp->getdents == NULL ) {
		r = EX_NOTSUP;
	} else if ( ( r = pos_lock(f) ) >= EX_OK ) {
		r = f->mount->fimp->getdents(f, buf, nent);
		pos_unlock(f);
	}
	fd_put(f);
	return r;
}

EXPORT ER fs_ioctl( INT fd, UINT cmd, void *arg )
{
	T_FILE	*f = fd_get(fd);
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( f->mount->fimp->ioctl != NULL ) {
		er = f->mount->fimp->ioctl(f, cmd, arg);
	} else {
		er = EX_NOTTY;
	}
	fd_put(f);
	return er;
}

/* The flags of the open file: the access, O_APPEND and FS_O_NONBLOCK; only the last two are set */
EXPORT INT fs_fcntl( INT fd, INT cmd, INT arg )
{
	T_FILE	*f = fd_get(fd);
	INT	r = EX_INVAL;

	if ( f == NULL ) {
		return EX_BADF;
	}
	switch ( cmd ) {
	  case FS_F_GETFL:
		r = (INT)( f->oflags & ( O_ACCMODE | O_APPEND | FS_O_NONBLOCK ) );
		break;
	  case FS_F_SETFL:
		f->oflags = ( f->oflags & ~(UINT)( O_APPEND | FS_O_NONBLOCK ) )
			  | ( (UINT)arg & ( O_APPEND | FS_O_NONBLOCK ) );
		r = EX_OK;
		knl_fs_wake();
		break;
	  default:
		break;
	}
	fd_put(f);
	return r;
}

/* ---------------------------------------------------------------- locks */

#define LK_LAST		0x7FFFFFFFFFFFFFFFLL

EXPORT ER knl_fs_lock_as( INT fd, INT cmd, T_FSLOCK *lk, ID owner )
{
	T_FILE	*f;
	void	*km;
	UD	kino;
	D	start = 0, end = LK_LAST;
	UINT	acc;
	ER	er;

	if ( lk == NULL || ( cmd & 0x0F ) > FS_LK_WAIT
	  || lk->type < FS_LK_UNLCK || lk->type > FS_LK_WRLCK ) {
		return EX_INVAL;
	}
	if ( ( cmd & FS_LK_FLOCK ) != 0 && ( cmd & 0x0F ) == FS_LK_GET ) {
		return EX_INVAL;
	}
	if ( ( cmd & FS_LK_FLOCK ) == 0 ) {
		/* the range: len 0 to the end, a negative len the bytes before start */
		if ( lk->start < 0 ) return EX_INVAL;
		if ( lk->len > 0 ) {
			if ( lk->len - 1 > LK_LAST - lk->start ) return EX_INVAL;
			start = lk->start;
			end = lk->start + lk->len - 1;
		} else if ( lk->len < 0 ) {
			if ( lk->start + lk->len < 0 ) return EX_INVAL;
			start = lk->start + lk->len;
			end = lk->start - 1;
		} else {
			start = lk->start;
		}
	}
	f = fd_get(fd);
	if ( f == NULL ) {
		return EX_BADF;
	}
	acc = f->oflags & O_ACCMODE;
	if ( ( cmd & FS_LK_FLOCK ) == 0 && ( cmd & 0x0F ) != FS_LK_GET
	  && ( ( lk->type == FS_LK_RDLCK && acc == O_WRONLY )
	    || ( lk->type == FS_LK_WRLCK && acc == O_RDONLY ) ) ) {
		er = EX_BADF;			/* a lock asks for the access it is about */
	} else {
		lk_key(f, &km, &kino);
		er = knl_fslk_op(km, kino, f, cmd, lk, owner, start, end);
	}
	fd_put(f);
	return er;
}

/* The record locks are the descriptor's owner's, the process its close lets them go for (fs_close) */
EXPORT ER fs_lock( INT fd, INT cmd, T_FSLOCK *lk )
{
	ID	owner;

	if ( fd < 0 || fd >= FS_MAX_FILE ) {
		return EX_BADF;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	owner = fs_slot[fd].used ? fs_slot[fd].owner : 0;
	tk_unl_mtx(fs_mtxid);
	return knl_fs_lock_as(fd, cmd, lk, owner);
}

EXPORT BOOL knl_fs_fd_ino( INT fd, void **p_mount, UD *p_ino )
{
	T_FILE	*f = fd_get(fd);

	if ( f == NULL ) {
		return FALSE;
	}
	lk_key(f, p_mount, p_ino);
	fd_put(f);
	return TRUE;
}

/* The mount pipes are open files of: a FIFO opened by its name becomes one of them (pipefs.c) */
EXPORT T_MOUNT *knl_fs_pipe_mount( void )
{
	return &fs_pipe_mount;
}

/* A file a waiter held let go (knl_fs_wait_fd) */
LOCAL void wait_rel( void *arg )
{
	fd_put((T_FILE *)arg);
}

/*
 * w put on the wait queues of descriptor fd's open file (the fimp's
 * pollwait), and the file held until the wait ends, so that its queues
 * stay while w is on them. A file whose fimp has no pollwait is looked
 * at again on every knl_fs_wake only.
 */
EXPORT ER knl_fs_wait_fd( T_FSWAITER *w, INT fd, UINT events )
{
	T_FILE	*f = fd_get(fd);
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( GONE(f) || f->mount->fimp->pollwait == NULL ) {
		fd_put(f);
		return EX_OK;
	}
	er = knl_fs_wait_hold(w, wait_rel, f);
	if ( er < E_OK ) {
		fd_put(f);
		return EX_NOMEM;
	}
	f->mount->fimp->pollwait(f, events, w);
	return EX_OK;
}

/*
 * The identity of the open file descriptor fd names (knl_fs_poll_id):
 * the same for every descriptor of it, in any process, and never that
 * of another open file, even one later made in the same entry; 0 for no
 * open file.
 */
EXPORT UD knl_fs_file_id( INT fd )
{
	UD	id = 0;
	INT	i;

	if ( fd < 0 || fd >= FS_MAX_FILE || fs_mtxid <= 0 ) {
		return 0;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( fs_slot[fd].used && fs_slot[fd].f != NULL ) {
		i = (INT)( fs_slot[fd].f - fs_file );
		id = ( (UD)fs_file_gen[i] << 32 ) | (UD)( i + 1 );
	}
	tk_unl_mtx(fs_mtxid);
	return id;
}

/* The open file of identity id held busy until fd_put; NULL when no descriptor names it any more */
LOCAL T_FILE *id_get( UD id )
{
	T_FILE	*f = NULL;
	INT	i = (INT)( id & 0xFFFFFFFFULL ) - 1;

	if ( i < 0 || i >= FS_MAX_FILE || fs_mtxid <= 0 ) {
		return NULL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( fs_file[i].used && fs_file[i].refs > 0 && fs_file_gen[i] == (UW)( id >> 32 ) ) {
		f = &fs_file[i];
		f->busy++;
	}
	tk_unl_mtx(fs_mtxid);
	return f;
}

/*
 * Which of events (FS_POLL_*) the open file of identity id is ready for,
 * as fs_poll looks at a descriptor; FS_POLL_NVAL once no descriptor of
 * any process names it. w, unless NULL, is put on its wait queues and
 * the file held until the wait ends, as knl_fs_wait_fd does. For a
 * watcher that keeps the open file rather than a number of a process's
 * (an epoll of the Linux layer).
 */
EXPORT UINT knl_fs_poll_id( UD id, UINT events, T_FSWAITER *w )
{
	T_FILE	*f = id_get(id);
	UINT	r;

	if ( f == NULL ) {
		return FS_POLL_NVAL;
	}
	events |= FS_POLL_ERR | FS_POLL_HUP;
	if ( w != NULL && !GONE(f) && f->mount->fimp->pollwait != NULL ) {
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		f->busy++;			/* the wait's own hold */
		tk_unl_mtx(fs_mtxid);
		if ( knl_fs_wait_hold(w, wait_rel, f) < E_OK ) {
			fd_put(f);
		} else {
			f->mount->fimp->pollwait(f, events, w);
		}
	}
	if ( GONE(f) ) {
		r = FS_POLL_ERR;
	} else if ( f->mount->fimp->poll != NULL ) {
		r = f->mount->fimp->poll(f, events) & events;
	} else {
		r = events & ( FS_POLL_IN | FS_POLL_OUT );
	}
	fd_put(f);
	return r;
}

/*
 * Which of the descriptors are ready: a fimp without poll is always
 * ready for what was asked (a file on a volume never waits). A wait is
 * put on the queues of every descriptor before the first look (design
 * 7.2, waits), and looks again whenever one of them is woken; a signal
 * to be handed over stops it (EX_INTR).
 */
EXPORT INT fs_poll( T_FSPOLL *fds, INT n, TMO tmout )
{
	T_FSWAITER w;
	UD	until = 0;
	BOOL	waiting = FALSE, first = TRUE;
	INT	i, ready;
	ER	er;

	if ( n < 0 || ( n > 0 && fds == NULL ) ) {
		return EX_INVAL;
	}
	if ( tmout != TMO_POL ) {
		if ( tmout != TMO_FEVR ) {
			(void)ts_get_mono(&until);
			until += (UD)tmout * 1000000ULL;
		}
		if ( knl_fs_wait_begin(&w) < E_OK ) {
			return EX_NOMEM;
		}
		waiting = TRUE;
	}
	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		ready = 0;
		for ( i = 0; i < n; i++ ) {
			T_FILE	*f;
			UINT	ev = fds[i].events | FS_POLL_ERR | FS_POLL_HUP;

			fds[i].revents = 0;
			if ( fds[i].fd < 0 ) continue;
			if ( waiting && first ) (void)knl_fs_wait_fd(&w, fds[i].fd, ev);
			f = fd_get(fds[i].fd);
			if ( f == NULL ) {
				fds[i].revents = FS_POLL_NVAL;
			} else {
				if ( GONE(f) ) {
					fds[i].revents = FS_POLL_ERR;
				} else if ( f->mount->fimp->poll != NULL ) {
					fds[i].revents = f->mount->fimp->poll(f, ev) & ev;
				} else {
					fds[i].revents = fds[i].events & ( FS_POLL_IN | FS_POLL_OUT );
				}
				fd_put(f);
			}
			if ( fds[i].revents != 0 ) ready++;
		}
		first = FALSE;
		if ( ready > 0 || !waiting ) {
			break;
		}
		er = knl_fs_wait(&w, until);
		if ( er == EX_INTR ) {
			ready = EX_INTR;
			break;
		}
		if ( er == E_TMOUT ) {
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return ready;
}

/* ---------------------------------------------------------------- names */

#define FS_PATH_OP(fn, member)						\
	CONST char *rest;						\
	T_MOUNT	*m;							\
	ER	er;							\
	er = path_check(path);						\
	if ( er < EX_OK ) return er;					\
	m = mount_get(path, &rest);					\
	if ( m == NULL ) return EX_NOENT;				\
	if ( mount_rdonly(m) ) {					\
		er = EX_ROFS;						\
	} else {							\
		er = ( m->fimp->member != NULL ) ? m->fimp->member(m, rest) : EX_NOTSUP; \
	}								\
	mount_put(m);							\
	return er;

LOCAL ER mkdir_once( CONST char *path )
{
	FS_PATH_OP(fs_mkdir, mkdir)
}

EXPORT ER fs_mkdir( CONST char *path )
{
	XL_RUN(path, TRUE, mkdir_once(xp))
}

LOCAL ER rmdir_once( CONST char *path )
{
	FS_PATH_OP(fs_rmdir, rmdir)
}

EXPORT ER fs_rmdir( CONST char *path )
{
	XL_RUN(path, TRUE, rmdir_once(xp))
}

/* The file's number told to what keeps files as it goes: its first cluster may be another's next */
LOCAL ER unlink_once( CONST char *path )
{
	CONST char *rest;
	T_MOUNT	*m;
	UD	ino = 0;
	BOOL	kept;
	ER	er;

	er = path_check(path);
	if ( er < EX_OK ) return er;
	m = mount_get(path, &rest);
	if ( m == NULL ) return EX_NOENT;
	if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		kept = keep_ino(m, rest, &ino);
		er = ( m->fimp->unlink != NULL ) ? m->fimp->unlink(m, rest) : EX_NOTSUP;
		if ( kept ) keep_drop(m, ino);
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_unlink( CONST char *path )
{
	XL_RUN(path, TRUE, unlink_once(xp))
}

LOCAL ER utime_once( CONST char *path, UD mtime )
{
	CONST char *rest;
	T_MOUNT	*m;
	ER	er;

	er = path_check(path);
	if ( er < EX_OK ) return er;
	m = mount_get(path, &rest);
	if ( m == NULL ) return EX_NOENT;
	if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		er = ( m->fimp->utime != NULL ) ? m->fimp->utime(m, rest, mtime) : EX_NOTSUP;
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_utime( CONST char *path, UD mtime )
{
	XL_RUN(path, TRUE, utime_once(xp, mtime))
}

EXPORT ER fs_rename( CONST char *from, CONST char *to )
{
	CONST char	*rfrom, *rto;
	T_MOUNT		*mf, *mt;
	ER		er;

	if ( from == NULL || to == NULL ) {
		return EX_INVAL;
	}
	if ( ( er = path_check(from) ) < EX_OK || ( er = path_check(to) ) < EX_OK ) {
		return er;
	}
	mf = mount_get(from, &rfrom);
	if ( mf == NULL ) {
		return EX_NOENT;
	}
	mt = mount_get(to, &rto);
	if ( mt == NULL ) {
		er = EX_NOENT;
	} else if ( mf != mt ) {
		er = EX_NOTSUP;			/* across volumes: copy and delete */
	} else if ( mount_rdonly(mf) ) {
		er = EX_ROFS;
	} else {
		UD	fino = 0, tino = 0;
		BOOL	fk = keep_ino(mf, rfrom, &fino), tk = keep_ino(mf, rto, &tino);

		er = ( mf->fimp->rename != NULL ) ? mf->fimp->rename(mf, rfrom, rto) : EX_NOTSUP;
		if ( fk ) keep_drop(mf, fino);
		if ( tk ) keep_drop(mf, tino);
	}
	if ( mt != NULL ) mount_put(mt);
	mount_put(mf);

	return er;
}

/* A second name for a file, on the same mount */
EXPORT ER fs_link( CONST char *from, CONST char *to )
{
	CONST char	*rfrom, *rto;
	T_MOUNT		*mf, *mt;
	ER		er;

	if ( from == NULL || to == NULL ) {
		return EX_INVAL;
	}
	if ( ( er = path_check(from) ) < EX_OK || ( er = path_check(to) ) < EX_OK ) {
		return er;
	}
	mf = mount_get(from, &rfrom);
	if ( mf == NULL ) {
		return EX_NOENT;
	}
	mt = mount_get(to, &rto);
	if ( mt == NULL ) {
		er = EX_NOENT;
	} else if ( mf != mt ) {
		er = EX_NOTSUP;			/* EXDEV */
	} else if ( mount_rdonly(mf) ) {
		er = EX_ROFS;
	} else {
		er = ( mf->fimp->link != NULL ) ? mf->fimp->link(mf, rfrom, rto) : EX_PERM;
	}
	if ( mt != NULL ) mount_put(mt);
	mount_put(mf);

	return er;
}

/* ---------------------------------------------------------------- symbolic links */

LOCAL ER symlink_once( CONST char *target, CONST char *path )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( target == NULL || target[0] == 0 ) {
		return EX_NOENT;
	}
	if ( str_len(target) >= FS_PATH_MAX ) {
		return EX_NAMETOOLONG;
	}
	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		er = ( m->fimp->symlink != NULL ) ? m->fimp->symlink(m, target, rest) : EX_PERM;
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_symlink( CONST char *target, CONST char *path )
{
	XL_RUN(path, TRUE, symlink_once(target, xp))
}

LOCAL ER mkfifo_once( CONST char *path, UINT mode )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		er = ( m->fimp->mkfifo != NULL ) ? m->fimp->mkfifo(m, rest, mode & 07777) : EX_PERM;
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_mkfifo( CONST char *path, UINT mode )
{
	XL_RUN(path, TRUE, mkfifo_once(xp, mode))
}

LOCAL INT readlink_once( CONST char *path, char *buf, INT max )
{
	CONST char	*rest;
	T_MOUNT		*m;
	INT		r;
	T_FSXSTAT	*st;

	if ( buf == NULL || max <= 0 ) {
		return EX_INVAL;
	}
	r = path_check(path);
	if ( r < EX_OK ) {
		return r;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( m->fimp->readlink != NULL ) {
		r = m->fimp->readlink(m, rest, buf, max);
	} else {
		/* a fimp without links: a name there is not one, a name not there is not there */
		st = (T_FSXSTAT *)Kmalloc(sizeof(T_FSXSTAT));
		r = ( st == NULL ) ? EX_NOMEM : ( m->fimp->xstat != NULL ) ? m->fimp->xstat(m, rest, st)
		  : ( m->fimp->stat != NULL ) ? m->fimp->stat(m, rest, &st->st) : EX_NOTSUP;
		if ( st != NULL ) Kfree(st);
		if ( r >= EX_OK ) r = EX_INVAL;
	}
	mount_put(m);
	return r;
}

EXPORT INT fs_readlink( CONST char *path, char *buf, INT max )
{
	XL_RUN(path, TRUE, readlink_once(xp, buf, max))
}

LOCAL ER lxstat_once( CONST char *path, T_FSXSTAT *st )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( path == NULL || st == NULL ) {
		return EX_INVAL;
	}
	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( m->fimp->lxstat == NULL ) {
		mount_put(m);
		return fs_xstat(path, st);	/* no links there: the same as the name's own */
	}
	knl_memset(st, 0, sizeof(*st));
	er = m->fimp->lxstat(m, rest, st);
	if ( er >= EX_OK ) {
		mount_obj(m, &st->st.dev);
		xstat_fill(st);
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_lxstat( CONST char *path, T_FSXSTAT *st )
{
	XL_RUN(path, TRUE, lxstat_once(xp, st))
}

LOCAL ER chmod_once( CONST char *path, UINT mode )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		er = ( m->fimp->chmod != NULL ) ? m->fimp->chmod(m, rest, mode & 07777) : EX_OK;
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_chmod( CONST char *path, UINT mode )
{
	XL_RUN(path, TRUE, chmod_once(xp, mode))
}

EXPORT ER fs_statvfs( CONST char *path, T_FSSTAT *st )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( path == NULL || st == NULL ) {
		return EX_INVAL;
	}
	er = path_check(path);
	if ( er < EX_OK ) {
		return er;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	er = ( m->fimp->statvfs != NULL ) ? m->fimp->statvfs(m, st) : EX_NOTSUP;
	mount_put(m);

	return er;
}

EXPORT ER fs_sync( void )
{
	INT	i;
	ER	er = EX_OK, e;

	for ( i = 0; ; i++ ) {
		T_MOUNT *m;
		BOOL	go;

		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		if ( i >= fs_nmount ) {
			tk_unl_mtx(fs_mtxid);
			break;
		}
		m = fs_mount[i];
		go = ( m->used && !m->gone && m->fimp->sync != NULL && !mount_rdonly(m) );
		if ( go ) m->busy++;
		tk_unl_mtx(fs_mtxid);
		if ( !go ) continue;

		e = m->fimp->sync(m);
		if ( e < EX_OK ) er = e;
		mount_put(m);
	}

	return er;
}


/* ---------------------------------------------------------------- the machine going off */

/* What a mount is called on the console */
LOCAL CONST char *mount_said( CONST T_MOUNT *m )
{
	return ( m->pathlen > 0 ) ? (CONST char *)m->path : (CONST char *)m->dev;
}

/*
 * The person told that a mount could not be written as the machine went
 * off. Called with no lock held: the device's object is looked up in the
 * device manager, which may write its box on the system volume.
 */
LOCAL void mount_note_unsaved( CONST T_MOUNT *m )
{
	TS_UUID	u;
	BOOL	dev = ( m->dev[0] != 0 && knl_obdev_uuid(m->dev, &u) >= E_OK );

	knl_sys_note(SN_ERROR, "fs.unsaved", NULL, dev ? &u : NULL,
		     "終了時にボリュームへ書き込めませんでした",
		     "OSの終了時に、ボリュームへの書き込みに失敗しました。\n"
		     "最後に変更した内容が失われている恐れがあります。\n"
		     "ディスク修復でボリュームを検査してください。");
}

/* One mount written, and out of the device's cache. A device with no cache says E_PAR, which is no failure */
LOCAL ER mount_write( T_MOUNT *m )
{
	SZ	asz;
	ER	er, e;

	er = m->fimp->sync(m);
	if ( er >= EX_OK && m->dd > 0 ) {
		e = tk_swri_dev(m->dd, TDN_FLUSH, NULL, 0, &asz);
		if ( e < E_OK && e != E_PAR && e != E_NOSPT ) {
			er = EX_IO;
		}
	}
	return er;
}

/*
 * fs_sync as the machine goes off, where it matters what became of each
 * volume: each is told on the console, also one whose disk has gone and
 * one that is only read, and a failure is tried once more. How many
 * could not be written.
 */
EXPORT INT knl_fs_sync_report( void )
{
	INT	i, bad = 0;

	for ( i = 0; ; i++ ) {
		T_MOUNT	*m;
		BOOL	go = FALSE;
		ER	er;

		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		if ( i >= fs_nmount ) {
			tk_unl_mtx(fs_mtxid);
			break;
		}
		m = fs_mount[i];
		if ( m->used ) {
			if ( m->gone ) {
				DLOG(FS, (UB *)"shutdown: %s (%s): its disk has gone, nothing written\n", mount_said(m), m->fimp->name);
			} else if ( m->fimp->sync != NULL && !mount_rdonly(m) ) {
				go = TRUE;
				m->busy++;
			}
		}
		tk_unl_mtx(fs_mtxid);
		if ( !go ) continue;

		er = mount_write(m);
		if ( er < EX_OK ) {
			DLOG(FS, (UB *)"shutdown: %s (%s): not written (%d), once more\n", mount_said(m), m->fimp->name, (INT)er);
			er = mount_write(m);
		}
		DLOG(FS, (UB *)"shutdown: %s (%s): %s (%d)\n", mount_said(m), m->fimp->name,
			  ( er >= EX_OK ) ? "written" : "COULD NOT BE WRITTEN", (INT)er);
		if ( er < EX_OK ) {
			bad++;
			mount_note_unsaved(m);
		}
		mount_put(m);
	}
	return bad + knl_obfile_shut(FALSE);
}

/*
 * The last of the file systems, every machine alike: the volumes of
 * objects left clean and read only (the system volume cannot be closed,
 * the kernel keeps objects of it open), then every other mount that can
 * be written taken down, which takes the in-use mark off it and leaves it
 * out of the device's cache. One with a file still open is written and
 * left, and told; the next start looks it over. 'keep1' and 'keep2' are
 * paths left for the caller, who has something still to write there; this
 * is called again for them. Called with the devices still working.
 */
EXPORT void knl_fs_finish( CONST char *keep1, CONST char *keep2 )
{
	INT	i, k, open, down = 0, left = 0;
	ER	er;

	if ( fs_mtxid <= 0 ) {
		return;
	}
	(void)knl_obfile_shut(TRUE);

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT	*m = fs_mount[i];

		if ( !m->used || m->gone || m->dd <= 0 || mount_rdonly(m) ) {
			continue;
		}
		if ( ( keep1 != NULL && str_same((CONST char *)m->path, keep1) )
		  || ( keep2 != NULL && str_same((CONST char *)m->path, keep2) ) ) {
			continue;
		}
		if ( mount_idle(m) ) {
			DLOG(FS, (UB *)"shutdown: %s (%s): taken down\n", mount_said(m), m->fimp->name);
			mount_free(m);
			down++;
			continue;
		}
		for ( k = 0, open = 0; k < FS_MAX_FILE; k++ ) {
			if ( fs_file[k].used && fs_file[k].mount == m ) open++;
		}
		er = ( m->fimp->sync != NULL ) ? mount_write(m) : EX_OK;
		DLOG(FS, (UB *)"shutdown: %s (%s): %d files still open, written (%d) and left marked in use\n",
			  mount_said(m), m->fimp->name, open, (INT)er);
		left++;
	}
	tk_unl_mtx(fs_mtxid);
	DLOG(FS, (UB *)"shutdown: %d mounts taken down, %d left\n", down, left);
}


/* ---------------------------------------------------------------- a disk reached through its key */

/*
 * The volume of a disk reached from its device object's key, with no
 * path of its own (fs_opn_vol, design 7.2). The mount has an empty mount
 * point, so no path reaches it; its root is a descriptor (vd), and the
 * paths of the *at calls go below that root only. The mount goes when
 * the last descriptor of it is closed.
 */

/*
 * A path below a volume's root made plain into buf ("/a/b"): "." taken
 * out, ".." taking out the name before it. A ".." that would leave the
 * root is refused (EX_ACCES): nothing above the vd's root is reached,
 * whatever the path says.
 */
LOCAL ER below( CONST char *path, char *buf )
{
	INT	n = 1, i = 0, k, j;

	buf[0] = '/';
	buf[1] = '\0';
	if ( path == NULL ) {
		return EX_INVAL;
	}
	while ( path[i] != '\0' ) {
		while ( path[i] == '/' ) i++;
		if ( path[i] == '\0' ) break;
		for ( k = 0; path[i + k] != '\0' && path[i + k] != '/'; k++ ) ;
		if ( k >= FS_NAME_MAX ) {
			return EX_NAMETOOLONG;		/* a name longer than NAME_MAX */
		}
		if ( k == 1 && path[i] == '.' ) {
			i += k;
			continue;
		}
		if ( k == 2 && path[i] == '.' && path[i + 1] == '.' ) {
			if ( n == 1 ) {
				return EX_ACCES;		/* above the volume's root */
			}
			while ( n > 1 && buf[n - 1] != '/' ) n--;
			if ( n > 1 ) n--;
			buf[n] = '\0';
			i += k;
			continue;
		}
		if ( n + 1 + k >= FS_PATH_MAX ) {
			return EX_NAMETOOLONG;
		}
		if ( n > 1 ) buf[n++] = '/';
		for ( j = 0; j < k; j++ ) buf[n++] = path[i + j];
		buf[n] = '\0';
		i += k;
	}
	return EX_OK;
}

/*
 * The mount of a vd, held busy until mount_put, and its path below the
 * root into rest. EX_BADF when vd is not one, EX_IO when the disk went,
 * EX_ROFS when it is to change something and the vd only reads.
 */
LOCAL T_MOUNT *vd_mount( INT vd, CONST char *path, BOOL change, char *rest, ER *p_er )
{
	T_FILE	*f = fd_get(vd);
	T_MOUNT	*m = NULL;
	ER	er;

	if ( f == NULL ) {
		*p_er = EX_BADF;
		return NULL;
	}
	er = ( ( f->oflags & FS_O_VOLUME ) == 0 ) ? EX_BADF : below(path, rest);
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	if ( er >= EX_OK ) {
		if ( f->mount->gone ) {
			er = EX_IO;
		} else if ( change && ( ( f->oflags & O_ACCMODE ) == O_RDONLY || mount_rdonly(f->mount) ) ) {
			er = EX_ROFS;
		} else {
			m = f->mount;
			m->busy++;
		}
	}
	tk_unl_mtx(fs_mtxid);
	fd_put(f);
	*p_er = er;
	return m;
}

/* A descriptor of a file opened on mount m at rest, for owner. Called without the lock, m held busy */
LOCAL INT open_on( T_MOUNT *m, CONST char *rest, UINT oflags, UINT mode, ID owner )
{
	T_FILE	*f = NULL;
	INT	fd = -1;
	UD	ino = 0;
	BOOL	kept = FALSE;
	ER	er;

	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	f = file_new();
	if ( f != NULL ) {
		fd = slot_new(f, owner);
		if ( fd < 0 ) f->used = FALSE;
	}
	if ( fd < 0 ) {
		tk_unl_mtx(fs_mtxid);
		return EX_MFILE;
	}
	f->owner  = owner;
	f->mount  = m;
	f->oflags = oflags & ~(UINT)FS_O_VOLUME;
	f->cmode  = mode;
	f->busy   = 1;
	tk_unl_mtx(fs_mtxid);

	if ( (f->oflags & O_TRUNC) != 0 ) {
		kept = keep_ino(m, rest, &ino);
	}
	er = ( m->fimp->open != NULL ) ? m->fimp->open(m, rest, f->oflags, f) : EX_NOTSUP;
	if ( kept ) {
		keep_drop(m, ino);
	}
	if ( er < EX_OK ) {
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		fs_slot[fd].used = FALSE;
		fs_slot[fd].f = NULL;
		f->owner = 0;
		f->used = FALSE;
		mount_reap(m);
		tk_unl_mtx(fs_mtxid);
		return (INT)er;
	}
	if ( (oflags & O_APPEND) != 0 ) {
		f->offset = f->size;
	}
	fd_put(f);
	return fd;
}

EXPORT INT knl_fs_open_vol( CONST char *fimpnm, CONST char *devnm, UINT flags, ID owner )
{
	T_MOUNT	*m;
	BOOL	write = (BOOL)( ( flags & FS_MNT_RDONLY ) == 0 );
	INT	fd;
	ER	er = EX_OK;

	if ( devnm == NULL || fimpnm == NULL ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(NULL, devnm);
	if ( m != NULL && write && mount_rdonly(m) ) {
		/* read only so far: made writable when nothing of it is open */
		if ( !mount_idle(m) ) {
			er = EX_BUSY;
		} else {
			char	path[FS_PATH_MAX];
			UINT	mf = m->flags & ~(UINT)FS_MNT_RDONLY;
			CONST char *fn = m->fimp->name;
			TS_UUID	own = m->owner;		/* the same person's, mounted again */

			str_ncpy(path, (CONST char *)m->path, FS_PATH_MAX);
			mount_free(m);
			tk_unl_mtx(fs_mtxid);
			er = attach(fn, devnm, ( path[0] != '\0' ) ? path : "", mf, TRUE, &own);
			tk_loc_mtx(fs_mtxid, TMO_FEVR);
			m = ( er >= EX_OK ) ? mount_by(NULL, devnm) : NULL;
		}
	}
	if ( m != NULL ) m->busy++;
	tk_unl_mtx(fs_mtxid);
	if ( er < EX_OK ) {
		return er;
	}
	if ( m == NULL ) {
		er = attach(fimpnm, devnm, "", flags, TRUE, NULL);
		if ( er < EX_OK ) {
			return er;
		}
		tk_loc_mtx(fs_mtxid, TMO_FEVR);
		m = mount_by(NULL, devnm);
		if ( m != NULL ) m->busy++;
		tk_unl_mtx(fs_mtxid);
		if ( m == NULL ) {
			return EX_IO;
		}
	}
	fd = open_on(m, "/", O_RDONLY | O_DIRECTORY, FS_CMODE_NONE, owner);
	if ( fd >= 0 ) {
		T_FILE	*f = fd_get(fd);

		if ( f != NULL ) {
			f->oflags = ( write ? O_RDWR : O_RDONLY ) | O_DIRECTORY | FS_O_VOLUME;
			fd_put(f);
		}
	}
	mount_put(m);
	return fd;
}

EXPORT INT knl_fs_openat_mode_as( INT vd, CONST char *path, UINT oflags, UINT mode, ID owner )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	INT	fd;
	ER	er;

	m = vd_mount(vd, path, (BOOL)( ( oflags & O_ACCMODE ) != O_RDONLY
				      || ( oflags & ( O_CREAT | O_TRUNC ) ) != 0 ), rest, &er);
	if ( m == NULL ) {
		return er;
	}
	fd = open_on(m, rest, oflags, mode, owner);
	mount_put(m);
	return fd;
}

EXPORT INT knl_fs_openat_as( INT vd, CONST char *path, UINT oflags, ID owner )
{
	return knl_fs_openat_mode_as(vd, path, oflags, FS_CMODE_NONE, owner);
}

EXPORT INT fs_openat( INT vd, CONST char *path, UINT oflags )
{
	return knl_fs_openat_mode_as(vd, path, oflags, FS_CMODE_NONE, 0);
}

EXPORT INT fs_openat_mode( INT vd, CONST char *path, UINT oflags, UINT mode )
{
	return knl_fs_openat_mode_as(vd, path, oflags, mode & 07777, 0);
}

EXPORT ER fs_statat( INT vd, CONST char *path, T_FSTAT *st )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er = EX_OK;

	if ( st == NULL ) return EX_INVAL;
	m = vd_mount(vd, path, FALSE, rest, &er);
	if ( m == NULL ) return er;
	er = ( m->fimp->stat != NULL ) ? m->fimp->stat(m, rest, st) : EX_NOTSUP;
	if ( er >= EX_OK ) mount_obj(m, &st->dev);
	mount_put(m);
	return er;
}

/* A path operation of a vd's disk: the fimp's mkdir, rmdir or unlink on the path below the root */
#define VD_MKDIR	0
#define VD_RMDIR	1
#define VD_UNLINK	2

LOCAL ER vd_path_op( INT vd, CONST char *path, INT op )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	(*fn)( T_MOUNT *m, CONST char *path );
	UD	ino = 0;
	BOOL	kept;
	ER	er;

	m = vd_mount(vd, path, TRUE, rest, &er);
	if ( m == NULL ) return er;
	fn = ( op == VD_MKDIR ) ? m->fimp->mkdir : ( op == VD_RMDIR ) ? m->fimp->rmdir : m->fimp->unlink;
	kept = ( op == VD_UNLINK && keep_ino(m, rest, &ino) );
	er = ( fn != NULL ) ? fn(m, rest) : EX_NOTSUP;
	if ( kept ) keep_drop(m, ino);
	mount_put(m);
	return er;
}

EXPORT ER fs_mkdirat( INT vd, CONST char *path )
{
	return vd_path_op(vd, path, VD_MKDIR);
}

EXPORT ER fs_rmdirat( INT vd, CONST char *path )
{
	return vd_path_op(vd, path, VD_RMDIR);
}

EXPORT ER fs_unlinkat( INT vd, CONST char *path )
{
	return vd_path_op(vd, path, VD_UNLINK);
}

EXPORT ER fs_utimeat( INT vd, CONST char *path, UD mtime )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er;

	m = vd_mount(vd, path, TRUE, rest, &er);
	if ( m == NULL ) return er;
	er = ( m->fimp->utime != NULL ) ? m->fimp->utime(m, rest, mtime) : EX_NOTSUP;
	mount_put(m);
	return er;
}

/* A name changed within the vd's disk */
EXPORT ER fs_renameat( INT vd, CONST char *from, CONST char *to )
{
	char	rf[FS_PATH_MAX], rt[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er;

	m = vd_mount(vd, from, TRUE, rf, &er);
	if ( m == NULL ) return er;
	er = below(to, rt);
	if ( er >= EX_OK ) {
		UD	fino = 0, tino = 0;
		BOOL	fk = keep_ino(m, rf, &fino), tk = keep_ino(m, rt, &tino);

		er = ( m->fimp->rename != NULL ) ? m->fimp->rename(m, rf, rt) : EX_NOTSUP;
		if ( fk ) keep_drop(m, fino);
		if ( tk ) keep_drop(m, tino);
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_fstatvfs( INT vd, T_FSSTAT *st )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er;

	if ( st == NULL ) return EX_INVAL;
	m = vd_mount(vd, "", FALSE, rest, &er);
	if ( m == NULL ) return er;
	er = ( m->fimp->statvfs != NULL ) ? m->fimp->statvfs(m, st) : EX_NOTSUP;
	mount_put(m);
	return er;
}

/* ---------------------------------------------------------------- times to the nanosecond */

#define FS_NS_S	1000000000LL

/* The times of a fimp that keeps them to the second (xstat), as T_FSTIME */
LOCAL void stx_secs( T_FSSTATX *s )
{
	s->mtime.sec = (D)s->x.st.mtime;
	s->atime.sec = (D)s->x.atime;
	s->ctime.sec = (D)s->x.ctime;
	s->mask = FS_STX_ATIME | FS_STX_MTIME | FS_STX_CTIME;
}

/* The T_FSSTATX of rest on mount m, held busy */
LOCAL ER mount_statx( T_MOUNT *m, CONST char *rest, UINT flags, T_FSSTATX *s )
{
	CONST T_FIMP	*fi = m->fimp;
	ER		er;

	knl_memset(s, 0, sizeof(*s));
	if ( fi->statx != NULL ) {
		er = fi->statx(m, rest, flags, s);
	} else if ( ( flags & FS_AT_NOFOLLOW ) != 0 && fi->lxstat != NULL ) {
		er = fi->lxstat(m, rest, &s->x);
	} else if ( fi->xstat != NULL ) {
		er = fi->xstat(m, rest, &s->x);
	} else if ( fi->stat != NULL ) {
		er = fi->stat(m, rest, &s->x.st);
		if ( er >= EX_OK ) {
			s->x.st.mode = ( s->x.st.mode & FS_IFMT ) | ( ( s->x.st.mode & FS_IFDIR ) ? 0755 : 0644 );
		}
	} else {
		er = EX_NOTSUP;
	}
	if ( er >= EX_OK ) {
		mount_obj(m, &s->x.st.dev);
		xstat_fill(&s->x);
		if ( fi->statx == NULL ) stx_secs(s);
	}
	return er;
}

/* The mount a path of fs_statx and fs_utimens names, held busy; rest the path on it */
LOCAL T_MOUNT *at_mount( INT vd, CONST char *path, BOOL change, char *rest, ER *p_er )
{
	CONST char	*r;
	T_MOUNT		*m;
	ER		er;

	if ( vd != FS_AT_TREE ) {
		return vd_mount(vd, path, change, rest, p_er);
	}
	er = ( path == NULL ) ? EX_INVAL : path_check(path);
	if ( er < EX_OK ) {
		*p_er = er;
		return NULL;
	}
	m = mount_get(path, &r);
	if ( m == NULL ) {
		*p_er = EX_NOENT;
		return NULL;
	}
	if ( change && mount_rdonly(m) ) {
		mount_put(m);
		*p_er = EX_ROFS;
		return NULL;
	}
	str_ncpy(rest, r, FS_PATH_MAX);
	*p_er = EX_OK;
	return m;
}

LOCAL ER statx_once( INT vd, CONST char *path, UINT flags, T_FSSTATX *st, SZ size )
{
	char		rest[FS_PATH_MAX];
	T_FSSTATX	s;
	T_MOUNT		*m;
	ER		er;

	if ( st == NULL || size <= 0 ) {
		return EX_INVAL;
	}
	m = at_mount(vd, path, FALSE, rest, &er);
	if ( m == NULL ) {
		return er;
	}
	er = mount_statx(m, rest, flags, &s);
	mount_put(m);
	if ( er >= EX_OK ) {
		knl_memcpy(st, &s, ( size < (SZ)sizeof(s) ) ? (size_t)size : sizeof(s));
	}
	return er;
}

EXPORT ER fs_statx( INT vd, CONST char *path, UINT flags, T_FSSTATX *st, SZ size )
{
	XL_RUN(path, vd == FS_AT_TREE, statx_once(vd, xp, flags, st, size))
}

EXPORT ER fs_fstatx( INT fd, T_FSSTATX *st, SZ size )
{
	T_FSSTATX	s;
	T_FILE		*f;
	ER		er;

	if ( st == NULL || size <= 0 ) {
		return EX_INVAL;
	}
	f = fd_get(fd);
	if ( f == NULL ) {
		return EX_BADF;
	}
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( f->mount->fimp->fstatx != NULL ) {
		knl_memset(&s, 0, sizeof(s));
		er = f->mount->fimp->fstatx(f, &s);
		if ( er >= EX_OK ) {
			if ( f->mount != &fs_pipe_mount ) mount_obj(f->mount, &s.x.st.dev);
			xstat_fill(&s.x);
		}
	} else {
		er = EX_NOTSUP;
	}
	fd_put(f);
	if ( er == EX_NOTSUP ) {
		knl_memset(&s, 0, sizeof(s));
		er = fs_fxstat(fd, &s.x);
		if ( er >= EX_OK ) stx_secs(&s);
	}
	if ( er >= EX_OK ) {
		knl_memcpy(st, &s, ( size < (SZ)sizeof(s) ) ? (size_t)size : sizeof(s));
	}
	return er;
}

/* Times utimensat takes: a nanosecond within a second, or one of the two marks */
LOCAL BOOL times_ok( CONST T_FSTIME *t )
{
	INT	i;

	for ( i = 0; t != NULL && i < 2; i++ ) {
		if ( t[i].nsec != FS_UTIME_NOW && t[i].nsec != FS_UTIME_OMIT && t[i].nsec >= (UW)FS_NS_S ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * The time of the last write as a fimp that keeps it to the second
 * takes it (utime): FALSE when it is to be left as it is
 */
LOCAL BOOL utime_secs( CONST T_FSTIME *t, UD *p_mtime )
{
	D	ns = 0;

	if ( t != NULL && t[1].nsec == FS_UTIME_OMIT ) {
		return FALSE;
	}
	if ( t == NULL || t[1].nsec == FS_UTIME_NOW ) {
		(void)ts_get_real(&ns);
		*p_mtime = ( ns > 0 ) ? (UD)( ns / FS_NS_S ) : 0;
	} else {
		*p_mtime = ( t[1].sec > 0 ) ? (UD)t[1].sec : 0;
	}
	return TRUE;
}

LOCAL ER utimens_once( INT vd, CONST char *path, CONST T_FSTIME t[2], UINT flags )
{
	char		rest[FS_PATH_MAX];
	T_FSSTATX	s;
	T_MOUNT		*m;
	UD		mtime = 0;
	ER		er;

	if ( !times_ok(t) ) {
		return EX_INVAL;
	}
	if ( t != NULL && t[0].nsec == FS_UTIME_OMIT && t[1].nsec == FS_UTIME_OMIT ) {
		/* nothing to set: the path only looked up, as Linux does */
		return fs_statx(vd, path, flags, &s, (SZ)sizeof(s));
	}
	m = at_mount(vd, path, TRUE, rest, &er);
	if ( m == NULL ) {
		return er;
	}
	if ( m->fimp->utimens != NULL ) {
		er = m->fimp->utimens(m, rest, t, flags);
	} else if ( m->fimp->utime != NULL ) {
		er = utime_secs(t, &mtime) ? m->fimp->utime(m, rest, mtime) : mount_statx(m, rest, flags, &s);
	} else {
		er = EX_NOTSUP;
	}
	mount_put(m);
	return er;
}

EXPORT ER fs_utimens( INT vd, CONST char *path, CONST T_FSTIME t[2], UINT flags )
{
	XL_RUN(path, vd == FS_AT_TREE, utimens_once(vd, xp, t, flags))
}

EXPORT ER fs_futimens( INT fd, CONST T_FSTIME t[2] )
{
	T_FILE	*f;
	T_MOUNT	*m;
	char	*path;
	UD	mtime = 0;
	ER	er;

	if ( !times_ok(t) ) {
		return EX_INVAL;
	}
	f = fd_get(fd);
	if ( f == NULL ) {
		return EX_BADF;
	}
	m = f->mount;
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( m == &fs_pipe_mount ) {
		er = EX_OK;			/* a pipe keeps no times */
	} else if ( mount_rdonly(m) ) {
		er = EX_ROFS;
	} else if ( m->fimp->futimens != NULL ) {
		er = m->fimp->futimens(f, t);
	} else if ( ( f->mode & FS_IFMT ) == FS_IFCHR ) {
		er = EX_OK;			/* nor does a terminal */
	} else if ( m->fimp->utime == NULL || m->fimp->name_of == NULL ) {
		er = EX_NOTSUP;
	} else if ( ( path = (char *)Kmalloc(FS_PATH_MAX) ) == NULL ) {
		er = EX_NOMEM;
	} else {
		/* a fimp that sets them by path alone: the path that names the file now */
		er = m->fimp->name_of(f, path, FS_PATH_MAX);
		if ( er >= EX_OK && utime_secs(t, &mtime) ) {
			er = m->fimp->utime(m, path, mtime);
		}
		Kfree(path);
	}
	fd_put(f);
	return er;
}

/* ---------------------------------------------------------------- extended attributes */

/* What is asked of the extended attributes, before any file system is: as Linux checks it */
LOCAL ER xattr_args( INT op, CONST char *name, CONST void *buf, INT size, UINT xflags )
{
	INT	n;

	switch ( op ) {
	  case FS_XA_LIST:
		return ( size < 0 || ( size > 0 && buf == NULL ) ) ? EX_INVAL : EX_OK;
	  case FS_XA_SET:
		if ( ( xflags & ~(UINT)( FS_XA_CREATE | FS_XA_REPLACE ) ) != 0 ) return EX_INVAL;
		if ( size > FS_XA_SIZE_MAX ) return EX_2BIG;
		break;
	  case FS_XA_GET:
	  case FS_XA_REMOVE:
		break;
	  default:
		return EX_INVAL;
	}
	if ( size < 0 || ( size > 0 && buf == NULL ) ) return EX_INVAL;
	if ( name == NULL ) return EX_FAULT;
	for ( n = 0; n <= FS_XA_NAME_MAX && name[n] != 0; n++ ) ;
	return ( n == 0 || n > FS_XA_NAME_MAX ) ? EX_RANGE : EX_OK;
}

/* What a file system that keeps no extended attributes answers: none there, none to be set */
LOCAL INT xattr_none( INT op )
{
	return ( op == FS_XA_LIST ) ? 0 : EX_NOTSUP;
}

LOCAL INT xattr_once( CONST char *path, UINT flags, INT op, CONST char *name, void *buf, INT size,
		      UINT xflags )
{
	char	rest[FS_PATH_MAX];
	T_MOUNT	*m;
	ER	er;

	m = at_mount(FS_AT_TREE, path, (BOOL)( op == FS_XA_SET || op == FS_XA_REMOVE ), rest, &er);
	if ( m == NULL ) {
		return er;
	}
	er = ( m->fimp->xattr != NULL ) ? m->fimp->xattr(m, rest, flags, op, name, buf, size, xflags)
					: xattr_none(op);
	mount_put(m);
	return er;
}

EXPORT INT fs_xattr( CONST char *path, UINT flags, INT op, CONST char *name, void *buf, INT size,
		     UINT xflags )
{
	ER	er = xattr_args(op, name, buf, size, xflags);

	if ( er < EX_OK ) {
		return er;
	}
	{
		XL_RUN(path, ( flags & FS_AT_NOFOLLOW ) == 0, xattr_once(xp, flags, op, name, buf, size, xflags))
	}
}

EXPORT INT fs_fxattr( INT fd, INT op, CONST char *name, void *buf, INT size, UINT xflags )
{
	T_FILE	*f;
	T_MOUNT	*m;
	ER	er = xattr_args(op, name, buf, size, xflags);

	if ( er < EX_OK ) {
		return er;
	}
	f = fd_get(fd);
	if ( f == NULL ) {
		return EX_BADF;
	}
	m = f->mount;
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( m == &fs_pipe_mount || m->fimp->fxattr == NULL ) {
		er = xattr_none(op);
	} else if ( ( op == FS_XA_SET || op == FS_XA_REMOVE ) && mount_rdonly(m) ) {
		er = EX_ROFS;
	} else {
		er = m->fimp->fxattr(f, op, name, buf, size, xflags);
	}
	fd_put(f);
	return er;
}

EXPORT ER fs_fsync( INT fd )
{
	T_FILE	*f = fd_get(fd);
	T_MOUNT	*m;
	ER	er;

	if ( f == NULL ) {
		return EX_BADF;
	}
	m = f->mount;
	if ( GONE(f) ) {
		er = EX_IO;
	} else if ( m->fimp->fsync != NULL ) {
		er = m->fimp->fsync(f);
	} else if ( m->fimp->sync != NULL && !mount_rdonly(m) ) {
		er = m->fimp->sync(m);
	} else {
		er = EX_OK;
	}
	fd_put(f);
	return er;
}

/*
 * The mount of the file a descriptor names, for what keeps files by
 * their mount and number; NULL for none, a pipe or a mount that went
 */
EXPORT T_MOUNT *knl_fs_fd_mount( INT fd )
{
	T_FILE	*f = fd_get(fd);
	T_MOUNT	*m;

	if ( f == NULL ) {
		return NULL;
	}
	m = ( f->mount == &fs_pipe_mount || GONE(f) ) ? NULL : f->mount;
	fd_put(f);
	return m;
}

/*
 * The path that names an open file now: the mount point, as it is now,
 * put in front of the fimp's name_of. A mount that has no path any more
 * (only opened from its key) reaches the file by no path: EX_NOENT.
 */
EXPORT ER fs_fdpath( INT fd, char *path, INT max )
{
	char	mp[FS_PATH_MAX];
	T_FILE	*f;
	T_MOUNT	*m;
	INT	n;
	ER	er;

	if ( path == NULL || max < 2 ) {
		return EX_INVAL;
	}
	f = fd_get(fd);
	if ( f == NULL ) {
		return EX_BADF;
	}
	m = f->mount;
	if ( GONE(f) ) {
		fd_put(f);
		return EX_IO;
	}
	if ( m->fimp->name_of == NULL ) {
		fd_put(f);
		return EX_NOTSUP;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	n = m->pathlen;
	if ( n > 0 ) {
		str_ncpy(mp, (CONST char *)m->path, FS_PATH_MAX);
	}
	tk_unl_mtx(fs_mtxid);
	if ( n <= 0 ) {
		fd_put(f);
		return EX_NOENT;
	}
	if ( n == 1 ) {
		n = 0;				/* "/": the fimp's path is the whole */
	}
	if ( n >= max ) {
		fd_put(f);
		return EX_NAMETOOLONG;
	}
	er = m->fimp->name_of(f, path + n, max - n);
	fd_put(f);
	if ( er < EX_OK ) {
		return er;
	}
	if ( n > 0 ) {
		/* "/mnt" with "/" is "/mnt", with "/a" "/mnt/a" */
		knl_memcpy(path, mp, (SZ)n);
		if ( path[n] == '/' && path[n + 1] == '\0' ) {
			path[n] = '\0';
		}
	}
	return EX_OK;
}

/* ---------------------------------------------------------------- the mounts */

/*
 * The live mounts, a copy of the table. The device object of each is
 * asked of the device manager once the table's lock is let go.
 */
EXPORT INT fs_mounts( T_FSMNT *buf, INT max )
{
	INT	i, n = 0;

	if ( max < 0 || ( max > 0 && buf == NULL ) ) {
		return EX_INVAL;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	for ( i = 0; i < fs_nmount; i++ ) {
		T_MOUNT	*m = fs_mount[i];

		if ( !m->used || m->gone ) continue;
		if ( n < max ) {
			mnt_copy(&buf[n], m);
		}
		n++;
	}
	tk_unl_mtx(fs_mtxid);

	for ( i = 0; i < n && i < max; i++ ) {
		if ( buf[i].dev[0] != 0 ) {
			(void)knl_obdev_uuid(buf[i].dev, &buf[i].obj);
		}
	}
	return n;
}

/*
 * FS_MEDIA_DIR, a slash and one plain name: not empty, not "." or "..",
 * with no slash in it and short enough to be a device's name, which is
 * what the name there is.
 */
EXPORT BOOL knl_fs_media_path( CONST char *path )
{
	CONST char	*dir = FS_MEDIA_DIR;
	INT		i, n;

	if ( path == NULL ) {
		return FALSE;
	}
	for ( i = 0; dir[i] != '\0'; i++ ) {
		if ( path[i] != dir[i] ) return FALSE;
	}
	if ( path[i++] != '/' ) {
		return FALSE;
	}
	path += i;
	for ( n = 0; path[n] != '\0'; n++ ) {
		if ( path[n] == '/' || n >= FS_DEVNM_MAX - 1 ) return FALSE;
	}
	if ( n == 0 || ( n == 1 && path[0] == '.' ) || ( n == 2 && path[0] == '.' && path[1] == '.' ) ) {
		return FALSE;
	}
	return TRUE;
}

/*
 * What the mount a path lies on is, for who may reach it by name. A
 * mount with no device keeps its own protection (the objects at "/");
 * a disk's volume carries none of its own -- FAT, exFAT and NTFS as
 * mounted here give every file to everyone -- so it is closed as a
 * whole: to all but its owner and the administrators under
 * FS_MEDIA_DIR, to all but the administrators anywhere else, which is
 * where the system mounts its own volumes (/boot, /tslog). A mount that
 * is gone is reached by nothing.
 */
EXPORT INT knl_fs_mount_kind( CONST char *path, TS_UUID *p_owner )
{
	T_MOUNT	*m;
	INT	kind = FS_MT_OWN;

	if ( p_owner != NULL ) {
		knl_memset(p_owner, 0, sizeof(*p_owner));
	}
	if ( path == NULL || path[0] != '/' || fs_mtxid <= 0 ) {
		return FS_MT_OWN;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = find_mount(path, NULL);
	if ( m != NULL && ( m->dev[0] != '\0' || m->dd > 0 ) ) {
		if ( knl_fs_media_path((CONST char *)m->path) ) {
			kind = FS_MT_MEDIA;
			if ( p_owner != NULL ) *p_owner = m->owner;
		} else {
			kind = FS_MT_SYSTEM;
		}
	}
	tk_unl_mtx(fs_mtxid);

	return kind;
}

/*
 * The person a medium was given to is gone (obdev.c, a session ended):
 * the mount of it at FS_MEDIA_DIR, if it is theirs, goes as the medium
 * goes to nobody -- at once when nothing of it is open, and otherwise
 * it is left with no owner, for the administrators alone, until the
 * last of it is closed and it is taken off.
 */
EXPORT INT knl_fs_media_end( CONST char *devnm, CONST TS_UUID *user )
{
	T_MOUNT	*m;
	INT	n = 0;

	if ( devnm == NULL || user == NULL || fs_mtxid <= 0 ) {
		return 0;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	m = mount_by(NULL, devnm);
	if ( m != NULL && knl_fs_media_path((CONST char *)m->path)
	  && m->owner.d.hi == user->d.hi && m->owner.d.lo == user->d.lo ) {
		if ( !vd_open(m) && detach(m) >= EX_OK ) {
			n = 1;
		} else {
			knl_memset(&m->owner, 0, sizeof(m->owner));
		}
	}
	tk_unl_mtx(fs_mtxid);

	return n;
}

/* How many entries of the mount table have been made, and how many are in use now */
EXPORT INT knl_fs_slots( INT *p_used )
{
	INT	i, n, used = 0;

	if ( fs_mtxid <= 0 ) {
		if ( p_used != NULL ) *p_used = 0;
		return 0;
	}
	tk_loc_mtx(fs_mtxid, TMO_FEVR);
	n = fs_nmount;
	for ( i = 0; i < n; i++ ) {
		if ( fs_mount[i]->used ) used++;
	}
	tk_unl_mtx(fs_mtxid);
	if ( p_used != NULL ) *p_used = used;
	return n;
}

#ifdef USE_KTEST
/* For the tests: fn on the mount of path, held busy while it runs */
EXPORT ER knl_fs_on_mount( CONST char *path, ER (*fn)( T_MOUNT *m, void *arg ), void *arg )
{
	CONST char	*rest;
	T_MOUNT		*m;
	ER		er;

	if ( path == NULL || fn == NULL ) {
		return EX_INVAL;
	}
	m = mount_get(path, &rest);
	if ( m == NULL ) {
		return EX_NOENT;
	}
	er = m->gone ? EX_IO : fn(m, arg);
	mount_put(m);

	return er;
}
#endif
