/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bootlogfs.c
 *	The file layer for the records of a PC's start
 *	(kernel/sysdepend/x64/bootlog.c, T_BOOTLOGFS)
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include "sysdepend/x64/boot_ext.h"
#include "devprc.h"

LOCAL BOOL bf_mounted( CONST char *vol )
{
	return knl_fs_mount_of(vol, NULL);
}

LOCAL ER bf_mount( CONST char *vol, CONST char *path )
{
	return fs_attach("fatfs", vol, path, 0);
}

LOCAL ER bf_unmount( CONST char *path )
{
	return fs_detach(path);
}

LOCAL ER bf_put( CONST char *path, CONST UB *a, INT alen, CONST UB *b, INT blen )
{
	INT	fd;
	ER	er = E_OK;

	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) {
		return (ER)fd;
	}
	if ( alen > 0 && fs_write(fd, a, alen) != alen ) er = E_IO;
	if ( er >= E_OK && blen > 0 && fs_write(fd, b, blen) != blen ) er = E_IO;
	fs_close(fd);
	return er;
}

LOCAL void bf_move( CONST char *from, CONST char *to )
{
	(void)fs_unlink(to);
	(void)fs_rename(from, to);
}

LOCAL void bf_mkdir( CONST char *path )
{
	(void)fs_mkdir(path);
}

LOCAL void bf_sync( void )
{
	(void)fs_sync();
}

LOCAL CONST T_BOOTLOGFS	bootlogfs = {
	bf_mounted, bf_mount, bf_unmount, bf_put, bf_move, bf_mkdir, bf_sync
};

EXPORT void knl_bootlogfs_regist( void )
{
	knl_bootlog_hook(&bootlogfs);
}
