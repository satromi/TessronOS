/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts_syscalls.c
 *	What the C library (newlib) is built on, for a program with
 *	lib/libcxxrt (design 9.13, 17.19).
 *
 *	The heap (_sbrk) is one reservation of TS_HEAP_MAX bytes of
 *	addresses made on first use; it is made writable in steps of
 *	HEAP_STEP as the break goes up, and each page is made when it is
 *	first touched. When the break comes down (malloc_trim), the whole
 *	pages above it are given up (TS_MEM_DISCARD) and go back to the
 *	system, as brk gives them back on Linux. Descriptors 0 to 2 are the console: what is
 *	written there goes out with tm_putstring, reading gives end of file.
 *	Sockets have descriptors of their own range (ts_socket.c), and so
 *	have the ends of streams between processes (ts_chan.c). Any
 *	other descriptor is a file of the file layer (fs_), numbered
 *	FD_BASE above the layer's own. Time comes from the monotonic clock
 *	(ts_get_mono) and the calendar (tk_get_utc).
 */

#include <config.h>
#include <stdint.h>
#include <stdarg.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <tk/syscall.h>
#include <ts/umem.h>
#include <ts/time.h>
#include <ts/proc.h>
#include <ts/sbx.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <reent.h>
#include <unistd.h>
#include <stdlib.h>
#include <malloc.h>
#include <signal.h>
#include <sys/wait.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

IMPORT void ts_ext_prc( INT exitcd );
IMPORT ID   ts_get_pid( void );
IMPORT ER   tm_putstring( CONST UB *s );

/*
 * The file layer's calls (include/ts/fs.h), declared here with its own
 * flags: that header's O_ names are those of newlib's <fcntl.h> with
 * other values.
 */
typedef struct {
	UINT	mode;
	UD	size;
	UD	mtime;			/* seconds since 1985-01-01 UTC */
	UD	ino;
	UB	dev[16];
} FS_STAT;

IMPORT INT fs_open( CONST char *path, UINT oflags );
IMPORT INT fs_open_mode( CONST char *path, UINT oflags, UINT mode );
IMPORT ER  fs_close( INT fd );
IMPORT INT fs_read( INT fd, void *buf, SZ len );
IMPORT INT fs_write( INT fd, CONST void *buf, SZ len );
IMPORT D   fs_lseek( INT fd, D offset, INT whence );
IMPORT INT fs_pread( INT fd, void *buf, SZ len, D off );
IMPORT INT fs_pwrite( INT fd, CONST void *buf, SZ len, D off );
IMPORT ER  fs_stat( CONST char *path, FS_STAT *st );
IMPORT ER  fs_fstat( INT fd, FS_STAT *st );
IMPORT ER  fs_unlink( CONST char *path );
IMPORT ER  fs_rename( CONST char *from, CONST char *to );
IMPORT ER  fs_mkdir( CONST char *path );
IMPORT ER  fs_ftruncate( INT fd, UD len );

#define FS_O_WRONLY	0x0001
#define FS_O_RDWR	0x0002
#define FS_O_CREAT	0x0100
#define FS_O_EXCL	0x0200
#define FS_O_TRUNC	0x0400
#define FS_O_APPEND	0x0800
#define FS_IFDIR	0x4000

#define FD_BASE		3
#define SOCK_BASE	0x4000		/* TS_SOCK_FD_BASE of include/tsposix/sys/socket.h */

/* ts_socket.c */
extern int	ts_sock_close( int fd );
extern int	ts_evfd_is( int fd );
extern long	ts_evfd_read( int fd, void *buf, size_t n );
extern long	ts_evfd_write( int fd, const void *buf, size_t n );
extern int	ts_evfd_close( int fd );
extern int	ts_sock_fcntl( int fd, int cmd, int val );
extern long	send( int fd, const void *buf, size_t len, int flags );
extern long	recv( int fd, void *buf, size_t len, int flags );

/* ts_chan.c: the ends of streams between processes, and keys held as descriptors */
extern int	ts_chan_is( int fd );
extern long	ts_chan_read( int fd, void *buf, size_t n, int flags );
extern long	ts_chan_write( int fd, const void *buf, size_t n, int flags );
extern int	ts_chan_close( int fd );
extern int	ts_chan_fcntl( int fd, int cmd, int arg );
extern int	ts_chan_fstat( int fd, struct stat *st );

/* ts_urandom.c: /dev/urandom and /dev/random, the random source object */
extern int	ts_rnd_open( const char *path );
extern int	ts_rnd_is( int fd );
extern long	ts_rnd_read( int fd, void *buf, size_t n );
extern long	ts_rnd_write( int fd, const void *buf, size_t n );
extern int	ts_rnd_close( int fd );

/* ts_mman.c: the memory objects of memfd_create */
extern int	ts_memfd_is( int fd );
extern int	ts_memfd_close( int fd );
extern int	ts_memfd_truncate( int fd, size_t len );
extern int	ts_memfd_fstat( int fd, struct stat *st );
extern int	ts_memfd_fcntl( int fd, int cmd, int arg );

/* the GPU's descriptors (lib/libgl/gl_drm.c), when OpenGL ES is linked in */
extern int	ts_gpu_fd_close( int fd ) __attribute__((weak));
extern int	ts_gpu_fd_fcntl( int fd, int cmd, int arg ) __attribute__((weak));
extern int	ts_gpu_fd_lseek( int fd, off_t off, int whence, off_t *pos ) __attribute__((weak));
#ifdef __x86_64__
extern int	ts_gpu_fd_fstat( int fd, struct stat *st ) __attribute__((weak));
#endif
#define TRON_EPOCH	473385600LL	/* 1985-01-01 as seconds since 1970-01-01 */

/* ---------------------------------------------------------------- memory */

#define TS_HEAP_MAX	( 64ULL * 1024 * 1024 * 1024 )
#define HEAP_STEP	( 1024 * 1024 )

static char	*heap_base, *heap_brk, *heap_made;

void *_sbrk( ptrdiff_t incr )
{
	char	*old;

	if ( heap_base == NULL ) {
		void	*p = NULL;

		if ( ts_map_mem(&p, (SZ)TS_HEAP_MAX, 0, TS_MEM_NONE) < E_OK ) {
			errno = ENOMEM;
			return (void *)-1;
		}
		heap_base = heap_brk = heap_made = (char *)p;
	}
	old = heap_brk;
	if ( incr < 0 ) {
		if ( (size_t)( -incr ) > (size_t)( heap_brk - heap_base ) ) {
			errno = EINVAL;
			return (void *)-1;
		}
		heap_brk += incr;
		{
			/* the whole pages above the break given back; made again when touched */
			char	*from = (char *)( ( (uintptr_t)heap_brk + 4095 ) & ~(uintptr_t)4095 );

			if ( from < heap_made ) (void)ts_ctl_mem(from, (SZ)( heap_made - from ), TS_MEM_DISCARD);
		}
		return old;
	}
	if ( (size_t)incr > (size_t)( heap_base + TS_HEAP_MAX - heap_brk ) ) {
		errno = ENOMEM;
		return (void *)-1;
	}
	if ( heap_brk + incr > heap_made ) {
		size_t	need = (size_t)( heap_brk + incr - heap_made );

		need = ( need + HEAP_STEP - 1 ) & ~(size_t)( HEAP_STEP - 1 );
		if ( ts_ctl_mem(heap_made, (SZ)need, TS_MEM_RW) < E_OK ) {
			errno = ENOMEM;
			return (void *)-1;
		}
		heap_made += need;
	}
	heap_brk += incr;
	return old;
}

/* ---------------------------------------------------------------- descriptors */

static void put_console( const char *buf, size_t n )
{
	char	tmp[256];
	size_t	k, done = 0;

	while ( done < n ) {
		k = n - done;
		if ( k > sizeof(tmp) - 1 ) k = sizeof(tmp) - 1;
		memcpy(tmp, buf + done, k);
		tmp[k] = 0;
		tm_putstring((CONST UB *)tmp);
		done += k;
	}
}

static int fs_errno( int er )
{
	return ( er < 0 && er > -200 ) ? -er : EIO;
}

int _write( int fd, const void *buf, size_t n )
{
	INT	r;

	if ( fd == 1 || fd == 2 ) {
		put_console((const char *)buf, n);
		return (int)n;
	}
	if ( fd >= SOCK_BASE ) {
		return (int)send(fd, buf, n, 0);
	}
	if ( ts_evfd_is(fd) ) {
		return (int)ts_evfd_write(fd, buf, n);
	}
	if ( ts_chan_is(fd) ) {
		return (int)ts_chan_write(fd, buf, n, 0);
	}
	if ( ts_rnd_is(fd) ) {
		return (int)ts_rnd_write(fd, buf, n);
	}
	if ( fd < FD_BASE ) {
		errno = EBADF;
		return -1;
	}
	r = fs_write(fd - FD_BASE, buf, (SZ)n);
	if ( r < 0 ) {
		errno = fs_errno(r);
		return -1;
	}
	return r;
}

int _read( int fd, void *buf, size_t n )
{
	INT	r;

	if ( fd < FD_BASE ) {
		return 0;
	}
	if ( fd >= SOCK_BASE ) {
		return (int)recv(fd, buf, n, 0);
	}
	if ( ts_evfd_is(fd) ) {
		return (int)ts_evfd_read(fd, buf, n);
	}
	if ( ts_chan_is(fd) ) {
		return (int)ts_chan_read(fd, buf, n, 0);
	}
	if ( ts_rnd_is(fd) ) {
		return (int)ts_rnd_read(fd, buf, n);
	}
	r = fs_read(fd - FD_BASE, buf, (SZ)n);
	if ( r < 0 ) {
		errno = fs_errno(r);
		return -1;
	}
	return r;
}

/*
 * A file a restricted process asked for by its path and was refused
 * (include/ts/sbx.h): said on the console, the first 16 times, with the
 * path, which the kernel's line of the refusal does not carry, so that
 * what still opens files by path in a process to be shut out of them is
 * found (design 5.9)
 */
void ts_sbx_path_refused( const char *what, const char *path, INT er )
{
	static int	said;

	if ( fs_errno(er) != EPERM || ( ts_get_sbx() & TS_SBX_OBJ ) == 0 || said >= 16 ) return;
	said++;
	DLOG(APP, "libcxxrt: %s of the path %.200s refused by the sandbox\n", what, path != NULL ? path : "(none)");
}

/*
 * The same for a process whose sandbox ends it instead of refusing: said
 * before the call, as the process does not come back from it
 */
void ts_sbx_path_ends( const char *what, const char *path )
{
	INT	sbx = ts_get_sbx();

	if ( sbx < 0 || ( sbx & TS_SBX_OBJ ) == 0 || ( ( (UW)sbx >> TS_SBX_HOW_SHIFT ) & TS_SBX_REFUSE ) != 0 ) return;
	DLOG(APP, "libcxxrt: %s of the path %.200s, which ends the process (its sandbox)\n", what, path != NULL ? path : "(none)");
	fflush(stdout);
}

/* No umask(2) here: the one a process starts with on Linux */
#define CXX_UMASK	022

int _open( const char *path, int flags, ... )
{
	UINT	f = 0, mode = 0;
	INT	fd;
	va_list	ap;

	fd = ts_rnd_open(path);
	if ( fd != -2 ) {
		return fd;			/* /dev/urandom, /dev/random, or why not */
	}
	switch ( flags & O_ACCMODE ) {
	case O_WRONLY:	f = FS_O_WRONLY; break;
	case O_RDWR:	f = FS_O_RDWR; break;
	default:	f = 0; break;
	}
	if ( flags & O_CREAT ) {
		f |= FS_O_CREAT;
		va_start(ap, flags);
		mode = (UINT)va_arg(ap, int);
		va_end(ap);
	}
	if ( flags & O_EXCL )	f |= FS_O_EXCL;
	if ( flags & O_TRUNC )	f |= FS_O_TRUNC;
	if ( flags & O_APPEND )	f |= FS_O_APPEND;
	ts_sbx_path_ends("open", path);
	fd = ( flags & O_CREAT ) ? fs_open_mode(path, f, mode & ~(UINT)CXX_UMASK & 07777) : fs_open(path, f);
	if ( fd < 0 ) {
		ts_sbx_path_refused("open", path, fd);
		errno = fs_errno(fd);
		return -1;
	}
	return fd + FD_BASE;
}

int _close( int fd )
{
	ER	er;

	if ( fd < FD_BASE ) {
		return 0;
	}
	if ( fd >= SOCK_BASE ) {
		return ts_sock_close(fd);
	}
	if ( ts_evfd_is(fd) ) {
		return ts_evfd_close(fd);
	}
	if ( ts_chan_is(fd) ) {
		return ts_chan_close(fd);
	}
	if ( ts_rnd_is(fd) ) {
		return ts_rnd_close(fd);
	}
	if ( ts_memfd_is(fd) ) {
		return ts_memfd_close(fd);
	}
	if ( ts_gpu_fd_close != NULL && ts_gpu_fd_close(fd) >= 0 ) {
		return 0;
	}
	er = fs_close(fd - FD_BASE);
	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	return 0;
}

off_t _lseek( int fd, off_t off, int whence )
{
	D	r;
	off_t	pos;

	if ( fd < FD_BASE || ts_rnd_is(fd) ) {
		return 0;
	}
	/* a BO's PRIME descriptor: its end is the BO's size */
	if ( ts_gpu_fd_lseek != NULL && ts_gpu_fd_lseek(fd, off, whence, &pos) == 0 ) {
		return pos;
	}
	r = fs_lseek(fd - FD_BASE, (D)off, whence);
	if ( r < 0 ) {
		errno = fs_errno((int)r);
		return -1;
	}
	return (off_t)r;
}

static void to_stat( const FS_STAT *f, struct stat *st )
{
	memset(st, 0, sizeof(*st));
	st->st_mode = ( f->mode & FS_IFDIR ) ? ( S_IFDIR | 0755 ) : ( S_IFREG | 0644 );
	st->st_size = (off_t)f->size;
	st->st_ino = (ino_t)f->ino;
	st->st_nlink = 1;
	st->st_blksize = 4096;
	st->st_blocks = (blkcnt_t)( ( f->size + 511 ) / 512 );
	st->st_mtime = (time_t)( (long long)f->mtime + TRON_EPOCH );
	st->st_atime = st->st_mtime;
	st->st_ctime = st->st_mtime;
}

int _fstat( int fd, struct stat *st )
{
	FS_STAT	f;
	ER	er;

	if ( ts_memfd_is(fd) ) {
		return ts_memfd_fstat(fd, st);
	}
	if ( ts_chan_is(fd) ) {
		return ts_chan_fstat(fd, st);
	}
#ifdef __x86_64__
	/* the GPU's descriptors (lib/libgl): a device node, as Intel's driver looks for one */
	if ( ts_gpu_fd_fstat != NULL && ts_gpu_fd_fstat(fd, st) == 0 ) {
		return 0;
	}
#endif
	if ( fd < FD_BASE || fd >= SOCK_BASE || ts_rnd_is(fd) ) {
		memset(st, 0, sizeof(*st));
		st->st_mode = ( fd >= SOCK_BASE ) ? S_IFSOCK : S_IFCHR;
		return 0;
	}
	er = fs_fstat(fd - FD_BASE, &f);
	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	to_stat(&f, st);
	return 0;
}

int _stat( const char *path, struct stat *st )
{
	FS_STAT	f;
	ER	er;

	ts_sbx_path_ends("stat", path);
	er = fs_stat(path, &f);

	if ( er < 0 ) {
		ts_sbx_path_refused("stat", path, er);
		errno = fs_errno(er);
		return -1;
	}
	to_stat(&f, st);
	return 0;
}

/* The file layer has no symbolic links */
int lstat( const char *path, struct stat *st )
{
	return _stat(path, st);
}

/* fcntl: whether a socket blocks; a file's flags are not kept */
int _fcntl( int fd, int cmd, int arg )
{
	if ( fd >= SOCK_BASE ) {
		return ts_sock_fcntl(fd, cmd, arg);
	}
	if ( ts_memfd_is(fd) ) {
		return ts_memfd_fcntl(fd, cmd, arg);
	}
	if ( ts_chan_is(fd) ) {
		return ts_chan_fcntl(fd, cmd, arg);
	}
	if ( ts_gpu_fd_fcntl != NULL ) {
		int r = ts_gpu_fd_fcntl(fd, cmd, arg);

		if ( r >= 0 || errno != EBADF ) {
			return r;
		}
	}
	switch ( cmd ) {
	case F_GETFL:	return O_RDWR;
	case F_GETFD:	return 0;
	default:	return 0;
	}
}

/*
 * fcntl itself: newlib's, built without HAVE_FCNTL, answers ENOSYS for
 * every request and never reaches _fcntl. Every request here takes an
 * int or nothing as its third argument.
 */
int fcntl( int fd, int cmd, ... )
{
	va_list	ap;
	int	arg;

	va_start(ap, cmd);
	arg = va_arg(ap, int);
	va_end(ap);
	return _fcntl(fd, cmd, arg);
}

ssize_t readv( int fd, const struct iovec *iov, int n )
{
	ssize_t	done = 0;
	int	i;

	for ( i = 0; i < n; i++ ) {
		int r = _read(fd, iov[i].iov_base, iov[i].iov_len);

		if ( r < 0 ) return ( done > 0 ) ? done : -1;
		done += r;
		if ( (size_t)r < iov[i].iov_len ) break;
	}
	return done;
}

ssize_t writev( int fd, const struct iovec *iov, int n )
{
	ssize_t	done = 0;
	int	i;

	for ( i = 0; i < n; i++ ) {
		int r = _write(fd, iov[i].iov_base, iov[i].iov_len);

		if ( r < 0 ) return ( done > 0 ) ? done : -1;
		done += r;
		if ( (size_t)r < iov[i].iov_len ) break;
	}
	return done;
}

int _isatty( int fd )
{
	return ( fd >= 0 && fd < FD_BASE );
}

int _unlink( const char *path )
{
	ER	er = fs_unlink(path);

	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	return 0;
}

int _rename( const char *from, const char *to )
{
	ER	er = fs_rename(from, to);

	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	return 0;
}

int mkdir( const char *path, mode_t mode )
{
	ER	er;

	(void)mode;
	er = fs_mkdir(path);
	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	return 0;
}

long sysconf( int name )
{
	switch ( name ) {
	case _SC_PAGESIZE:		return 4096;
	case _SC_NPROCESSORS_CONF:
	case _SC_NPROCESSORS_ONLN: {
		T_TSCPU	c;

		return ( ts_ref_cpu(&c, (SZ)sizeof(c)) > 0 && c.ncpu > 0 ) ? c.ncpu : 1;	/* the number alone */
	}
	case _SC_CLK_TCK:		return 100;
	case _SC_OPEN_MAX:		return 16;
	case _SC_PHYS_PAGES:		return 256 * 1024;
	case _SC_THREAD_STACK_MIN:	return 16384;
	default:
		errno = EINVAL;
		return -1;
	}
}

int getpagesize( void )
{
	return 4096;
}

int posix_memalign( void **p, size_t align, size_t size )
{
	void	*q = memalign(align, size);

	if ( q == NULL ) {
		return ENOMEM;
	}
	*p = q;
	return 0;
}

/* No links on the file layer: nothing is a symbolic link */
ssize_t readlink( const char *path, char *buf, size_t len )
{
	(void)path; (void)buf; (void)len;
	errno = EINVAL;
	return -1;
}

char *realpath( const char *path, char *resolved )
{
	size_t	n = strlen(path);

	if ( resolved == NULL ) {
		resolved = (char *)malloc(n + 1);
		if ( resolved == NULL ) {
			errno = ENOMEM;
			return NULL;
		}
	}
	memcpy(resolved, path, n + 1);
	return resolved;
}

/*
 * At an offset, the descriptor's own neither read nor moved: a file of
 * the file layer by fs_pread and fs_pwrite (threads sharing it may use
 * it at once); a descriptor of this library's own kinds has no offset
 * (ESPIPE), and a BO's PRIME descriptor is moved there and back.
 */
static ssize_t prw( int fd, void *buf, size_t n, off_t off, int wr )
{
	off_t	was, pos;
	INT	r;

	if ( fd < FD_BASE || fd >= SOCK_BASE || ts_evfd_is(fd) || ts_chan_is(fd) || ts_rnd_is(fd) ) {
		errno = ESPIPE;
		return -1;
	}
	if ( ts_gpu_fd_lseek != NULL && ts_gpu_fd_lseek(fd, 0, SEEK_CUR, &pos) == 0 ) {
		was = pos;
		if ( _lseek(fd, off, SEEK_SET) < 0 ) return -1;
		r = wr ? _write(fd, buf, n) : _read(fd, buf, n);
		(void)_lseek(fd, was, SEEK_SET);
		return r;
	}
	r = wr ? fs_pwrite(fd - FD_BASE, buf, (SZ)n, (D)off) : fs_pread(fd - FD_BASE, buf, (SZ)n, (D)off);
	if ( r < 0 ) {
		errno = fs_errno(r);
		return -1;
	}
	return r;
}

ssize_t pread( int fd, void *buf, size_t n, off_t off )
{
	return prw(fd, buf, n, off, 0);
}

ssize_t pwrite( int fd, const void *buf, size_t n, off_t off )
{
	return prw(fd, (void *)buf, n, off, 1);
}

int ftruncate( int fd, off_t len )
{
	ER	er;

	if ( ts_memfd_is(fd) ) {
		return ts_memfd_truncate(fd, (size_t)len);
	}
	if ( fd < FD_BASE || fd >= SOCK_BASE ) {
		errno = EBADF;
		return -1;
	}
	er = fs_ftruncate(fd - FD_BASE, (UD)len);
	if ( er < 0 ) {
		errno = fs_errno(er);
		return -1;
	}
	return 0;
}

int _link( const char *from, const char *to )
{
	(void)from; (void)to;
	errno = EMLINK;
	return -1;
}

/* ---------------------------------------------------------------- the process */

void _exit( int code )
{
	ts_ext_prc(code);
	for ( ;; ) ;
}

/*
 * A signal that ends a process ends it as ts_ter_prc does (its waits
 * are cut and it is collected with TS_ABORT_TERM, read as SIGKILL);
 * signal 0 asks whether it is there. The caller ends another only when
 * it may delete its process object, or is its parent. No other signal
 * is carried between these programs.
 */
int _kill( int pid, int sig )
{
	T_RPRC	r;
	ER	er;

	if ( pid == (int)ts_get_pid() && sig != 0 ) {
		_exit(128 + sig);
	}
	if ( pid <= 0 ) {
		errno = EINVAL;
		return -1;
	}
	if ( sig == 0 ) {
		if ( ts_ref_prc((ID)pid, &r) >= E_OK ) return 0;
		errno = ESRCH;
		return -1;
	}
	if ( sig != SIGKILL && sig != SIGTERM && sig != SIGINT && sig != SIGHUP
	  && sig != SIGQUIT && sig != SIGABRT ) {
		errno = EINVAL;
		return -1;
	}
	er = ts_ter_prc((ID)pid, TS_ABORT_TERM);
	if ( er >= E_OK || er == E_OBJ ) {
		return 0;			/* ending already counts as ended */
	}
	errno = ( er == E_OACV ) ? EPERM : ESRCH;
	return -1;
}

extern ID	ts_random_key( void );

/*
 * The caller restricted (include/ts/sbx.h, design 5.9). What this
 * library opens by name the first time it is used is opened first: the
 * key of 乱数 that getrandom reads. The rest it makes without a name
 * (ob_cre_key: memfd_create, socketpair, the port of epoll), which a
 * restricted process may.
 */
int ts_sandbox_enter( unsigned groups, unsigned how )
{
	ER	er;

	(void)ts_random_key();
	er = ts_set_sbx((UINT)groups, (UINT)how);
	if ( er < E_OK ) {
		errno = ( er == E_PAR ) ? EINVAL : EPERM;
		return -1;
	}
	return 0;
}

/* How a process ended, as POSIX's macros read it */
static int wait_status( INT code )
{
	switch ( code ) {
	case TS_ABORT_FAULT:	return SIGSEGV;
	case TS_ABORT_ILL:	return SIGILL;
	case TS_ABORT_SBX:	return SIGSYS;	/* a call its restriction shuts out (include/ts/sbx.h) */
	default:		return ( code < 0 ) ? SIGKILL : ( code & 0xff ) << 8;
	}
}

/*
 * A child waited for by its number (ts_wai_prc), and collected, as
 * base::Process waits for each it started. WNOHANG answers 0 while it
 * runs. Any child (-1) and groups are not waited for: ts_wai_prc does
 * not say which child it was (EINVAL).
 */
pid_t waitpid( pid_t pid, int *status, int options )
{
	T_PSTS	ps;
	ER	er;

	if ( pid <= 0 ) {
		errno = EINVAL;
		return -1;
	}
	er = ts_wai_prc((ID)pid, &ps, ( options & WNOHANG ) ? TMO_POL : TMO_FEVR);
	if ( er == E_TMOUT ) {
		return 0;
	}
	if ( er < E_OK ) {
		errno = ( er == E_RLWAI ) ? EINTR : ECHILD;
		return -1;
	}
	if ( status != NULL ) *status = wait_status(ps.exitcd);
	return pid;
}

pid_t getppid( void )
{
	T_RPRC	r;

	return ( ts_ref_prc(ts_get_pid(), &r) >= E_OK ) ? (pid_t)r.ppid : 0;
}

int _getpid( void )
{
	return (int)ts_get_pid();
}

int _fork( void )
{
	errno = ENOSYS;
	return -1;
}

int _wait( int *status )
{
	(void)status;
	errno = ECHILD;
	return -1;
}

int _execve( const char *path, char *const argv[], char *const envp[] )
{
	(void)path; (void)argv; (void)envp;
	errno = ENOSYS;
	return -1;
}

/* ---------------------------------------------------------------- time */

static int64_t	rt_offset;		/* CLOCK_REALTIME - CLOCK_MONOTONIC, nanoseconds */
static uint64_t	rt_taken;		/* when it was last read from the calendar */

static uint64_t mono_ns( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return (uint64_t)ns;
}

static void rt_refresh( uint64_t now )
{
	SYSTIM	t;

	if ( tk_get_utc(&t) >= E_OK ) {
		int64_t	ms = ( (int64_t)t.hi << 32 ) | t.lo;

		rt_offset = ms * 1000000LL - (int64_t)now;
		rt_taken = now;
	}
}

void __ts_time_init( void )
{
	rt_refresh(mono_ns());
}

/* The calendar is read again once a second, so that a clock set meanwhile is seen */
int64_t __ts_realtime_offset( void )
{
	uint64_t now = mono_ns();

	if ( now - rt_taken > 1000000000ULL ) {
		rt_refresh(now);
	}
	return rt_offset;
}

int clock_gettime( clockid_t clk, struct timespec *ts )
{
	uint64_t now = mono_ns();
	int64_t	t = (int64_t)now;

	if ( clk == CLOCK_REALTIME ) {
		t += __ts_realtime_offset();
	}
	ts->tv_sec = (time_t)( t / 1000000000LL );
	ts->tv_nsec = (long)( t % 1000000000LL );
	return 0;
}

/* The calendar's time of a broken-down UTC time; days from the civil calendar */
time_t timegm( struct tm *tm )
{
	long long	y = tm->tm_year + 1900LL, m = tm->tm_mon, days;

	y += m / 12;
	m %= 12;
	if ( m < 0 ) {
		m += 12;
		y--;
	}
	if ( m < 2 ) y--;
	{
		long long era = ( y >= 0 ? y : y - 399 ) / 400;
		long long yoe = y - era * 400;
		long long mp = ( m + 9 ) % 12;
		long long doy = ( 153 * mp + 2 ) / 5 + tm->tm_mday - 1;
		long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

		days = era * 146097 + doe - 719468;
	}
	return (time_t)( days * 86400 + tm->tm_hour * 3600LL + tm->tm_min * 60LL + tm->tm_sec );
}

int uname( struct utsname *u )
{
	memset(u, 0, sizeof(*u));
	strcpy(u->sysname, "TessronOS");
	strcpy(u->nodename, "tessronos");
	strcpy(u->release, "1");
	strcpy(u->version, "1");
#if defined(__x86_64__)
	strcpy(u->machine, "x86_64");
#else
	strcpy(u->machine, "aarch64");
#endif
	return 0;
}

int clock_getres( clockid_t clk, struct timespec *ts )
{
	(void)clk;
	if ( ts != NULL ) {
		ts->tv_sec = 0;
		ts->tv_nsec = 1000;
	}
	return 0;
}

int _gettimeofday( struct timeval *tv, void *tz )
{
	struct timespec	ts;

	(void)tz;
	clock_gettime(CLOCK_REALTIME, &ts);
	if ( tv != NULL ) {
		tv->tv_sec = ts.tv_sec;
		tv->tv_usec = ts.tv_nsec / 1000;
	}
	return 0;
}

clock_t _times( struct tms *buf )
{
	clock_t	c = (clock_t)( mono_ns() / ( 1000000000ULL / CLOCKS_PER_SEC ) );

	if ( buf != NULL ) {
		buf->tms_utime = c;
		buf->tms_stime = 0;
		buf->tms_cutime = 0;
		buf->tms_cstime = 0;
	}
	return c;
}

int nanosleep( const struct timespec *req, struct timespec *rem )
{
	uint64_t us = (uint64_t)req->tv_sec * 1000000ULL + (uint64_t)req->tv_nsec / 1000;

	if ( req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L ) {
		errno = EINVAL;
		return -1;
	}
	if ( us > 0 ) {
		(void)tk_dly_tsk_u((RELTIM_U)us);
	}
	if ( rem != NULL ) {
		rem->tv_sec = 0;
		rem->tv_nsec = 0;
	}
	return 0;
}

int usleep( useconds_t us )
{
	if ( us > 0 ) (void)tk_dly_tsk_u((RELTIM_U)us);
	return 0;
}

unsigned sleep( unsigned s )
{
	(void)tk_dly_tsk_u((RELTIM_U)s * 1000000ULL);
	return 0;
}
