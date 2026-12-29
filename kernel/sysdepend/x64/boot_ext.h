/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	boot_ext.h
 *	What the start of a PC tells the rest of the system: the record of
 *	the console kept in files (bootlog.c), and the volumes it started
 *	from (bootdisk.c)
 */

#ifndef __BOOT_EXT_H__
#define __BOOT_EXT_H__

#include <ts/bootlog.h>

/*
 * bootlog.c: what the console says, kept; the files written from the
 * time /boot is mounted, and once more soon after knl_bootlog_soon; a
 * stop marked passed on to the task that writes them (timer interrupt)
 */
IMPORT void	knl_bootlog_put( const UB *buf, INT size );
IMPORT void	knl_bootlog_start( void );
IMPORT void	knl_bootlog_kick( void );

/*
 * bootlog.c: the machine going off or starting again: the files
 * written a last time, then /boot and /tslog unmounted
 */
IMPORT void	knl_bootlog_final( CONST char *why );
IMPORT void	knl_bootlog_unmount( void );

/*
 * bootdisk.c: the disk it started from looked for, and again; the
 * log's volume, "" for none; what was found, for the record
 */
IMPORT BOOL	knl_bootdisk_find( CONST T_BOOTINFO *bi, TMO tmo );
IMPORT BOOL	knl_bootdisk_again( void );
IMPORT unsigned char	knl_logvol_name[L_DEVNM + 1];
IMPORT unsigned char	knl_bootdisk_note[256];

/*
 * fbcon.c: the start-up's watch, from each processor's timer; a square
 * drawn before there is a console; what is called before the console
 * draws on a screen the driver has had, NULL for nothing
 */
IMPORT void	knl_fbcon_watch( UD now, UD frq, INT me, INT ticking, INT online, CONST UB *quiet );
IMPORT void	knl_fbcon_mark( CONST T_BOOTINFO *bi, UW k, UW r, UW g, UW b );
IMPORT void	(*knl_fbcon_wake)( void );

/* gfxdump.c: the display's registers, for the record */
IMPORT INT	knl_gfx_report( char *buf, INT max );

/* bootdisk.c: the devices of the system volume and of the EFI system partition, "" for none */
IMPORT unsigned char	knl_sysvol_name[];
IMPORT unsigned char	knl_bootvol_name[];

/*
 * What the start's records need of the file layer (bootlog.c), registered
 * once before any device is started; every entry is there. Used only once
 * knl_bootlog_start was called, by a task.
 *
 *	mounted	whether the FAT volume of that name is mounted
 *	mount	it is, on path; unmount: it no longer is
 *	put	a file made of a and then b, in the place of the one there was
 *	move	a file given another name, in the place of the one there was
 *	mkdir	a directory made, unless it is there
 *	sync	what the file layer keeps, written out
 */
typedef struct {
	BOOL	(*mounted)( CONST char *vol );
	ER	(*mount)( CONST char *vol, CONST char *path );
	ER	(*unmount)( CONST char *path );
	ER	(*put)( CONST char *path, CONST UB *a, INT alen, CONST UB *b, INT blen );
	void	(*move)( CONST char *from, CONST char *to );
	void	(*mkdir)( CONST char *path );
	void	(*sync)( void );
} T_BOOTLOGFS;

IMPORT void	knl_bootlog_hook( CONST T_BOOTLOGFS *h );

#endif /* __BOOT_EXT_H__ */
