/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	cxxrt_int.h
 *	Inside lib/libcxxrt: what its files ask of each other. A descriptor
 *	is told apart by its range, and read, write, close, fcntl and poll
 *	go to the file that has it.
 *
 *	Only plain C types are used: some of the files keep the system's
 *	headers out, whose names are also those of the C library (an ID is
 *	an int here).
 */

#ifndef __CXXRT_INT_H__
#define __CXXRT_INT_H__

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>

struct msghdr;
struct pollfd;

/* ---------------------------------------------------------------- ts_syscalls.c */
int	_open( const char *path, int flags, ... );
int	_stat( const char *path, struct stat *st );
int	_unlink( const char *path );
void	__ts_time_init( void );
/* Nanoseconds between the monotonic clock and CLOCK_REALTIME (lib/libpthread asks too) */
int64_t	__ts_realtime_offset( void );
/* A path a restricted process was refused, said on the console */
void	ts_sbx_path_refused( const char *what, const char *path, int er );
void	ts_sbx_path_ends( const char *what, const char *path );

/* ---------------------------------------------------------------- ts_socket.c: the network sockets */
int	ts_sock_so( int fd );
int	ts_sock_close( int fd );
int	ts_sock_fcntl( int fd, int cmd, int val );
int	ts_sock_poll( const int *fds, const short *events, short *revents, int n, int ms );

/* ---------------------------------------------------------------- ts_evfd.c: eventfds, pipes and epolls */
int	ts_evfd_is( int fd );
long	ts_evfd_read( int fd, void *buf, size_t n );
long	ts_evfd_write( int fd, const void *buf, size_t n );
int	ts_evfd_close( int fd );
int	ts_evfd_forget( int fd );	/* a descriptor about to be closed, taken out of every epoll */
int	ts_wait_fds( struct pollfd *fds, unsigned long nfds, int timeout );	/* poll over any descriptors */

/* ---------------------------------------------------------------- ts_chan.c: the ends of streams between processes, and keys held as descriptors */
int	ts_chan_is( int fd );
int	ts_chan_end( int fd, int *p_key );	/* 1 an end (its key), 0 a descriptor that only holds a key, -1 neither */
int	ts_chan_pair( int type, int sv[2] );
int	ts_chan_close( int fd );
long	ts_chan_read( int fd, void *buf, size_t n, int flags );
long	ts_chan_write( int fd, const void *buf, size_t n, int flags );
long	ts_chan_sendmsg( int fd, const struct msghdr *msg, int flags );
long	ts_chan_recvmsg( int fd, struct msghdr *msg, int flags );
int	ts_chan_shutdown( int fd, int how );
int	ts_chan_fcntl( int fd, int cmd, int arg );
int	ts_chan_fstat( int fd, struct stat *st );

/* ---------------------------------------------------------------- ts_urandom.c: /dev/urandom and /dev/random */
int	ts_rnd_open( const char *path );
int	ts_rnd_is( int fd );
long	ts_rnd_read( int fd, void *buf, size_t n );
long	ts_rnd_write( int fd, const void *buf, size_t n );
int	ts_rnd_close( int fd );

/* ---------------------------------------------------------------- ts_mman.c: the memory objects of memfd_create */
int	ts_memfd_is( int fd );
int	ts_memfd_dup( int fd );
int	ts_memfd_close( int fd );
int	ts_memfd_truncate( int fd, size_t len );
int	ts_memfd_fstat( int fd, struct stat *st );
int	ts_memfd_fcntl( int fd, int cmd, int arg );

#endif /* __CXXRT_INT_H__ */
