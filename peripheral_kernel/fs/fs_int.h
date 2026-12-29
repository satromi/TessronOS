/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fs_int.h
 *	Inside the file management: what fs.c, its pipes, its locks and
 *	its devices give one another and the other parts of the peripheral
 *	kernel, beside the calls of ts/fs.h
 */

#ifndef _FS_FS_INT_H_
#define _FS_FS_INT_H_

#include <ts/fs.h>
#include <ts/uuid.h>

/* fs.c */
IMPORT T_MOUNT	*knl_fs_pipe_mount( void );	/* the mount the pipes are open files of */
IMPORT T_MOUNT	*knl_fs_fd_mount( INT fd );
IMPORT void	knl_fs_keep_regist( BOOL (*has)( T_MOUNT *m ), void (*drop)( T_MOUNT *m, UD ino, BOOL all ) );
IMPORT CONST char *knl_fs_fimp_name( INT i );

/* pipefs.c */
IMPORT ER	knl_pipe_init( void );
IMPORT ER	knl_pipe_make( T_FILE *rd, T_FILE *wr );
IMPORT ER	knl_fifo_open( CONST TS_UUID *u, UINT oflags, T_FILE *f );

/* fslock.c: the locks of a file, by its mount and number */
IMPORT void	knl_fslk_close( void *m, UD ino, ID pid );
IMPORT void	knl_fslk_last( void *m, UD ino, T_FILE *f );
IMPORT ER	knl_fslk_op( void *m, UD ino, T_FILE *f, INT cmd, T_FSLOCK *lk, ID owner, D start, D end );

/* objfs.c: the number of the file of an object (T_FSTAT.ino), its UUID hashed (FNV-1a) */
Inline UD knl_objfs_ino( CONST TS_UUID *u )
{
	UD	h = 1469598103934665603ULL;
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		h = ( h ^ u->b[i] ) * 1099511628211ULL;
	}
	return h & 0x7FFFFFFFFFFFFFFFULL;
}

/* devfs.c */
IMPORT ID	knl_ttydev_fg( INT no );

#endif /* _FS_FS_INT_H_ */
