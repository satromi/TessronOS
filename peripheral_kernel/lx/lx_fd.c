/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_fd.c
 *	The descriptors and the files of a Linux process (design 5.10.5).
 *
 *	A Linux process numbers its descriptors as Linux does: the lowest
 *	free number, any number dup2 asks for, FD_CLOEXEC of each. Each
 *	names what is behind it: a descriptor of the file layer (fs.c) owned
 *	by the process, which a file of objfs, a terminal or a pipe is, or an
 *	eventfd, timerfd or epoll of this layer (lx_ev.c) the descriptor
 *	holds. Those go with dup, fork and a vfork child's table; execve into
 *	a new process does not hand them on.
 *
 *	A path is made absolute against the working directory (or the
 *	directory of the descriptor of an *at call), its "." and ".." taken
 *	out as words, and let through knl_fs_path_let as a TessronOS call's
 *	path is; the file layer then opens it with the process's
 *	credentials, so what the process may reach is what a TessronOS
 *	program of its user may.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/proc.h>
#include <ts/ob.h>
#include <tm/tmonitor.h>

#define AT_FDCWD		(-100)
#define AT_SYMLINK_NOFOLLOW	0x100
#define AT_EACCESS		0x200
#define AT_REMOVEDIR		0x200
#define AT_EMPTY_PATH		0x1000

/* open flags common to the architectures here; O_DIRECTORY is not (lx_sysent.c) */
#define LO_ACCMODE		0x0003
#define LO_ACCMODE_RDWR		0x0002
#define LO_CREAT		0x0040
#define LO_EXCL			0x0080
#define LO_NOCTTY		0x0100
#define LO_TRUNC		0x0200
#define LO_APPEND		0x0400
#define LO_NONBLOCK		0x0800
#define LO_CLOEXEC		0x80000
#define LO_PATH			0x200000

#define F_DUPFD			0
#define F_GETFD			1
#define F_SETFD			2
#define F_GETFL			3
#define F_SETFL			4
#define F_SETLK			6
#define F_SETLKW		7
#define F_GETLK			5
#define F_OFD_GETLK		36
#define F_OFD_SETLK		37
#define F_OFD_SETLKW		38
#define F_DUPFD_CLOEXEC		1030
#define FD_CLOEXEC		1

#define LX_SEEK_MAX		4	/* SEEK_SET .. SEEK_END, SEEK_DATA, SEEK_HOLE */

IMPORT CONST UINT knl_lx_o_directory;	/* O_DIRECTORY of the architecture (lx_sysent.c) */
IMPORT CONST UINT knl_lx_o_nofollow;	/* O_NOFOLLOW of the architecture */

/* ---------------------------------------------------------------- the table */

LOCAL void lk( LXPRC *lp )	{ tk_loc_mtx(lp->mtx, TMO_FEVR); }
LOCAL void ulk( LXPRC *lp )	{ tk_unl_mtx(lp->mtx); }

/*
 * Whose record locks a table's are (design 5.10.5): the process's, and a
 * vfork child's its own number, though its descriptors of the file layer
 * are its parent's, so that closing one of them lets go of none of the
 * parent's locks
 */
LOCAL ID lk_owner( CONST LXPRC *lp )
{
	return ( lp->vtsk != 0 ) ? lp->pid : lp->fspid;
}

/* A descriptor of the table closed, the owner's record locks on its file let go with it */
LOCAL ER hclose( CONST LXPRC *lp, INT h )
{
	return knl_fs_close_as(h, lk_owner(lp));
}

/* The descriptor of the file layer behind fd, or -errno */
LOCAL INT fs_of( LXPRC *lp, UD fd )
{
	INT	h;

	if ( lp == NULL || fd >= LX_FD_MAX ) {
		return -LX_EBADF;
	}
	lk(lp);
	h = ( lp->fd[fd].kind == LXF_FS ) ? lp->fd[fd].h : -LX_EBADF;
	ulk(lp);
	return h;
}

/*
 * What is behind fd: LXF_NONE, LXF_FS with its handle in *p_h, or
 * LXF_OBJ with its object held in *p_o; its reads and writes in *p_gen
 */
EXPORT INT knl_lx_fd_what( LXPRC *lp, INT fd, INT *p_h, struct lxobj **p_o, UW *p_gen )
{
	INT	k;

	*p_o = NULL;
	*p_h = -1;
	*p_gen = 0;
	if ( lp == NULL || fd < 0 || fd >= LX_FD_MAX ) {
		return LXF_NONE;
	}
	lk(lp);
	k = lp->fd[fd].kind;
	if ( k == LXF_FS ) {
		*p_h = lp->fd[fd].h;
	} else if ( k == LXF_OBJ ) {
		*p_o = lp->fd[fd].obj;
		knl_lx_obj_hold(*p_o);
	}
	*p_gen = lp->fd[fd].gen;
	ulk(lp);
	return k;
}

/* The lowest free number holding o (the caller's hold passes to it), or -EMFILE */
EXPORT BINT knl_lx_fd_obj( LXPRC *lp, struct lxobj *o, BOOL cloexec )
{
	INT	i;

	if ( lp == NULL ) return -LX_EBADF;
	lk(lp);
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		if ( lp->fd[i].kind == LXF_NONE ) {
			lp->fd[i].kind = LXF_OBJ;
			lp->fd[i].obj = o;
			lp->fd[i].h = -1;
			lp->fd[i].gen = 0;
			lp->fd[i].cloexec = cloexec ? 1 : 0;
			ulk(lp);
			return i;
		}
	}
	ulk(lp);
	return -LX_EMFILE;
}

/*
 * A forked child's descriptors of objects: the parent's, each held
 * again; for execve (exec), those without FD_CLOEXEC alone
 */
EXPORT void knl_lx_fd_objs( LXPRC *to, LXPRC *from, BOOL exec )
{
	INT	i;

	lk(from);
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		if ( from->fd[i].kind != LXF_OBJ || to->fd[i].kind != LXF_NONE ) continue;
		if ( exec && from->fd[i].cloexec ) continue;
		knl_lx_obj_hold(from->fd[i].obj);
		to->fd[i] = from->fd[i];
		to->fd[i].pend = NULL;
	}
	to->umask = from->umask;
	ulk(from);
}

/* A free number from 'from' up, holding h: the number, or -EMFILE; under the lock */
LOCAL INT fd_put( LXPRC *lp, INT from, INT h, BOOL cloexec )
{
	INT	i;

	for ( i = from; i < LX_FD_MAX; i++ ) {
		if ( lp->fd[i].kind == LXF_NONE ) {
			lp->fd[i].kind = LXF_FS;
			lp->fd[i].h = h;
			lp->fd[i].cloexec = cloexec ? 1 : 0;
			lp->fd[i].dots = 0;
			return i;
		}
	}
	return -LX_EMFILE;
}

/* ---------------------------------------------------------------- paths */

/*
 * The absolute path of upath against base (an absolute path), its "."
 * and ".." taken away as words: into out of FS_PATH_MAX. 0, or -errno.
 */
LOCAL BINT path_join( char *out, CONST char *base, CONST char *rel )
{
	INT	n = 0, i, k;
	CONST char *p;

	if ( rel[0] != '/' ) {
		for ( i = 0; base[i] != '\0'; i++ ) {
			if ( n >= FS_PATH_MAX - 1 ) return -LX_ENAMETOOLONG;
			out[n++] = base[i];
		}
	}
	if ( n == 0 || out[n - 1] != '/' ) {
		if ( n >= FS_PATH_MAX - 1 ) return -LX_ENAMETOOLONG;
		out[n++] = '/';
	}
	for ( p = rel; *p != '\0'; ) {
		while ( *p == '/' ) p++;
		if ( *p == '\0' ) break;
		for ( k = 0; p[k] != '\0' && p[k] != '/'; k++ ) ;
		if ( k == 1 && p[0] == '.' ) {
			/* nothing */
		} else if ( k == 2 && p[0] == '.' && p[1] == '.' ) {
			/* back over the last word: "/a/b/" to "/a/" */
			if ( n > 1 ) {
				n--;
				while ( n > 0 && out[n - 1] != '/' ) n--;
			}
		} else {
			if ( n + k + 1 >= FS_PATH_MAX ) return -LX_ENAMETOOLONG;
			for ( i = 0; i < k; i++ ) out[n++] = p[i];
			out[n++] = '/';
		}
		p += k;
	}
	if ( n > 1 && out[n - 1] == '/' ) n--;
	out[n] = '\0';
	return 0;
}

/*
 * The path that names the directory or file of descriptor h of the file
 * layer now, "/" for none (h < 0: the working directory not changed
 * since the start): into out of FS_PATH_MAX. 0, -ENOENT when no path
 * reaches it any more (moved away or taken out), -ENOTDIR for one that
 * has no path (a pipe, a terminal), or -errno.
 */
LOCAL BINT start_path( INT h, char *out )
{
	ER	er;

	if ( h < 0 ) {
		out[0] = '/';
		out[1] = '\0';
		return 0;
	}
	er = fs_fdpath(h, out, FS_PATH_MAX);
	if ( er == EX_NOTSUP ) return -LX_ENOTDIR;
	return ( er < EX_OK ) ? knl_lx_errno(er) : 0;
}

/* Whether s begins with head */
LOCAL BOOL has_head( CONST char *s, CONST char *head )
{
	while ( *head != '\0' ) {
		if ( *s++ != *head++ ) return FALSE;
	}
	return TRUE;
}

/*
 * The descriptor of the calling process an absolute path begins with a
 * link to: /proc/self/fd/N, /proc/thread-self/fd/N, /proc/<its pid>/fd/N
 * or /dev/fd/N. N into *p_fd and where the path goes on after it (at its
 * end, or at a '/'); NULL for a path that begins with none of them.
 */
LOCAL CONST char *fd_link( LXPRC *lp, CONST char *path, INT *p_fd )
{
	CONST char *s;
	INT	n = 0;
	UINT	pid = 0;

	if ( has_head(path, "/dev/fd/") ) {
		s = path + 8;
	} else if ( has_head(path, "/proc/") ) {
		s = path + 6;
		if ( has_head(s, "self/") ) {
			s += 4;
		} else if ( has_head(s, "thread-self/") ) {
			s += 11;
		} else {
			if ( *s < '0' || *s > '9' ) return NULL;
			for ( ; *s >= '0' && *s <= '9'; s++ ) {
				pid = pid * 10 + (UINT)( *s - '0' );
				if ( pid >= CNF_PID_MAX ) return NULL;
			}
			if ( pid != (UINT)lp->pid ) return NULL;
		}
		if ( !has_head(s, "/fd/") ) return NULL;
		s += 4;
	} else {
		return NULL;
	}
	if ( *s < '0' || *s > '9' ) return NULL;
	for ( ; *s >= '0' && *s <= '9'; s++ ) {
		n = n * 10 + ( *s - '0' );
		if ( n >= LX_FD_MAX ) return NULL;
	}
	if ( *s != '\0' && *s != '/' ) return NULL;
	*p_fd = n;
	return s;
}

/*
 * The path a call of the process names, by dirfd and upath, as the file
 * layer is to be given it: into out of FS_PATH_MAX. 0, or -errno.
 *
 * The start (the working directory or dirfd) is kept as the open
 * directory itself, not as a name: what names it now is asked of the
 * file layer at every call, so a directory renamed since it was opened
 * still serves as the start. Between that look and the call that uses
 * the path the start may be renamed again and another put by the old
 * name; the call then reaches that other one (design 5.10.3).
 *
 * A path that goes on through the link to one of the process's own
 * descriptors (/proc/self/fd/N/rest and the other spellings fd_link
 * knows) names rest from the directory N is open on, as Linux follows
 * that link to the open file itself and not to a name: N then serves as
 * the start just as a dirfd does. N not open is ENOENT (the link is not
 * there), N not of a directory ENOTDIR.
 */
LOCAL BINT lx_path( LXPRC *lp, INT dirfd, UD upath, char *out, BOOL empty_ok )
{
	CONST char *rest = NULL;
	char	*rel;
	BINT	r;
	INT	n;

	rel = (char *)Kmalloc(FS_PATH_MAX * 2);		/* the name asked, then the start's */
	if ( rel == NULL ) {
		return -LX_ENOMEM;
	}
	r = knl_lx_cstr(rel, upath, FS_PATH_MAX);
	if ( r >= 0 && rel[0] == '\0' && !empty_ok ) {
		r = -LX_ENOENT;
	}
	if ( r >= 0 && rel[0] == '/' && ( rest = fd_link(lp, rel, &n) ) != NULL && *rest == '/' ) {
		while ( *rest == '/' ) rest++;
		dirfd = n;
	} else {
		rest = NULL;
	}
	if ( r >= 0 && rel[0] == '/' && rest == NULL ) {
		r = path_join(out, "/", rel);
	} else if ( r >= 0 ) {
		/*
		 * Against the path that names the start now (fs_fdpath): the
		 * working directory, or dirfd; with "" (AT_EMPTY_PATH) dirfd
		 * itself. The lock keeps the descriptor from being closed under
		 * the look.
		 */
		char	*base = rel + FS_PATH_MAX;
		INT	h = -1;

		lk(lp);
		if ( dirfd == AT_FDCWD && rest == NULL ) {
			h = lp->cwdh;
			r = 0;
		} else if ( dirfd < 0 || dirfd >= LX_FD_MAX || lp->fd[dirfd].kind == LXF_NONE ) {
			r = ( rest != NULL ) ? -LX_ENOENT : -LX_EBADF;
		} else if ( lp->fd[dirfd].kind != LXF_FS ) {
			r = -LX_ENOTDIR;	/* an object of this layer */
		} else {
			h = lp->fd[dirfd].h;
			r = 0;
		}
		if ( r >= 0 && rest != NULL ) {
			T_FSXSTAT x;
			ER	er = fs_fxstat(h, &x);

			if ( er < EX_OK ) {
				r = ( er == EX_NOTSUP ) ? -LX_ENOTDIR : knl_lx_errno(er);
			} else if ( ( x.st.mode & FS_IFMT ) != FS_IFDIR ) {
				r = -LX_ENOTDIR;
			}
		}
		if ( r >= 0 ) r = start_path(h, base);
		ulk(lp);
		if ( r >= 0 ) r = path_join(out, base, ( rest != NULL ) ? rest : rel);
	}
	Kfree(rel);
	if ( r >= 0 && !knl_fs_path_let(out, knl_ob_crd_of(lp->fspid)) ) {
		r = -LX_EACCES;
	}
	return r;
}

/* The absolute path of the process's upath, against its working directory: 0 or -errno */
EXPORT BINT knl_lx_path( LXPRC *lp, UD upath, char *out )
{
	return lx_path(lp, AT_FDCWD, upath, out, FALSE);
}

/* Every descriptor of the table closed (a vfork child's, as it goes) */
EXPORT void knl_lx_fd_drop( LXPRC *lp )
{
	INT	i, h;
	void	*pend;
	struct lxobj *o;

	for ( i = 0; i < LX_FD_MAX; i++ ) {
		lk(lp);
		h = ( lp->fd[i].kind == LXF_FS ) ? lp->fd[i].h : -1;
		o = ( lp->fd[i].kind == LXF_OBJ ) ? lp->fd[i].obj : NULL;
		pend = lp->fd[i].pend;
		lp->fd[i].kind = LXF_NONE;
		lp->fd[i].pend = NULL;
		lp->fd[i].obj = NULL;
		ulk(lp);
		if ( pend != NULL ) Kfree(pend);
		if ( h >= 0 ) (void)hclose(lp, h);
		if ( o != NULL ) knl_lx_obj_drop(o);
	}
	lk(lp);
	h = lp->cwdh;
	lp->cwdh = -1;
	ulk(lp);
	if ( h >= 0 ) (void)knl_fs_close_as(h, 0);	/* no lock is the working directory's */
}

/*
 * A vfork child's table from its parent's: every descriptor a second
 * descriptor of the same open file (of the same process of the file
 * layer), the same numbers and FD_CLOEXEC, the working directory (a
 * second descriptor of its open directory too).
 * 0 or -errno; on an error what was taken is given back.
 */
EXPORT BINT knl_lx_fd_copy( LXPRC *to, LXPRC *from )
{
	INT	i, nh;

	lk(from);
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		if ( from->fd[i].kind == LXF_OBJ ) {
			knl_lx_obj_hold(from->fd[i].obj);
			to->fd[i] = from->fd[i];
			to->fd[i].pend = NULL;
			continue;
		}
		if ( from->fd[i].kind != LXF_FS ) continue;
		nh = knl_fs_dup_as(from->fd[i].h, from->fspid);
		if ( nh < 0 ) {
			ulk(from);
			knl_lx_fd_drop(to);
			return knl_lx_errno(nh);
		}
		to->fd[i].kind = LXF_FS;
		to->fd[i].h = nh;
		to->fd[i].cloexec = from->fd[i].cloexec;
		to->fd[i].pend = NULL;
	}
	to->cwdh = -1;
	if ( from->cwdh >= 0 ) {
		nh = knl_fs_dup_as(from->cwdh, from->fspid);
		if ( nh < 0 ) {
			ulk(from);
			knl_lx_fd_drop(to);
			return knl_lx_errno(nh);
		}
		to->cwdh = nh;
	}
	to->umask = from->umask;
	ulk(from);
	return 0;
}

/*
 * The descriptors execve hands to the new program: those without
 * FD_CLOEXEC (all: every one, for fork), their handles of the file
 * layer into fds and their numbers into fdno, at most max. Their count,
 * or -EMFILE when there are more than max.
 */
EXPORT INT knl_lx_fd_exec( LXPRC *lp, INT *fds, INT *fdno, INT max, BOOL all )
{
	INT	i, n = 0;

	lk(lp);
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		if ( lp->fd[i].kind != LXF_FS || ( lp->fd[i].cloexec && !all ) ) continue;
		if ( n == max ) {
			ulk(lp);
			return -LX_EMFILE;
		}
		fds[n] = lp->fd[i].h;
		fdno[n] = i;
		n++;
	}
	ulk(lp);
	return n;
}

/* The descriptors with FD_CLOEXEC closed: execve in the same process */
EXPORT void knl_lx_fd_cloexec( LXPRC *lp )
{
	INT	i;

	for ( i = 0; i < LX_FD_MAX; i++ ) {
		BOOL	c;

		lk(lp);
		c = (BOOL)( lp->fd[i].kind != LXF_NONE && lp->fd[i].cloexec );
		ulk(lp);
		if ( c ) (void)lx_close((UD)i, 0, 0, 0, 0, 0);
	}
}

/* ---------------------------------------------------------------- reading and writing */

#define LX_PIECE	( 256 * 1024 )

/*
 * What fs_pieces of the TessronOS gateway does: the transfer in pieces,
 * the end looked at between. off < 0: at the descriptor's offset, its
 * lock held across the pieces, so that another thread's read or write
 * of the descriptor comes before or after the whole (the caller may
 * hold it already: readv). Else at off, the descriptor's offset not
 * touched.
 */
LOCAL BINT rw_at( INT h, UD ubuf, UD len, BOOL wr, D off )
{
	T_FILE	*hold;
	D	start;
	UD	done = 0, want;
	INT	n = 0;
	BINT	r;

	if ( (D)len < 0 ) {
		return -LX_EINVAL;
	}
	if ( len > 0x7FFFF000ULL ) len = 0x7FFFF000ULL;	/* as Linux, at most this much at once */
	if ( len > 0 && !knl_lx_uok(ubuf, (SZ)len, !wr) ) {
		return -LX_EFAULT;
	}
	hold = ( off < 0 ) ? knl_fs_pos_hold(h) : NULL;
	if ( knl_lx_shm_files() ) {
		/* what a MAP_SHARED mapping of the stretch holds is what the read sees (lx_shm.c) */
		start = ( off < 0 ) ? fs_lseek(h, 0, SEEK_CUR_) : off;
		if ( !wr ) knl_lx_shm_rw(h, start, len, FALSE);
	}
	do {
		want = ( len - done > LX_PIECE ) ? LX_PIECE : len - done;
		if ( off < 0 ) {
			n = UACCESS(wr ? fs_write(h, (CONST void *)(UBINT)( ubuf + done ), (SZ)want)
				       : fs_read(h, (void *)(UBINT)( ubuf + done ), (SZ)want));
		} else {
			n = UACCESS(wr ? fs_pwrite(h, (CONST void *)(UBINT)( ubuf + done ), (SZ)want, off + (D)done)
				       : fs_pread(h, (void *)(UBINT)( ubuf + done ), (SZ)want, off + (D)done));
		}
		if ( n <= 0 ) break;
		done += (UD)n;
	} while ( (UD)n == want && done < len && !knl_prc_ending() );
	if ( wr && done > 0 && knl_lx_shm_files() ) {
		/* and what it wrote is in the mappings: where the offset ended, for O_APPEND */
		start = ( off < 0 ) ? fs_lseek(h, 0, SEEK_CUR_) - (D)done : off;
		knl_lx_shm_rw(h, start, done, TRUE);
	}
	knl_fs_pos_free(hold);
	r = ( done > 0 ) ? (BINT)done : knl_lx_errno(n);
	return r;
}

LOCAL BINT rw( INT h, UD ubuf, UD len, BOOL wr )	{ return rw_at(h, ubuf, len, wr, -1); }

/* read and write of a descriptor of either kind; each counted for EPOLLET (lx_ev.c) */
LOCAL BINT rw_fd( UD fd, UD buf, UD len, BOOL wr )
{
	LXPRC	*lp = knl_lx_me();
	struct lxobj *o;
	INT	h, k;
	UW	gen;
	BINT	r;

	k = knl_lx_fd_what(lp, (fd < LX_FD_MAX) ? (INT)fd : -1, &h, &o, &gen);
	if ( k == LXF_NONE ) return -LX_EBADF;
	r = ( k == LXF_OBJ ) ? knl_lx_obj_rw(o, buf, len, wr) : rw(h, buf, len, wr);
	if ( o != NULL ) knl_lx_obj_drop(o);
	lk(lp);
	lp->fd[fd].gen++;
	ulk(lp);
	return r;
}

EXPORT BINT lx_read( UD fd, UD buf, UD len, UD a3, UD a4, UD a5 )	{ return rw_fd(fd, buf, len, FALSE); }
EXPORT BINT lx_write( UD fd, UD buf, UD len, UD a3, UD a4, UD a5 )	{ return rw_fd(fd, buf, len, TRUE); }

#define IOV_MAX		1024

/*
 * readv and writev of a descriptor of either kind. A socket takes the
 * iovecs as one send or recv (a datagram stays one); for the rest each
 * iovec in turn, a short transfer ending it as on Linux.
 */
LOCAL BINT rwv( UD fd, UD uiov, UD cnt, BOOL wr )
{
	LXPRC	*lp = knl_lx_me();
	struct lxobj *o;
	struct lxsock *sk;
	INT	h, k;
	UW	gen;
	UD	iov[2], i;
	BINT	total = 0, r = 0;

	if ( cnt > IOV_MAX ) return -LX_EINVAL;
	k = knl_lx_fd_what(lp, (fd < LX_FD_MAX) ? (INT)fd : -1, &h, &o, &gen);
	if ( k == LXF_NONE ) return -LX_EBADF;
	sk = ( k == LXF_OBJ ) ? knl_lx_obj_sock(o) : NULL;
	if ( sk != NULL ) {
		total = knl_lx_sock_rwv(o, sk, uiov, cnt, wr);
	} else {
		/* a file's offset held across the iovecs: the vector is one read or write of it */
		T_FILE	*hold = ( k == LXF_FS ) ? knl_fs_pos_hold(h) : NULL;

		for ( i = 0; i < cnt; i++ ) {
			if ( !knl_lx_cpin(iov, uiov + i * 16, 16) ) {
				r = -LX_EFAULT;
				break;
			}
			if ( iov[1] == 0 ) continue;
			r = ( k == LXF_OBJ ) ? knl_lx_obj_rw(o, iov[0], iov[1], wr) : rw(h, iov[0], iov[1], wr);
			if ( r < 0 ) break;
			total += r;
			if ( (UD)r < iov[1] ) break;	/* a short transfer ends it, as on Linux */
		}
		knl_fs_pos_free(hold);
		if ( total == 0 && r < 0 ) total = r;
	}
	if ( o != NULL ) knl_lx_obj_drop(o);
	lk(lp);
	lp->fd[fd].gen++;
	ulk(lp);
	return total;
}

EXPORT BINT lx_readv( UD fd, UD iov, UD cnt, UD a3, UD a4, UD a5 )	{ return rwv(fd, iov, cnt, FALSE); }
EXPORT BINT lx_writev( UD fd, UD iov, UD cnt, UD a3, UD a4, UD a5 )	{ return rwv(fd, iov, cnt, TRUE); }

/*
 * The handle of the file layer behind fd for a read or write at an
 * offset: EBADF for none, ESPIPE for an object of this layer (a socket,
 * an eventfd...), which has no offset
 */
LOCAL INT fs_or_spipe( UD fd )
{
	LXPRC	*lp = knl_lx_me();
	INT	h = fs_of(lp, fd);

	if ( h < 0 && lp != NULL && fd < LX_FD_MAX ) {
		lk(lp);
		if ( lp->fd[fd].kind == LXF_OBJ ) h = -LX_ESPIPE;
		ulk(lp);
	}
	return h;
}

/*
 * pread and pwrite: at off, the descriptor's offset neither read nor
 * moved, so that threads sharing the descriptor may use it at once.
 * ESPIPE for a pipe, a terminal or a socket.
 */
LOCAL BINT prw( UD fd, UD buf, UD len, UD off, BOOL wr )
{
	INT	h = fs_or_spipe(fd);

	if ( h < 0 ) return h;
	if ( (D)off < 0 ) return -LX_EINVAL;
	return rw_at(h, buf, len, wr, (D)off);
}

EXPORT BINT lx_pread64( UD fd, UD buf, UD len, UD off, UD a4, UD a5 )	{ return prw(fd, buf, len, off, FALSE); }

/* For mmap of a file: whether fd is open, and len bytes of it from off read into the process's va */
EXPORT BOOL knl_lx_fd_ok( UD fd )
{
	return ( fs_of(knl_lx_me(), fd) >= 0 );
}

EXPORT BINT knl_lx_file_fill( UD fd, UD va, UD len, UD off )
{
	UD	done = 0;
	BINT	r;

	while ( done < len ) {
		r = prw(fd, va + done, len - done, off + done, FALSE);
		if ( r < 0 ) return r;
		if ( r == 0 ) break;		/* the end of the file: the rest stays 0 */
		done += (UD)r;
	}
	return 0;
}
EXPORT BINT lx_pwrite64( UD fd, UD buf, UD len, UD off, UD a4, UD a5 )	{ return prw(fd, buf, len, off, TRUE); }

/* For MAP_SHARED of a file: a descriptor of the kernel's of fd's open file, which the mapping keeps (lx_shm.c) */
EXPORT INT knl_lx_fd_kdup( UD fd )
{
	INT	h = fs_or_spipe(fd), nh;

	if ( h < 0 ) {
		return ( h == -LX_ESPIPE ) ? -LX_ENODEV : h;
	}
	nh = knl_fs_dup_as(h, 0);
	return ( nh < 0 ) ? knl_lx_errno(nh) : nh;
}

/*
 * preadv, pwritev and their forms with flags: the vector at offset off,
 * the descriptor's offset kept; off -1 (the forms with flags only) is
 * the descriptor's offset, moved on, as readv and writev do
 */
#define RWF_HIPRI	0x01
#define RWF_DSYNC	0x02
#define RWF_SYNC	0x04
#define RWF_NOWAIT	0x08
#define RWF_APPEND	0x10

/*
 * The vector at off as one read or write at an offset of the file layer
 * (fs_preadv, fs_pwritev): a write of it is not split by another
 * thread's write of the file. The iovecs are taken into the kernel's
 * memory first, each looked at; the whole is at most what one read or
 * write moves on Linux.
 */
LOCAL BINT prwv( UD fd, UD uiov, UD cnt, UD off, UD flags, BOOL any, BOOL wr )
{
	INT	h;
	T_FSIOV	*v;
	UD	iov[2], i, total = 0;
	BINT	r;

	if ( ( flags & ~(UD)( RWF_HIPRI | RWF_DSYNC | RWF_SYNC | RWF_NOWAIT | RWF_APPEND ) ) != 0 ) {
		return -LX_EOPNOTSUPP;
	}
	if ( any && (D)off == -1 ) {
		if ( ( flags & RWF_NOWAIT ) != 0 ) return -LX_EOPNOTSUPP;
		return rwv(fd, uiov, cnt, wr);
	}
	h = fs_or_spipe(fd);
	if ( h < 0 ) return h;
	if ( ( flags & RWF_NOWAIT ) != 0 ) return -LX_EOPNOTSUPP;	/* as a file that cannot say it would wait */
	if ( (D)off < 0 || cnt > IOV_MAX ) return -LX_EINVAL;
	v = (T_FSIOV *)Kmalloc(( cnt > 0 ? cnt : 1 ) * sizeof(T_FSIOV));
	if ( v == NULL ) return -LX_ENOMEM;
	r = 0;
	for ( i = 0; i < cnt; i++ ) {
		if ( !knl_lx_cpin(iov, uiov + i * 16, 16) ) {
			r = -LX_EFAULT;
			break;
		}
		if ( (D)iov[1] < 0 ) {
			r = -LX_EINVAL;
			break;
		}
		if ( iov[1] > 0x7FFFF000ULL - total ) iov[1] = 0x7FFFF000ULL - total;
		if ( iov[1] > 0 && !knl_lx_uok(iov[0], (SZ)iov[1], !wr) ) {
			r = -LX_EFAULT;
			break;
		}
		v[i].base = (void *)(UBINT)iov[0];
		v[i].len = (SZ)iov[1];
		total += iov[1];
	}
	if ( r == 0 ) {
		if ( !wr ) knl_lx_shm_rw(h, (D)off, total, FALSE);
		r = UACCESS(wr ? fs_pwritev(h, v, (INT)cnt, (D)off) : fs_preadv(h, v, (INT)cnt, (D)off));
		r = knl_lx_errno((INT)r);
		if ( wr && r > 0 ) knl_lx_shm_rw(h, (D)off, (UD)r, TRUE);
	}
	Kfree(v);
	if ( r >= 0 ) {
		LXPRC	*lp = knl_lx_me();

		lk(lp);
		lp->fd[fd].gen++;
		ulk(lp);
	}
	return r;
}

EXPORT BINT lx_preadv( UD fd, UD iov, UD cnt, UD off, UD a4, UD a5 )	{ return prwv(fd, iov, cnt, off, 0, FALSE, FALSE); }
EXPORT BINT lx_pwritev( UD fd, UD iov, UD cnt, UD off, UD a4, UD a5 )	{ return prwv(fd, iov, cnt, off, 0, FALSE, TRUE); }
EXPORT BINT lx_preadv2( UD fd, UD iov, UD cnt, UD off, UD a4, UD flags ) { return prwv(fd, iov, cnt, off, flags, TRUE, FALSE); }
EXPORT BINT lx_pwritev2( UD fd, UD iov, UD cnt, UD off, UD a4, UD flags ) { return prwv(fd, iov, cnt, off, flags, TRUE, TRUE); }

EXPORT BINT lx_lseek( UD fd, UD off, UD whence, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	INT	h = fs_or_spipe(fd);		/* a socket and the like: ESPIPE, as a pipe (fs_lseek) */
	D	r;
	void	*pend = NULL;

	if ( h < 0 ) return h;
	if ( whence > SEEK_END_ ) return -LX_EINVAL;
	r = fs_lseek(h, (D)off, (INT)whence);
	if ( r == 0 ) {
		/* a directory read again from its start (rewinddir): "." and ".." first again, no entry kept */
		lk(lp);
		if ( lp->fd[fd].kind == LXF_FS && lp->fd[fd].h == h ) {
			lp->fd[fd].dots = 0;
			pend = lp->fd[fd].pend;
			lp->fd[fd].pend = NULL;
		}
		ulk(lp);
		if ( pend != NULL ) Kfree(pend);
	}
	return ( r < 0 ) ? knl_lx_errno((INT)r) : (BINT)r;
}

/* ---------------------------------------------------------------- opening and closing */

LOCAL BINT dup_to( UD fd, INT to, BOOL exact, BOOL cloexec );
LOCAL BOOL proc_exe( LXPRC *lp, CONST char *path );

/*
 * The process's own /proc/self/exe (or thread-self, or its pid's) in
 * path, of FS_PATH_MAX, put as the path that names its program's file
 * now: on Linux the link is followed to the file itself, which open,
 * stat and access then reach (Bun opens it to read and map the code of
 * its image). 0, or -errno when the file has no path any more.
 */
LOCAL BINT exe_follow( LXPRC *lp, char *path )
{
	INT	n;

	if ( !proc_exe(lp, path) ) return 0;
	n = knl_lx_exe_path(lp, path, FS_PATH_MAX);
	return ( n < 0 ) ? n : 0;
}

/* The descriptor /dev/fd/N, /dev/stdin, /dev/stdout or /dev/stderr names, or -1 */
LOCAL INT own_fd( CONST char *path )
{
	CONST char *s, *t = "/dev/";
	INT	n = 0;

	for ( s = path; *t != 0; s++, t++ ) {
		if ( *s != *t ) return -1;
	}
	if ( s[0] == 's' && s[1] == 't' && s[2] == 'd' ) {
		s += 3;
		return ( s[0] == 'i' && s[1] == 'n' && s[2] == 0 ) ? 0
		     : ( s[0] == 'o' && s[1] == 'u' && s[2] == 't' && s[3] == 0 ) ? 1
		     : ( s[0] == 'e' && s[1] == 'r' && s[2] == 'r' && s[3] == 0 ) ? 2 : -1;
	}
	if ( s[0] != 'f' || s[1] != 'd' || s[2] != '/' || s[3] == 0 ) return -1;
	for ( s += 3; *s >= '0' && *s <= '9'; s++ ) {
		n = n * 10 + ( *s - '0' );
		if ( n >= LX_FD_MAX ) return -1;
	}
	return ( *s == 0 ) ? n : -1;
}

EXPORT BINT lx_openat( UD dirfd, UD upath, UD flags, UD mode, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	UINT	of;
	INT	h;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = lx_path(lp, (INT)dirfd, upath, path, FALSE);
	if ( r < 0 ) goto exit;
	if ( proc_exe(lp, path) ) {
		/* as a link at the last name: ELOOP with O_NOFOLLOW, but O_PATH opens what it names */
		if ( ( flags & knl_lx_o_nofollow ) != 0 && ( flags & LO_PATH ) == 0 ) {
			r = -LX_ELOOP;
			goto exit;
		}
		r = exe_follow(lp, path);
		if ( r < 0 ) goto exit;
	}

	/* a descriptor of its own by name: another descriptor of the same open file */
	r = own_fd(path);
	if ( r >= 0 ) {
		r = dup_to((UD)r, 0, FALSE, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
		goto exit;
	}

	of = (UINT)( flags & LO_ACCMODE );
	if ( of == LO_ACCMODE ) of = O_RDONLY;		/* 3: as Linux's own use of it, no transfer */
	if ( flags & LO_CREAT )		of |= O_CREAT;
	if ( flags & LO_EXCL )		of |= O_EXCL;
	if ( flags & LO_TRUNC )		of |= O_TRUNC;
	if ( flags & LO_APPEND )	of |= O_APPEND;
	if ( flags & LO_NONBLOCK )	of |= FS_O_NONBLOCK;
	if ( flags & LO_NOCTTY )	of |= FS_O_NOCTTY;
	if ( flags & knl_lx_o_directory ) of |= O_DIRECTORY;
	/*
	 * A link as the last name: ELOOP, but O_PATH opens what it names (no
	 * descriptor of a link itself). O_PATH|O_NOFOLLOW|O_DIRECTORY of a
	 * link is ENOTDIR, as on Linux, where the descriptor would be of the
	 * link and the link is not a directory: a program that walks a tree
	 * so finds a link put in its way.
	 */
	if ( ( flags & knl_lx_o_nofollow ) != 0
	  && ( ( flags & LO_PATH ) == 0 || ( flags & knl_lx_o_directory ) != 0 ) ) {
		of |= FS_O_NOFOLLOW;
	}
	h = ( ( flags & LO_CREAT ) != 0 )
	    ? knl_fs_open_mode_as(path, of, (UINT)( mode & ~(UD)lp->umask & 07777 ), lp->fspid)
	    : knl_fs_open_as(path, of, lp->fspid);
	if ( h < 0 ) {
		r = knl_lx_errno(h);
		if ( r == -LX_ELOOP && ( flags & LO_PATH ) != 0 ) r = -LX_ENOTDIR;
		goto exit;
	}
	lk(lp);
	r = fd_put(lp, 0, h, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
	ulk(lp);
	if ( r < 0 ) {
		(void)knl_fs_close_as(h, 0);	/* never a descriptor of the process's: its locks stay */
	}

    exit:
	Kfree(path);
	return r;
}

EXPORT BINT lx_open( UD upath, UD flags, UD mode, UD a3, UD a4, UD a5 )
{
	return lx_openat((UD)(BINT)AT_FDCWD, upath, flags, mode, 0, 0);
}

/* creat (x86-64 alone has it): open with O_CREAT, O_WRONLY (1) and O_TRUNC */
EXPORT BINT lx_creat( UD upath, UD mode, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_openat((UD)(BINT)AT_FDCWD, upath, 0x1 | LO_CREAT | LO_TRUNC, mode, 0, 0);
}

EXPORT BINT lx_close( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	void	*pend;
	struct lxobj *o;
	INT	h;
	UB	kind;
	UD	fid;
	ER	er = EX_OK;

	if ( lp == NULL || fd >= LX_FD_MAX ) return -LX_EBADF;
	lk(lp);
	if ( lp->fd[fd].kind == LXF_NONE ) {
		ulk(lp);
		return -LX_EBADF;
	}
	fid = knl_lx_ep_fid(lp, (INT)fd, &kind);	/* for the epolls' waits, once it is closed */
	o = ( lp->fd[fd].kind == LXF_OBJ ) ? lp->fd[fd].obj : NULL;
	h = ( lp->fd[fd].kind == LXF_FS ) ? lp->fd[fd].h : -1;
	pend = lp->fd[fd].pend;
	lp->fd[fd].kind = LXF_NONE;
	lp->fd[fd].pend = NULL;
	lp->fd[fd].obj = NULL;
	ulk(lp);
	if ( pend != NULL ) Kfree(pend);
	if ( o != NULL ) knl_lx_obj_drop(o);
	if ( h >= 0 ) {
		/*
		 * Linux: the number is free even when the close says no. The last
		 * close of a document of objfs says why its text was not put back
		 * (EINVAL, EBUSY).
		 */
		er = hclose(lp, h);
	}
	lk(lp);
	knl_lx_ep_closed(lp, kind, fid);
	ulk(lp);
	return ( er < EX_OK ) ? knl_lx_errno(er) : 0;
}

EXPORT BINT lx_close_range( UD first, UD last, UD flags, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	UD	i;

	if ( lp == NULL ) return -LX_EBADF;
	if ( first > last ) return -LX_EINVAL;
	if ( last >= LX_FD_MAX ) last = LX_FD_MAX - 1;
	for ( i = first; i <= last && i < LX_FD_MAX; i++ ) {
		if ( ( flags & 4 ) != 0 ) {		/* CLOSE_RANGE_CLOEXEC */
			lk(lp);
			if ( lp->fd[i].kind != LXF_NONE ) lp->fd[i].cloexec = 1;
			ulk(lp);
		} else {
			(void)lx_close(i, 0, 0, 0, 0, 0);
		}
	}
	return 0;
}

/* dup, dup2, dup3 and F_DUPFD: a second descriptor of the same open file */
LOCAL BINT dup_to( UD fd, INT to, BOOL exact, BOOL cloexec )
{
	LXPRC	*lp = knl_lx_me();
	struct lxobj *o, *oldo = NULL;
	INT	h, nh = -1, old = -1, k, i;
	UW	gen;
	BINT	r;
	UB	okind = LXF_NONE;
	UD	ofid = 0;

	if ( lp == NULL || fd >= LX_FD_MAX ) return -LX_EBADF;
	if ( to < 0 || to >= LX_FD_MAX ) return exact ? -LX_EBADF : -LX_EINVAL;
	k = knl_lx_fd_what(lp, (INT)fd, &h, &o, &gen);	/* an object comes held */
	if ( k == LXF_NONE ) return -LX_EBADF;
	if ( k == LXF_FS ) {
		nh = knl_fs_dup_as(h, lp->fspid);
		if ( nh < 0 ) return knl_lx_errno(nh);
	}
	lk(lp);
	if ( exact ) {
		i = to;
		if ( lp->fd[i].kind != LXF_NONE ) ofid = knl_lx_ep_fid(lp, i, &okind);
		if ( lp->fd[i].kind == LXF_FS ) old = lp->fd[i].h;
		if ( lp->fd[i].kind == LXF_OBJ ) oldo = lp->fd[i].obj;
		if ( lp->fd[i].pend != NULL ) {
			Kfree(lp->fd[i].pend);
			lp->fd[i].pend = NULL;
		}
	} else {
		for ( i = to; i < LX_FD_MAX && lp->fd[i].kind != LXF_NONE; i++ ) ;
	}
	if ( i < LX_FD_MAX ) {
		lp->fd[i].kind = (UB)k;
		lp->fd[i].h = nh;
		lp->fd[i].obj = o;
		lp->fd[i].gen = 0;
		lp->fd[i].cloexec = cloexec ? 1 : 0;
		r = i;
	} else {
		r = -LX_EMFILE;
	}
	ulk(lp);
	if ( old >= 0 ) (void)hclose(lp, old);
	if ( oldo != NULL ) knl_lx_obj_drop(oldo);
	if ( okind != LXF_NONE ) {
		lk(lp);
		knl_lx_ep_closed(lp, okind, ofid);	/* the descriptor it replaced */
		ulk(lp);
	}
	if ( r < 0 ) {
		if ( nh >= 0 ) (void)knl_fs_close_as(nh, 0);
		if ( o != NULL ) knl_lx_obj_drop(o);
	}
	return r;
}

EXPORT BINT lx_dup( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return dup_to(fd, 0, FALSE, FALSE);
}

EXPORT BINT lx_dup3( UD fd, UD to, UD flags, UD a3, UD a4, UD a5 )
{
	if ( fd == to ) return -LX_EINVAL;
	if ( ( flags & ~(UD)LO_CLOEXEC ) != 0 ) return -LX_EINVAL;
	return dup_to(fd, (INT)to, TRUE, (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
}

EXPORT BINT lx_dup2( UD fd, UD to, UD a2, UD a3, UD a4, UD a5 )
{
	if ( fd == to ) {
		INT	h;
		struct lxobj *o;
		UW	gen;
		INT	k = knl_lx_fd_what(knl_lx_me(), ( fd < LX_FD_MAX ) ? (INT)fd : -1, &h, &o, &gen);

		if ( o != NULL ) knl_lx_obj_drop(o);
		return ( k == LXF_NONE ) ? -LX_EBADF : (BINT)to;
	}
	return dup_to(fd, (INT)to, TRUE, FALSE);
}

/*
 * The record locks of fcntl (design 5.10.5): struct flock, the same on
 * arm64 and x86-64 -- l_type and l_whence (shorts), l_start and l_len
 * (64 bits), l_pid -- turned into the file layer's (fs_lock). F_GETLK
 * answers the lock in the way, with its process (-1 for an open
 * file's), or F_UNLCK; F_SETLK EAGAIN when another holds the range;
 * F_SETLKW waits, EINTR on a signal (made again under SA_RESTART) and
 * EDEADLK when its holder waits for one of the caller's. The F_OFD_
 * ones are the open file's own and ask l_pid 0.
 */
#define LF_RDLCK	0
#define LF_WRLCK	1
#define LF_UNLCK	2
#define LFLOCK_SIZE	32

LOCAL BINT rec_lock( LXPRC *lp, INT h, INT cmd, UD arg )
{
	UB	b[LFLOCK_SIZE];
	H	type, whence;
	D	start, len, base = 0;
	W	pid;
	T_FSLOCK lk;
	T_FSTAT	st;
	BOOL	ofd = ( cmd == F_OFD_GETLK || cmd == F_OFD_SETLK || cmd == F_OFD_SETLKW );
	INT	c;
	ER	er;

	if ( !knl_lx_cpin(b, arg, sizeof(b)) ) return -LX_EFAULT;
	knl_memcpy(&type, b, 2);
	knl_memcpy(&whence, b + 2, 2);
	knl_memcpy(&start, b + 8, 8);
	knl_memcpy(&len, b + 16, 8);
	knl_memcpy(&pid, b + 24, 4);
	if ( ofd && pid != 0 ) return -LX_EINVAL;
	switch ( type ) {
	  case LF_RDLCK:	lk.type = FS_LK_RDLCK; break;
	  case LF_WRLCK:	lk.type = FS_LK_WRLCK; break;
	  case LF_UNLCK:	lk.type = FS_LK_UNLCK; break;
	  default:		return -LX_EINVAL;
	}
	if ( whence == SEEK_CUR_ ) {
		base = fs_lseek(h, 0, SEEK_CUR_);
		if ( base < 0 ) base = 0;		/* a pipe: no offset, counted from its start */
	} else if ( whence == SEEK_END_ ) {
		er = fs_fstat(h, &st);
		if ( er < EX_OK ) return knl_lx_errno(er);
		base = (D)st.size;
	} else if ( whence != SEEK_SET_ ) {
		return -LX_EINVAL;
	}
	if ( start > 0 && base > 0x7FFFFFFFFFFFFFFFLL - start ) return -LX_EOVERFLOW;
	lk.start = base + start;
	lk.len = len;
	lk.pid = 0;
	c = ( cmd == F_GETLK || cmd == F_OFD_GETLK ) ? FS_LK_GET
	  : ( cmd == F_SETLK || cmd == F_OFD_SETLK ) ? FS_LK_SET : FS_LK_WAIT;
	if ( ofd ) c |= FS_LK_OFD;
	er = knl_fs_lock_as(h, c, &lk, lk_owner(lp));
	if ( er < EX_OK ) return knl_lx_errno(er);
	if ( ( c & 0x0F ) != FS_LK_GET ) return 0;

	type = ( lk.type == FS_LK_RDLCK ) ? LF_RDLCK : ( lk.type == FS_LK_WRLCK ) ? LF_WRLCK : LF_UNLCK;
	knl_memcpy(b, &type, 2);
	if ( lk.type != FS_LK_UNLCK ) {
		whence = SEEK_SET_;
		pid = (W)lk.pid;
		knl_memcpy(b + 2, &whence, 2);
		knl_memcpy(b + 8, &lk.start, 8);
		knl_memcpy(b + 16, &lk.len, 8);
		knl_memcpy(b + 24, &pid, 4);
	}
	return knl_lx_cpout(arg, b, sizeof(b)) ? 0 : -LX_EFAULT;
}

EXPORT BINT lx_fcntl( UD fd, UD cmd, UD arg, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	struct lxobj *o;
	INT	h, fl, k;
	UW	gen;
	BINT	r;

	k = knl_lx_fd_what(lp, ( fd < LX_FD_MAX ) ? (INT)fd : -1, &h, &o, &gen);
	if ( k == LXF_NONE ) return -LX_EBADF;
	if ( o != NULL ) {
		/* an object of this layer: read and write, O_NONBLOCK its own */
		r = -LX_EINVAL;
		if ( cmd == F_GETFL ) {
			r = LO_ACCMODE_RDWR | ( knl_lx_obj_nonblock(o, -1) ? LO_NONBLOCK : 0 );
		} else if ( cmd == F_SETFL ) {
			(void)knl_lx_obj_nonblock(o, ( arg & LO_NONBLOCK ) ? 1 : 0);
			r = 0;
		} else if ( cmd == F_GETLK || cmd == F_SETLK || cmd == F_SETLKW
			 || cmd == F_OFD_GETLK || cmd == F_OFD_SETLK || cmd == F_OFD_SETLKW ) {
			r = -LX_EBADF;
		}
		knl_lx_obj_drop(o);
		if ( cmd != F_DUPFD && cmd != F_DUPFD_CLOEXEC && cmd != F_GETFD && cmd != F_SETFD ) {
			return r;
		}
	}
	switch ( cmd ) {
	  case F_DUPFD:
		return dup_to(fd, (INT)arg, FALSE, FALSE);
	  case F_DUPFD_CLOEXEC:
		return dup_to(fd, (INT)arg, FALSE, TRUE);
	  case F_GETFD:
		lk(lp);
		r = lp->fd[fd].cloexec ? FD_CLOEXEC : 0;
		ulk(lp);
		return r;
	  case F_SETFD:
		lk(lp);
		lp->fd[fd].cloexec = ( arg & FD_CLOEXEC ) ? 1 : 0;
		ulk(lp);
		return 0;
	  case F_GETFL:
		fl = fs_fcntl(h, FS_F_GETFL, 0);
		if ( fl < 0 ) return knl_lx_errno(fl);
		r = fl & O_ACCMODE;
		if ( fl & O_APPEND ) r |= LO_APPEND;
		if ( fl & FS_O_NONBLOCK ) r |= LO_NONBLOCK;
		return r;
	  case F_SETFL:
		fl = 0;
		if ( arg & LO_APPEND ) fl |= O_APPEND;
		if ( arg & LO_NONBLOCK ) fl |= FS_O_NONBLOCK;
		return knl_lx_errno(fs_fcntl(h, FS_F_SETFL, fl));
	  case F_GETLK:
	  case F_SETLK:
	  case F_SETLKW:
	  case F_OFD_GETLK:
	  case F_OFD_SETLK:
	  case F_OFD_SETLKW:
		return rec_lock(lp, h, (INT)cmd, arg);
	  default:
		return -LX_EINVAL;
	}
}

/*
 * flock: the open file's lock of the whole file (design 5.10.5), apart
 * from the record locks. LOCK_NB answers EWOULDBLOCK (EAGAIN) instead of
 * waiting; a wait a signal breaks is EINTR, made again under SA_RESTART.
 * An object of this layer (a socket, an eventfd) has no file others
 * open by a name: its lock is had at once.
 */
#define LOCK_SH		1
#define LOCK_EX		2
#define LOCK_NB		4
#define LOCK_UN		8

EXPORT BINT lx_flock( UD fd, UD op, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	struct lxobj *o;
	T_FSLOCK lk;
	INT	h, k, cmd;
	UW	gen;
	ER	er;

	k = knl_lx_fd_what(lp, ( fd < LX_FD_MAX ) ? (INT)fd : -1, &h, &o, &gen);
	if ( k == LXF_NONE ) return -LX_EBADF;
	if ( o != NULL ) knl_lx_obj_drop(o);
	switch ( op & ~(UD)LOCK_NB ) {
	  case LOCK_SH:	lk.type = FS_LK_RDLCK; break;
	  case LOCK_EX:	lk.type = FS_LK_WRLCK; break;
	  case LOCK_UN:	lk.type = FS_LK_UNLCK; break;
	  default:	return -LX_EINVAL;
	}
	if ( k == LXF_OBJ ) return 0;
	lk.start = 0;
	lk.len = 0;
	lk.pid = 0;
	cmd = FS_LK_FLOCK | ( ( ( op & LOCK_NB ) != 0 || lk.type == FS_LK_UNLCK ) ? FS_LK_SET : FS_LK_WAIT );
	er = knl_fs_lock_as(h, cmd, &lk, lk_owner(lp));
	return ( er < EX_OK ) ? knl_lx_errno(er) : 0;
}

/*
 * memfd_create: a file made in shm (/dev/shm) and unlinked at once, so
 * that it is reached only by the descriptor and goes at its last close,
 * as a file a Linux program makes and unlinks does (design 5.10.17). Its
 * pages mapped with MAP_SHARED are a segment as any file's (lx_shm.c).
 * tmp takes it on a volume made before there was shm. The name is not
 * the file's: Linux shows it only in /proc. Seals are taken and not
 * kept; MFD_HUGETLB is EINVAL, as on a Linux without huge pages.
 */
#define MFD_CLOEXEC		0x0001
#define MFD_ALLOW_SEALING	0x0002
#define MFD_HUGETLB		0x0004
#define MFD_NOEXEC_SEAL		0x0008
#define MFD_EXEC		0x0010

LOCAL volatile UW memfd_seq = 0;

EXPORT BINT lx_memfd_create( UD uname, UD flags, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	name[250], path[64];
	CONST char *dir;
	INT	h = EX_EXIST, tries, d;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	if ( ( flags & ~(UD)( MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL | MFD_EXEC ) ) != 0 ) {
		return -LX_EINVAL;
	}
	r = knl_lx_cstr(name, uname, (INT)sizeof(name));
	if ( r < 0 ) return ( r == -LX_ENAMETOOLONG ) ? -LX_EINVAL : r;
	for ( d = 0; d < 2; d++ ) {
		dir = ( d == 0 ) ? "/dev/shm" : "/tmp";
		for ( tries = 0; tries < 16; tries++ ) {
			tm_sprintf((UB *)path, (CONST UB *)"%s/.memfd.%d.%u", dir, (INT)lp->pid,
				   (UINT)__atomic_add_fetch(&memfd_seq, 1, __ATOMIC_RELAXED));
			h = knl_fs_open_mode_as(path, O_RDWR | O_CREAT | O_EXCL, 0600, lp->fspid);
			if ( h != EX_EXIST ) break;
		}
		if ( h != EX_NOENT ) break;
	}
	if ( h < 0 ) return knl_lx_errno(h);
	(void)fs_unlink(path);
	lk(lp);
	r = fd_put(lp, 0, h, (BOOL)( ( flags & MFD_CLOEXEC ) != 0 ));
	ulk(lp);
	if ( r < 0 ) {
		(void)knl_fs_close_as(h, 0);
	}
	return r;
}

/* A pipe of the file layer: its read end and its write end as two descriptors */
EXPORT BINT lx_pipe2( UD ufds, UD flags, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	INT	h[2], v[2];
	BOOL	cloexec = (BOOL)( ( flags & LO_CLOEXEC ) != 0 );
	ER	er;

	if ( lp == NULL ) return -LX_EBADF;
	if ( ( flags & ~(UD)( LO_CLOEXEC | LO_NONBLOCK ) ) != 0 ) return -LX_EINVAL;
	if ( !knl_lx_uok(ufds, sizeof(v), TRUE) ) return -LX_EFAULT;
	er = knl_fs_pipe_as(h, lp->fspid);
	if ( er < E_OK ) return knl_lx_errno(er);
	if ( ( flags & LO_NONBLOCK ) != 0 ) {
		(void)fs_fcntl(h[0], FS_F_SETFL, FS_O_NONBLOCK);
		(void)fs_fcntl(h[1], FS_F_SETFL, FS_O_NONBLOCK);
	}
	lk(lp);
	v[0] = fd_put(lp, 0, h[0], cloexec);
	v[1] = ( v[0] >= 0 ) ? fd_put(lp, 0, h[1], cloexec) : -LX_EMFILE;
	if ( v[1] < 0 && v[0] >= 0 ) {
		lp->fd[v[0]].kind = LXF_NONE;
	}
	ulk(lp);
	if ( v[1] < 0 ) {
		(void)fs_close(h[0]);
		(void)fs_close(h[1]);
		return -LX_EMFILE;
	}
	if ( !knl_lx_cpout(ufds, v, sizeof(v)) ) {
		(void)lx_close((UD)v[0], 0, 0, 0, 0, 0);
		(void)lx_close((UD)v[1], 0, 0, 0, 0, 0);
		return -LX_EFAULT;
	}
	return 0;
}

EXPORT BINT lx_pipe( UD ufds, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_pipe2(ufds, 0, 0, 0, 0, 0);
}

/* ---------------------------------------------------------------- devices */

#define TCGETS		0x5401
#define TCSETS		0x5402
#define TCSETSW		0x5403
#define TCSETSF		0x5404
#define TCSBRK		0x5409
#define TCFLSH		0x540B
#define TIOCSCTTY	0x540E
#define TIOCGPGRP	0x540F
#define TIOCSPGRP	0x5410
#define TIOCGWINSZ	0x5413
#define TIOCSWINSZ	0x5414
#define FIONREAD	0x541B
#define FIONBIO		0x5421
#define TIOCNOTTY	0x5422
#define TIOCGSID	0x5429
#define TIOCGPTN	0x80045430
#define TIOCSPTLCK	0x40045431
#define FIONCLEX	0x5450
#define FIOCLEX		0x5451
#define BLKGETSIZE	0x1260		/* unsigned long: the 512 byte sectors */
#define BLKFLSBUF	0x1261
#define BLKSSZGET	0x1268		/* int: the bytes of a sector */
#define BLKPBSZGET	0x127B		/* unsigned int: the same, as the medium writes them */
#define BLKGETSIZE64	0x80081272	/* u64: the bytes */
#define FICLONE		0x40049409	/* _IOW(0x94, 9, int) */
#define FICLONERANGE	0x4020940d	/* _IOW(0x94, 13, struct file_clone_range) */

/*
 * FICLONE and FICLONERANGE: a copy that shares the blocks of the source
 * (reflink). No volume of the file layer shares blocks between files,
 * so they fail as Linux's do on a file system without it (ext4): EBADF
 * for a source that is not open, EISDIR for a directory, EINVAL for
 * what is not a regular file, and EOPNOTSUPP for two regular files.
 * Programs then copy the bytes (copy_file_range, read and write):
 * coreutils' cp, and Bun's copyFile, which Claude Code's install uses.
 */
LOCAL BINT clone_fail( INT hout, UD cmd, UD arg )
{
	T_FSXSTAT x;
	LXPRC	*lp = knl_lx_me();
	D	src = (D)arg;
	INT	hin, i;
	ER	er;

	if ( cmd == FICLONERANGE && !knl_lx_cpin(&src, arg, sizeof(src)) ) return -LX_EFAULT;
	hin = ( src < 0 ) ? -LX_EBADF : fs_of(lp, (UD)src);
	if ( hin < 0 ) return -LX_EBADF;
	for ( i = 0; i < 2; i++ ) {
		er = fs_fxstat(( i == 0 ) ? hin : hout, &x);
		if ( er < EX_OK ) return knl_lx_errno(er);
		if ( ( x.st.mode & FS_IFMT ) == FS_IFDIR ) return -LX_EISDIR;
		if ( ( x.st.mode & FS_IFMT ) != FS_IFREG ) return -LX_EINVAL;
	}
	return -LX_EOPNOTSUPP;
}

/*
 * Linux's struct termios of the ioctls (36 bytes on both machines: four
 * flag words, c_line, 19 c_cc) against the terminal's, whose flags and
 * indexes of c_cc are NetBSD's (include/ts/fs.h). Each pair below is a
 * bit of Linux's and the same bit of the terminal's; a bit Linux has and
 * the terminal does not is dropped, and one only the terminal has is
 * kept as it is when Linux's termios is set.
 */
#define LX_NCCS		19
#define LX_TERMIOS_SZ	36

typedef struct { UINT lx, ts; } BITPAIR;

LOCAL CONST BITPAIR iflag_map[] = {
	{ 0x1, 0x1 }, { 0x2, 0x2 }, { 0x4, 0x4 }, { 0x8, 0x8 }, { 0x10, 0x10 },		/* IGNBRK .. INPCK */
	{ 0x20, 0x20 }, { 0x40, 0x40 }, { 0x80, 0x80 }, { 0x100, 0x100 },		/* ISTRIP .. ICRNL */
	{ 0x400, 0x200 }, { 0x800, 0x800 }, { 0x1000, 0x400 }, { 0x2000, 0x2000 },	/* IXON IXANY IXOFF IMAXBEL */
	{ 0, 0 }
};
LOCAL CONST BITPAIR oflag_map[] = {
	{ 0x1, 0x1 }, { 0x4, 0x2 }, { 0x8, 0x10 }, { 0x10, 0x20 }, { 0x20, 0x40 },	/* OPOST ONLCR OCRNL ONOCR ONLRET */
	{ 0x1800, 0x4 },								/* TAB3: OXTABS */
	{ 0, 0 }
};
LOCAL CONST BITPAIR cflag_map[] = {
	{ 0x10, 0x100 }, { 0x20, 0x200 }, { 0x40, 0x400 }, { 0x80, 0x800 },		/* CSIZE CSTOPB CREAD */
	{ 0x100, 0x1000 }, { 0x200, 0x2000 }, { 0x400, 0x4000 }, { 0x800, 0x8000 },	/* PARENB PARODD HUPCL CLOCAL */
	{ 0, 0 }
};
LOCAL CONST BITPAIR lflag_map[] = {
	{ 0x1, 0x80 }, { 0x2, 0x100 }, { 0x8, 0x8 }, { 0x10, 0x2 }, { 0x20, 0x4 },	/* ISIG ICANON ECHO ECHOE ECHOK */
	{ 0x40, 0x10 }, { 0x80, 0x80000000 }, { 0x100, 0x400000 }, { 0x200, 0x40 },	/* ECHONL NOFLSH TOSTOP ECHOCTL */
	{ 0x400, 0x20 }, { 0x800, 0x1 }, { 0x1000, 0x800000 }, { 0x4000, 0x20000000 },	/* ECHOPRT ECHOKE FLUSHO PENDIN */
	{ 0x8000, 0x400 }, { 0x10000, 0x800 },						/* IEXTEN EXTPROC */
	{ 0, 0 }
};
#define LX_B38400	0xF		/* the speed Linux's c_cflag says: the terminal has none of its own */

/* Linux's index of c_cc against the terminal's, -1 for none (VSWTC) */
LOCAL CONST B cc_map[LX_NCCS] = {
	8, 9, 3, 5, 0, 17, 16, -1, 12, 13, 10, 1, 6, 15, 4, 14, 2, -1, -1
};

LOCAL UINT to_lx( UINT v, CONST BITPAIR *m )
{
	UINT	r = 0;

	for ( ; m->lx != 0; m++ ) {
		if ( ( v & m->ts ) == m->ts ) r |= m->lx;
	}
	return r;
}

LOCAL UINT to_ts( UINT old, UINT v, CONST BITPAIR *m )
{
	for ( ; m->lx != 0; m++ ) {
		old &= ~m->ts;
		if ( ( v & m->lx ) == m->lx ) old |= m->ts;
	}
	return old;
}

LOCAL BINT tc_get( INT h, UD arg )
{
	T_FSTERMIOS t;
	UB	b[LX_TERMIOS_SZ];
	UINT	w[4];
	INT	i;
	ER	er;

	er = fs_ioctl(h, FS_IOC_TCGETS, &t);
	if ( er < EX_OK ) return knl_lx_errno(er);
	knl_memset(b, 0, sizeof(b));
	w[0] = to_lx(t.c_iflag, iflag_map);
	w[1] = to_lx(t.c_oflag, oflag_map);
	w[2] = to_lx(t.c_cflag, cflag_map) | LX_B38400;
	w[3] = to_lx(t.c_lflag, lflag_map);
	knl_memcpy(b, w, sizeof(w));
	for ( i = 0; i < LX_NCCS; i++ ) {
		if ( cc_map[i] >= 0 ) b[17 + i] = t.c_cc[(INT)cc_map[i]];
	}
	return knl_lx_cpout(arg, b, sizeof(b)) ? 0 : -LX_EFAULT;
}

LOCAL BINT tc_set( INT h, UD arg, INT how )
{
	T_FSTERMIOS t;
	UB	b[LX_TERMIOS_SZ];
	UINT	w[4];
	INT	i;
	ER	er;

	if ( !knl_lx_cpin(b, arg, sizeof(b)) ) return -LX_EFAULT;
	er = fs_ioctl(h, FS_IOC_TCGETS, &t);
	if ( er < EX_OK ) return knl_lx_errno(er);
	knl_memcpy(w, b, sizeof(w));
	t.c_iflag = to_ts(t.c_iflag, w[0], iflag_map);
	t.c_oflag = to_ts(t.c_oflag, w[1], oflag_map);
	t.c_cflag = to_ts(t.c_cflag, w[2], cflag_map);
	t.c_lflag = to_ts(t.c_lflag, w[3], lflag_map);
	for ( i = 0; i < LX_NCCS; i++ ) {
		if ( cc_map[i] >= 0 ) t.c_cc[(INT)cc_map[i]] = b[17 + i];
	}
	return knl_lx_errno(fs_ioctl(h, how, &t));
}

EXPORT BINT lx_ioctl( UD fd, UD cmd, UD arg, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	INT	h = fs_of(lp, fd), v;
	T_FSWINSZ ws;
	ER	er;

	if ( h < 0 ) {
		struct lxobj *o;
		UW	gen;
		BINT	r;

		/* an object of this layer: FIOCLEX and FIONCLEX below, the rest its own */
		if ( knl_lx_fd_what(lp, ( fd < LX_FD_MAX ) ? (INT)fd : -1, &h, &o, &gen) != LXF_OBJ ) return h;
		if ( cmd == FIOCLEX || cmd == FIONCLEX ) {
			knl_lx_obj_drop(o);
			lk(lp);
			lp->fd[fd].cloexec = ( cmd == FIOCLEX ) ? 1 : 0;
			ulk(lp);
			return 0;
		}
		r = knl_lx_obj_ioctl(o, cmd, arg);
		knl_lx_obj_drop(o);
		return r;
	}
	switch ( (UINT)cmd ) {
	  case TCGETS:
		return tc_get(h, arg);
	  case TCSETS:
		return tc_set(h, arg, FS_IOC_TCSETS);
	  case TCSETSW:
		return tc_set(h, arg, FS_IOC_TCSETSW);
	  case TCSETSF:
		return tc_set(h, arg, FS_IOC_TCSETSF);
	  case TCSBRK:
		/* tcdrain is TCSBRK with 1; a break (0) is nothing on a pseudo terminal */
		return ( arg != 0 ) ? knl_lx_errno(fs_ioctl(h, FS_IOC_DRAIN, NULL)) : 0;
	  case TCFLSH:
		v = (INT)arg;		/* TCIFLUSH 0, TCOFLUSH 1, TCIOFLUSH 2: the terminal's own numbers */
		if ( v < 0 || v > 2 ) return -LX_EINVAL;
		return knl_lx_errno(fs_ioctl(h, FS_IOC_FLUSH, &v));
	  case TIOCNOTTY:
		return knl_lx_errno(fs_ioctl(h, FS_IOC_NOTTY, NULL));
	  case TIOCGSID:
		er = fs_ioctl(h, FS_IOC_GSID, &v);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  case TIOCGPTN:
		er = fs_ioctl(h, FS_IOC_GPTN, &v);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  case TIOCSPTLCK:
		if ( !knl_lx_cpin(&v, arg, sizeof(v)) ) return -LX_EFAULT;
		return knl_lx_errno(fs_ioctl(h, FS_IOC_SPTLCK, &v));
	  case TIOCGWINSZ:
		er = fs_ioctl(h, FS_IOC_GWINSZ, &ws);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &ws, sizeof(ws)) ? 0 : -LX_EFAULT;
	  case TIOCSWINSZ:
		if ( !knl_lx_cpin(&ws, arg, sizeof(ws)) ) return -LX_EFAULT;
		return knl_lx_errno(fs_ioctl(h, FS_IOC_SWINSZ, &ws));
	  case FIONREAD:
		er = fs_ioctl(h, FS_IOC_NREAD, &v);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  case TIOCGPGRP:
		er = fs_ioctl(h, FS_IOC_GPGRP, &v);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  case TIOCSPGRP:
		if ( !knl_lx_cpin(&v, arg, sizeof(v)) ) return -LX_EFAULT;
		return knl_lx_errno(fs_ioctl(h, FS_IOC_SPGRP, &v));
	  case TIOCSCTTY:
		return knl_lx_errno(fs_ioctl(h, FS_IOC_SCTTY, NULL));
	  case FIONBIO:
		if ( !knl_lx_cpin(&v, arg, sizeof(v)) ) return -LX_EFAULT;
		v = fs_fcntl(h, FS_F_GETFL, 0);
		if ( v < 0 ) return knl_lx_errno(v);
		{
			INT	on;

			(void)knl_lx_cpin(&on, arg, sizeof(on));
			v = on ? ( v | FS_O_NONBLOCK ) : ( v & ~FS_O_NONBLOCK );
		}
		return knl_lx_errno(fs_fcntl(h, FS_F_SETFL, v));
	  case FIOCLEX:
	  case FIONCLEX:
		lk(lp);
		lp->fd[fd].cloexec = ( cmd == FIOCLEX ) ? 1 : 0;
		ulk(lp);
		return 0;
	  case FICLONE:
	  case FICLONERANGE:
		return clone_fail(h, cmd, arg);
	  case BLKGETSIZE64:
	  case BLKGETSIZE:
		{
			UD	bytes = 0;

			er = fs_ioctl(h, FS_IOC_BLKSIZE, &bytes);
			if ( er < EX_OK ) return knl_lx_errno(er);
			if ( cmd == BLKGETSIZE ) bytes /= 512;
			return knl_lx_cpout(arg, &bytes, sizeof(bytes)) ? 0 : -LX_EFAULT;
		}
	  case BLKSSZGET:
	  case BLKPBSZGET:
		er = fs_ioctl(h, FS_IOC_BLKSSZ, &v);
		if ( er < EX_OK ) return knl_lx_errno(er);
		return knl_lx_cpout(arg, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  case BLKFLSBUF:
		return knl_lx_errno(fs_ioctl(h, FS_IOC_BLKFLUSH, NULL));
	  default:
		return -LX_ENOTTY;
	}
}

/* ---------------------------------------------------------------- waiting for descriptors */

#define LPOLLIN		0x0001
#define LPOLLPRI	0x0002
#define LPOLLOUT	0x0004
#define LPOLLERR	0x0008
#define LPOLLHUP	0x0010
#define LPOLLNVAL	0x0020
#define LPOLLRDNORM	0x0040
#define LPOLLWRNORM	0x0100

/* A timeout of the process's (a struct timespec, 0 for none: no end) in ms, rounded up */
LOCAL BINT tmo_of( UD uts, TMO *p_tmo )
{
	D	t[2];
	D	ms;

	if ( uts == 0 ) {
		*p_tmo = TMO_FEVR;
		return 0;
	}
	if ( !knl_lx_cpin(t, uts, sizeof(t)) ) return -LX_EFAULT;
	if ( t[0] < 0 || t[1] < 0 || t[1] >= 1000000000 ) return -LX_EINVAL;
	ms = t[0] * 1000 + ( t[1] + 999999 ) / 1000000;
	*p_tmo = ( ms > 0x7FFFFFFF ) ? TMO_FEVR : (TMO)ms;
	return 0;
}

/*
 * The descriptors of Linux's struct pollfd (8 bytes each) waited for as
 * the file layer's: one not open is POLLNVAL, a negative one is passed
 * over. Answers how many have something to say, 0 when the time ran out.
 */
/* A wait on no descriptor: up to tmo, cut short with EINTR by a signal to be handed over */
LOCAL BINT sig_dly( TMO tmo )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	end = 0, now = 0;

	if ( tmo == 0 ) return 0;
	(void)ts_get_mono(&end);
	end += (UD)tmo * 1000000ULL;
	for ( ;; ) {
		if ( knl_psx_intr() ) return -LX_EINTR;
		(void)ts_get_mono(&now);
		if ( tmo != TMO_FEVR && now >= end ) return 0;
		if ( t != NULL ) {
			(void)knl_lx_nap(t, ( tmo == TMO_FEVR ) ? 100000 : (TMO_U)( ( end - now ) / 1000ULL + 1 ));
		} else {
			(void)knl_psx_sig_wait(100);
		}
	}
}

LOCAL BINT do_poll_k( UB *raw, INT n, TMO tmo )
{
	LXPRC	*lp = knl_lx_me();
	T_FSPOLL *pf;
	struct lxobj **ob;
	INT	i, nready, nwait = 0, nbad = 0, *at;
	UD	end = 0, wake, now = 0;
	BINT	r = 0;
	T_FSWAITER w;
	BOOL	waiting = FALSE, on = FALSE;

	if ( n == 0 ) {
		return sig_dly(tmo);
	}
	pf = (T_FSPOLL *)Kmalloc((SZ)n * ( sizeof(T_FSPOLL) + sizeof(struct lxobj *) + sizeof(INT) ));
	if ( pf == NULL ) return -LX_ENOMEM;
	ob = (struct lxobj **)( pf + n );
	at = (INT *)( ob + n );
	for ( i = 0; i < n; i++ ) {
		INT	fd = *(INT *)( raw + i * 8 );
		UH	ev = *(UH *)( raw + i * 8 + 4 );
		UINT	e = 0;
		INT	h, k;
		UW	gen;

		*(UH *)( raw + i * 8 + 6 ) = 0;
		at[i] = -1;
		ob[i] = NULL;
		if ( fd < 0 ) continue;
		k = knl_lx_fd_what(lp, fd, &h, &ob[i], &gen);
		if ( k == LXF_NONE ) {
			*(UH *)( raw + i * 8 + 6 ) = LPOLLNVAL;
			nbad++;
			continue;
		}
		if ( k == LXF_OBJ ) continue;
		if ( ev & ( LPOLLIN | LPOLLRDNORM ) )	e |= FS_POLL_IN;
		if ( ev & LPOLLPRI )			e |= FS_POLL_PRI;
		if ( ev & ( LPOLLOUT | LPOLLWRNORM ) )	e |= FS_POLL_OUT;
		pf[nwait].fd = h;
		pf[nwait].events = e;
		pf[nwait].revents = 0;
		at[i] = nwait++;
	}
	if ( tmo != TMO_FEVR && tmo > 0 ) {
		(void)ts_get_mono(&now);
		end = now + (UD)tmo * 1000000ULL;
	}

	/*
	 * every one looked at, until one is ready, the time is up or a signal
	 * comes; once it is to wait, put on the queue of each before the look
	 */
	for ( ;; ) {
		if ( waiting ) {
			knl_fs_wait_arm(&w);
			if ( !on ) {
				for ( i = 0; i < n; i++ ) {
					if ( ob[i] != NULL ) {
						knl_lx_obj_wait(ob[i], &w);
					} else if ( at[i] >= 0 ) {
						(void)knl_fs_wait_fd(&w, pf[at[i]].fd,
								     pf[at[i]].events | FS_POLL_ERR | FS_POLL_HUP);
					}
				}
				on = TRUE;
			}
		}
		nready = nbad;
		wake = 0;
		if ( nwait > 0 ) {
			r = fs_poll(pf, nwait, TMO_POL);
			if ( r < 0 ) {
				r = knl_lx_errno((INT)r);
				break;
			}
		}
		for ( i = 0; i < n; i++ ) {
			UH	ev = *(UH *)( raw + i * 8 + 4 ), rv = 0;
			UINT	e;

			if ( ob[i] != NULL ) {
				UD	w;
				UW	seq;

				rv = (UH)( knl_lx_obj_poll(ob[i], &w, &seq) & ( ev | LPOLLERR | LPOLLHUP ) );
				if ( w != 0 && ( wake == 0 || w < wake ) ) wake = w;
			} else if ( at[i] >= 0 ) {
				e = pf[at[i]].revents;
				if ( e & FS_POLL_IN )	rv |= ev & ( LPOLLIN | LPOLLRDNORM );
				if ( e & FS_POLL_PRI )	rv |= LPOLLPRI;
				if ( e & FS_POLL_OUT )	rv |= ev & ( LPOLLOUT | LPOLLWRNORM );
				if ( e & FS_POLL_ERR )	rv |= LPOLLERR;
				if ( e & FS_POLL_HUP )	rv |= LPOLLHUP;
				if ( e & FS_POLL_NVAL )	rv |= LPOLLNVAL;
			} else {
				continue;
			}
			*(UH *)( raw + i * 8 + 6 ) = rv;
			if ( rv != 0 ) nready++;
		}
		r = nready;
		if ( nready > 0 || tmo == 0 ) break;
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
	for ( i = 0; i < n; i++ ) {
		if ( ob[i] != NULL ) knl_lx_obj_drop(ob[i]);
	}
	Kfree(pf);
	return r;
}

LOCAL BINT do_poll( UD ufds, UD nfds, TMO tmo )
{
	UB	*raw;
	BINT	r;

	if ( nfds > LX_FD_MAX ) return -LX_EINVAL;
	raw = (UB *)Kmalloc((SZ)( nfds + 1 ) * 8);
	if ( raw == NULL ) return -LX_ENOMEM;
	if ( !knl_lx_cpin(raw, ufds, (SZ)nfds * 8) ) {
		Kfree(raw);
		return -LX_EFAULT;
	}
	r = do_poll_k(raw, (INT)nfds, tmo);
	if ( r >= 0 && !knl_lx_cpout(ufds, raw, (SZ)nfds * 8) ) r = -LX_EFAULT;
	Kfree(raw);
	return r;
}

/* ppoll: the signal mask it is given waits with the signals (design 5.10.7), not yet */
/* ppoll and pselect6: the mask while it waits (design 5.10.7) */
LOCAL BINT mask_in( UD umask, UD size, BOOL *p_on, UD *p_mask )
{
	*p_on = FALSE;
	if ( umask == 0 ) return 0;
	if ( size != 8 ) return -LX_EINVAL;
	if ( !knl_lx_cpin(p_mask, umask, sizeof(UD)) ) return -LX_EFAULT;
	*p_on = TRUE;
	return 0;
}

EXPORT BINT lx_ppoll( UD ufds, UD nfds, UD uts, UD usigmask, UD sigsetsize, UD a5 )
{
	TMO	tmo;
	UD	m = 0;
	BOOL	on;
	BINT	r = tmo_of(uts, &tmo);

	if ( r == 0 ) r = mask_in(usigmask, sigsetsize, &on, &m);
	if ( r < 0 ) return r;
	if ( on ) knl_lx_sig_temp(m);
	r = do_poll(ufds, nfds, tmo);
	if ( on ) knl_lx_sig_untemp(r);
	return r;
}

EXPORT BINT lx_poll( UD ufds, UD nfds, UD timeout, UD a3, UD a4, UD a5 )
{
	INT	ms = (INT)timeout;

	return do_poll(ufds, nfds, ( ms < 0 ) ? TMO_FEVR : (TMO)ms);
}

/*
 * select and pselect6 by poll: the three sets of nfds bits (an unsigned
 * long's bits each, as Linux's fd_set), each set descriptor waited for
 * reading, writing or what is out of the ordinary, the sets given back
 * with only the ready ones.
 */
LOCAL BINT do_select( UD nfds, UD urd, UD uwr, UD uex, TMO tmo )
{
	UD	set[3][LX_FD_MAX / 64];
	UD	us[3];
	UB	*pfd;
	INT	i, k, n = 0, nb;
	BINT	r;

	if ( (BINT)nfds < 0 || nfds > LX_FD_MAX ) return -LX_EINVAL;
	nb = (INT)( ( nfds + 63 ) / 64 ) * 8;
	us[0] = urd; us[1] = uwr; us[2] = uex;
	knl_memset(set, 0, sizeof(set));
	for ( k = 0; k < 3; k++ ) {
		if ( us[k] != 0 && !knl_lx_cpin(set[k], us[k], nb) ) return -LX_EFAULT;
	}
	pfd = (UB *)Kmalloc((SZ)( nfds + 1 ) * 8);
	if ( pfd == NULL ) return -LX_ENOMEM;
	for ( i = 0; i < (INT)nfds; i++ ) {
		UH	ev = 0;

		if ( set[0][i / 64] & ( 1ULL << ( i % 64 ) ) ) ev |= LPOLLIN;
		if ( set[1][i / 64] & ( 1ULL << ( i % 64 ) ) ) ev |= LPOLLOUT;
		if ( set[2][i / 64] & ( 1ULL << ( i % 64 ) ) ) ev |= LPOLLPRI;
		if ( ev == 0 ) continue;
		*(INT *)( pfd + n * 8 ) = i;
		*(UH *)( pfd + n * 8 + 4 ) = ev;
		*(UH *)( pfd + n * 8 + 6 ) = 0;
		n++;
	}
	r = do_poll_k(pfd, n, tmo);
	if ( r >= 0 ) {
		knl_memset(set, 0, sizeof(set));
		r = 0;
		for ( k = 0; k < n; k++ ) {
			INT	fd = *(INT *)( pfd + k * 8 );
			UH	rv = *(UH *)( pfd + k * 8 + 6 ), ev = *(UH *)( pfd + k * 8 + 4 );

			if ( rv & LPOLLNVAL ) {
				r = -LX_EBADF;
				break;
			}
			if ( ( ev & LPOLLIN ) && ( rv & ( LPOLLIN | LPOLLHUP | LPOLLERR ) ) ) {
				set[0][fd / 64] |= 1ULL << ( fd % 64 );
				r++;
			}
			if ( ( ev & LPOLLOUT ) && ( rv & ( LPOLLOUT | LPOLLERR ) ) ) {
				set[1][fd / 64] |= 1ULL << ( fd % 64 );
				r++;
			}
			if ( ( ev & LPOLLPRI ) && ( rv & LPOLLPRI ) ) {
				set[2][fd / 64] |= 1ULL << ( fd % 64 );
				r++;
			}
		}
		for ( k = 0; r >= 0 && k < 3; k++ ) {
			if ( us[k] != 0 && !knl_lx_cpout(us[k], set[k], nb) ) r = -LX_EFAULT;
		}
	}
	Kfree(pfd);
	return r;
}

EXPORT BINT lx_pselect6( UD nfds, UD urd, UD uwr, UD uex, UD uts, UD usig )
{
	TMO	tmo;
	UD	sg[2] = { 0, 0 }, m = 0;
	BOOL	on = FALSE;
	BINT	r = tmo_of(uts, &tmo);

	/* the sixth: the address of { const sigset_t *, size_t } */
	if ( r == 0 && usig != 0 ) {
		r = knl_lx_cpin(sg, usig, sizeof(sg)) ? mask_in(sg[0], sg[1], &on, &m) : -LX_EFAULT;
	}
	if ( r < 0 ) return r;
	if ( on ) knl_lx_sig_temp(m);
	r = do_select(nfds, urd, uwr, uex, tmo);
	if ( on ) knl_lx_sig_untemp(r);
	return r;
}

EXPORT BINT lx_select( UD nfds, UD urd, UD uwr, UD uex, UD utv, UD a5 )
{
	D	tv[2];
	TMO	tmo = TMO_FEVR;

	if ( utv != 0 ) {
		if ( !knl_lx_cpin(tv, utv, sizeof(tv)) ) return -LX_EFAULT;
		if ( tv[0] < 0 || tv[1] < 0 ) return -LX_EINVAL;
		tmo = (TMO)( tv[0] * 1000 + ( tv[1] + 999 ) / 1000 );
	}
	return do_select(nfds, urd, uwr, uex, tmo);
}

/* ---------------------------------------------------------------- what files are */

/* A volume's device object as the 64 bit st_dev */
LOCAL UD dev_of( CONST TS_UUID *u )
{
	CONST UB *b = (CONST UB *)u;
	UD	d = 0;
	INT	i;

	for ( i = 0; i < (INT)sizeof(TS_UUID); i++ ) {
		d = ( d << 5 ) ^ ( d >> 59 ) ^ b[i];
	}
	return d;
}

/* A time of the file layer (from 1985) as Linux's, from 1970 */
LOCAL void lx_time_of( CONST T_FSTIME *t, D *p_sec, UD *p_ns )
{
	*p_sec = t->sec + (D)LX_TS_EPOCH;
	*p_ns = t->nsec;
}

LOCAL void stat_of( CONST T_FSSTATX *s, LXSTAT *st )
{
	CONST T_FSXSTAT	*x = &s->x;

	knl_memset(st, 0, sizeof(*st));
	st->dev = dev_of(&x->st.dev);
	st->ino = x->st.ino;
	st->nlink = ( x->nlink > 0 ) ? x->nlink : 1;
	st->mode = x->st.mode;
	st->uid = x->uid;
	st->gid = x->gid;
	st->rdev = x->rdev;
	st->size = (D)x->st.size;
	st->blksize = ( x->blksize > 0 ) ? (D)x->blksize : 4096;
	st->blocks = ( (D)x->st.size + 511 ) / 512;
	lx_time_of(&s->mtime, &st->mtime, &st->mtime_ns);
	lx_time_of(( s->mask & FS_STX_ATIME ) ? &s->atime : &s->mtime, &st->atime, &st->atime_ns);
	lx_time_of(( s->mask & FS_STX_CTIME ) ? &s->ctime : &s->mtime, &st->ctime, &st->ctime_ns);
	if ( ( s->mask & FS_STX_BTIME ) != 0 ) {
		lx_time_of(&s->btime, &st->btime, &st->btime_ns);
		st->has_btime = TRUE;
	}
}

#define AT_EACCESS		0x200
#define AT_SYMLINK_FOLLOW	0x400
#define AT_NO_AUTOMOUNT		0x800
#define AT_STATX_SYNC_TYPE	0x6000

/*
 * The path a call names by dirfd and upath, AT_EMPTY_PATH in flags
 * letting "" name dirfd itself: Kmalloc'd into *p_path. 0 or -errno.
 */
LOCAL BINT at_name( UD dirfd, UD upath, UD flags, char **p_path )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	BINT	r;

	*p_path = NULL;
	if ( lp == NULL ) return -LX_EBADF;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = lx_path(lp, (INT)dirfd, upath, path, (BOOL)( ( flags & AT_EMPTY_PATH ) != 0 ));
	if ( r < 0 ) {
		Kfree(path);
		return r;
	}
	*p_path = path;
	return 0;
}

/*
 * The path that names descriptor fd's file of the table lp now into out
 * of FS_PATH_MAX: 0, 1 for one that has no path (a pipe, a terminal, an
 * object of this layer), -ENOENT for one no path reaches any more, or
 * -EBADF
 */
LOCAL BINT fd_name_of( LXPRC *lp, UD fd, char *out )
{
	BINT	r;

	if ( lp == NULL || fd >= LX_FD_MAX ) return -LX_EBADF;
	lk(lp);
	if ( lp->fd[fd].kind == LXF_NONE ) {
		r = -LX_EBADF;
	} else if ( lp->fd[fd].kind != LXF_FS ) {
		r = 1;
	} else {
		r = start_path(lp->fd[fd].h, out);
		if ( r == -LX_ENOTDIR ) r = 1;
	}
	ulk(lp);
	return r;
}

/* The same of the caller's own table */
LOCAL BINT fd_name( UD fd, char *out )
{
	return fd_name_of(knl_lx_me(), fd, out);
}

/* What an open descriptor is, of either kind */
LOCAL BINT stat_fd( UD fd, LXSTAT *st )
{
	INT	h = fs_of(knl_lx_me(), fd);
	T_FSSTATX x;
	ER	er;

	if ( h < 0 ) {
		struct lxobj *o;
		UW	gen;

		if ( knl_lx_fd_what(knl_lx_me(), ( fd < LX_FD_MAX ) ? (INT)fd : -1, &h, &o, &gen) != LXF_OBJ ) {
			return h;
		}
		/* an eventfd, timerfd or epoll: as Linux's anonymous inode, no type, 0600; a socket S_IFSOCK */
		knl_memset(st, 0, sizeof(*st));
		st->ino = (UD)(UBINT)o & 0xFFFFFFFFULL;
		st->mode = knl_lx_obj_mode(o);
		st->nlink = 1;
		st->blksize = 4096;
		knl_lx_obj_drop(o);
		return 0;
	}
	er = fs_fstatx(h, &x, (SZ)sizeof(x));
	if ( er < EX_OK ) return knl_lx_errno(er);
	stat_of(&x, st);
	return 0;
}

/* What the file a call names by dirfd and upath is; AT_EMPTY_PATH with "" is dirfd itself */
LOCAL BINT stat_at( UD dirfd, UD upath, UD flags, LXSTAT *st )
{
	char	*path;
	T_FSSTATX x;
	BINT	r;
	ER	er;

	if ( ( flags & AT_EMPTY_PATH ) != 0 ) {
		char	c = 1;

		if ( knl_lx_cpin(&c, upath, 1) && c == '\0' ) {
			return stat_fd(dirfd, st);
		}
	}
	r = at_name(dirfd, upath, 0, &path);
	if ( r < 0 ) return r;
	if ( ( flags & AT_SYMLINK_NOFOLLOW ) == 0 && ( r = exe_follow(knl_lx_me(), path) ) < 0 ) {
		Kfree(path);
		return r;
	}
	er = fs_statx(FS_AT_TREE, path, ( ( flags & AT_SYMLINK_NOFOLLOW ) != 0 ) ? FS_AT_NOFOLLOW : 0,
		      &x, (SZ)sizeof(x));
	Kfree(path);
	if ( er < EX_OK ) return knl_lx_errno(er);
	stat_of(&x, st);
	return 0;
}

EXPORT BINT lx_fstat( UD fd, UD ustat, UD a2, UD a3, UD a4, UD a5 )
{
	LXSTAT	st;
	BINT	r = stat_fd(fd, &st);

	return ( r < 0 ) ? r : knl_lx_stat_out(ustat, &st);
}

EXPORT BINT lx_newfstatat( UD dirfd, UD upath, UD ustat, UD flags, UD a4, UD a5 )
{
	LXSTAT	st;
	BINT	r;

	if ( ( flags & ~(UD)( AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	r = stat_at(dirfd, upath, flags, &st);
	return ( r < 0 ) ? r : knl_lx_stat_out(ustat, &st);
}

EXPORT BINT lx_stat( UD upath, UD ustat, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_newfstatat((UD)(BINT)AT_FDCWD, upath, ustat, 0, 0, 0);
}

EXPORT BINT lx_lstat( UD upath, UD ustat, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_newfstatat((UD)(BINT)AT_FDCWD, upath, ustat, AT_SYMLINK_NOFOLLOW, 0, 0);
}

/*
 * statx: struct statx of 256 bytes from what stat tells, every field of
 * STATX_BASIC_STATS, and the birth time (STATX_BTIME) where the file
 * system keeps it. st_dev and st_rdev are
 * split into major and minor as glibc's and musl's makedev put them
 * together, so that statx and stat tell the same device.
 */
#define STATX_BASIC_STATS	0x7FF
#define STATX_BTIME		0x800
#define STATX__RESERVED		0x80000000U

LOCAL UW dev_major( UD d )	{ return (UW)( ( ( d >> 8 ) & 0xFFFULL ) | ( ( d >> 32 ) & ~0xFFFULL ) ); }
LOCAL UW dev_minor( UD d )	{ return (UW)( ( d & 0xFFULL ) | ( ( d >> 12 ) & ~0xFFULL ) ); }

EXPORT BINT lx_statx( UD dirfd, UD upath, UD flags, UD mask, UD ubuf, UD a5 )
{
	UB	b[256];
	LXSTAT	st;
	BINT	r;

	if ( ( flags & ~(UD)( AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT | AT_EMPTY_PATH | AT_STATX_SYNC_TYPE ) ) != 0
	  || ( flags & AT_STATX_SYNC_TYPE ) == AT_STATX_SYNC_TYPE || ( mask & STATX__RESERVED ) != 0 ) {
		return -LX_EINVAL;
	}
	r = stat_at(dirfd, upath, flags, &st);
	if ( r < 0 ) return r;
	knl_memset(b, 0, sizeof(b));
#define PUTX(off, v, n)	do { UD _v = (UD)(v); knl_memcpy(b + (off), &_v, (n)); } while ( 0 )
	PUTX(0, STATX_BASIC_STATS | ( st.has_btime ? STATX_BTIME : 0 ), 4);	/* stx_mask */
	PUTX(4, st.blksize, 4);
	PUTX(16, st.nlink, 4);
	PUTX(20, st.uid, 4);
	PUTX(24, st.gid, 4);
	PUTX(28, st.mode, 2);
	PUTX(32, st.ino, 8);
	PUTX(40, st.size, 8);
	PUTX(48, st.blocks, 8);
	PUTX(64, st.atime, 8);			/* stx_atime: tv_sec, tv_nsec */
	PUTX(72, st.atime_ns, 4);
	if ( st.has_btime ) {
		PUTX(80, st.btime, 8);		/* stx_btime */
		PUTX(88, st.btime_ns, 4);
	}
	PUTX(96, st.ctime, 8);			/* stx_ctime */
	PUTX(104, st.ctime_ns, 4);
	PUTX(112, st.mtime, 8);			/* stx_mtime */
	PUTX(120, st.mtime_ns, 4);
	PUTX(128, dev_major(st.rdev), 4);
	PUTX(132, dev_minor(st.rdev), 4);
	PUTX(136, dev_major(st.dev), 4);
	PUTX(140, dev_minor(st.dev), 4);
#undef PUTX
	return knl_lx_cpout(ubuf, b, sizeof(b)) ? 0 : -LX_EFAULT;
}

/*
 * The mount a path lies on, the one with the longest mount point that
 * begins it: TRUE with it in *out
 */
#define LX_MNT_MAX	64

LOCAL BOOL mount_of( CONST char *path, T_FSMNT *out )
{
	T_FSMNT	*m;
	INT	n, i, j, k, best = -1, blen = -1;

	m = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT) * LX_MNT_MAX);
	if ( m == NULL ) return FALSE;
	n = fs_mounts(m, LX_MNT_MAX);
	for ( i = 0; i < n && i < LX_MNT_MAX; i++ ) {
		k = (INT)knl_strlen((CONST char *)m[i].path);
		if ( k > 1 && m[i].path[k - 1] == '/' ) k--;
		for ( j = 0; j < k && path[j] == (char)m[i].path[j]; j++ ) ;
		if ( j < k ) continue;
		if ( !( k <= 1 || path[k] == '/' || path[k] == '\0' ) ) continue;
		if ( k > blen ) {
			blen = k;
			best = i;
		}
	}
	if ( best >= 0 ) *out = m[best];
	Kfree(m);
	return (BOOL)( best >= 0 );
}

/*
 * access, faccessat and faccessat2, for the user the process acts for:
 * the real and the effective one are the same (getuid). Writing is not
 * let on a read-only mount (EROFS) nor on a file whose bits let nobody
 * write (an object made read only: EACCES), whoever asks.
 *
 * The system (uid 0) is let read and write whatever the bits say, as
 * Linux's root. Another user is answered for a file of the objects by
 * the object layer (ob_acc_obj, the rights ob_opn_obj opens with), so
 * that access says what open will do: R_OK asks for reading the object,
 * W_OK for writing it, X_OK of a directory for reading it (walking a
 * box reads its links); W_OK of a document (its record 0 as text, which
 * objfs writes through a copy read at the open) for reading it as well,
 * as stat shows w only where r is. X_OK of a file is answered by the bits stat
 * shows, of the owner's, the group's or the others' class as the
 * process's numbers match: running is left to execve, which does not
 * ask for the right. A file outside the objects (a FAT volume, devfs)
 * keeps no owner of its own and is answered as for the system.
 */
#define LX_X_OK		1
#define LX_W_OK		2
#define LX_R_OK		4

LOCAL BOOL in_groups( UINT gid )
{
	CONST T_OBCRD	*c = knl_ob_crd_of(ts_get_pid());
	INT		i;

	for ( i = 0; i < c->ngrp && i < CNF_OB_MAX_GROUPS; i++ ) {
		if ( knl_fs_uid_of(&c->grp[i]) == gid ) return TRUE;
	}
	return FALSE;
}

LOCAL BINT acc_obj( CONST char *path, CONST T_FSXSTAT *x, UD mode )
{
	TS_UUID	u;
	BOOL	dir;
	INT	rec;
	UINT	ops = 0, bits;
	UINT	uid = knl_lx_uid(ts_get_pid());

	if ( uid == 0 || knl_objfs_uuid_of(path, &u, &dir, &rec) < EX_OK ) return 0;
	if ( ( mode & LX_R_OK ) != 0 ) ops |= OB_OP_READ;
	if ( ( mode & LX_W_OK ) != 0 ) ops |= OB_OP_WRITE;
	if ( ( mode & LX_X_OK ) != 0 && dir ) ops |= OB_OP_READ;
	if ( ( mode & LX_W_OK ) != 0 && !dir && rec < 0 && ( x->st.mode & FS_IFMT ) == FS_IFREG ) {
		ops |= OB_OP_READ;		/* a document is written through the copy of its text read at the open */
	}
	if ( ops != 0 && ob_acc_obj(&u, ops) < E_OK ) return -LX_EACCES;
	if ( ( mode & LX_X_OK ) != 0 && !dir ) {
		bits = ( x->uid == uid ) ? ( x->st.mode >> 6 ) : in_groups(x->gid) ? ( x->st.mode >> 3 )
		     : x->st.mode;
		if ( ( bits & 1 ) == 0 ) return -LX_EACCES;
	}
	return 0;
}

EXPORT BINT lx_faccessat2( UD dirfd, UD upath, UD mode, UD flags, UD a4, UD a5 )
{
	char	*path;
	T_FSXSTAT x;
	T_FSMNT	*m;
	BOOL	objs = FALSE;
	BINT	r;
	ER	er;

	if ( ( mode & ~(UD)7 ) != 0 ) return -LX_EINVAL;
	if ( ( flags & ~(UD)( AT_EACCESS | AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	r = at_name(dirfd, upath, flags, &path);
	if ( r < 0 ) return r;
	if ( ( flags & AT_SYMLINK_NOFOLLOW ) == 0 && ( r = exe_follow(knl_lx_me(), path) ) < 0 ) {
		Kfree(path);
		return r;
	}
	er = fs_xstat(path, &x);
	r = ( er < EX_OK ) ? knl_lx_errno(er) : 0;
	m = ( r == 0 ) ? (T_FSMNT *)Kmalloc(sizeof(T_FSMNT)) : NULL;
	if ( m != NULL && mount_of(path, m) ) {
		objs = (BOOL)( knl_strcmp((CONST char *)m->fimp, knl_fimp_obj.name) == 0 );
		if ( ( mode & LX_W_OK ) != 0 && ( m->flags & FS_MNT_RDONLY ) != 0 ) r = -LX_EROFS;
	}
	if ( m != NULL ) Kfree(m);
	if ( r == 0 && ( mode & LX_W_OK ) != 0 && ( x.st.mode & 0222 ) == 0
	  && ( x.st.mode & FS_IFMT ) != FS_IFCHR ) {
		r = -LX_EACCES;
	}	if ( r == 0 && objs ) r = acc_obj(path, &x, mode);
	Kfree(path);
	return r;
}

EXPORT BINT lx_faccessat( UD dirfd, UD upath, UD mode, UD a3, UD a4, UD a5 )
{
	return lx_faccessat2(dirfd, upath, mode, 0, 0, 0);
}

EXPORT BINT lx_access( UD upath, UD mode, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_faccessat2((UD)(BINT)AT_FDCWD, upath, mode, 0, 0, 0);
}

/* ---------------------------------------------------------------- names made, taken away, changed */

#define AT_REMOVEDIR		0x200
#define RENAME_NOREPLACE	0x1

/* A box made: its mode is the protection the layer gives (design 5.10.5) */
EXPORT BINT lx_mkdirat( UD dirfd, UD upath, UD mode, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = lx_path(lp, (INT)dirfd, upath, path, FALSE);
	if ( r >= 0 ) r = knl_lx_errno(fs_mkdir(path));
	Kfree(path);
	return r;
}

/*
 * mknodat and mknod (design 5.10.5): a FIFO (S_IFIFO), an object the
 * file layer opens as a pipe shared by its openers, or an empty regular
 * file (S_IFREG or 0); a device of either kind or a socket is EPERM, as
 * Linux answers a process without CAP_MKNOD. The mode less the umask.
 */
#define LS_IFMT		0170000
#define LS_IFIFO	0010000
#define LS_IFREG	0100000

EXPORT BINT lx_mknodat( UD dirfd, UD upath, UD mode, UD dev, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	UINT	perm;
	INT	h;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	if ( ( mode & LS_IFMT ) != 0 && ( mode & LS_IFMT ) != LS_IFIFO && ( mode & LS_IFMT ) != LS_IFREG ) {
		return -LX_EPERM;
	}
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	perm = (UINT)( mode & ~(UD)lp->umask & 07777 );
	r = lx_path(lp, (INT)dirfd, upath, path, FALSE);
	if ( r >= 0 && ( mode & LS_IFMT ) == LS_IFIFO ) {
		r = knl_lx_errno(fs_mkfifo(path, perm));
	} else if ( r >= 0 ) {
		h = knl_fs_open_mode_as(path, O_WRONLY | O_CREAT | O_EXCL | FS_O_NOFOLLOW, perm, lp->fspid);
		r = ( h < 0 ) ? knl_lx_errno(h) : 0;
		if ( h >= 0 ) (void)knl_fs_close_as(h, 0);
	}
	Kfree(path);
	return r;
}

EXPORT BINT lx_mknod( UD upath, UD mode, UD dev, UD a3, UD a4, UD a5 )
{
	return lx_mknodat((UD)(BINT)AT_FDCWD, upath, mode, dev, 0, 0);
}

/* A name taken away, of a box with AT_REMOVEDIR */
EXPORT BINT lx_unlinkat( UD dirfd, UD upath, UD flags, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	if ( ( flags & ~(UD)AT_REMOVEDIR ) != 0 ) return -LX_EINVAL;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = lx_path(lp, (INT)dirfd, upath, path, FALSE);
	if ( r >= 0 ) r = knl_lx_errno(( flags & AT_REMOVEDIR ) ? fs_rmdir(path) : fs_unlink(path));
	Kfree(path);
	return r;
}

/* A name changed, the one it takes replaced unless RENAME_NOREPLACE (RENAME_EXCHANGE and WHITEOUT: EINVAL) */
EXPORT BINT lx_renameat2( UD ofd, UD uold, UD nfd, UD unew, UD flags, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*from, *to;
	T_FSTAT	st;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	if ( ( flags & ~(UD)RENAME_NOREPLACE ) != 0 ) return -LX_EINVAL;
	from = (char *)Kmalloc(FS_PATH_MAX * 2);
	if ( from == NULL ) return -LX_ENOMEM;
	to = from + FS_PATH_MAX;
	r = lx_path(lp, (INT)ofd, uold, from, FALSE);
	if ( r >= 0 ) r = lx_path(lp, (INT)nfd, unew, to, FALSE);
	if ( r >= 0 && ( flags & RENAME_NOREPLACE ) != 0 && fs_stat(to, &st) >= EX_OK ) r = -LX_EEXIST;
	if ( r >= 0 ) r = knl_lx_errno(fs_rename(from, to));
	Kfree(from);
	return r;
}

EXPORT BINT lx_renameat( UD ofd, UD uold, UD nfd, UD unew, UD a4, UD a5 )
{
	return lx_renameat2(ofd, uold, nfd, unew, 0, 0);
}

EXPORT BINT lx_mkdir( UD upath, UD mode, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_mkdirat((UD)(BINT)AT_FDCWD, upath, mode, 0, 0, 0);
}

EXPORT BINT lx_rmdir( UD upath, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_unlinkat((UD)(BINT)AT_FDCWD, upath, AT_REMOVEDIR, 0, 0, 0);
}

EXPORT BINT lx_unlink( UD upath, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_unlinkat((UD)(BINT)AT_FDCWD, upath, 0, 0, 0, 0);
}

EXPORT BINT lx_rename( UD uold, UD unew, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_renameat2((UD)(BINT)AT_FDCWD, uold, (UD)(BINT)AT_FDCWD, unew, 0, 0);
}

/*
 * The descriptor of the calling process a path of /proc names as Linux's
 * link to its file: /proc/self/fd/N, /proc/thread-self/fd/N and
 * /proc/<its pid>/fd/N, or /dev/fd/N; -1 for any other path
 */
LOCAL INT proc_fd( LXPRC *lp, CONST char *path )
{
	CONST char *s;
	INT	n;

	s = fd_link(lp, path, &n);
	if ( s == NULL ) return own_fd(path);
	return ( *s == '\0' ) ? n : -1;
}

/* Whether path is the calling process's own /proc/self/exe, /proc/thread-self/exe or /proc/<its pid>/exe */
LOCAL BOOL proc_exe( LXPRC *lp, CONST char *path )
{
	CONST char *s = path, *t = "/proc/";
	UINT	pid = 0;

	for ( ; *t != 0; s++, t++ ) {
		if ( *s != *t ) return FALSE;
	}
	if ( s[0] == 's' && s[1] == 'e' && s[2] == 'l' && s[3] == 'f' && s[4] == '/' ) {
		s += 4;
	} else if ( s[0] == 't' && s[1] == 'h' && s[2] == 'r' && s[3] == 'e' && s[4] == 'a' && s[5] == 'd'
		 && s[6] == '-' && s[7] == 's' && s[8] == 'e' && s[9] == 'l' && s[10] == 'f' && s[11] == '/' ) {
		s += 11;
	} else {
		if ( *s < '0' || *s > '9' ) return FALSE;
		for ( ; *s >= '0' && *s <= '9'; s++ ) {
			pid = pid * 10 + (UINT)( *s - '0' );
			if ( pid >= CNF_PID_MAX ) return FALSE;
		}
		if ( pid != (UINT)lp->pid ) return FALSE;
	}
	return s[0] == '/' && s[1] == 'e' && s[2] == 'x' && s[3] == 'e' && s[4] == 0;
}

/*
 * "<head>[<num>]" into out of FS_PATH_MAX, as Linux names a descriptor
 * that has no path: pipe:[N], socket:[N], anon_inode:[...]
 */
LOCAL void anon_name( char *out, CONST char *head, UD num )
{
	char	d[24];
	INT	n = 0, k = 0;

	do { d[k++] = (char)( '0' + num % 10 ); num /= 10; } while ( num != 0 );
	while ( *head != 0 ) out[n++] = *head++;
	out[n++] = '[';
	while ( k > 0 ) out[n++] = d[--k];
	out[n++] = ']';
	out[n] = 0;
}

/*
 * A path of the file layer as a Linux program names it: the slave of a
 * pseudo terminal, /dev/ptsN in dev, is /dev/pts/N (lx_name.c maps it
 * the other way). path is of FS_PATH_MAX.
 */
LOCAL void lx_path_of( char *path )
{
	INT	n, k;

	if ( path[0] != '/' || path[1] != 'd' || path[2] != 'e' || path[3] != 'v' || path[4] != '/'
	     || path[5] != 'p' || path[6] != 't' || path[7] != 's' || path[8] < '0' || path[8] > '9' ) {
		return;
	}
	for ( k = 8; path[k] >= '0' && path[k] <= '9'; k++ ) ;
	if ( path[k] != 0 || k + 1 >= FS_PATH_MAX ) return;
	for ( n = k; n >= 8; n-- ) path[n + 1] = path[n];
	path[8] = '/';
}

/*
 * Symbolic links are link objects of the file layer (design 7.2):
 * readlink gives what one names (EINVAL for a name that is not a link,
 * ENOENT for one not there), symlink makes one. The links of /proc to a
 * process's own descriptors (/proc/self/fd/N) are answered with the path
 * that names the file now (fd_name); one without a path as Linux names
 * it (pipe:[N], socket:[N], anon_inode:[N]). Programs find a file's real
 * path so (realpath of musl and of Bun: open with O_PATH, then this).
 */
EXPORT BINT lx_readlinkat( UD dirfd, UD upath, UD buf, UD len, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	T_FSTAT	st;
	BINT	r;
	INT	fd, n;
	ER	er;

	if ( (D)len <= 0 ) return -LX_EINVAL;
	r = at_name(dirfd, upath, 0, &path);
	if ( r < 0 ) return r;
	if ( lp != NULL && proc_exe(lp, path) ) {
		/* the program's own file, by the path that names it now (Bun's process.execPath) */
		n = knl_lx_exe_path(lp, path, FS_PATH_MAX);
		if ( n >= 0 ) {
			if ( (UD)n > len ) n = (INT)len;	/* cut, not ended with 0, as Linux */
			r = knl_lx_cpout(buf, path, (SZ)n) ? n : -LX_EFAULT;
		} else {
			r = n;
		}
		Kfree(path);
		return r;
	}
	fd = ( lp != NULL ) ? proc_fd(lp, path) : -1;
	if ( fd >= 0 ) {
		r = knl_lx_fd_link(lp, fd, path);
		if ( r == 0 ) {
			for ( n = 0; path[n] != 0; n++ ) ;
			if ( (UD)n > len ) n = (INT)len;	/* cut, not ended with 0, as Linux */
			r = knl_lx_cpout(buf, path, (SZ)n) ? n : -LX_EFAULT;
		}
		Kfree(path);
		return r;
	}
	(void)st;
	(void)er;
	n = fs_readlink(path, path, ( len < FS_PATH_MAX ) ? (INT)len : FS_PATH_MAX);
	if ( n >= 0 ) {
		r = knl_lx_cpout(buf, path, (SZ)n) ? n : -LX_EFAULT;
	} else {
		r = knl_lx_errno(n);
	}
	Kfree(path);
	return r;
}

/*
 * What readlink of /proc/<pid>/fd/N says of descriptor fd of the table
 * lp, into out of FS_PATH_MAX: the path that names its file now, or as
 * Linux names one without a path (pipe:[N], socket:[N], anon_inode:[N]).
 * LX_FD_CWD: the path of the working directory, as getcwd says it.
 * 0, or -errno. The process tree asks it for any process's descriptor
 * (T_PRCVIEW), so another's readlink says what the process's own does.
 */
EXPORT BINT knl_lx_fd_link( LXPRC *lp, INT fd, char *out )
{
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	if ( fd == LX_FD_CWD ) {
		lk(lp);
		r = start_path(lp->cwdh, out);
		ulk(lp);
		return ( r > 0 ) ? 0 : r;
	}
	if ( fd < 0 ) return -LX_EBADF;
	r = fd_name_of(lp, (UD)fd, out);
	if ( r == 1 ) {
		struct lxobj *o = NULL;
		UW	gen;
		INT	h = -1;

		if ( knl_lx_fd_what(lp, fd, &h, &o, &gen) == LXF_OBJ ) {
			anon_name(out, ( knl_lx_obj_mode(o) == 0140777 ) ? "socket:" : "anon_inode:",
				  (UD)(UBINT)o & 0xFFFFFFFFULL);
			knl_lx_obj_drop(o);
		} else {
			T_FSSTATX	x;

			/* the pipe's own number, which fstat tells as st_ino, the same from every process */
			anon_name(out, "pipe:", ( h >= 0 && fs_fstatx(h, &x, (SZ)sizeof(x)) >= EX_OK )
					      ? x.x.st.ino : (UD)(UINT)h);
		}
		r = 0;
	} else if ( r == 0 ) {
		lx_path_of(out);
	}
	return r;
}

EXPORT BINT lx_readlink( UD upath, UD buf, UD len, UD a3, UD a4, UD a5 )
{
	return lx_readlinkat((UD)(BINT)AT_FDCWD, upath, buf, len, 0, 0);
}

EXPORT BINT lx_symlinkat( UD utarget, UD dirfd, UD upath, UD a3, UD a4, UD a5 )
{
	char	*target, *path;
	BINT	r;
	ER	er;

	target = (char *)Kmalloc(FS_PATH_MAX);
	if ( target == NULL ) return -LX_ENOMEM;
	r = knl_lx_cstr(target, utarget, FS_PATH_MAX);
	if ( r >= FS_PATH_MAX ) r = -LX_ENAMETOOLONG;
	if ( r == 0 ) r = -LX_ENOENT;		/* an empty one names nothing */
	if ( r < 0 ) {
		Kfree(target);
		return r;
	}
	r = at_name(dirfd, upath, 0, &path);
	if ( r < 0 ) {
		Kfree(target);
		return r;
	}
	er = fs_symlink(target, path);		/* kept as it is given: relative to the link's directory */
	Kfree(path);
	Kfree(target);
	return ( er < EX_OK ) ? knl_lx_errno(er) : 0;
}

EXPORT BINT lx_symlink( UD utarget, UD upath, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_symlinkat(utarget, (UD)(BINT)AT_FDCWD, upath, 0, 0, 0);
}

/* A second name of a file, on the same volume (EXDEV across volumes, EPERM where the volume has none) */
EXPORT BINT lx_linkat( UD ofd, UD uold, UD nfd, UD unew, UD flags, UD a5 )
{
	char	*from, *to;
	BINT	r;
	ER	er;

	if ( ( flags & ~(UD)( AT_SYMLINK_FOLLOW | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	r = at_name(ofd, uold, flags, &from);
	if ( r < 0 ) return r;
	r = at_name(nfd, unew, 0, &to);
	if ( r >= 0 ) {
		er = fs_link(from, to);
		r = ( er == EX_NOTSUP ) ? -LX_EXDEV : knl_lx_errno(er);
		Kfree(to);
	}
	Kfree(from);
	return r;
}

EXPORT BINT lx_link( UD uold, UD unew, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_linkat((UD)(BINT)AT_FDCWD, uold, (UD)(BINT)AT_FDCWD, unew, 0, 0);
}

/* ---------------------------------------------------------------- sizes, the medium, modes, owners, times */

/* The handle of the file layer behind fd: EBADF for none, EINVAL for an object of this layer (a socket...) */
LOCAL INT fs_or_inval( UD fd )
{
	LXPRC	*lp = knl_lx_me();
	INT	h = fs_of(lp, fd);

	if ( h < 0 && lp != NULL && fd < LX_FD_MAX ) {
		lk(lp);
		if ( lp->fd[fd].kind == LXF_OBJ ) h = -LX_EINVAL;
		ulk(lp);
	}
	return h;
}

EXPORT BINT lx_truncate( UD upath, UD len, UD a2, UD a3, UD a4, UD a5 )
{
	char	*path;
	BINT	r;

	if ( (D)len < 0 ) return -LX_EINVAL;
	r = at_name((UD)(BINT)AT_FDCWD, upath, 0, &path);
	if ( r < 0 ) return r;
	r = knl_lx_errno(fs_truncate(path, len));
	Kfree(path);
	return r;
}

EXPORT BINT lx_ftruncate( UD fd, UD len, UD a2, UD a3, UD a4, UD a5 )
{
	INT	h = fs_or_inval(fd);

	if ( h < 0 ) return h;
	if ( (D)len < 0 ) return -LX_EINVAL;
	return knl_lx_errno(fs_ftruncate(h, len));
}

/*
 * fallocate of mode 0: the file made at least off + len long, the
 * blocks taken now. Keeping the size, punching holes and the others the
 * file layer cannot do: EOPNOTSUPP, as Linux on a file system without
 * them (glibc's posix_fallocate writes the blocks itself then).
 */
EXPORT BINT lx_fallocate( UD fd, UD mode, UD off, UD len, UD a4, UD a5 )
{
	INT	h = fs_or_inval(fd);
	T_FSXSTAT x;
	UD	end;
	ER	er;

	if ( h < 0 ) return h;
	if ( (D)off < 0 || (D)len <= 0 ) return -LX_EINVAL;
	if ( mode != 0 ) return -LX_EOPNOTSUPP;
	end = off + len;
	if ( (D)end < 0 ) return -LX_EFBIG;
	er = fs_fxstat(h, &x);
	if ( er < EX_OK ) return knl_lx_errno(er);
	if ( ( x.st.mode & FS_IFMT ) == FS_IFIFO ) return -LX_ESPIPE;
	if ( ( x.st.mode & FS_IFMT ) == FS_IFDIR ) return -LX_EISDIR;
	if ( ( x.st.mode & FS_IFMT ) != FS_IFREG ) return -LX_ENODEV;
	if ( end <= x.st.size ) return 0;
	return knl_lx_errno(fs_ftruncate(h, end));
}

/* fsync and fdatasync alike: what was written to the file on the medium */
EXPORT BINT lx_fsync( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	INT	h = fs_or_inval(fd);

	if ( h < 0 ) return h;
	return knl_lx_errno(fs_fsync(h));
}

EXPORT BINT lx_fdatasync( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_fsync(fd, 0, 0, 0, 0, 0);
}

EXPORT BINT lx_sync( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	(void)fs_sync();
	return 0;
}

/* syncfs: every volume, the file layer having no call for one of them */
EXPORT BINT lx_syncfs( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXSTAT	st;
	BINT	r = stat_fd(fd, &st);

	if ( r < 0 ) return r;
	return knl_lx_errno(fs_sync());
}

/*
 * The permission bits of a file. By a descriptor, the file is the one of
 * the name it was opened by (renamed since, the name no longer reaches
 * it); a pipe or an object of this layer keeps no bits: nothing to do.
 */
EXPORT BINT lx_fchmodat2( UD dirfd, UD upath, UD mode, UD flags, UD a4, UD a5 )
{
	char	*path;
	BINT	r;

	if ( ( flags & ~(UD)( AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	r = at_name(dirfd, upath, flags, &path);
	if ( r < 0 ) return r;
	r = knl_lx_errno(fs_chmod(path, (UINT)( mode & 07777 )));
	Kfree(path);
	return r;
}

EXPORT BINT lx_fchmodat( UD dirfd, UD upath, UD mode, UD a3, UD a4, UD a5 )
{
	return lx_fchmodat2(dirfd, upath, mode, 0, 0, 0);
}

EXPORT BINT lx_chmod( UD upath, UD mode, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_fchmodat2((UD)(BINT)AT_FDCWD, upath, mode, 0, 0, 0);
}

EXPORT BINT lx_fchmod( UD fd, UD mode, UD a2, UD a3, UD a4, UD a5 )
{
	char	*path;
	BINT	r;

	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = fd_name(fd, path);
	if ( r == 0 ) r = knl_lx_errno(fs_chmod(path, (UINT)( mode & 07777 )));
	Kfree(path);
	return ( r == 1 ) ? 0 : r;
}

/*
 * The owner of a file is the object's and not changed from here: asking
 * for the owner and group it has (or -1, unchanged) is done, asking for
 * another EPERM
 */
LOCAL BINT own_same( BINT r, CONST LXSTAT *st, UD uid, UD gid )
{
	if ( r < 0 ) return r;
	if ( (UW)uid != 0xFFFFFFFFU && (UW)uid != st->uid ) return -LX_EPERM;
	if ( (UW)gid != 0xFFFFFFFFU && (UW)gid != st->gid ) return -LX_EPERM;
	return 0;
}

EXPORT BINT lx_fchownat( UD dirfd, UD upath, UD uid, UD gid, UD flags, UD a5 )
{
	LXSTAT	st;

	if ( ( flags & ~(UD)( AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	return own_same(stat_at(dirfd, upath, flags, &st), &st, uid, gid);
}

EXPORT BINT lx_fchown( UD fd, UD uid, UD gid, UD a3, UD a4, UD a5 )
{
	LXSTAT	st;

	return own_same(stat_fd(fd, &st), &st, uid, gid);
}

EXPORT BINT lx_chown( UD upath, UD uid, UD gid, UD a3, UD a4, UD a5 )
{
	return lx_fchownat((UD)(BINT)AT_FDCWD, upath, uid, gid, 0, 0);
}

EXPORT BINT lx_lchown( UD upath, UD uid, UD gid, UD a3, UD a4, UD a5 )
{
	return lx_fchownat((UD)(BINT)AT_FDCWD, upath, uid, gid, AT_SYMLINK_NOFOLLOW, 0);
}

/*
 * The times of a file (design 7.3): the time of the last read and of
 * the last write, each now (UTIME_NOW), left (UTIME_OMIT) or a time,
 * to the nanosecond; the time of the change of the attributes moves to
 * now with them. Who may is the file layer's to say, as Linux's:
 * now, the owner or one who may write it; another time, the owner
 * alone (EPERM). A NULL path (futimens) is dirfd's open file itself; a
 * pipe, a terminal or an object of this layer keeps no times. A file
 * system that keeps none has nothing to set.
 */
#define UTIME_NOW	0x3FFFFFFFLL
#define UTIME_OMIT	0x3FFFFFFELL

/* Linux's struct timespec[2] (or NULL) as the file layer's, from 1985 */
LOCAL BINT times_in( CONST D *ts, T_FSTIME *t )
{
	INT	i;

	for ( i = 0; i < 2; i++ ) {
		D	ns = ts[i * 2 + 1];

		if ( ns != UTIME_NOW && ns != UTIME_OMIT && ( ns < 0 || ns >= 1000000000LL ) ) {
			return -LX_EINVAL;
		}
		t[i].sec = ( ns == UTIME_NOW || ns == UTIME_OMIT ) ? 0 : ts[i * 2] - (D)LX_TS_EPOCH;
		t[i].nsec = (UW)ns;		/* UTIME_NOW and UTIME_OMIT are the file layer's numbers */
		t[i].resv = 0;
	}
	return 0;
}

LOCAL BINT set_times( UD dirfd, UD upath, UD flags, CONST T_FSTIME *t )
{
	char	*path;
	BINT	r;
	ER	er;

	if ( upath != 0 && ( flags & AT_EMPTY_PATH ) != 0 ) {
		char	c = 1;

		if ( knl_lx_cpin(&c, upath, 1) && c == '\0' ) upath = 0;
	}
	if ( upath == 0 ) {
		struct lxobj *o;
		UW	gen;
		INT	h;
		INT	k;

		if ( (BINT)dirfd == AT_FDCWD ) return -LX_EFAULT;
		k = knl_lx_fd_what(knl_lx_me(), ( dirfd < LX_FD_MAX ) ? (INT)dirfd : -1, &h, &o, &gen);
		if ( o != NULL ) knl_lx_obj_drop(o);
		if ( k == LXF_NONE ) return -LX_EBADF;
		if ( k != LXF_FS ) return 0;		/* an object of this layer: no times kept */
		er = fs_futimens(h, t);
		return ( er == EX_NOTSUP ) ? 0 : knl_lx_errno(er);
	}
	r = at_name(dirfd, upath, flags, &path);
	if ( r < 0 ) return r;
	if ( ( flags & AT_SYMLINK_NOFOLLOW ) == 0 && ( r = exe_follow(knl_lx_me(), path) ) < 0 ) {
		Kfree(path);
		return r;
	}
	er = fs_utimens(FS_AT_TREE, path, t, ( flags & AT_SYMLINK_NOFOLLOW ) ? FS_AT_NOFOLLOW : 0);
	Kfree(path);
	return ( er == EX_NOTSUP ) ? 0 : knl_lx_errno(er);
}

EXPORT BINT lx_utimensat( UD dirfd, UD upath, UD utimes, UD flags, UD a4, UD a5 )
{
	D		ts[4];
	T_FSTIME	t[2];
	BINT		r;

	if ( ( flags & ~(UD)( AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH ) ) != 0 ) return -LX_EINVAL;
	if ( utimes == 0 ) return set_times(dirfd, upath, flags, NULL);
	if ( !knl_lx_cpin(ts, utimes, sizeof(ts)) ) return -LX_EFAULT;
	r = times_in(ts, t);
	return ( r < 0 ) ? r : set_times(dirfd, upath, flags, t);
}

/* struct timeval[2] as timespec: the same seconds, microseconds made nanoseconds */
LOCAL BINT tv_times( UD dirfd, UD upath, UD utv )
{
	D		tv[4], ts[4];
	T_FSTIME	t[2];
	INT		i;
	BINT		r;

	if ( upath == 0 ) return -LX_EFAULT;
	if ( utv == 0 ) return set_times(dirfd, upath, 0, NULL);
	if ( !knl_lx_cpin(tv, utv, sizeof(tv)) ) return -LX_EFAULT;
	for ( i = 0; i < 2; i++ ) {
		if ( tv[i * 2 + 1] < 0 || tv[i * 2 + 1] >= 1000000LL ) return -LX_EINVAL;
		ts[i * 2] = tv[i * 2];
		ts[i * 2 + 1] = tv[i * 2 + 1] * 1000;
	}
	r = times_in(ts, t);
	return ( r < 0 ) ? r : set_times(dirfd, upath, 0, t);
}

/* futimesat, utimes: struct timeval[2]; NULL for now */
EXPORT BINT lx_futimesat( UD dirfd, UD upath, UD utv, UD a3, UD a4, UD a5 )
{
	return tv_times(dirfd, upath, utv);
}

EXPORT BINT lx_utimes( UD upath, UD utv, UD a2, UD a3, UD a4, UD a5 )
{
	return tv_times((UD)(BINT)AT_FDCWD, upath, utv);
}

/* utime: struct utimbuf { actime, modtime }; NULL for now */
EXPORT BINT lx_utime( UD upath, UD ubuf, UD a2, UD a3, UD a4, UD a5 )
{
	D		u[2], ts[4];
	T_FSTIME	t[2];
	BINT		r;

	if ( upath == 0 ) return -LX_EFAULT;
	if ( ubuf == 0 ) return set_times((UD)(BINT)AT_FDCWD, upath, 0, NULL);
	if ( !knl_lx_cpin(u, ubuf, sizeof(u)) ) return -LX_EFAULT;
	ts[0] = u[0];
	ts[1] = 0;
	ts[2] = u[1];
	ts[3] = 0;
	r = times_in(ts, t);
	return ( r < 0 ) ? r : set_times((UD)(BINT)AT_FDCWD, upath, 0, t);
}

/*
 * statfs and fstatfs: struct statfs of 64 bit Linux (the same on arm64
 * and x86-64, 120 bytes) from the volume's blocks. f_type is the magic
 * number of Linux's driver of the same format; the object world's own
 * volumes take "TSFS". A pipe takes pipefs's, an object of this layer
 * sockfs's or the anonymous inodes'.
 */
#define LX_MSDOS_MAGIC		0x4D44
#define LX_EXFAT_MAGIC		0x2011BAB0
#define LX_NTFS_MAGIC		0x5346544E
#define LX_TMPFS_MAGIC		0x01021994
#define LX_PIPEFS_MAGIC		0x50495045
#define LX_SOCKFS_MAGIC		0x534F434B
#define LX_ANON_MAGIC		0x09041934
#define LX_TSFS_MAGIC		0x54534653
#define LX_ST_RDONLY		0x0001
#define LX_S_IFSOCK		0140000
#define LX_S_IFIFO		0010000

LOCAL BOOL fimp_is( CONST UB *f, CONST char *name )
{
	while ( *name != '\0' ) {
		if ( *f++ != (UB)*name++ ) return FALSE;
	}
	return (BOOL)( *f == 0 );
}

LOCAL BINT statfs_out( UD ubuf, D type, CONST T_FSSTAT *s, UD fsid, UD flags )
{
	D	b[15];

	knl_memset(b, 0, sizeof(b));
	b[0] = type;					/* f_type */
	b[1] = (D)s->bsize;				/* f_bsize */
	b[2] = (D)s->blocks;				/* f_blocks */
	b[3] = (D)s->bfree;				/* f_bfree */
	b[4] = (D)s->bfree;				/* f_bavail */
	knl_memcpy(&b[7], &fsid, sizeof(fsid));		/* f_fsid */
	b[8] = FS_NAME_MAX - 1;				/* f_namelen */
	b[9] = (D)s->bsize;				/* f_frsize */
	b[10] = (D)flags;				/* f_flags */
	return knl_lx_cpout(ubuf, b, sizeof(b)) ? 0 : -LX_EFAULT;
}

LOCAL BINT statfs_of( CONST char *path, UD ubuf )
{
	T_FSMNT	*m;
	T_FSSTAT s;
	T_FSTAT	st;
	D	type = LX_TSFS_MAGIC;
	UD	fsid = 0, fl = 0;
	ER	er;

	er = fs_stat(path, &st);
	if ( er < EX_OK ) return knl_lx_errno(er);
	knl_memset(&s, 0, sizeof(s));
	er = fs_statvfs(path, &s);
	if ( er < EX_OK && er != EX_NOTSUP ) return knl_lx_errno(er);
	m = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT));
	if ( m == NULL ) return -LX_ENOMEM;
	if ( mount_of(path, m) ) {
		type = fimp_is(m->fimp, "fatfs") ? LX_MSDOS_MAGIC
		     : fimp_is(m->fimp, "exfatfs") ? LX_EXFAT_MAGIC
		     : fimp_is(m->fimp, "ntfsfs") ? LX_NTFS_MAGIC
		     : fimp_is(m->fimp, "devfs") ? LX_TMPFS_MAGIC : LX_TSFS_MAGIC;
		fsid = dev_of(&m->obj);
		if ( ( m->flags & FS_MNT_RDONLY ) != 0 ) fl |= LX_ST_RDONLY;
	}
	Kfree(m);
	if ( s.bsize == 0 ) s.bsize = 4096;
	return statfs_out(ubuf, type, &s, fsid, fl);
}

EXPORT BINT lx_statfs( UD upath, UD ubuf, UD a2, UD a3, UD a4, UD a5 )
{
	char	*path;
	BINT	r;

	r = at_name((UD)(BINT)AT_FDCWD, upath, 0, &path);
	if ( r < 0 ) return r;
	r = statfs_of(path, ubuf);
	Kfree(path);
	return r;
}

EXPORT BINT lx_fstatfs( UD fd, UD ubuf, UD a2, UD a3, UD a4, UD a5 )
{
	char	*path;
	BINT	r;

	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = fd_name(fd, path);
	if ( r == 0 ) {
		r = statfs_of(path, ubuf);
	} else if ( r == 1 ) {
		T_FSSTAT s = { 0, 0, 4096 };
		LXSTAT	st;

		r = stat_fd(fd, &st);
		if ( r == 0 ) {
			D type = ( fs_of(knl_lx_me(), fd) >= 0 )
				 ? ( ( ( st.mode & 0170000 ) == LX_S_IFIFO ) ? LX_PIPEFS_MAGIC : LX_TSFS_MAGIC )
			       : ( ( st.mode & 0170000 ) == LX_S_IFSOCK ) ? LX_SOCKFS_MAGIC : LX_ANON_MAGIC;

			r = statfs_out(ubuf, type, &s, 0, 0);
		}
	}
	Kfree(path);
	return r;
}

/*
 * copy_file_range and sendfile: the bytes moved by the kernel, a piece
 * at a time through its own memory, at most LX_COPY_MAX in one call (a
 * shorter count is what both may answer; the caller asks again). An
 * offset given is read and written back, the descriptor's own left as
 * it was; else the descriptor's moves on by what was moved.
 */
#define LX_COPY_PIECE	( 64 * 1024 )
#define LX_COPY_MAX	( 8 * 1024 * 1024 )

LOCAL BINT copy_k( INT hin, D *pin, INT hout, D *pout, UD len )
{
	UB	*buf;
	UD	done = 0;
	INT	n, w;
	BINT	r = 0;

	if ( len > LX_COPY_MAX ) len = LX_COPY_MAX;
	if ( ( pin != NULL && *pin < 0 ) || ( pout != NULL && *pout < 0 ) ) return -LX_EINVAL;
	buf = (UB *)Kmalloc(LX_COPY_PIECE);
	if ( buf == NULL ) {
		return -LX_ENOMEM;
	}
	while ( done < len && !knl_prc_ending() ) {
		SZ	want = (SZ)( ( len - done > LX_COPY_PIECE ) ? LX_COPY_PIECE : len - done );

		n = ( pin != NULL ) ? fs_pread(hin, buf, want, *pin + (D)done) : fs_read(hin, buf, want);
		if ( n <= 0 ) {
			if ( n < 0 && done == 0 ) r = knl_lx_errno(n);
			break;
		}
		w = ( pout != NULL ) ? fs_pwrite(hout, buf, (SZ)n, *pout + (D)done) : fs_write(hout, buf, (SZ)n);
		if ( w < n ) {
			/* what was read and not written goes back to be read again */
			if ( pin == NULL ) (void)fs_lseek(hin, -(D)( n - ( ( w > 0 ) ? w : 0 ) ), SEEK_CUR_);
			if ( w > 0 ) done += (UD)w;
			if ( w < 0 && done == 0 ) r = knl_lx_errno(w);
			break;
		}
		done += (UD)n;
	}
	Kfree(buf);
	if ( pin != NULL ) *pin += (D)done;
	if ( pout != NULL ) *pout += (D)done;
	return ( r < 0 ) ? r : (BINT)done;
}

/* The kind of the file behind h, FS_IF*, or -errno */
LOCAL BINT kind_of( INT h )
{
	T_FSXSTAT x;
	ER	er = fs_fxstat(h, &x);

	return ( er < EX_OK ) ? knl_lx_errno(er) : (BINT)( x.st.mode & FS_IFMT );
}

EXPORT BINT lx_copy_file_range( UD fdin, UD uoffin, UD fdout, UD uoffout, UD len, UD flags )
{
	INT	hin = fs_or_inval(fdin), hout = fs_or_inval(fdout);
	D	oin = 0, oout = 0;
	BINT	k, r;

	if ( hin < 0 ) return hin;
	if ( hout < 0 ) return hout;
	if ( flags != 0 ) return -LX_EINVAL;
	if ( ( k = kind_of(hin) ) < 0 ) return k;
	if ( k == FS_IFDIR ) return -LX_EISDIR;
	if ( k != FS_IFREG ) return -LX_EINVAL;
	if ( ( k = kind_of(hout) ) < 0 ) return k;
	if ( k == FS_IFDIR ) return -LX_EISDIR;
	if ( k != FS_IFREG ) return -LX_EINVAL;
	if ( uoffin != 0 && ( !knl_lx_cpin(&oin, uoffin, sizeof(oin)) || oin < 0 ) ) return oin < 0 ? -LX_EINVAL : -LX_EFAULT;
	if ( uoffout != 0 && ( !knl_lx_cpin(&oout, uoffout, sizeof(oout)) || oout < 0 ) ) return oout < 0 ? -LX_EINVAL : -LX_EFAULT;
	if ( fdin == fdout ) {
		/* the same file: the two ranges are not to overlap */
		D a = ( uoffin != 0 ) ? oin : fs_lseek(hin, 0, SEEK_CUR_);
		D b = ( uoffout != 0 ) ? oout : fs_lseek(hout, 0, SEEK_CUR_);

		if ( a < b + (D)len && b < a + (D)len ) return -LX_EINVAL;
	}
	if ( len == 0 ) return 0;
	r = copy_k(hin, ( uoffin != 0 ) ? &oin : NULL, hout, ( uoffout != 0 ) ? &oout : NULL, len);
	if ( r > 0 ) {
		if ( uoffin != 0 ) (void)knl_lx_cpout(uoffin, &oin, sizeof(oin));
		if ( uoffout != 0 ) (void)knl_lx_cpout(uoffout, &oout, sizeof(oout));
	}
	return r;
}

/*
 * sendfile: from a file to a file or pipe of the file layer. To a socket
 * (an object of this layer) EINVAL, and the caller writes what it reads.
 */
EXPORT BINT lx_sendfile( UD fdout, UD fdin, UD uoff, UD count, UD a4, UD a5 )
{
	INT	hin = fs_or_inval(fdin), hout = fs_or_inval(fdout);
	D	off = 0;
	BINT	k, r;

	if ( hin < 0 ) return hin;
	if ( hout < 0 ) return hout;
	if ( ( k = kind_of(hin) ) < 0 ) return k;
	if ( k != FS_IFREG ) return -LX_EINVAL;
	if ( uoff != 0 ) {
		if ( !knl_lx_cpin(&off, uoff, sizeof(off)) ) return -LX_EFAULT;
		if ( off < 0 ) return -LX_EINVAL;
	}
	if ( count == 0 ) return 0;
	r = copy_k(hin, ( uoff != 0 ) ? &off : NULL, hout, NULL, count);
	if ( r > 0 && uoff != 0 ) (void)knl_lx_cpout(uoff, &off, sizeof(off));
	return r;
}

/*
 * The extended attributes (design 7.2): what the file layer keeps of
 * them (fs_xattr, fs_fxattr), the value and the list through a buffer of
 * the kernel's of at most FS_XA_SIZE_MAX and FS_XA_LIST_MAX bytes, as
 * Linux limits them. who is a path (XA_PATH, XA_LINK: the link itself)
 * or a descriptor (XA_FD); a descriptor of no file (a pipe, a socket)
 * keeps none.
 */
#define XATTR_CREATE	0x1
#define XATTR_REPLACE	0x2

#define XA_PATH		0
#define XA_LINK		1
#define XA_FD		2

LOCAL BINT xattr_do( INT how, UD who, UD uname, INT op, UD ubuf, UD size, UD flags )
{
	char	name[FS_XA_NAME_MAX + 2];
	char	*path = NULL;
	UB	*kb = NULL;
	UINT	xf = 0;
	INT	ks = 0, h;
	BINT	r;

	name[0] = 0;
	if ( op != FS_XA_LIST ) {
		r = knl_lx_cstr(name, uname, (INT)sizeof(name));
		if ( r == -LX_ENAMETOOLONG ) return -LX_ERANGE;
		if ( r < 0 ) return r;
	}
	switch ( op ) {
	  case FS_XA_SET:
		if ( ( flags & ~(UD)( XATTR_CREATE | XATTR_REPLACE ) ) != 0 ) return -LX_EINVAL;
		if ( size > FS_XA_SIZE_MAX ) return -LX_E2BIG;
		if ( ( flags & XATTR_CREATE ) != 0 ) xf |= FS_XA_CREATE;
		if ( ( flags & XATTR_REPLACE ) != 0 ) xf |= FS_XA_REPLACE;
		ks = (INT)size;
		break;
	  case FS_XA_GET:
		ks = ( size > FS_XA_SIZE_MAX ) ? FS_XA_SIZE_MAX : (INT)size;
		break;
	  case FS_XA_LIST:
		ks = ( size > FS_XA_LIST_MAX ) ? FS_XA_LIST_MAX : (INT)size;
		break;
	  default:
		break;
	}
	if ( ks > 0 ) {
		kb = (UB *)Kmalloc((SZ)ks);
		if ( kb == NULL ) return -LX_ENOMEM;
		if ( op == FS_XA_SET && !knl_lx_cpin(kb, ubuf, (SZ)ks) ) {
			r = -LX_EFAULT;
			goto out;
		}
	}
	if ( how == XA_FD ) {
		h = fs_of(knl_lx_me(), who);
		if ( h < 0 ) {
			path = (char *)Kmalloc(FS_PATH_MAX);
			if ( path == NULL ) {
				r = -LX_ENOMEM;
				goto out;
			}
			r = fd_name(who, path);
			r = ( r < 0 ) ? r : ( op == FS_XA_LIST ) ? 0 : -LX_EOPNOTSUPP;
			goto out;
		}
		r = knl_lx_errno(fs_fxattr(h, op, name, kb, ks, xf));
	} else {
		r = at_name((UD)(BINT)AT_FDCWD, who, 0, &path);
		if ( r < 0 ) goto out;
		r = knl_lx_errno(fs_xattr(path, ( how == XA_LINK ) ? FS_AT_NOFOLLOW : 0, op, name, kb, ks, xf));
	}
	if ( r > 0 && ks > 0 && ( op == FS_XA_GET || op == FS_XA_LIST )
	  && !knl_lx_cpout(ubuf, kb, (SZ)r) ) {
		r = -LX_EFAULT;
	}
    out:
	if ( path != NULL ) Kfree(path);
	if ( kb != NULL ) Kfree(kb);
	return r;
}

EXPORT BINT lx_setxattr( UD upath, UD uname, UD uval, UD size, UD flags, UD a5 )
{
	return xattr_do(XA_PATH, upath, uname, FS_XA_SET, uval, size, flags);
}

EXPORT BINT lx_lsetxattr( UD upath, UD uname, UD uval, UD size, UD flags, UD a5 )
{
	return xattr_do(XA_LINK, upath, uname, FS_XA_SET, uval, size, flags);
}

EXPORT BINT lx_fsetxattr( UD fd, UD uname, UD uval, UD size, UD flags, UD a5 )
{
	return xattr_do(XA_FD, fd, uname, FS_XA_SET, uval, size, flags);
}

EXPORT BINT lx_getxattr( UD upath, UD uname, UD uval, UD size, UD a4, UD a5 )
{
	return xattr_do(XA_PATH, upath, uname, FS_XA_GET, uval, size, 0);
}

EXPORT BINT lx_lgetxattr( UD upath, UD uname, UD uval, UD size, UD a4, UD a5 )
{
	return xattr_do(XA_LINK, upath, uname, FS_XA_GET, uval, size, 0);
}

EXPORT BINT lx_fgetxattr( UD fd, UD uname, UD uval, UD size, UD a4, UD a5 )
{
	return xattr_do(XA_FD, fd, uname, FS_XA_GET, uval, size, 0);
}

EXPORT BINT lx_listxattr( UD upath, UD ulist, UD size, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_PATH, upath, 0, FS_XA_LIST, ulist, size, 0);
}

EXPORT BINT lx_llistxattr( UD upath, UD ulist, UD size, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_LINK, upath, 0, FS_XA_LIST, ulist, size, 0);
}

EXPORT BINT lx_flistxattr( UD fd, UD ulist, UD size, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_FD, fd, 0, FS_XA_LIST, ulist, size, 0);
}

EXPORT BINT lx_removexattr( UD upath, UD uname, UD a2, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_PATH, upath, uname, FS_XA_REMOVE, 0, 0, 0);
}

EXPORT BINT lx_lremovexattr( UD upath, UD uname, UD a2, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_LINK, upath, uname, FS_XA_REMOVE, 0, 0, 0);
}

EXPORT BINT lx_fremovexattr( UD fd, UD uname, UD a2, UD a3, UD a4, UD a5 )
{
	return xattr_do(XA_FD, fd, uname, FS_XA_REMOVE, 0, 0, 0);
}

EXPORT BINT lx_umask( UD mask, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	UW	old;

	if ( lp == NULL ) return -LX_EBADF;
	lk(lp);
	old = lp->umask;
	lp->umask = (UW)( mask & 0777 );
	ulk(lp);
	return (BINT)old;
}

EXPORT BINT lx_getcwd( UD ubuf, UD size, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*c;
	UD	n;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	c = (char *)Kmalloc(FS_PATH_MAX);
	if ( c == NULL ) return -LX_ENOMEM;
	/* what names the working directory now: ENOENT, as Linux, when nothing does */
	lk(lp);
	r = start_path(lp->cwdh, c);
	ulk(lp);
	if ( r >= 0 ) {
		n = (UD)knl_strlen(c) + 1;
		if ( size < n ) {
			r = -LX_ERANGE;
		} else {
			r = knl_lx_cpout(ubuf, c, (SZ)n) ? (BINT)n : -LX_EFAULT;
		}
	}
	Kfree(c);
	return r;
}

/*
 * The working directory made the open directory h (the process's own
 * descriptor of the file layer, which it takes), when it is one and the
 * caller may look names up in it (its x, EACCES): the one before closed.
 */
LOCAL BINT cwd_to( LXPRC *lp, INT h )
{
	ER	er;
	INT	old;

	er = fs_fsearch(h);
	if ( er < EX_OK ) {
		(void)knl_fs_close_as(h, 0);
		return knl_lx_errno(er);
	}
	lk(lp);
	old = lp->cwdh;
	lp->cwdh = h;
	ulk(lp);
	if ( old >= 0 ) (void)knl_fs_close_as(old, 0);	/* the working directory holds no lock */
	return 0;
}

EXPORT BINT lx_chdir( UD upath, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	char	*path;
	BINT	r;

	if ( lp == NULL ) return -LX_EBADF;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) return -LX_ENOMEM;
	r = lx_path(lp, AT_FDCWD, upath, path, FALSE);
	if ( r >= 0 ) {
		INT	h = knl_fs_open_as(path, O_RDONLY | O_DIRECTORY, lp->fspid);

		r = ( h < 0 ) ? knl_lx_errno(h) : cwd_to(lp, h);
	}
	Kfree(path);
	return r;
}

/* fchdir: to the directory of fd, a second descriptor of its open directory kept */
EXPORT BINT lx_fchdir( UD fd, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	INT	nh;

	if ( lp == NULL || fd >= LX_FD_MAX ) return -LX_EBADF;
	lk(lp);
	if ( lp->fd[fd].kind == LXF_FS ) {
		/* under the lock: the descriptor is not closed and its number taken again meanwhile */
		nh = knl_fs_dup_as(lp->fd[fd].h, lp->fspid);
		if ( nh < 0 ) nh = (INT)knl_lx_errno(nh);
	} else {
		nh = ( lp->fd[fd].kind == LXF_NONE ) ? -LX_EBADF : -LX_ENOTDIR;	/* an object of this layer */
	}
	ulk(lp);
	if ( nh < 0 ) return nh;
	return cwd_to(lp, nh);
}

/*
 * The entries of a directory as struct linux_dirent64, as many as fit.
 * One read that does not fit is kept and given first next time.
 */
/* One entry of getdents64 at ubuf + done (reclen bytes, the name nl of them): FALSE when it cannot be put */
LOCAL BOOL dent_put( UD ubuf, UD done, UD reclen, UD ino, UINT mode, CONST UB *name, UD nl )
{
	UB	rec[24 + FS_NAME_MAX + 8];
	UD	v;
	UH	rl;

	knl_memset(rec, 0, sizeof(rec));
	v = ( ino != 0 ) ? ino : 1;
	knl_memcpy(rec, &v, 8);
	v = done + reclen;			/* d_off: a cookie of the position */
	knl_memcpy(rec + 8, &v, 8);
	rl = (UH)reclen;
	knl_memcpy(rec + 16, &rl, 2);
	rec[18] = ( ( mode & FS_IFMT ) == FS_IFDIR ) ? 4	/* DT_DIR */
		: ( ( mode & FS_IFMT ) == FS_IFLNK ) ? 10	/* DT_LNK */
		: ( ( mode & FS_IFMT ) == FS_IFCHR ) ? 2	/* DT_CHR */
		: ( ( mode & FS_IFMT ) == FS_IFBLK ) ? 6	/* DT_BLK */
		: ( ( mode & FS_IFMT ) == FS_IFIFO ) ? 1	/* DT_FIFO */
		: 8;						/* DT_REG */
	knl_memcpy(rec + 19, name, (SZ)nl);
	return knl_lx_cpout(ubuf + done, rec, (SZ)reclen);
}

/*
 * The entries of a directory as Linux gives them: "." and ".." first,
 * as every directory of Linux has them (the file layer lists only the
 * names in it), then those of the file layer. An entry that does not
 * fit is kept for the next call.
 */
EXPORT BINT lx_getdents64( UD fd, UD ubuf, UD len, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	INT	h = fs_of(lp, fd), n;
	T_DIRENT *de;
	T_FSTAT	st;
	UD	done = 0, nl, reclen;
	UB	dots;
	BOOL	kept = FALSE;

	if ( h < 0 ) return h;
	lk(lp);
	dots = lp->fd[fd].dots;
	ulk(lp);
	while ( dots < 2 ) {
		reclen = ( 19 + (UD)( dots + 1 ) + 1 + 7 ) & ~(UD)7;
		if ( done + reclen > len ) {
			return ( done == 0 ) ? -LX_EINVAL : (BINT)done;
		}
		if ( fs_fstat(h, &st) < EX_OK ) {
			break;				/* not a directory the file layer can say: getdents says */
		}
		if ( ( st.mode & FS_IFMT ) != FS_IFDIR ) {
			break;
		}
		if ( !dent_put(ubuf, done, reclen, st.ino, FS_IFDIR, (CONST UB *)"..", (UD)( dots + 1 )) ) {
			return ( done > 0 ) ? (BINT)done : -LX_EFAULT;
		}
		done += reclen;
		dots++;
		lk(lp);
		if ( lp->fd[fd].kind == LXF_FS && lp->fd[fd].h == h ) lp->fd[fd].dots = dots;
		ulk(lp);
	}
	lk(lp);
	de = (T_DIRENT *)lp->fd[fd].pend;
	lp->fd[fd].pend = NULL;
	ulk(lp);
	if ( de != NULL ) {
		kept = TRUE;
	} else {
		de = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT));
		if ( de == NULL ) return ( done > 0 ) ? (BINT)done : -LX_ENOMEM;
	}
	for ( ;; ) {
		if ( kept ) {
			n = 1;
			kept = FALSE;
		} else {
			n = fs_getdents(h, de, 1);
		}
		if ( n <= 0 ) {
			if ( n < 0 && done == 0 ) {
				Kfree(de);
				return knl_lx_errno(n);
			}
			break;
		}
		nl = (UD)knl_strlen((CONST char *)de->name);
		if ( ( nl == 1 && de->name[0] == '.' ) || ( nl == 2 && de->name[0] == '.' && de->name[1] == '.' ) ) {
			continue;			/* given above already */
		}
		reclen = ( 19 + nl + 1 + 7 ) & ~(UD)7;
		if ( done + reclen > len ) {
			/* no room: the entry kept for the next call */
			lk(lp);
			if ( lp->fd[fd].kind == LXF_FS && lp->fd[fd].pend == NULL ) {
				lp->fd[fd].pend = de;
				de = NULL;
			}
			ulk(lp);
			if ( de != NULL ) Kfree(de);
			return ( done == 0 ) ? -LX_EINVAL : (BINT)done;
		}
		if ( !dent_put(ubuf, done, reclen, de->ino, de->mode, de->name, nl) ) {
			Kfree(de);
			return ( done > 0 ) ? (BINT)done : -LX_EFAULT;
		}
		done += reclen;
	}
	Kfree(de);
	return (BINT)done;
}
