/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_fs.c
 *	The file calls (fs_, class 2) as a process makes them: which paths
 *	and descriptors it may use, and what it hands by pointer made sure
 *	of and copied through the kernel's own memory. Called by the gateway
 *	(svc_gate.c).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <ts/svc.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include <ts/psx.h>
#include "obj/obj.h"
#include "sysman.h"
#include "svc_gate.h"
#include "svc_int.h"

#define F(fn)	((FP)(fn))

/*
 * fs_ from a process. A path is taken only in its plain form -- no "."
 * or ".." and no empty part -- so that what it names is what it says,
 * and the files an object store keeps its objects in are closed to all
 * but administrators: a process reaches objects through ob_, where
 * their protection is (design 18.9). A disk's volume, whose files have
 * no owner, is reached as a whole (knl_fs_mount_kind, design 7.2):
 * one the system mounted for itself (/boot, /tslog: the kernel, the
 * loader, the start-up settings) by the administrators alone, for
 * reading too, and a medium under FS_MEDIA_DIR by who mounted it and
 * the administrators. An administrator for a while (ob_end_adm) is one
 * while the rights hold, as knl_ob_crd_of says. The kernel's own use of
 * fs_ -- the system's update, the packages, the store -- does not come
 * this way.
 */
EXPORT BOOL knl_fs_path_let( CONST char *path, CONST T_OBCRD *crd )
{
	TS_UUID	owner;
	INT	i, part = 0;

	if ( path == NULL || path[0] != '/' ) {
		return ( path != NULL );	/* the file layer answers for these */
	}
	for ( i = 1; ; i++ ) {
		if ( path[i] == '/' || path[i] == 0 ) {
			CONST char *p = path + i - part;

			if ( part == 0 && path[i] == '/' ) return FALSE;		/* "//" */
			if ( part == 1 && p[0] == '.' ) return FALSE;
			if ( part == 2 && p[0] == '.' && p[1] == '.' ) return FALSE;
			if ( path[i] == 0 ) break;
			part = 0;
		} else {
			part++;
		}
	}
	if ( crd == NULL ) {
		return FALSE;
	}
	if ( knl_ob_is_admin(crd) ) {
		return TRUE;
	}
	switch ( knl_fs_mount_kind(path, &owner) ) {
	  case FS_MT_SYSTEM:
		return FALSE;
	  case FS_MT_MEDIA:
		if ( knl_ob_uuid_zero(&owner) || ts_uuid_cmp(&owner, &crd->user) != 0 ) {
			return FALSE;
		}
		break;
	  default:
		break;
	}
	return !knl_tsfs_guards(path);
}

/* A path of the process's, taken in and let through knl_fs_path_let */
LOCAL ER user_path( CONST char *src, char *dst )
{
	ER	er = knl_svc_cstr(src, dst, FS_PATH_MAX);

	if ( er < EX_OK ) {
		return er;
	}
	return knl_fs_path_let(dst, knl_ob_crd_of(ts_get_pid())) ? EX_OK : EX_ACCES;
}

/* A descriptor the calling process opened itself */
LOCAL BOOL fd_mine( INT fd )
{
	ID	pid = ts_get_pid();

	return ( pid > 0 && knl_fs_mine(fd, pid) );
}

LOCAL INT svc_fs_open( CONST char *path, UINT oflags )
{
	char	p[FS_PATH_MAX];
	ID	pid = ts_get_pid();
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( pid <= 0 ) return EX_PERM;		/* not a process: nobody would own it */
	return knl_fs_open_as(p, oflags, pid);
}

LOCAL INT svc_fs_open_mode( CONST char *path, UINT oflags, UINT mode )
{
	char	p[FS_PATH_MAX];
	ID	pid = ts_get_pid();
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( pid <= 0 ) return EX_PERM;
	return knl_fs_open_mode_as(p, oflags, mode & 07777, pid);
}

LOCAL ER svc_fs_close( INT fd )
{
	return fd_mine(fd) ? fs_close(fd) : EX_BADF;
}

/*
 * A process's read or write goes to the file layer in pieces of up to
 * FS_PRC_PIECE. Between them it looks whether the process is to end
 * (ts_ter_prc while it is inside, knl_prc_call_enter), and if so stops
 * with what it has moved: a process ended in the middle of a large
 * transfer is out of the file layer after one piece, and the volume is
 * as a short read or write leaves it.
 */
#define FS_PRC_PIECE	( 256 * 1024 )

/*
 * off < 0: at the descriptor's offset, its lock held across the pieces
 * so that another thread's read or write of it comes before or after
 * the whole; else at off, the descriptor's offset not touched.
 */
LOCAL INT fs_pieces( INT fd, UB *buf, SZ len, BOOL wr, D off )
{
	T_FILE	*hold = ( off < 0 ) ? knl_fs_pos_hold(fd) : NULL;
	SZ	done = 0, want;
	INT	n;

	do {
		want = ( len - done > FS_PRC_PIECE ) ? FS_PRC_PIECE : len - done;
		if ( off < 0 ) {
			n = UACCESS(wr ? fs_write(fd, buf + done, want) : fs_read(fd, buf + done, want));
		} else {
			n = UACCESS(wr ? fs_pwrite(fd, buf + done, want, off + done) : fs_pread(fd, buf + done, want, off + done));
		}
		if ( n <= 0 ) {
			if ( done == 0 ) done = n;
			break;
		}
		done += n;
	} while ( n == (INT)want && done < len && !knl_prc_ending() );

	knl_fs_pos_free(hold);
	return (INT)done;
}

LOCAL INT svc_fs_read( INT fd, void *buf, SZ len )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, TRUE) ) return EX_FAULT;
	return fs_pieces(fd, (UB *)buf, len, FALSE, -1);
}

LOCAL INT svc_fs_write( INT fd, CONST void *buf, SZ len )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, FALSE) ) return EX_FAULT;
	return fs_pieces(fd, (UB *)buf, len, TRUE, -1);
}

/* pread and pwrite: at off, the descriptor's offset not touched */
LOCAL INT svc_fs_pread( INT fd, void *buf, SZ len, D off )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 || off < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, TRUE) ) return EX_FAULT;
	if ( len == 0 ) return fs_pread(fd, buf, 0, off);	/* what may not be read at an offset still told */
	return fs_pieces(fd, (UB *)buf, len, FALSE, off);
}

LOCAL INT svc_fs_pwrite( INT fd, CONST void *buf, SZ len, D off )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 || off < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, FALSE) ) return EX_FAULT;
	if ( len == 0 ) return fs_pwrite(fd, buf, 0, off);
	return fs_pieces(fd, (UB *)buf, len, TRUE, off);
}

/*
 * readv and writev: the vector as one transfer at the descriptor's
 * offset, its lock held across the whole, so that another thread's read
 * or write of the open file comes before or after it (a pipe or a
 * terminal has no lock). The vector is taken into the kernel and each
 * piece looked at first; each goes in pieces of FS_PRC_PIECE as a read
 * or write does, and a short one ends it.
 */
#define FS_IOV_MAX	1024

LOCAL INT svc_fs_rwv( INT fd, CONST T_FSIOV *uiov, INT cnt, BOOL wr )
{
	T_FSIOV	*v;
	T_FILE	*hold;
	SZ	total = 0;
	INT	i, n = 0;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( cnt < 0 || cnt > FS_IOV_MAX ) return EX_INVAL;
	if ( cnt == 0 ) return 0;
	if ( !user_ok(uiov, (SZ)cnt * (SZ)sizeof(T_FSIOV), FALSE) ) return EX_FAULT;
	v = (T_FSIOV *)Kmalloc((SZ)cnt * (SZ)sizeof(T_FSIOV));
	if ( v == NULL ) return EX_NOMEM;
	knl_ua_get(v, uiov, (SZ)cnt * (SZ)sizeof(T_FSIOV));
	for ( i = 0; i < cnt; i++ ) {
		if ( v[i].len < 0 || v[i].len > (SZ)0x7FFFF000 - total ) {
			Kfree(v);
			return EX_INVAL;
		}
		if ( v[i].len > 0 && !user_ok(v[i].base, v[i].len, !wr) ) {
			Kfree(v);
			return EX_FAULT;
		}
		total += v[i].len;
	}
	hold = knl_fs_pos_hold(fd);
	total = 0;
	for ( i = 0; i < cnt; i++ ) {
		if ( v[i].len == 0 ) continue;
		n = fs_pieces(fd, (UB *)v[i].base, v[i].len, wr, -1);
		if ( n < 0 ) break;
		total += n;
		if ( n < v[i].len || knl_prc_ending() ) break;
	}
	knl_fs_pos_free(hold);
	Kfree(v);
	return ( total > 0 || n >= 0 ) ? (INT)total : n;
}

LOCAL INT svc_fs_readv( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return svc_fs_rwv(fd, iov, cnt, FALSE); }
LOCAL INT svc_fs_writev( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return svc_fs_rwv(fd, iov, cnt, TRUE); }

LOCAL D svc_fs_lseek( INT fd, D offset, INT whence )
{
	return fd_mine(fd) ? fs_lseek(fd, offset, whence) : EX_BADF;
}

LOCAL ER svc_fs_stat( CONST char *path, T_FSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_stat(p, st));
}

LOCAL ER svc_fs_fstat( INT fd, T_FSTAT *st )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_fstat(fd, st));
}

LOCAL ER svc_fs_ftruncate( INT fd, UD len )
{
	return fd_mine(fd) ? fs_ftruncate(fd, len) : EX_BADF;
}

LOCAL ER svc_fs_truncate( CONST char *path, UD len )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_truncate(p, len);
}

#define GETDENTS_MAX	1024

LOCAL INT svc_fs_getdents( INT fd, T_DIRENT *buf, INT nent )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( nent <= 0 || nent > GETDENTS_MAX ) return EX_INVAL;
	if ( !user_ok(buf, (SZ)nent * (SZ)sizeof(T_DIRENT), TRUE) ) return EX_FAULT;
	return UACCESS(fs_getdents(fd, buf, nent));
}

LOCAL ER svc_fs_mkdir( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_mkdir(p);
}

LOCAL ER svc_fs_rmdir( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_rmdir(p);
}

LOCAL ER svc_fs_unlink( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_unlink(p);
}

LOCAL ER svc_fs_rename( CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er = user_path(from, f);

	if ( er < EX_OK ) return er;
	er = user_path(to, t);
	return ( er < EX_OK ) ? er : fs_rename(f, t);
}

LOCAL ER svc_fs_statvfs( CONST char *path, T_FSSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_statvfs(p, st));
}

/*
 * Mounting through a device object's key (design 12.2.3): the key and
 * its rights say everything, so nothing more is looked at here than
 * the fimp's name, copied in. No name: the kind on the disk says.
 */
LOCAL ER svc_fs_attach_dev( ID devkey, CONST char *fimpnm, UINT flags )
{
	char	f[FS_FIMPNM_MAX];
	ER	er;

	if ( fimpnm == NULL ) return fs_attach_dev(devkey, NULL, flags);
	if ( ( er = knl_svc_cstr(fimpnm, f, sizeof(f)) ) < EX_OK ) return er;
	return fs_attach_dev(devkey, f, flags);
}

LOCAL ER svc_fs_utime( CONST char *path, UD mtime )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_utime(p, mtime);
}

LOCAL INT svc_fs_mounts( T_FSMNT *buf, INT max )
{
	if ( max < 0 || max > FS_MAX_MOUNT * 4 ) return EX_INVAL;
	if ( max > 0 && !user_ok(buf, (SZ)max * (SZ)sizeof(T_FSMNT), TRUE) ) return EX_FAULT;
	return UACCESS(fs_mounts(buf, max));
}

/* ---------------------------------------------------------------- the POSIX layer's (design 5.8) */

LOCAL INT svc_fs_dup( INT fd )
{
	return fd_mine(fd) ? knl_fs_dup_as(fd, ts_get_pid()) : EX_BADF;
}

LOCAL ER svc_fs_pipe( INT *ufd )
{
	INT	fd[2];
	ER	er;

	if ( !user_ok(ufd, sizeof(fd), TRUE) ) return EX_FAULT;
	er = knl_fs_pipe_as(fd, ts_get_pid());
	if ( er >= EX_OK ) {
		knl_ua_put(ufd, fd, sizeof(fd));
	}
	return er;
}

LOCAL ER svc_fs_xstat( CONST char *path, T_FSXSTAT *st )
{
	char		p[FS_PATH_MAX];
	T_FSXSTAT	x;
	ER		er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_xstat(p, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

/*
 * The times to the nanosecond: a path from the top of the tree (vd
 * FS_AT_TREE, let through as fs_xstat's) or below a disk's root opened
 * by fs_opn_vol; as much of T_FSSTATX as the caller's size
 */
LOCAL ER at_path_in( INT vd, CONST char *path, char *p )
{
	if ( vd == FS_AT_TREE ) return user_path(path, p);
	if ( !fd_mine(vd) ) return EX_BADF;
	return knl_svc_cstr(path, p, FS_PATH_MAX);
}

LOCAL ER svc_fs_statx( INT vd, CONST char *path, UINT flags, T_FSSTATX *st, SZ size )
{
	char		p[FS_PATH_MAX];
	T_FSSTATX	x;
	ER		er;

	if ( size <= 0 ) return EX_INVAL;
	if ( size > (SZ)sizeof(x) ) size = (SZ)sizeof(x);
	if ( ( er = at_path_in(vd, path, p) ) < EX_OK ) return er;
	if ( !user_ok(st, size, TRUE) ) return EX_FAULT;
	er = fs_statx(vd, p, flags, &x, (SZ)sizeof(x));
	if ( er >= EX_OK ) knl_ua_put(st, &x, size);
	return er;
}

LOCAL ER svc_fs_fstatx( INT fd, T_FSSTATX *st, SZ size )
{
	T_FSSTATX	x;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( size <= 0 ) return EX_INVAL;
	if ( size > (SZ)sizeof(x) ) size = (SZ)sizeof(x);
	if ( !user_ok(st, size, TRUE) ) return EX_FAULT;
	er = fs_fstatx(fd, &x, (SZ)sizeof(x));
	if ( er >= EX_OK ) knl_ua_put(st, &x, size);
	return er;
}

LOCAL ER svc_fs_utimens( INT vd, CONST char *path, CONST T_FSTIME *t, UINT flags )
{
	char		p[FS_PATH_MAX];
	T_FSTIME	k[2];
	ER		er;

	if ( ( er = at_path_in(vd, path, p) ) < EX_OK ) return er;
	if ( t != NULL ) {
		if ( !user_ok(t, sizeof(k), FALSE) ) return EX_FAULT;
		knl_ua_get(k, t, sizeof(k));
	}
	return fs_utimens(vd, p, ( t != NULL ) ? k : NULL, flags);
}

LOCAL ER svc_fs_futimens( INT fd, CONST T_FSTIME *t )
{
	T_FSTIME	k[2];

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( t != NULL ) {
		if ( !user_ok(t, sizeof(k), FALSE) ) return EX_FAULT;
		knl_ua_get(k, t, sizeof(k));
	}
	return fs_futimens(fd, ( t != NULL ) ? k : NULL);
}

LOCAL ER svc_fs_fxstat( INT fd, T_FSXSTAT *st )
{
	T_FSXSTAT	x;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_fxstat(fd, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

/* What a request takes in and gives out through its argument */
LOCAL INT ioc_size( UINT cmd, BOOL *p_in, BOOL *p_out )
{
	*p_in = *p_out = FALSE;
	switch ( cmd ) {
	  case FS_IOC_TCGETS:	*p_out = TRUE; return sizeof(T_FSTERMIOS);
	  case FS_IOC_TCSETS:
	  case FS_IOC_TCSETSW:
	  case FS_IOC_TCSETSF:	*p_in = TRUE; return sizeof(T_FSTERMIOS);
	  case FS_IOC_GWINSZ:	*p_out = TRUE; return sizeof(T_FSWINSZ);
	  case FS_IOC_SWINSZ:	*p_in = TRUE; return sizeof(T_FSWINSZ);
	  case FS_IOC_GPGRP:
	  case FS_IOC_GPTN:
	  case FS_IOC_NREAD:
	  case FS_IOC_GSID:	*p_out = TRUE; return sizeof(INT);
	  case FS_IOC_SPGRP:
	  case FS_IOC_FLUSH:	*p_in = TRUE; return sizeof(INT);
	  case FS_IOC_SCTTY:
	  case FS_IOC_NOTTY:
	  case FS_IOC_DRAIN:
	  case FS_IOC_ISTTY:	return 0;
	  default:		return -1;
	}
}

LOCAL ER svc_fs_ioctl( INT fd, UINT cmd, void *arg )
{
	UB	k[sizeof(T_FSTERMIOS) + sizeof(T_FSWINSZ) + 16];
	BOOL	in, out;
	INT	n;
	ER	er;

	if ( !fd_mine(fd) ) return EX_BADF;
	n = ioc_size(cmd, &in, &out);
	if ( n < 0 ) return EX_NOTTY;
	if ( n > 0 && !user_ok(arg, n, out) ) return EX_FAULT;
	knl_memset(k, 0, sizeof(k));
	if ( in ) knl_ua_get(k, arg, n);
	er = fs_ioctl(fd, cmd, k);
	if ( er >= EX_OK && out ) knl_ua_put(arg, k, n);
	return er;
}

LOCAL INT svc_fs_fcntl( INT fd, INT cmd, INT arg )
{
	return fd_mine(fd) ? fs_fcntl(fd, cmd, arg) : EX_BADF;
}

#define POLL_MAX	256

LOCAL INT svc_fs_poll( T_FSPOLL *ufds, INT n, TMO tmout )
{
	T_FSPOLL	*k;
	BOOL		*bad;
	INT		i, r;
	ID		pid = ts_get_pid();

	if ( n < 0 || n > POLL_MAX ) return EX_INVAL;
	if ( n > 0 && !user_ok(ufds, (SZ)n * (SZ)sizeof(T_FSPOLL), TRUE) ) return EX_FAULT;
	k = (T_FSPOLL *)Kmalloc(sizeof(T_FSPOLL) * (SZ)( n + 1 ) + sizeof(BOOL) * (SZ)( n + 1 ));
	if ( k == NULL ) return EX_NOMEM;
	bad = (BOOL *)( k + n + 1 );
	if ( n > 0 ) knl_ua_get(k, ufds, (SZ)n * (SZ)sizeof(T_FSPOLL));
	for ( i = 0; i < n; i++ ) {
		bad[i] = ( k[i].fd >= 0 && !knl_fs_mine(k[i].fd, pid) );
		if ( bad[i] ) k[i].fd = -1;
	}
	r = fs_poll(k, n, tmout);
	if ( r >= 0 ) {
		for ( i = 0; i < n; i++ ) {
			if ( bad[i] ) {
				k[i].revents = FS_POLL_NVAL;
				r++;
			}
		}
		if ( n > 0 ) {
			for ( i = 0; i < n; i++ ) {
				knl_ua_put(&ufds[i].revents, &k[i].revents, sizeof(k[i].revents));
			}
		}
	}
	Kfree(k);
	return r;
}

LOCAL ER svc_fs_link( CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er = user_path(from, f);

	if ( er < EX_OK ) return er;
	er = user_path(to, t);
	return ( er < EX_OK ) ? er : fs_link(f, t);
}

/*
 * A lock of a descriptor of the caller's (fs_lock): T_FSLOCK taken in and,
 * for FS_LK_GET, given back. A wait is the caller's: a signal ends it.
 */
LOCAL ER svc_fs_lock( INT fd, INT cmd, T_FSLOCK *lk )
{
	T_FSLOCK	k;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(lk, sizeof(k), TRUE) ) return EX_FAULT;
	knl_ua_get(&k, lk, sizeof(k));
	er = knl_fs_lock_as(fd, cmd, &k, ts_get_pid());
	if ( er >= EX_OK && ( cmd & 0x0F ) == FS_LK_GET ) knl_ua_put(lk, &k, sizeof(k));
	return er;
}

LOCAL ER svc_fs_mkfifo( CONST char *path, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_mkfifo(p, mode);
}

LOCAL ER svc_fs_symlink( CONST char *target, CONST char *path )
{
	char	t[FS_PATH_MAX], p[FS_PATH_MAX];
	ER	er;

	er = knl_svc_cstr(target, t, FS_PATH_MAX);
	if ( er < EX_OK ) return er;
	er = user_path(path, p);
	return ( er < EX_OK ) ? er : fs_symlink(t, p);
}

LOCAL INT svc_fs_readlink( CONST char *path, char *buf, INT max )
{
	char	p[FS_PATH_MAX], t[FS_PATH_MAX];
	INT	n;
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( max <= 0 ) return EX_INVAL;
	if ( max > FS_PATH_MAX ) max = FS_PATH_MAX;
	if ( !user_ok(buf, (SZ)max, TRUE) ) return EX_FAULT;
	n = fs_readlink(p, t, max);
	if ( n > 0 ) knl_ua_put(buf, t, (SZ)n);
	return n;
}

LOCAL ER svc_fs_lxstat( CONST char *path, T_FSXSTAT *st )
{
	char		p[FS_PATH_MAX];
	T_FSXSTAT	x;
	ER		er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_lxstat(p, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

LOCAL ER svc_fs_chmod( CONST char *path, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_chmod(p, mode);
}

/*
 * A disk reached from its device object's key (design 7.2): the key's
 * rights are all there is to it, so the paths below the disk's root are
 * not looked at as paths of the tree are (knl_fs_path_let); they are
 * copied in and the layer keeps them below the root.
 */
LOCAL INT svc_fs_opn_vol( ID devkey, CONST char *fimpnm, UINT flags )
{
	char	f[FS_FIMPNM_MAX];
	ID	pid = ts_get_pid();
	ER	er;

	if ( pid <= 0 ) return EX_PERM;
	if ( fimpnm == NULL ) return knl_fs_opn_vol_as(devkey, NULL, flags, pid);
	if ( ( er = knl_svc_cstr(fimpnm, f, sizeof(f)) ) < EX_OK ) return er;
	return knl_fs_opn_vol_as(devkey, f, flags, pid);
}

LOCAL INT svc_fs_openat( INT vd, CONST char *path, UINT oflags )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return knl_fs_openat_as(vd, p, oflags, ts_get_pid());
}

LOCAL INT svc_fs_openat_mode( INT vd, CONST char *path, UINT oflags, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return knl_fs_openat_mode_as(vd, p, oflags, mode & 07777, ts_get_pid());
}

LOCAL ER svc_fs_statat( INT vd, CONST char *path, T_FSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_statat(vd, p, st));
}

/* mkdirat, rmdirat and unlinkat: one path, the change of the disk */
LOCAL ER at_path( INT vd, CONST char *path, ER (*fn)( INT vd, CONST char *path ) )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return fn(vd, p);
}

LOCAL ER svc_fs_mkdirat( INT vd, CONST char *path ) { return at_path(vd, path, fs_mkdirat); }
LOCAL ER svc_fs_rmdirat( INT vd, CONST char *path ) { return at_path(vd, path, fs_rmdirat); }
LOCAL ER svc_fs_unlinkat( INT vd, CONST char *path ) { return at_path(vd, path, fs_unlinkat); }

LOCAL ER svc_fs_utimeat( INT vd, CONST char *path, UD mtime )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return fs_utimeat(vd, p, mtime);
}

LOCAL ER svc_fs_renameat( INT vd, CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = knl_svc_cstr(from, f, FS_PATH_MAX) ) < EX_OK ) return er;
	if ( ( er = knl_svc_cstr(to, t, FS_PATH_MAX) ) < EX_OK ) return er;
	return fs_renameat(vd, f, t);
}

LOCAL ER svc_fs_fstatvfs( INT vd, T_FSSTAT *st )
{
	if ( !fd_mine(vd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_fstatvfs(vd, st));
}

/* How a disk's volume is in use, the calling process's descriptors told apart */
LOCAL ER svc_fs_ref_dev( ID devkey, T_FSRDEV *pk )
{
	ID		pid = ts_get_pid();
	T_FSRDEV	*k;
	ER		er;

	if ( pid <= 0 ) return EX_PERM;
	if ( !user_ok(pk, sizeof(*pk), TRUE) ) return EX_FAULT;
	/* filled under the file layer's lock in the kernel's memory, then copied out */
	k = (T_FSRDEV *)Kmalloc(sizeof(T_FSRDEV));
	if ( k == NULL ) return EX_NOMEM;
	er = knl_fs_ref_dev_as(devkey, k, pid);
	if ( er >= EX_OK ) knl_ua_put(pk, k, sizeof(*k));
	Kfree(k);
	return er;
}

LOCAL ER svc_fs_fsync( INT fd )
{
	return fd_mine(fd) ? fs_fsync(fd) : EX_BADF;
}

LOCAL ER svc_fs_fsearch( INT fd )
{
	return fd_mine(fd) ? fs_fsearch(fd) : EX_BADF;
}

EXPORT const FP knl_fs_svc_tbl[TSN_FS_MAX + 1] = {
	[TSN_NUMBER(TSN_FS_DUP)]	= F(svc_fs_dup),
	[TSN_NUMBER(TSN_FS_PIPE)]	= F(svc_fs_pipe),
	[TSN_NUMBER(TSN_FS_XSTAT)]	= F(svc_fs_xstat),
	[TSN_NUMBER(TSN_FS_FXSTAT)]	= F(svc_fs_fxstat),
	[TSN_NUMBER(TSN_FS_IOCTL)]	= F(svc_fs_ioctl),
	[TSN_NUMBER(TSN_FS_FCNTL)]	= F(svc_fs_fcntl),
	[TSN_NUMBER(TSN_FS_POLL)]	= F(svc_fs_poll),
	[TSN_NUMBER(TSN_FS_LINK)]	= F(svc_fs_link),
	[TSN_NUMBER(TSN_FS_CHMOD)]	= F(svc_fs_chmod),
	[TSN_NUMBER(TSN_FS_SYMLINK)]	= F(svc_fs_symlink),
	[TSN_NUMBER(TSN_FS_READLINK)]	= F(svc_fs_readlink),
	[TSN_NUMBER(TSN_FS_LXSTAT)]	= F(svc_fs_lxstat),
	[TSN_NUMBER(TSN_FS_OPEN)]	= F(svc_fs_open),
	[TSN_NUMBER(TSN_FS_CLOSE)]	= F(svc_fs_close),
	[TSN_NUMBER(TSN_FS_READ)]	= F(svc_fs_read),
	[TSN_NUMBER(TSN_FS_WRITE)]	= F(svc_fs_write),
	[TSN_NUMBER(TSN_FS_LSEEK)]	= F(svc_fs_lseek),
	[TSN_NUMBER(TSN_FS_STAT)]	= F(svc_fs_stat),
	[TSN_NUMBER(TSN_FS_FSTAT)]	= F(svc_fs_fstat),
	[TSN_NUMBER(TSN_FS_FTRUNCATE)]	= F(svc_fs_ftruncate),
	[TSN_NUMBER(TSN_FS_TRUNCATE)]	= F(svc_fs_truncate),
	[TSN_NUMBER(TSN_FS_GETDENTS)]	= F(svc_fs_getdents),
	[TSN_NUMBER(TSN_FS_MKDIR)]	= F(svc_fs_mkdir),
	[TSN_NUMBER(TSN_FS_RMDIR)]	= F(svc_fs_rmdir),
	[TSN_NUMBER(TSN_FS_UNLINK)]	= F(svc_fs_unlink),
	[TSN_NUMBER(TSN_FS_RENAME)]	= F(svc_fs_rename),
	[TSN_NUMBER(TSN_FS_STATVFS)]	= F(svc_fs_statvfs),
	[TSN_NUMBER(TSN_FS_SYNC)]	= F(fs_sync),
	[TSN_NUMBER(TSN_FS_ATTACH_DEV)]	= F(svc_fs_attach_dev),
	[TSN_NUMBER(TSN_FS_DETACH_DEV)]	= F(fs_detach_dev),
	[TSN_NUMBER(TSN_FS_MOUNTS)]	= F(svc_fs_mounts),
	[TSN_NUMBER(TSN_FS_UTIME)]	= F(svc_fs_utime),
	[TSN_NUMBER(TSN_FS_OPN_VOL)]	= F(svc_fs_opn_vol),
	[TSN_NUMBER(TSN_FS_OPENAT)]	= F(svc_fs_openat),
	[TSN_NUMBER(TSN_FS_OPEN_MODE)]	= F(svc_fs_open_mode),
	[TSN_NUMBER(TSN_FS_OPENAT_MODE)] = F(svc_fs_openat_mode),
	[TSN_NUMBER(TSN_FS_STATAT)]	= F(svc_fs_statat),
	[TSN_NUMBER(TSN_FS_MKDIRAT)]	= F(svc_fs_mkdirat),
	[TSN_NUMBER(TSN_FS_RMDIRAT)]	= F(svc_fs_rmdirat),
	[TSN_NUMBER(TSN_FS_UNLINKAT)]	= F(svc_fs_unlinkat),
	[TSN_NUMBER(TSN_FS_UTIMEAT)]	= F(svc_fs_utimeat),
	[TSN_NUMBER(TSN_FS_RENAMEAT)]	= F(svc_fs_renameat),
	[TSN_NUMBER(TSN_FS_FSTATVFS)]	= F(svc_fs_fstatvfs),
	[TSN_NUMBER(TSN_FS_FSYNC)]	= F(svc_fs_fsync),
	[TSN_NUMBER(TSN_FS_REF_DEV)]	= F(svc_fs_ref_dev),
	[TSN_NUMBER(TSN_FS_FSEARCH)]	= F(svc_fs_fsearch),
	[TSN_NUMBER(TSN_FS_PREAD)]	= F(svc_fs_pread),
	[TSN_NUMBER(TSN_FS_PWRITE)]	= F(svc_fs_pwrite),
	[TSN_NUMBER(TSN_FS_READV)]	= F(svc_fs_readv),
	[TSN_NUMBER(TSN_FS_WRITEV)]	= F(svc_fs_writev),
	[TSN_NUMBER(TSN_FS_STATX)]	= F(svc_fs_statx),
	[TSN_NUMBER(TSN_FS_FSTATX)]	= F(svc_fs_fstatx),
	[TSN_NUMBER(TSN_FS_UTIMENS)]	= F(svc_fs_utimens),
	[TSN_NUMBER(TSN_FS_FUTIMENS)]	= F(svc_fs_futimens),
	[TSN_NUMBER(TSN_FS_LOCK)]	= F(svc_fs_lock),
	[TSN_NUMBER(TSN_FS_MKFIFO)]	= F(svc_fs_mkfifo),
};
